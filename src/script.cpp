#include "script.h"
#include "http.h"
#include "navigation.h"

#include <quickjs.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sbl {
namespace {

constexpr std::size_t js_heap_limit = 12u * 1024u * 1024u; // 12 MiB of JS heap per page
constexpr std::size_t js_stack_limit = 512u * 1024u;       // 512 KiB of JS stack per page
constexpr std::chrono::milliseconds operation_deadline{120};
constexpr std::size_t job_budget = 4096;   // microtasks run per operation
constexpr std::size_t timer_limit = 128;   // live timers per page
constexpr std::size_t fetch_limit = 16;    // queued fetch requests per page and per operation
constexpr std::size_t text_cap = 4096;     // title and URL strings handed back to the host
constexpr long long timer_cap_ms = 60'000;
constexpr int next_ms_ceiling = 3'600'000;

constexpr std::string_view dom_script =
#include "dom.inc"
    ;

} // namespace

struct Script::Impl {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    ScriptUpdate* out = nullptr;
    std::string last_title;
    std::wstring address;
    std::chrono::steady_clock::time_point deadline{};
    bool armed = false;
    bool interrupted = false;

    unsigned next_fetch = 1;
    unsigned next_timer = 1;
    std::vector<std::pair<unsigned, JSValue>> pending; // fetch id -> [resolve, reject]

    struct Timer {
        unsigned id = 0;
        long long due = 0;
        long long period = 0;
        JSValue fn = JS_UNDEFINED;
    };
    std::vector<Timer> timers;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() { release(); }

    static long long clock_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    static int interrupt_cb(JSContext*, void* opaque) {
        auto* p = static_cast<Impl*>(opaque);
        if (!p || !p->armed) return 0;
        if (std::chrono::steady_clock::now() < p->deadline) return 0;
        p->interrupted = true;
        return 1;
    }

    void arm() {
        interrupted = false;
        deadline = std::chrono::steady_clock::now() + operation_deadline;
        armed = true;
    }

    void disarm() { armed = false; }

    // Drops every JS value and the whole runtime. Called on interrupts and page unloads.
    void release() {
        if (ctx) {
            for (auto& p : pending) JS_FreeValue(ctx, p.second); // the [resolve, reject] pair
            for (auto& t : timers) JS_FreeValue(ctx, t.fn);
        }
        pending.clear();
        timers.clear();
        if (ctx) {
            JS_FreeContext(ctx);
            ctx = nullptr;
        }
        if (rt) {
            JS_FreeRuntime(rt);
            rt = nullptr;
        }
        armed = false;
        interrupted = false;
        out = nullptr;
    }

    bool ensure() {
        if (ctx) return true;
        rt = JS_NewRuntime();
        if (!rt) return false;
        JS_SetRuntimeInfo(rt, "SentinelBrowserLITE");
        JS_SetMemoryLimit(rt, js_heap_limit);
        JS_SetMaxStackSize(rt, js_stack_limit);
        JS_SetInterruptHandler(rt, &Impl::interrupt_cb, this);
        // The runtime records the stack top where it is created; with a 512 KiB limit
        // a runtime made inside a later, deeper frame would see those frames as overflow.
        JS_UpdateStackTop(rt);
        ctx = JS_NewContext(rt);
        if (!ctx) {
            JS_FreeRuntime(rt);
            rt = nullptr;
            return false;
        }
        JS_SetContextOpaque(ctx, this);
        return true;
    }

    static Impl* self(JSContext* ctx) { return static_cast<Impl*>(JS_GetContextOpaque(ctx)); }

    std::string text(JSValueConst v) {
        std::string s;
        if (!ctx) return s;
        const char* p = JS_ToCString(ctx, v);
        if (!p) return s;
        s.assign(p);
        JS_FreeCString(ctx, p);
        return s;
    }

    std::string error_text() {
        if (!ctx) return "script error";
        JSValue e = JS_GetException(ctx);
        std::string msg;
        if (JS_IsObject(e)) {
            JSValue m = JS_GetPropertyStr(ctx, e, "message");
            if (JS_IsException(m)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
            } else {
                if (!JS_IsUndefined(m) && !JS_IsNull(m)) msg = text(m);
                JS_FreeValue(ctx, m);
            }
        }
        if (msg.empty()) msg = text(e);
        JS_FreeValue(ctx, e);
        if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
        if (msg.empty()) msg = "script error";
        if (msg.size() > 512) msg.resize(512);
        return msg;
    }

    JSValue bridge() {
        if (!ctx) return JS_UNDEFINED;
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue b = JS_GetPropertyStr(ctx, g, "__sbl");
        JS_FreeValue(ctx, g);
        return b;
    }

    JSValue call_bridge(const char* name, int argc, JSValueConst* argv) {
        if (!ctx) return JS_EXCEPTION;
        JSValue b = bridge();
        if (JS_IsException(b)) clear_pending();
        if (!JS_IsObject(b)) {
            JS_FreeValue(ctx, b);
            return JS_ThrowInternalError(ctx, "page has no bridge");
        }
        JSValue fn = JS_GetPropertyStr(ctx, b, name);
        if (JS_IsException(fn)) clear_pending();
        if (!JS_IsFunction(ctx, fn)) {
            JS_FreeValue(ctx, fn);
            JS_FreeValue(ctx, b);
            return JS_ThrowInternalError(ctx, "page has no bridge.%s", name);
        }
        JSValue r = JS_Call(ctx, fn, b, argc, argv);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, b);
        return r;
    }

    void clear_pending() {
        if (ctx && JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    }

    // Calls a bridge function, owning the argument array. Escapes as OOM when an
    // argument could not be allocated so a huge page cannot corrupt the call.
    JSValue call_bridge_checked(const char* name, JSValue* args, int n) {
        for (int i = 0; i < n; ++i) {
            if (!JS_IsException(args[i])) continue;
            for (int j = 0; j < n; ++j) {
                if (JS_IsException(args[j])) clear_pending();
                else JS_FreeValue(ctx, args[j]);
            }
            return JS_ThrowOutOfMemory(ctx);
        }
        JSValue r = call_bridge(name, n, args);
        for (int i = 0; i < n; ++i) JS_FreeValue(ctx, args[i]);
        return r;
    }

    // Reports a script error to the page (window.onerror and the error event).
    void report(const std::string& msg) {
        if (!ctx || interrupted) return;
        JSValue args[1] = {JS_NewStringLen(ctx, msg.data(), msg.size())};
        JSValue r = call_bridge_checked("report", args, 1);
        if (JS_IsException(r)) clear_pending();
        else JS_FreeValue(ctx, r);
    }

    // Frees a bridge result, reporting exceptions instead of letting them escape.
    void done(JSValue v) {
        if (!ctx) return;
        if (JS_IsException(v)) {
            report(error_text());
            return;
        }
        JS_FreeValue(ctx, v);
    }

    bool eval(std::string_view code, const char* name) {
        if (!ctx || interrupted) return false;
        JSValue r = JS_Eval(ctx, code.data(), code.size(), name, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) {
            report(error_text());
            return false;
        }
        JS_FreeValue(ctx, r);
        return true;
    }

    void fire(const char* kind) {
        if (!ctx || interrupted) return;
        JSValue args[1] = {JS_NewString(ctx, kind)};
        done(call_bridge_checked("fire", args, 1));
    }

    std::string markup() {
        if (!ctx || interrupted || !out) return {};
        // The bridge consumes the dirty flag once and returns an empty string on idle ticks.
        JSValue r = call_bridge("html", 0, nullptr);
        if (JS_IsException(r)) {
            report(error_text());
            return {};
        }
        std::string s = JS_IsString(r) ? text(r) : std::string{};
        JS_FreeValue(ctx, r);
        return s;
    }

    void drain() {
        if (!rt) return;
        for (std::size_t n = 0; n < job_budget; ++n) {
            if (interrupted || !rt || !JS_IsJobPending(rt)) return;
            JSContext* jc = nullptr;
            int rc = JS_ExecutePendingJob(rt, &jc);
            if (rc < 0) {
                report(error_text());
                return;
            }
            if (rc == 0) return;
        }
    }

    void run_timers() {
        const long long now = clock_ms();
        std::vector<unsigned> due;
        due.reserve(timers.size());
        for (const auto& t : timers)
            if (t.due <= now) due.push_back(t.id);
        for (unsigned id : due) {
            if (!ctx || interrupted) return;
            std::size_t idx = timers.size();
            for (std::size_t i = 0; i < timers.size(); ++i) {
                if (timers[i].id == id) {
                    idx = i;
                    break;
                }
            }
            if (idx == timers.size()) continue; // cleared by a callback
            Timer& slot = timers[idx];
            const long long period = slot.period;
            JSValue fn = JS_DupValue(ctx, slot.fn);
            if (period > 0) {
                slot.due = clock_ms() + period;
            } else {
                JS_FreeValue(ctx, slot.fn);
                timers.erase(timers.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
            JS_FreeValue(ctx, fn);
            done(r);
        }
    }

    int next_delay() const {
        if (timers.empty()) return -1;
        const long long now = clock_ms();
        long long best = -1;
        for (const auto& t : timers) {
            long long d = t.due - now;
            if (d < 0) d = 0;
            if (best < 0 || d < best) best = d;
        }
        if (best < 0) return -1;
        if (best > timer_cap_ms) best = timer_cap_ms;
        if (best > next_ms_ceiling) best = next_ms_ceiling;
        return static_cast<int>(best);
    }

    void begin(ScriptUpdate& u) {
        u.title = last_title;
        out = &u;
        arm();
    }

    void finish(ScriptUpdate& u) {
        if (interrupted) {
            u.html.clear();
            u.interrupted = true;
            u.next_ms = -1;
            u.title = last_title;
            disarm();
            release(); // the whole runtime goes away after an interrupt
            return;
        }
        u.next_ms = next_delay();
        out = nullptr;
        disarm();
    }

    void install_bridge() {
        JSValue b = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, b, "title", JS_NewCFunction(ctx, &Impl::js_title, "title", 1));
        JS_SetPropertyStr(ctx, b, "controlWrite", JS_NewCFunction(ctx, &Impl::js_control_write, "controlWrite", 0));
        JS_SetPropertyStr(ctx, b, "timerAdd", JS_NewCFunction(ctx, &Impl::js_timer_add, "timerAdd", 3));
        JS_SetPropertyStr(ctx, b, "timerClear", JS_NewCFunction(ctx, &Impl::js_timer_clear, "timerClear", 1));
        JS_SetPropertyStr(ctx, b, "fetch", JS_NewCFunction(ctx, &Impl::js_fetch, "fetch", 2));
        JS_SetPropertyStr(ctx, b, "open", JS_NewCFunction(ctx, &Impl::js_open, "open", 1));
        JS_SetPropertyStr(ctx, b, "navigate", JS_NewCFunction(ctx, &Impl::js_navigate, "navigate", 3));
        JS_SetPropertyStr(ctx, b, "close", JS_NewCFunction(ctx, &Impl::js_close, "close", 0));
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__sbl", b);
        JS_FreeValue(ctx, g);
    }

    static JSValue rejected(JSContext* ctx, const char* msg) {
        JSValue funcs[2];
        JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise)) return promise;
        JSValue err = JS_NewPlainError(ctx, "%s", msg);
        JSValue r = JS_Call(ctx, funcs[1], JS_UNDEFINED, 1, &err);
        if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx));
        else JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, err);
        JS_FreeValue(ctx, funcs[0]);
        JS_FreeValue(ctx, funcs[1]);
        return promise;
    }

    static JSValue js_control_write(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        if (auto* p = self(ctx); p && p->out) p->out->controls_changed = true;
        return JS_UNDEFINED;
    }

    static JSValue js_title(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p) return JS_UNDEFINED;
        std::string t;
        if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
            const char* s = JS_ToCString(ctx, argv[0]);
            if (!s) return JS_EXCEPTION;
            t.assign(s);
            JS_FreeCString(ctx, s);
        }
        if (t.size() > text_cap) t.resize(text_cap);
        p->last_title = t;
        if (p->out) p->out->title = t;
        return JS_UNDEFINED;
    }

    static JSValue js_timer_add(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p) return JS_UNDEFINED;
        if (argc < 3 || !JS_IsFunction(ctx, argv[2])) return JS_UNDEFINED;
        if (p->timers.size() >= timer_limit) return JS_ThrowRangeError(ctx, "too many timers");
        double delay = 0;
        if (JS_ToFloat64(ctx, &delay, argv[0]) < 0) return JS_EXCEPTION;
        const int repeat = JS_ToBool(ctx, argv[1]);
        if (repeat < 0) return JS_EXCEPTION;
        long long ms = 0;
        if (std::isfinite(delay) && delay > 0) ms = delay >= timer_cap_ms ? timer_cap_ms : static_cast<long long>(delay);
        Timer t;
        t.id = p->next_timer++;
        t.due = clock_ms() + ms;
        if (repeat) t.period = ms > 0 ? ms : 1;
        t.fn = JS_DupValue(ctx, argv[2]);
        p->timers.push_back(t);
        return JS_NewUint32(ctx, t.id);
    }

    static JSValue js_timer_clear(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || argc < 1) return JS_UNDEFINED;
        int32_t id = 0;
        if (JS_ToInt32(ctx, &id, argv[0]) < 0) return JS_EXCEPTION;
        for (std::size_t i = 0; i < p->timers.size(); ++i) {
            if (p->timers[i].id == static_cast<unsigned>(id)) {
                JS_FreeValue(ctx, p->timers[i].fn);
                p->timers.erase(p->timers.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        return JS_UNDEFINED;
    }

    static JSValue js_fetch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out) return rejected(ctx, "fetch: no document");
        if (argc < 1) return rejected(ctx, "fetch: missing url");
        const char* s = JS_ToCString(ctx, argv[0]);
        if (!s) return JS_EXCEPTION;
        std::string url(s);
        JS_FreeCString(ctx, s);
        if (url.empty() || url.size() > text_cap) return rejected(ctx, "fetch: bad url");
        if (p->pending.size() >= fetch_limit || p->out->fetches.size() >= fetch_limit)
            return rejected(ctx, "fetch: too many requests");
        JSValue funcs[2];
        JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise)) return promise;
        JSValue pair = JS_NewArray(ctx);
        if (JS_IsException(pair)) {
            JS_FreeValue(ctx, funcs[0]);
            JS_FreeValue(ctx, funcs[1]);
            JS_FreeValue(ctx, promise);
            return JS_EXCEPTION;
        }
        JS_SetPropertyUint32(ctx, pair, 0, funcs[0]);
        JS_SetPropertyUint32(ctx, pair, 1, funcs[1]);
        const unsigned id = p->next_fetch++;
        p->pending.emplace_back(id, pair);
        // History can change the document URL again before the host receives this batch.
        p->out->fetches.push_back({id, std::move(url), argc > 1 && JS_ToBool(ctx, argv[1]) > 0, p->address});
        return promise;
    }

    static JSValue js_open(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc < 1) return JS_UNDEFINED;
        const char* s = JS_ToCString(ctx, argv[0]);
        if (!s) return JS_EXCEPTION;
        p->out->popup.assign(s);
        JS_FreeCString(ctx, s);
        if (p->out->popup.size() > text_cap) p->out->popup.resize(text_cap);
        return JS_TRUE;
    }

    static JSValue js_navigate(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) return JS_UNDEFINED;
        const auto kind = p->text(argv[1]);
        const auto mode = kind == "pushState" ? ScriptNavigation::PushState :
                          kind == "replaceState" ? ScriptNavigation::ReplaceState :
                          kind == "replace" ? ScriptNavigation::Replace :
                          kind == "reload" ? ScriptNavigation::Reload : ScriptNavigation::Assign;
        const bool history = mode == ScriptNavigation::PushState || mode == ScriptNavigation::ReplaceState;
        auto url = mode == ScriptNavigation::Reload ? p->address : resolve_link(p->address, wide(p->text(argv[0])));
        if (url.empty() || url.size() > 8192 || (history && !same_web_origin(p->address, url)))
            return JS_ThrowRangeError(ctx, "invalid navigation URL");
        std::string state;
        if (history && argc > 2 && JS_IsString(argv[2])) state = p->text(argv[2]);
        if (state.size() > 8192 || p->out->navigations.size() >= 100)
            return JS_ThrowRangeError(ctx, "history limit reached");
        const auto base = [](std::wstring_view value) { return value.substr(0, value.find(L'#')); };
        const bool fragment = mode != ScriptNavigation::Reload && base(url) == base(p->address) &&
                              (url != p->address || url.find(L'#') != url.npos);
        if (!history && fragment && url == p->address) return JS_UNDEFINED;
        // Full navigation replaces the runtime after dispatch. In-page changes are visible immediately.
        JSValue result = JS_UNDEFINED;
        if (history || fragment) {
            const auto canonical = utf8(url);
            result = JS_NewStringLen(ctx, canonical.data(), canonical.size());
            if (JS_IsException(result)) return result;
            p->address = url;
        }
        p->out->navigations.push_back({mode, std::move(url), std::move(state)});
        return result;
    }

    static JSValue js_close(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        auto* p = self(ctx);
        if (p && p->out) p->out->close = true;
        return JS_UNDEFINED;
    }

    JSValue settle(bool ok, int status, const std::string& body, JSValue pair) {
        JSValue value;
        if (ok) {
            JSValue args[2] = {JS_NewInt32(ctx, status), JS_NewStringLen(ctx, body.data(), body.size())};
            value = call_bridge("__response", 2, args);
            for (auto& a : args) JS_FreeValue(ctx, a);
        } else {
            const char text_value[] = "fetch failed";
            JSValue arg = JS_NewStringLen(ctx, text_value, sizeof(text_value) - 1);
            value = call_bridge("__error", 1, &arg);
            JS_FreeValue(ctx, arg);
        }
        if (JS_IsException(value)) {
            done(value);
            return JS_UNDEFINED;
        }
        JSValue fn = JS_GetPropertyUint32(ctx, pair, ok ? 0 : 1);
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 1, &value);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, value);
        return r;
    }
};

Script::Script() : impl_(std::make_unique<Impl>()) {}
Script::~Script() = default;

ScriptUpdate Script::start(const std::string& url, const std::string& title, const std::string& nodes_json,
                           const std::vector<std::string>& scripts, ScriptViewport viewport,
                           const std::vector<std::pair<unsigned, std::string>>& edits, ScriptHistory history) {
    ScriptUpdate u;
    impl_->release();
    impl_->address = wide(url);
    impl_->last_title = title;
    if (title.size() > text_cap) impl_->last_title.resize(text_cap);
    u.title = impl_->last_title;
    if (!impl_->ensure()) return u;
    impl_->begin(u);
    impl_->install_bridge();
    if (!impl_->eval(dom_script, "<sentinel-dom>")) {
        impl_->finish(u);
        return u;
    }
    JSContext* ctx = impl_->ctx;
    if (!impl_->interrupted) {
        JSValue values = edits.empty() ? JS_UNDEFINED : JS_NewObject(ctx);
        for (const auto& [id, value] : edits) {
            if (JS_IsException(values)) break;
            JSValue text = JS_NewStringLen(ctx, value.data(), value.size());
            if (JS_IsException(text) || JS_SetPropertyUint32(ctx, values, id, text) < 0) {
                JS_FreeValue(ctx, values);
                values = JS_EXCEPTION;
                break;
            }
        }
        JSValue args[10] = {JS_NewStringLen(ctx, nodes_json.data(), nodes_json.size()),
                           JS_NewStringLen(ctx, impl_->last_title.data(), impl_->last_title.size()),
                           JS_NewStringLen(ctx, url.data(), url.size()), JS_NewInt32(ctx, viewport.width),
                           JS_NewInt32(ctx, viewport.height), JS_NewInt32(ctx, viewport.dpi), values,
                           JS_NewUint32(ctx, history.past), JS_NewUint32(ctx, history.future),
                           history.state.empty() ? JS_NULL : JS_NewStringLen(ctx, history.state.data(), history.state.size())};
        JSValue r = impl_->call_bridge_checked("build", args, 10);
        if (JS_IsException(r)) {
            impl_->clear_pending();
            impl_->interrupted = true;
        } else JS_FreeValue(ctx, r);
    }
    for (const std::string& code : scripts) {
        if (impl_->interrupted) break;
        impl_->eval(std::string_view(code.data(), code.size()), "<script>");
    }
    impl_->fire("DOMContentLoaded");
    impl_->fire("load");
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::location(const std::string& url, ScriptHistory history, bool traversal) {
    ScriptUpdate u;
    u.title = impl_->last_title;
    JSContext* ctx = impl_->ctx;
    if (!ctx) return u;
    impl_->begin(u);
    impl_->address = wide(url);
    JSValue args[] = {JS_NewStringLen(ctx, url.data(), url.size()), JS_NewUint32(ctx, history.past),
                      JS_NewUint32(ctx, history.future),
                      history.state.empty() ? JS_NULL : JS_NewStringLen(ctx, history.state.data(), history.state.size()),
                      JS_NewBool(ctx, traversal)};
    impl_->done(impl_->call_bridge_checked("location", args, 5));
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::resize(ScriptViewport viewport) {
    ScriptUpdate u;
    u.title = impl_->last_title;
    JSContext* ctx = impl_->ctx;
    if (!ctx) return u;
    impl_->begin(u);
    JSValue args[3] = {JS_NewInt32(ctx, viewport.width), JS_NewInt32(ctx, viewport.height),
                       JS_NewInt32(ctx, viewport.dpi)};
    impl_->done(impl_->call_bridge_checked("resize", args, 3));
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::event(unsigned node, const std::string& kind, const std::string& value, unsigned submitter) {
    ScriptUpdate u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    impl_->begin(u);
    JSContext* ctx = impl_->ctx;
    JSValue args[4] = {JS_NewUint32(ctx, node), JS_NewStringLen(ctx, kind.data(), kind.size()),
                       JS_NewStringLen(ctx, value.data(), value.size()), JS_NewUint32(ctx, submitter)};
    JSValue r = impl_->call_bridge_checked("dispatch", args, 4);
    if (JS_IsException(r)) {
        impl_->done(r);
    } else {
        u.prevented = JS_ToBool(ctx, r) > 0;
        JS_FreeValue(ctx, r);
    }
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::tick() {
    ScriptUpdate u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    impl_->begin(u);
    impl_->run_timers();
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::response(unsigned id, int status, const std::string& body) {
    ScriptUpdate u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    std::size_t idx = impl_->pending.size();
    for (std::size_t i = 0; i < impl_->pending.size(); ++i) {
        if (impl_->pending[i].first == id) {
            idx = i;
            break;
        }
    }
    if (idx == impl_->pending.size()) return u; // late or unknown response
    impl_->begin(u);
    JSContext* ctx = impl_->ctx;
    JSValue pair = impl_->pending[idx].second;
    impl_->pending.erase(impl_->pending.begin() + static_cast<std::ptrdiff_t>(idx));
    JSValue r = impl_->settle(status > 0, status, body, pair);
    JS_FreeValue(ctx, pair);
    impl_->done(r);
    impl_->drain();
    u.html = impl_->markup();
    impl_->finish(u);
    return u;
}

} // namespace sbl
