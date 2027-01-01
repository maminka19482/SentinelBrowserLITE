#include "script.h"
#include "load_profile.h"
#include "document.h"
#include "markup_writer.h"
#include "http.h"
#include "fetch.h"
#include "intl.h"
#include "navigation.h"
#include "reader.h"
#include "css_support.h"
#include "css_controls.h"
#include "css_selectors.h"
#include "css_ident.h"

#include "quickjs_scan.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sbl {
namespace {

constexpr std::size_t js_heap_limit = 128u * 1024u * 1024u; // Allocated on demand, bounded per page.
constexpr std::size_t js_stack_limit = 512u * 1024u;       // 512 KiB of JS stack per page
constexpr std::chrono::milliseconds operation_deadline{1000};
constexpr std::chrono::milliseconds batch_deadline{120};
constexpr std::chrono::milliseconds large_script_deadline{500};
constexpr std::chrono::milliseconds interactive_turn{8};
constexpr unsigned startup_slices = 32;
constexpr std::size_t job_budget = 4096;   // microtasks run per operation
constexpr std::size_t timer_limit = 128;   // live timers per page
constexpr std::size_t task_limit = 256;    // queued message callbacks, separate from timers
constexpr std::size_t fetch_limit = 16;    // queued fetch requests per page and per operation
constexpr std::size_t text_cap = 4096;     // title and URL strings handed back to the host
constexpr long long timer_cap_ms = 60'000;
constexpr int next_ms_ceiling = 3'600'000;

#include "bridge_bytecode.h"

// QuickJS supplies a null-prototype copy containing only string attributes.
// Validate once during parsing (or before queuing a dynamic import).
int check_module_attributes(JSContext* ctx, void*, JSValueConst attributes) {
    if (!JS_IsObject(attributes)) return 0;
    JSPropertyEnum* names = nullptr;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &names, &count, attributes, JS_GPN_STRING_MASK) < 0) return -1;
    JS_FreePropertyEnum(ctx, names, count);
    if (!count) return 0;
    if (count == 1) {
        JSValue type = JS_GetPropertyStr(ctx, attributes, "type");
        if (JS_IsException(type)) return -1;
        if (JS_IsString(type)) {
            std::size_t size = 0;
            const char* value = JS_ToCStringLen(ctx, &size, type);
            JS_FreeValue(ctx, type);
            if (!value) return -1;
            const bool json = std::string_view(value, size) == "json";
            JS_FreeCString(ctx, value);
            if (json) return 0;
        } else JS_FreeValue(ctx, type);
    }
    JS_ThrowTypeError(ctx, "Unsupported module attributes");
    return -1;
}

std::optional<ModuleType> module_type(JSContext* ctx, JSValueConst attributes) {
    if (!JS_IsObject(attributes)) return ModuleType::JavaScript;
    JSValue type = JS_GetPropertyStr(ctx, attributes, "type");
    if (JS_IsException(type)) return {};
    const bool json = JS_IsString(type);
    JS_FreeValue(ctx, type);
    return json ? ModuleType::Json : ModuleType::JavaScript;
}

struct ImportScan {
    std::wstring_view origin, base;
    std::stop_token cancel;
    const ImportMap* map;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + operation_deadline;
    ModuleImports urls{};

    bool stopped() const { return cancel.stop_requested() || std::chrono::steady_clock::now() >= deadline; }
    static int interrupt(JSContext*, void* opaque) { return static_cast<ImportScan*>(opaque)->stopped(); }

    static char* normalize(JSContext* ctx, const char*, const char* name, void* opaque) {
        auto& scan = *static_cast<ImportScan*>(opaque);
        try {
            const auto url = module_url(scan.origin, scan.base, name, scan.map);
            if (!url.empty() && !scan.stopped()) return js_strdup(ctx, url.c_str());
            JS_ThrowReferenceError(ctx, "Invalid module import");
        } catch (...) { JS_ThrowOutOfMemory(ctx); }
        return nullptr;
    }

    static JSModuleDef* record(JSContext* ctx, const char* name, void* opaque, JSValueConst attributes) {
        auto& scan = *static_cast<ImportScan*>(opaque);
        if (scan.urls.size() >= max_modules) {
            JS_ThrowRangeError(ctx, "Module import limit");
            return nullptr;
        }
        const auto type = module_type(ctx,attributes);
        if (!type) return nullptr;
        try { scan.urls.push_back({name,*type}); }
        catch (...) { JS_ThrowOutOfMemory(ctx); return nullptr; }
        // Compile-only resolution needs a cached definition for each distinct name, never its exports.
        return JS_NewCModule(ctx, name, nullptr);
    }
};

struct ModuleLoader {
    // Allocated only for pages that use modules. Source text is released as
    // QuickJS takes ownership of the compiled definitions. URL metadata stays
    // valid for import() calls from functions invoked long after startup.
    std::vector<ModuleSource> sources;
    std::wstring_view origin;
    const ImportMap* map;
    using Set = std::bitset<max_modules>;
    Set failed{}, loading{};
    std::array<Set, max_modules> imports{};
    struct Waiter { std::size_t index; JSValue token, attributes; };
    std::vector<Waiter> waiters;

    bool address_allowed(std::string_view url) const {
        return url.size() <= 8192 && web_address(wide(url)) &&
            (!origin.starts_with(L"https://") || url.starts_with("https://"));
    }

    ModuleLoader(JSRuntime* rt, std::wstring_view origin, const ImportMap* map, std::vector<ModuleSource> initial = {})
        : sources(std::move(initial)), origin(origin), map(map) {
        for (std::size_t i = 0; i < sources.size(); ++i) {
            if (sources[i].failed) failed.set(i);
            if (sources[i].base == sources[i].name) std::string{}.swap(sources[i].base);
        }
        JS_SetRuntimeOpaque(rt,this);
        JS_SetModuleLoaderFunc2(rt, nullptr, load, check_module_attributes, this);
        JS_SetModuleNormalizeFunc2(rt, normalize);
    }

    std::size_t index(std::string_view name, ModuleType type) const {
        for (std::size_t i = 0; i < sources.size(); ++i)
            if (sources[i].type == type && sources[i].name == name) return i;
        return max_modules;
    }

    const ModuleSource* find(std::string_view name, ModuleType type = ModuleType::JavaScript) const {
        const auto i = index(name,type);
        return i < max_modules && !failed[i] && !loading[i] ? &sources[i] : nullptr;
    }

    static char* normalize(JSContext* ctx, const char* from, const char* name, JSValueConst attributes, void* opaque) {
        auto* loader = static_cast<ModuleLoader*>(opaque);
        const auto type = module_type(ctx,attributes);
        if (!type) return nullptr;
        try {
            if (loader) {
                if (std::string_view(from) == "<entry>") {
                    if (loader->find(name,*type)) return js_strdup(ctx, name);
                } else if (const auto* parent = loader->find(from)) {
                    const auto url = module_url(loader->origin, wide(parent->url()), name, loader->map);
                    if (const auto* dep = url.empty() ? nullptr : loader->find(url,*type)) {
                        const auto* first = loader->sources.data();
                        loader->imports[parent - first].set(dep - first);
                        return js_strdup(ctx, url.c_str());
                    }
                }
            }
            JS_ThrowReferenceError(ctx, "Module unavailable: %.256s", name);
        } catch (...) { JS_ThrowOutOfMemory(ctx); }
        return nullptr;
    }

    // The source index survives vector growth, detached calls and writes to
    // import.meta.url. Resolving a name never spends a slot or fetches a URL.
    static JSValue resolve(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int index) {
        if (!argc) return JS_ThrowTypeError(ctx,"Expected a module specifier");
        auto& loader = *static_cast<ModuleLoader*>(JS_GetRuntimeOpaque(JS_GetRuntime(ctx)));
        std::size_t size = 0;
        const auto release = [ctx](const char* text) { JS_FreeCString(ctx,text); };
        std::unique_ptr<const char,decltype(release)> text(JS_ToCStringLen(ctx,&size,argv[0]),release);
        if (!text) return JS_EXCEPTION;
        try {
            auto url = module_url(loader.origin,wide(loader.sources.at(index).url()),{text.get(),size},loader.map,true);
            if (url.empty()) return JS_ThrowTypeError(ctx,"Invalid module URL");
            return JS_NewStringLen(ctx,url.data(),url.size());
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
    }

    static int export_json(JSContext* ctx, JSModuleDef* def) {
        return JS_SetModuleExport(ctx,def,"default",JS_GetModulePrivateValue(ctx,def));
    }

    static JSModuleDef* load(JSContext* ctx, const char* name, void* opaque, JSValueConst attributes) {
        auto& loader = *static_cast<ModuleLoader*>(opaque);
        const auto type = module_type(ctx,attributes);
        if (!type) return nullptr;
        const auto* source = loader.find(name,*type);
        try {
            if (!source || source->code.size() > module_limit || source->url().size() > 8192 ||
                (!source->name.starts_with("<inline-") && (!loader.address_allowed(name) ||
                !loader.address_allowed(source->url())))) {
                JS_ThrowReferenceError(ctx, "Invalid module source");
                return nullptr;
            }
        } catch (...) { JS_ThrowOutOfMemory(ctx); return nullptr; }
        const auto index = source - loader.sources.data();
        if (*type == ModuleType::Json) {
            // JSON has no dependency scan. Parse it exactly once on the page
            // heap, preserving even primitive values and own __proto__ keys.
            std::string_view text = source->code;
            if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
            JSValue data = JS_ParseJSON(ctx,text.data(),text.size(),name);
            std::string{}.swap(loader.sources[index].code);
            auto* def = JS_IsException(data) ? nullptr : JS_NewCModule(ctx,name,export_json);
            if (!def || JS_AddModuleExport(ctx,def,"default") < 0) {
                JS_FreeValue(ctx,data);
                loader.failed.set(index);
                return nullptr;
            }
            JS_SetModulePrivateValue(ctx,def,data);
            return def;
        }
        JSValue value = JS_Eval(ctx, source->code.c_str(), source->code.size(), name,
                                JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        std::string{}.swap(loader.sources[index].code);
        if (JS_IsException(value)) {
            loader.failed.set(index);
            return nullptr;
        }
        auto* def = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(value));
        JSValue meta = JS_GetImportMeta(ctx, def);
        const bool ok = !JS_IsException(meta) && JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, source->url().c_str())) >= 0 &&
            JS_SetPropertyStr(ctx,meta,"resolve",JS_NewCFunctionMagic(ctx,resolve,"resolve",1,JS_CFUNC_generic_magic,
                static_cast<int>(index))) >= 0;
        JS_FreeValue(ctx, meta);
        JS_FreeValue(ctx, value); // QuickJS owns the module cache for this context.
        if (!ok) loader.failed.set(index);
        return ok ? def : nullptr;
    }

    // Propagate a failure or an outstanding download through just the graphs
    // that reference it. Cycles are ready once all their members have arrived.
    Set dependents(Set affected) const {
        if (affected.none()) return affected;
        Set previous;
        do {
            previous = affected;
            for (std::size_t i = 0; i < sources.size(); ++i)
                if ((imports[i] & affected).any()) affected.set(i);
        } while (previous != affected);
        return affected;
    }

    JSValue evaluate(JSContext* ctx, const char* name, JSValueConst attributes = JS_UNDEFINED) {
        JSValue promise = JS_LoadModule(ctx, "<entry>", name, attributes);
        // A cached cycle can point back at a definition discarded on compile failure.
        failed = dependents(failed);
        return promise;
    }

    static void reject(JSContext* ctx, JSValue token, const char* reason) {
        JS_ThrowTypeError(ctx, "%s", reason);
        JS_FinishDynamicImport(ctx, token, JS_EXCEPTION, JS_GetException(ctx));
    }

    void complete(JSContext* ctx, std::size_t i, JSValue token, JSValueConst attributes) {
        if (failed[i]) return reject(ctx, token, "Module unavailable");
        JSValue promise = evaluate(ctx, sources[i].name.c_str(),attributes);
        JS_FinishDynamicImport(ctx, token, promise, JS_IsException(promise) ? JS_GetException(ctx) : JS_UNDEFINED);
    }

    // import() and inserted module elements share one map and one download.
    // Inline elements have distinct identities but resolve relative to the document base.
    std::size_t queue(ModuleKey target, std::size_t& slots, ScriptUpdate& update,
                      unsigned inline_id = 0, std::string_view code = {}) {
        if (!inline_id) {
            const auto cached = index(target.url,target.type);
            if (cached != max_modules) return cached;
        }
        if (!slots || sources.size() == max_modules) return max_modules;
        const auto i = sources.size();
        sources.push_back({inline_id ? inserted_module_name(inline_id) : target.url,{},{},false,target.type});
        loading.set(i);
        update.modules.push_back({std::move(target),{},inline_id,std::string(code)});
        --slots;
        return i;
    }

    void request(JSContext* ctx, ModuleKey target, JSValue token, JSValueConst attributes,
                 std::size_t& slots, ScriptUpdate& update) {
        auto i = index(target.url,target.type);
        if (i != max_modules && (failed[i] || !dependents(loading)[i])) return complete(ctx,i,token,attributes);
        if (waiters.size() >= max_modules) return reject(ctx, token, "Too many pending imports");
        if (i == max_modules) i = queue(std::move(target), slots, update);
        if (i == max_modules) return reject(ctx, token, "Module limit reached");
        waiters.push_back({i,token,JS_UNDEFINED});
        waiters.back().attributes = JS_DupValue(ctx,attributes);
    }

    bool received(std::size_t i, ModuleSource source, ModuleImports& deps,
                  std::size_t& slots, ScriptUpdate& update) {
        if (source.failed || source.code.size() > module_limit || source.url().size() > 8192 ||
            !address_allowed(source.url()) || deps.size() > max_modules) return false;
        if (source.type == ModuleType::Json && !deps.empty()) return false;
        // The worker's compile-only scan returns distinct URL/type pairs.
        // Charge a whole sibling group atomically before publishing any of it.
        std::erase_if(deps, [&](const auto& dep) {
            const auto existing = index(dep.url,dep.type);
            if (existing == max_modules) return false;
            imports[i].set(existing);
            return true;
        });
        const auto cost = (deps.size() + 1) / 2;
        if (cost > slots || sources.size() + deps.size() > max_modules) return false;
        for (const auto& dep : deps) if (!address_allowed(dep.url)) return false;
        if (source.base == source.name) std::string{}.swap(source.base);
        sources[i] = std::move(source);
        for (const auto& dep : deps) {
            imports[i].set(sources.size());
            loading.set(sources.size());
            sources.push_back({dep.url,{},{},false,dep.type});
        }
        for (std::size_t j = 0; j < deps.size(); j += 2)
            update.modules.push_back({std::move(deps[j]), j + 1 < deps.size() ? std::move(deps[j+1]) : ModuleKey{}});
        slots -= cost;
        return true;
    }

    void settle(JSContext* ctx, const bool& interrupted) {
        failed = dependents(failed);
        const auto blocked = dependents(loading);
        for (std::size_t i = 0; i < sources.size(); ++i)
            if (failed[i]) std::string{}.swap(sources[i].code);
        // JS_LoadModule runs the module body now, but nested dynamic imports
        // are jobs and cannot append another waiter until the next drain().
        std::erase_if(waiters, [&](const Waiter& w) {
            if (interrupted || (!failed[w.index] && blocked[w.index])) return false;
            complete(ctx, w.index, w.token, w.attributes);
            JS_FreeValue(ctx,w.attributes);
            return true;
        });
    }

    void cancel(JSContext* ctx) {
        // The token is owned by the host until Finish consumes it. Pending
        // jobs will be discarded with the runtime without executing page code.
        for (const auto& w : waiters) {
            JS_FinishDynamicImport(ctx, w.token, JS_EXCEPTION, JS_NULL);
            JS_FreeValue(ctx,w.attributes);
        }
        waiters.clear();
    }
};

} // namespace

std::optional<ModuleImports> module_imports(const std::string& code, std::wstring_view origin,
                                           std::wstring_view base, std::stop_token cancel, const ImportMap* map) {
    if (code.size() > module_limit || cancel.stop_requested()) return {};
    ImportScan scan{origin, base, cancel, map};
    using Runtime = std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)>;
    using Context = std::unique_ptr<JSContext, decltype(&JS_FreeContext)>;
    Runtime rt(JS_NewRuntime(), JS_FreeRuntime);
    if (!rt) return {};
    JS_SetMemoryLimit(rt.get(), js_heap_limit);
    JS_SetMaxStackSize(rt.get(), js_stack_limit);
    JS_SetInterruptHandler(rt.get(), ImportScan::interrupt, &scan);
    JS_SetModuleLoaderFunc2(rt.get(), ImportScan::normalize, ImportScan::record, check_module_attributes, &scan);
    // The scanner checks nested bindings and regexps but never emits a
    // runnable module. No page global or eval intrinsic is needed here.
    Context ctx(JS_NewContextRaw(rt.get()), JS_FreeContext);
    if (!ctx) return {};
    JS_AddIntrinsicRegExpCompiler(ctx.get());
    if (SBL_ScanModule(ctx.get(), code.c_str(), code.size()) < 0 || scan.stopped()) return {};
    return std::move(scan.urls);
}

struct Script::Impl {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    ScriptUpdate* out = nullptr;
    std::string last_title;
    const Document* document = nullptr;
    std::wstring address;
    std::shared_ptr<SiteData> data;
    StorageSession tab;
    Reader* view = nullptr;
    std::size_t local_slots = max_resources;
    std::size_t* slots = &local_slots;
    ImportMapPtr import_map;
    std::unique_ptr<ModuleLoader> modules;
    ScriptViewport viewport;
    bool watching_size = false, layout_pending = false, scroll_pending = false;
    std::wstring origin;
    std::chrono::steady_clock::time_point deadline{};
    Scheduling scheduling = Scheduling::Batch;
    bool armed = false;
    bool interrupted = false;
    ScriptUpdate::Stop stop = ScriptUpdate::Stop::None;
    std::size_t jobs_left = 0;

    enum class Turn { Startup, Tick, Download, Module, Response };
    struct Startup {
        Turn turn = Turn::Startup;
        struct Edit {
            unsigned node;
            std::string value;
            bool changed = false;
            bool has_input = true;
        };
        std::vector<std::string> scripts, script_urls;
        std::string document_url;
        std::vector<std::string> entries;
        std::string nodes;
        size_t offset = 0;
        JSValue build_args[11]{};
        std::vector<Edit> edits;
        std::size_t edit_bytes = 0;
        ScriptUpdate update;
        void* fiber = nullptr;
        void* caller = nullptr;
        std::chrono::steady_clock::time_point yield_at{}, paused_at{};
        unsigned slices = 1;
        int current_script = -1;
        bool progress = false, complete = false, compiling = false;
    };
    std::unique_ptr<Startup> startup;
    // Several tabs may have paused stacks on the UI thread. Restore its original
    // state only when the last of our fibers has unwound.
    inline static thread_local unsigned fibers = 0;
    inline static thread_local bool converted = false;

    unsigned next_fetch = 1;
#ifdef SBL_TRACE_LOAD
    unsigned refused_fetches = 0;
#endif
    unsigned next_timer = 1;
    struct PendingFetch {
        unsigned id;
        JSValue resolve, reject, promise;
        std::stop_source cancel;

        void release(JSContext* ctx) {
            JS_FreeValue(ctx, resolve);
            JS_FreeValue(ctx, reject);
            JS_FreeValue(ctx, promise);
        }
    };
    std::vector<PendingFetch> pending;
    std::size_t requests_left = 0;

    struct PendingScript {
        unsigned id;
        JSValue element;
        bool ordered, external;
        enum State { Queued, Waiting, Loaded, Error } state = Waiting;
        std::size_t module = max_modules, inline_bytes = 0;
        std::string url{}, code{};
    };
    std::vector<PendingScript> inserted;
    unsigned next_script = 1;
    std::size_t inline_bytes = 0;
    JSValue active_script = JS_UNDEFINED; // Borrowed for the duration of a classic evaluation.
    bool load_pending = false;

    struct Timer {
        unsigned id = 0;
        long long due = 0;
        long long period = 0;
        bool frame = false;
        JSValue fn = JS_UNDEFINED;
    };
    std::vector<Timer> timers;
    std::vector<JSValue> tasks;
    struct Rejection {
        JSValue promise;
        bool handled;
    };
    std::vector<Rejection> rejections;
    JSValue intersection_task = JS_UNDEFINED;
    std::size_t first_task = 0;
    long long frame_due = 0;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() { cancel_startup(); release(); }

    static long long clock_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    std::chrono::milliseconds turn_budget() const {
        return scheduling == Scheduling::Interactive ? operation_deadline : batch_deadline;
    }

    static int interrupt_cb(JSContext*, void* opaque) {
        auto* p = static_cast<Impl*>(opaque);
        if (!p || !p->armed) return 0;
        if (p->interrupted) return 1;
        const auto now = std::chrono::steady_clock::now();
        auto* work = p->startup.get();
        if (now >= p->deadline) {
            if (!work || (!work->progress && !work->compiling) || work->slices >= startup_slices) {
                p->stop = work && work->slices >= startup_slices ? ScriptUpdate::Stop::Startup : ScriptUpdate::Stop::Time;
                p->interrupted = true;
                return 1;
            }
            ++work->slices;
            work->progress = false;
            p->deadline = now + p->turn_budget();
        } else if (!work || now < work->yield_at) return 0;
        // Short turns let the UI handle input even inside a CPU-only loop.
        // Only the full operation deadline spends a slice or consumes progress.
        work->paused_at = now;
        SwitchToFiber(work->caller);
        return p->interrupted;
    }

    // Completing a top-level script advances the finite startup queue even
    // when it only defines functions. Account for that work at the boundary
    // so the next script can yield if it inherits a nearly expired slice.
    void script_completed() {
        if (!startup || interrupted) return;
        startup->progress = true;
        interrupt_cb(ctx, this);
    }

    static JSValue js_progress(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        if (auto* p = self(ctx); p && p->startup) p->startup->progress = true;
        return JS_UNDEFINED;
    }

    static JSValue js_current_script(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        auto* p = self(ctx);
        if (p && JS_IsObject(p->active_script)) return JS_DupValue(ctx,p->active_script);
        return JS_NewInt32(ctx, p && p->startup ? p->startup->current_script : -1);
    }

    // The host emits a flat JSON array of rows. Keep just one group of rows
    // alive in QuickJS while the bridge takes ownership of their attributes.
    static JSValue read_rows(JSContext* ctx, std::string& input, size_t& pos) {
        if (pos == input.size()) return JS_NULL;
        const auto first = input.find_first_not_of(" \r\n\t", pos);
        if (first == input.npos || input[first] != (pos ? ',' : '['))
            return JS_ThrowSyntaxError(ctx, "invalid DOM list");
        size_t i = first + 1;
        bool quoted = false;
        size_t depth = 0, count = 0;
        for (; i < input.size(); ++i) {
            auto ch = input[i];
            if (quoted) {
                if (ch == '\\') ++i;
                else if (ch == '"') quoted = false;
            } else if (ch == '"') quoted = true;
            else if (ch == '[' || ch == '{') ++depth;
            else if (ch == ']' || ch == '}') {
                if (!depth) break;
                --depth;
            } else if (ch == ',' && !depth && ++count == 128) break;
        }
        if (i >= input.size() || (pos && input.find_first_not_of(" \r\n\t", first + 1) == i) || (input[i] != ',' &&
            (input[i] != ']' || input.find_first_not_of(" \r\n\t", i + 1) != input.npos)))
            return JS_ThrowSyntaxError(ctx, "invalid DOM rows");
        // JS_ParseJSON needs a trailing NUL. Use the owned input in place
        // and leave the separator ready to open the next group.
        pos = input[i] == ',' ? i : input.size();
        input[first] = '[';
        const char separator = std::exchange(input[i], ']');
        const char next = i + 1 < input.size() ? std::exchange(input[i + 1], '\0') : '\0';
        auto result = JS_ParseJSON(ctx, input.data() + first, i + 1 - first, "<document>");
        input[i] = separator;
        if (i + 1 < input.size()) input[i + 1] = next;
        return result;
    }

    static JSValue js_read_rows(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        auto* p = self(ctx);
        if (!p || !p->startup) return JS_NULL;
        auto& work = *p->startup;
        work.progress = true;
        return read_rows(ctx, work.nodes, work.offset);
    }

    void defer_input(unsigned node, const std::string& value, bool change) {
        auto& work = *startup;
        auto& edits = work.edits;
        if (!node || interrupted) return;
        // A blur may accompany an action for another element. Only input
        // carries the field's value, and change commits its last input.
        if (!edits.empty() && edits.back().node == node && !edits.back().changed) {
            if (change) {
                edits.back().changed = true;
                return;
            }
            work.edit_bytes -= edits.back().value.size();
            edits.pop_back();
        }
        if (edits.size() >= 128 || (!change && value.size() > markup_limit - work.edit_bytes)) {
            stop = ScriptUpdate::Stop::Input;
            interrupted = true;
            return;
        }
        edits.push_back({node, change ? std::string{} : value, change, !change});
        work.edit_bytes += edits.back().value.size();
    }

    void finish_startup() {
        auto& work = *startup;
        while (!interrupted) {
            // A handler or the serializer can yield again. Only publish a
            // snapshot if no newer native edits arrived while it was built.
            if (work.edits.empty()) {
                auto html = markup();
                if (!work.edits.empty()) continue;
                work.update.html = std::move(html);
                return;
            }
            auto batch = std::exchange(work.edits, {});
            for (const auto& edit : batch) {
                JSValue args[] = {JS_NewUint32(ctx, edit.node),
                                  edit.has_input ? JS_NewStringLen(ctx, edit.value.data(), edit.value.size()) : JS_UNDEFINED,
                                  JS_NewBool(ctx, edit.changed)};
                auto r = call_bridge_checked("replayEdit", args, 3);
                if (JS_IsException(r)) { clear_pending(); interrupted = true; return; }
                JS_FreeValue(ctx, r);
                drain();
                if (interrupted) return;
                work.edit_bytes -= edit.value.size();
            }
        }
    }

    bool create_fiber(Startup& work, LPFIBER_START_ROUTINE run) {
        if (!fibers) converted = !IsThreadAFiber();
        if (!fibers && converted && !ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH)) return false;
        work.fiber = CreateFiberEx(0, 2 * js_stack_limit, FIBER_FLAG_FLOAT_SWITCH, run, this);
        if (!work.fiber) {
            if (!fibers && converted) ConvertFiberToThread();
            return false;
        }
        ++fibers;
        return true;
    }

    void run_turn(Turn turn) {
        if (turn == Turn::Tick) {
            if (std::exchange(scroll_pending, false)) done(call_bridge("viewportScrolled", 0, nullptr));
            if (std::exchange(layout_pending, false)) done(call_bridge("observeLayout", 0, nullptr));
        }
        if (turn == Turn::Module || turn == Turn::Response) drain();
        if (turn != Turn::Response) run_inserted();
        if (turn == Turn::Tick) {
            run_rejections();
            run_tasks();
            run_timers();
            drain();
        }
    }

    static void WINAPI run_interactive(void* opaque) {
        auto& p = *static_cast<Impl*>(opaque);
        auto& work = *p.startup;
        JS_UpdateStackTop(p.rt);
        try {
            p.run_turn(work.turn);
            p.finish_startup();
        } catch (...) { p.interrupted = true; }
        work.complete = true;
        SwitchToFiber(work.caller);
    }

    // Callbacks and their microtasks may build a whole page. The fiber owns
    // the update until the final snapshot and all queued edits are complete.
    ScriptUpdate deliver(Turn turn, ScriptUpdate u) {
        out = &u;
        try {
            if (!interrupted && scheduling == Scheduling::Interactive) {
                auto work = std::make_unique<Startup>();
                work->turn = turn;
                work->update = std::move(u);
                if (create_fiber(*work, run_interactive)) {
                    out = &work->update;
                    startup = std::move(work);
                    return resume_startup();
                }
                interrupted = true;
            } else {
                run_turn(turn);
                u.html = markup();
            }
        } catch (...) { interrupted = true; }
        finish(u);
        return u;
    }

    static void WINAPI run_startup(void* opaque) {
        auto& p = *static_cast<Impl*>(opaque);
        auto& work = *p.startup;
        JS_UpdateStackTop(p.rt);
        try {
            auto r = p.call_bridge_checked("build", work.build_args, 11);
            std::string{}.swap(work.nodes);
            if (JS_IsException(r)) {
                p.clear_pending();
                if (!p.interrupted) p.stop = ScriptUpdate::Stop::Document;
                p.interrupted = true;
                load_profile::mark("dom_failed");
            } else JS_FreeValue(p.ctx, r);
            if (!p.interrupted && !p.eval_bridge(storage_script)) p.interrupted = true;
            // Work done constructing the host DOM must not give an infinite
            // loop in the first authored script credit for making progress.
            work.progress = false;
            p.deadline = std::chrono::steady_clock::now() + p.turn_budget();
            for (size_t i = 0; i < work.scripts.size(); ++i) {
                if (p.interrupted) break;
                auto& code = work.scripts[i];
                if (code.empty()) continue;
                // A large program briefly needs its parser and bytecode at
                // once. Reclaim cycles left by earlier DOM probes first.
                if (code.size() >= 256u * 1024) JS_RunGC(p.rt);
                work.current_script = static_cast<int>(i);
                const auto& url = i < work.script_urls.size() && !work.script_urls[i].empty()
                    ? work.script_urls[i] : work.document_url;
                p.eval(code, url.c_str());
                work.current_script = -1;
                std::string{}.swap(code);
                p.drain();
                p.script_completed();
            }
            p.run_modules(work.entries);
            p.fire("DOMContentLoaded");
            p.drain();
            p.load_pending = true;
            p.maybe_load();
            if (!p.interrupted) JS_RunGC(p.rt);
            p.finish_startup();
        } catch (...) { p.interrupted = true; }
        work.complete = true;
        SwitchToFiber(work.caller);
    }

    ScriptUpdate resume_startup() {
        const load_profile::Span duration("script_slice");
        auto& work = *startup;
        work.caller = GetCurrentFiber();
        const auto now = std::chrono::steady_clock::now();
        // Other tabs and time waiting in the message queue do not count
        // against this page. A short yield never renews the remaining budget.
        if (work.paused_at.time_since_epoch().count()) deadline += now - work.paused_at;
        work.yield_at = scheduling == Scheduling::Interactive ? now + interactive_turn :
                        std::chrono::steady_clock::time_point::max();
        SwitchToFiber(work.fiber);
        if (!work.complete) {
            ScriptUpdate suspended;
            suspended.next_ms = 0;
            return suspended;
        }
        JS_UpdateStackTop(rt);
        DeleteFiber(work.fiber);
        if (!--fibers && converted) ConvertFiberToThread();
        finish(work.update);
        auto result = std::move(work.update);
#ifdef SBL_TRACE_LOAD
        if (rt && work.turn != Turn::Tick && (work.turn != Turn::Response || pending.empty())) {
            JSMemoryUsage stats{};
            JS_ComputeMemoryUsage(rt, &stats);
            load_profile::mark("js_heap", stats.malloc_size);
        }
#endif
        startup.reset();
        return result;
    }

    void cancel_startup() {
        if (!startup) return;
        // Resume at the interrupt callback so QuickJS and C++ release live
        // locals before the stack and runtime go away.
        interrupted = true;
        resume_startup();
    }

    void arm() {
        interrupted = false;
        measured_node = measurements = 0;
        stop = ScriptUpdate::Stop::None;
        jobs_left = job_budget;
        requests_left = fetch_limit;
        deadline = std::chrono::steady_clock::now() + turn_budget();
        armed = true;
    }

    void disarm() { armed = false; }

    // Drops every JS value and the whole runtime. Called on interrupts and page unloads.
    void release() {
        if (view && in_transition) {
            try { view->transition_state({}); } catch (...) {}
            in_transition = false;
        }
        if (ctx) {
            if (modules) modules->cancel(ctx);
            for (auto& script : inserted) JS_FreeValue(ctx,script.element);
            for (auto& p : pending) {
                p.cancel.request_stop();
                p.release(ctx);
            }
            for (auto& t : timers) JS_FreeValue(ctx, t.fn);
            for (auto fn : tasks) JS_FreeValue(ctx, fn);
            for (auto& r : rejections) JS_FreeValue(ctx, r.promise);
            JS_FreeValue(ctx, std::exchange(intersection_task, JS_UNDEFINED));
        }
        pending.clear();
        inserted.clear();
        load_pending = false;
        inline_bytes = 0;
        active_script = JS_UNDEFINED;
        timers.clear();
        tasks.clear();
        rejections.clear();
        first_task = 0;
        frame_due = 0;
        document = nullptr;
        watching_size = layout_pending = scroll_pending = false;
        if (ctx) {
            JS_FreeContext(ctx);
            ctx = nullptr;
        }
        if (rt) {
            JS_FreeRuntime(rt);
            rt = nullptr;
        }
        modules.reset();
        import_map.reset();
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
        JS_SetModuleLoaderFunc2(rt, nullptr, nullptr, check_module_attributes, nullptr);
        JS_SetDynamicImportFunc(rt, dynamic_import, this);
        JS_SetHostPromiseRejectionTracker(rt, track_rejection, this);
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

    template<size_t N>
    static JSValue read_bridge(JSContext* context, const unsigned char (&bytes)[N]) {
        // The only inputs here are arrays generated by compile_bridge at build
        // time. All downloaded code, including modules, must be parsed as text.
        JSValue fn = JS_ReadObject(context, bytes, N, JS_READ_OBJ_BYTECODE);
        return JS_IsException(fn) ? JS_EXCEPTION : JS_EvalFunction(context, fn);
    }

    template<auto& Bytes>
    static JSValue feature(JSContext* context, JSValueConst, int, JSValueConst*) {
        return read_bridge(context, Bytes);
    }

    template<size_t N>
    bool eval_bridge(const unsigned char (&bytes)[N]) {
        JSValue result = read_bridge(ctx, bytes);
        if (JS_IsException(result)) {
            report(error_text());
            return false;
        }
        JS_FreeValue(ctx, result);
        return true;
    }

    bool eval(std::string_view code, const char* name) {
        if (!ctx || interrupted) return false;
        JSValue r;
        if (startup && code.size() >= 256u * 1024) {
            // A bounded parse can take several slices before the page has
            // any opportunity to make DOM progress. Keep the same overall
            // slice ceiling and restore the loop watchdog before execution.
            startup->compiling = true;
            r = JS_Eval(ctx, code.data(), code.size(), name, JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            startup->compiling = false;
            if (!JS_IsException(r)) {
                startup->progress = false;
                deadline = std::chrono::steady_clock::now() + std::max(large_script_deadline,turn_budget());
                r = JS_EvalFunction(ctx, r);
            }
        } else {
            r = JS_Eval(ctx, code.data(), code.size(), name, JS_EVAL_TYPE_GLOBAL);
        }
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

    void maybe_load() {
        if (!load_pending || !inserted.empty() || interrupted) return;
        load_pending = false;
        fire("load");
        drain();
    }

    MarkupWriter* snapshot = nullptr;
    bool measuring = false;
    unsigned measurements = 0, measured_node = 0, measured_writes = 0;
    Reader::LayoutBox measured_box;
    const DomSource* style_source(JSValueConst value) const {
        uint32_t index;
        if (!document || !JS_IsNumber(value) || JS_ToUint32(ctx, &index, value) < 0 ||
            !index || index > document->dom_sources.size()) return nullptr;
        return &document->dom_sources[index - 1];
    }
    static JSValue js_style_source(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        const auto* source = p && argc ? p->style_source(argv[0]) : nullptr;
        if (!source) return JS_ThrowRangeError(ctx, "invalid style source");
        const auto text = source->view(p->document->markup);
        return JS_NewStringLen(ctx, text.data(), text.size());
    }

    // Write into the final UTF-8 buffer as we visit each element. Keeping an
    // array of escaped strings and joining it in JS can cost more than the
    // event handler itself, particularly when a single edit affects a large DOM.
    struct Utf8View {
        JSContext* ctx;
        size_t size = 0;
        const char* data;
        Utf8View(JSContext* c, JSValueConst value) : ctx(c), data(JS_ToCStringLen(ctx, &size, value)) {}
        Utf8View(JSContext* c, JSAtom name) : ctx(c), data(JS_AtomToCStringLen(ctx, &size, name)) {}
        ~Utf8View() { if (data) JS_FreeCString(ctx, data); }
        std::string_view view() const { return {data, size}; }
    };

    // Only the DOM factory holds this function. A classic inline script runs
    // on the caller's stack, with its existing deadline and microtask budget.
    static JSValue js_insert_script(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || p->interrupted || argc != 7 || !JS_IsObject(argv[0]) ||
            !JS_IsString(argv[1]) || !JS_IsString(argv[2])) return JS_FALSE;
        const bool external = JS_ToBool(ctx,argv[3]) > 0, module = JS_ToBool(ctx,argv[4]) > 0;
        const bool ordered = JS_ToBool(ctx,argv[5]) > 0;
        const Utf8View input(ctx,argv[1]), base(ctx,argv[2]);
        if (!input.data || !base.data) return JS_EXCEPTION;
        try {
            const bool valid = base.size <= 8192 && base.view().find('\0') == std::string_view::npos &&
                (external ? input.size && input.size <= 8192 && input.view().find('\0') == std::string_view::npos :
                            input.size <= module_limit);
            if (JS_ToBool(ctx,argv[6]) > 0) {
                // Never swap the resolver while workers are scanning a graph.
                if (external || !valid || p->modules || input.size > import_map_bytes) return JS_FALSE;
                auto map = add_import_map(p->import_map,std::string(input.view()),wide(base.view()));
                if (!map) return JS_FALSE;
                p->out->import_map = p->import_map = std::move(map);
                return JS_TRUE;
            }
            if (!external && !module && valid) {
                // Like eval(), this creates no host request or buffered body.
                // Keep the caller's heap, stack, job and time limits in force.
                auto previous = std::exchange(p->active_script,argv[0]);
                JSValue result = JS_Eval(ctx,input.data,input.size,base.data,JS_EVAL_TYPE_GLOBAL);
                p->active_script = previous;
                if (p->interrupted && JS_IsException(result)) return result;
                p->done(result);
                return JS_TRUE;
            }
            if (p->inserted.size() >= max_resources) return JS_FALSE;
            const auto id = p->next_script++;
            PendingScript script{id,argv[0],ordered,external,PendingScript::Error};
            if (valid && (external || module)) {
                auto url = external ? resolve_link(wide(base.view()),wide(input.view())) : wide(base.view());
                if (const auto at = url.find(L'#'); at != url.npos) url.resize(at);
                if (!url.empty() && url.size() <= 8192 &&
                    (!p->origin.starts_with(L"https://") || url.starts_with(L"https://"))) {
                    if (module && web_address(url) && (!p->origin.starts_with(L"https://") || url.starts_with(L"https://")) &&
                        (external || input.size <= markup_limit - p->inline_bytes)) {
                        if (!p->modules) p->modules = std::make_unique<ModuleLoader>(p->rt,p->origin,p->import_map.get());
                        script.module = p->modules->queue({utf8(url)},*p->slots,*p->out,external ? 0 : id,
                                                          external ? std::string_view{} : input.view());
                        if (script.module != max_modules) {
                            script.state = PendingScript::Waiting;
                            script.inline_bytes = external ? 0 : input.size;
                            p->inline_bytes += script.inline_bytes;
                        }
                    } else if (!module && *p->slots) {
                        script.url = utf8(url);
                        --*p->slots;
                        script.state = PendingScript::Queued;
                    }
                }
            }
            p->inserted.push_back(std::move(script));
            JS_DupValue(ctx,argv[0]);
            return JS_TRUE;
        } catch (...) {
            p->interrupted = true;
            return JS_ThrowOutOfMemory(ctx);
        }
    }

    static JSValue js_parse_html(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || argc != 4 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]) || !JS_IsFunction(ctx,argv[3]))
            return JS_ThrowTypeError(ctx,"Invalid HTML fragment");
        uint32_t ns = 0;
        const Utf8View input(ctx,argv[0]), context(ctx,argv[1]);
        if (!input.data || !context.data || JS_ToUint32(ctx,&ns,argv[2]) < 0) return JS_EXCEPTION;
        try {
            auto rows = parse_dom_html(input.view(),context.view(),ns);
            if (rows.empty()) return JS_ThrowRangeError(ctx,"HTML exceeds DOM limits");
            size_t offset = 0;
            while (offset < rows.size()) {
                if (interrupt_cb(ctx,p)) return JS_ThrowInternalError(ctx,"DOM time limit");
                JSValue batch = read_rows(ctx,rows,offset);
                if (JS_IsException(batch)) return batch;
                JSValue result = JS_Call(ctx,argv[3],JS_UNDEFINED,1,&batch);
                JS_FreeValue(ctx,batch);
                if (JS_IsException(result)) return result;
                JS_FreeValue(ctx,result);
            }
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
        return JS_UNDEFINED;
    }

    bool snapshot_start(JSValueConst* args) {
        const Utf8View tag(ctx, args[0]);
        uint32_t id;
        if (!tag.data || JS_ToUint32(ctx, &id, args[1]) < 0) return false;
        auto& writer = *snapshot;
        writer.raw('<'); writer.raw(tag.view()); writer.raw(" data-sbl=\""); writer.number(id); writer.raw('"');
        const bool animated = JS_IsString(args[3]);
        if (animated) {
            const Utf8View style(ctx, args[3]);
            if (!style.data) return false;
            writer.raw(" style=\""); writer.attribute(style.view()); writer.raw('"');
        }
        if (JS_ToBool(ctx, args[4])) writer.raw(" data-sbl-empty");
        if (JS_IsString(args[5])) {
            const Utf8View flags(ctx, args[5]);
            if (!flags.data) return false;
            writer.raw(" data-sbl-control=\""); writer.attribute(flags.view()); writer.raw('"');
        }
        if (JS_IsObject(args[2])) {
            struct Names {
                JSContext* ctx;
                JSPropertyEnum* list = nullptr;
                uint32_t count = 0;
                ~Names() { if (list) JS_FreePropertyEnum(ctx, list, count); }
            } names{ctx};
            if (JS_GetOwnPropertyNames(ctx, &names.list, &names.count, args[2], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
                return false;
            for (uint32_t i = 0; i < names.count && !writer.failed(); ++i) {
                const auto atom = names.list[i].atom;
                const Utf8View key(ctx, atom);
                if (!key.data) return false;
                const auto name = key.view();
                if (name == "data-sbl" || name == "data-sbl-empty" || name == "data-sbl-control" ||
                    (animated && name == "style") || name.find_first_of(" \t\n\r\f\"'<>/=") != name.npos) continue;
                JSValue value = JS_GetProperty(ctx, args[2], atom);
                if (JS_IsException(value)) return false;
                const Utf8View text(ctx, value);
                JS_FreeValue(ctx, value);
                if (!text.data) return false;
                writer.raw(' '); writer.raw(name); writer.raw("=\""); writer.attribute(text.view()); writer.raw('"');
            }
        }
        writer.raw('>');
        return true;
    }

    static JSValue js_write(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->snapshot || !argc) return JS_UNDEFINED;
        auto& writer = *p->snapshot;
        try {
            if (argc == 6) {
                if (!p->snapshot_start(argv)) return JS_EXCEPTION;
            } else if (const auto* source = p->style_source(argv[0])) {
                // Reserve once when a large sheet is actually emitted. A
                // clean document or a tiny replacement allocates no such buffer.
                if (source->length && !p->measuring) {
                    auto& offsets = p->out->source_offsets;
                    if (offsets.empty()) {
                        offsets.resize(p->document->dom_sources.size(), std::string::npos);
                        writer.reserve(std::min(markup_limit, p->document->markup.size() + 65536));
                    }
                    offsets[source - p->document->dom_sources.data()] = writer.size();
                }
                writer.raw(source->view(p->document->markup));
            } else {
                if (!JS_IsString(argv[0])) return JS_ThrowRangeError(ctx, "invalid snapshot source");
                const Utf8View text(ctx, argv[0]);
                if (!text.data) return JS_EXCEPTION;
                if (argc == 2 && JS_ToBool(ctx, argv[1])) writer.escaped(text.view());
                else writer.raw(text.view());
            }
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
        if (p->measuring && (writer.failed() || writer.size() > 256 * 1024))
            return JS_ThrowRangeError(ctx, "measurement too large");
        if (writer.failed()) {
            p->stop = ScriptUpdate::Stop::Snapshot;
            return JS_ThrowRangeError(ctx, "document too large");
        }
        if (p->startup && !p->measuring && writer.size()) p->startup->progress = true;
        return JS_UNDEFINED;
    }

    std::string markup() {
        if (!ctx || interrupted || !out) return {};
        // Stream fragments into the bounded host snapshot. Publish only a complete tree.
        out->source_offsets.clear();
        MarkupWriter writer;
        JSValue write = JS_NewCFunction(ctx, js_write, "write", 1);
        if (JS_IsException(write)) { clear_pending(); interrupted = true; return {}; }
        snapshot = &writer;
        JSValue r = call_bridge("html", 1, &write);
        snapshot = nullptr;
        JS_FreeValue(ctx, write);
        if (JS_IsException(r)) {
            clear_pending();
            interrupted = true;
            return {};
        }
        JS_FreeValue(ctx, r);
        return writer.take();
    }

    // QuickJS calls this from inside Promise resolution. Don't run any page
    // code or inspect the reason there. A catch attached by a later microtask
    // can still withdraw the notification before the next host task.
    static void track_rejection(JSContext* ctx, JSValueConst promise, JSValueConst, bool handled, void* opaque) {
        auto& p = *static_cast<Impl*>(opaque);
        if (!p.armed || p.interrupted) return;
        auto& list = p.rejections;
        if (handled) {
            for (auto it = list.begin(); it != list.end(); ++it) {
                if (!JS_IsStrictEqual(ctx,it->promise,promise)) continue;
                JS_FreeValue(ctx,it->promise);
                list.erase(it);
                return;
            }
        }
        if (list.size() >= task_limit) return;
        try { list.push_back({promise,handled}); }
        catch (...) { return; }
        JS_DupValue(ctx,promise);
    }

    void run_rejections() {
        // Leave promises rejected by an event handler for a subsequent turn.
        // A handler may also attach a catch to a later member of this batch.
        if (rejections.empty() || interrupted || JS_IsJobPending(rt)) return;
        auto batch = std::exchange(rejections,{});
        for (auto& item : batch) {
            if (!interrupted) {
                auto handled = std::find_if(rejections.begin(),rejections.end(),[&](const auto& other) {
                    return other.handled && JS_IsStrictEqual(ctx,item.promise,other.promise);
                });
                if (handled != rejections.end()) {
                    JS_FreeValue(ctx,handled->promise);
                    rejections.erase(handled);
                } else {
                    JSValue args[] = {item.promise,JS_PromiseResult(ctx,item.promise),JS_NewBool(ctx,item.handled)};
                    done(call_bridge("promiseRejection",3,args));
                    JS_FreeValue(ctx,args[1]);
                    drain();
                }
            }
            JS_FreeValue(ctx,item.promise);
        }
    }

    void drain() {
        if (!rt) return;
        while (jobs_left) {
            if (interrupted || !rt || !JS_IsJobPending(rt)) return;
            --jobs_left;
            JSContext* jc = nullptr;
            int rc = JS_ExecutePendingJob(rt, &jc);
            if (rc < 0) {
                report(error_text());
                continue;
            }
            if (rc == 0) return;
        }
    }

    static JSValue module_rejected(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* page = self(ctx);
        if (page && page->out && !page->interrupted && argc) {
            JS_Throw(ctx, JS_DupValue(ctx, argv[0]));
            page->report(page->error_text());
        }
        return JS_UNDEFINED;
    }

    static void dynamic_import(JSContext* ctx, const char* from, const char* name, JSValue token, JSValueConst attributes, void* opaque) {
        auto& page = *static_cast<Impl*>(opaque);
        try {
            if (!page.out || page.interrupted) return ModuleLoader::reject(ctx, token, "Inactive document");
            const auto* parent = page.modules ? page.modules->find(from) : nullptr;
            auto base = parent ? wide(parent->url()) : *from == '<' ? page.address : wide(from);
            auto url = module_url(page.origin, base, name, page.import_map.get());
            if (url.empty()) return ModuleLoader::reject(ctx, token, "Invalid module URL");
            if (!page.modules) page.modules = std::make_unique<ModuleLoader>(page.rt, page.origin, page.import_map.get());
            const auto type = module_type(ctx,attributes);
            if (!type) {
                JS_FinishDynamicImport(ctx,token,JS_EXCEPTION,JS_GetException(ctx));
                return;
            }
            page.modules->request(ctx, {std::move(url),*type}, token, attributes, *page.slots, *page.out);
        } catch (...) {
            JS_ThrowOutOfMemory(ctx);
            JS_FinishDynamicImport(ctx, token, JS_EXCEPTION, JS_GetException(ctx));
            page.interrupted = true;
        }
    }

    void run_module(const std::string& entry, JSValueConst rejected) {
        JSValue result = modules->evaluate(ctx, entry.c_str());
        if (!JS_IsException(result) && !interrupted) {
            // A top-level await can reject on a later timer, import or fetch.
            done(JS_PromiseThen(ctx, result, JS_UNDEFINED, rejected));
            drain();
        }
        done(result);
    }

    void run_modules(const std::vector<std::string>& entries) {
        if (interrupted || !modules || entries.empty() || entries.size() > max_resources) return;
        JSValue rejected = JS_NewCFunction(ctx, module_rejected, "moduleRejected", 1);
        if (JS_IsException(rejected)) return done(rejected);
        for (const auto& entry : entries) {
            if (interrupted || interrupt_cb(ctx, this)) break;
            run_module(entry,rejected);
            script_completed();
        }
        JS_FreeValue(ctx, rejected);
    }

    // Keep one worker window of ordered classic scripts in flight or ready.
    // A slow first request can hold up to three later bodies. Async scripts
    // and module dependencies can still make progress on the other workers.
    void dispatch_scripts(ScriptUpdate& update) {
        unsigned ordered = 0;
        for (auto& script : inserted) {
            if (script.module != max_modules || script.state == PendingScript::Error) continue;
            if (script.ordered && ++ordered > requests_per_page) continue;
            if (script.state == PendingScript::Queued) {
                update.scripts.push_back({script.id,std::move(script.url)});
                script.state = PendingScript::Waiting;
            }
        }
    }

    std::size_t ready_script() const {
        bool blocked = false;
        std::optional<ModuleLoader::Set> loading;
        for (std::size_t i = 0; i < inserted.size(); ++i) {
            const auto& script = inserted[i];
            if (script.ordered && blocked) continue;
            if (script.state == PendingScript::Loaded || script.state == PendingScript::Error) return i;
            if (script.module != max_modules) {
                if (!loading) loading = modules->dependents(modules->loading);
                if (modules->failed[script.module] || !(*loading)[script.module]) return i;
            }
            if (script.ordered) blocked = true;
        }
        return inserted.size();
    }

    // Keep out-of-order bodies in their original UTF-8 buffers, never as
    // Response objects or JS strings. Detaching the element does not cancel
    // it, but adoption into a different document prevents execution.
    void run_inserted() {
        if (inserted.empty() || interrupted) return;
        const auto until = clock_ms() + 5;
        for (unsigned count = 0; count < 16 && !interrupted; ++count) {
            const auto i = ready_script();
            if (i == inserted.size()) break;
            auto script = std::move(inserted[i]);
            inserted.erase(inserted.begin() + static_cast<std::ptrdiff_t>(i));
            inline_bytes -= script.inline_bytes;
            // Page code can append more scripts, reallocating either vector.
            const auto release_element = [this](JSValue* element) { JS_FreeValue(ctx,*element); };
            const std::unique_ptr<JSValue,decltype(release_element)> hold(&script.element,release_element);
            auto owner = call_bridge("scriptElement",1,&script.element);
            const bool same_document = JS_IsBool(owner) && JS_ToBool(ctx,owner) > 0;
            done(owner);
            if (same_document && !interrupted) {
                bool ok = script.state == PendingScript::Loaded;
                if (script.module != max_modules) {
                    ok = !modules->failed[script.module];
                    if (ok) {
                        JSValue rejected = JS_NewCFunction(ctx,module_rejected,"moduleRejected",1);
                        if (!JS_IsException(rejected)) {
                            const auto name = modules->sources[script.module].name;
                            run_module(name,rejected);
                        }
                        done(rejected);
                    }
                } else if (ok) {
                    if (script.code.size() >= 256u * 1024) JS_RunGC(rt);
                    active_script = script.element;
                    eval(script.code,script.url.c_str());
                    active_script = JS_UNDEFINED;
                    drain();
                }
                if (!interrupted && (script.external || !ok)) {
                    JSValue args[] = {script.element, JS_NewBool(ctx,ok)};
                    done(call_bridge("scriptElement",2,args));
                }
            }
            drain();
            if (clock_ms() >= until) break;
        }
        maybe_load();
    }

    // MessageChannel is commonly used as a cooperative scheduler. Take a
    // bounded batch and yield to the host even for a self-posting channel.
    void run_tasks() {
        if ((tasks.empty() && JS_IsUndefined(intersection_task)) || interrupted) return;
        const auto until = clock_ms() + 5;
        const bool observing = !JS_IsUndefined(intersection_task);
        const auto count = std::min<std::size_t>(observing ? 31 : 32, tasks.size());
        const auto run = [&](JSValue fn) {
            JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
            JS_FreeValue(ctx, fn);
            done(result);
            drain();
        };
        // One coalesced layout callback must still run with a full page
        // message queue. Reentrant registrations wait until the next tick.
        if (observing) run(std::exchange(intersection_task, JS_UNDEFINED));
        while (first_task < count && !interrupted && (first_task == 0 || clock_ms() < until)) {
            // A callback can post another message immediately, including
            // when the queue was full at the beginning of this tick.
            run(std::exchange(tasks[first_task++], JS_UNDEFINED));
        }
        tasks.erase(tasks.begin(), tasks.begin() + first_task);
        first_task = 0;
    }

    void run_timers() {
        if (timers.empty() || interrupted) return;
        const auto now = clock_ms();
        // Snapshot handles only. A callback or its microtasks may clear another
        // timer, append new ones or reallocate the vector underneath us.
        std::array<unsigned, timer_limit> due;
        size_t count = 0;
        for (const auto& t : timers) if (!t.frame && t.due <= now) due[count++] = t.id;
        const size_t first_frame = count;
        if (frame_due && frame_due <= now) {
            frame_due = 0;
            for (const auto& t : timers) if (t.frame) due[count++] = t.id;
        }
        JSValue stamp = JS_UNDEFINED;
        for (size_t i = 0; i < count && !interrupted; ++i) {
            if (i == first_frame) {
                stamp = call_bridge("frameTime", 0, nullptr);
                if (JS_IsException(stamp)) { done(stamp); break; }
            }
            const auto it = std::find_if(timers.begin(), timers.end(), [&](const Timer& t) { return t.id == due[i]; });
            if (it == timers.end()) continue;
            JSValue fn = it->fn;
            if (it->period) {
                it->due = clock_ms() + it->period;
                fn = JS_DupValue(ctx, fn);
            } else timers.erase(it);
            JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, i >= first_frame ? 1 : 0, &stamp);
            JS_FreeValue(ctx, fn);
            done(r);
            drain();
        }
        JS_FreeValue(ctx, stamp);
    }

    int next_delay() const {
        if (layout_pending || scroll_pending || !JS_IsUndefined(intersection_task) || !tasks.empty() || !rejections.empty() ||
            (!inserted.empty() && ready_script() != inserted.size()) ||
            (rt && JS_IsJobPending(rt))) return 0;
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
        if (!interrupted && !inserted.empty()) {
            try { dispatch_scripts(u); }
            catch (...) { interrupted = true; }
        }
        if (interrupted && stop == ScriptUpdate::Stop::None) stop = ScriptUpdate::Stop::Runtime;
#ifdef SBL_TRACE_LOAD
        // Count a burst of rejected promises once, outside the script's time slice.
        if (refused_fetches) load_profile::mark("pending_limit", std::exchange(refused_fetches, 0u));
        if (interrupted) load_profile::mark("script_interrupted", static_cast<unsigned>(stop));
#endif
        if (interrupted) {
            u = {};
            u.interrupted = true;
            u.stop = stop;
            disarm();
            release(); // the whole runtime goes away after an interrupt
            return;
        }
        last_title = u.title;
        u.next_ms = next_delay();
        out = nullptr;
        disarm();
    }

    static JSValue js_storage(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc < 2 || !JS_IsNumber(argv[0]) || !JS_IsBool(argv[1])) return JS_UNDEFINED;
        int op;
        if (JS_ToInt32(ctx,&op,argv[0]) < 0) return JS_EXCEPTION;
        if (op == 0) return JS_NewBool(ctx,!p->origin.empty());
        if (p->origin.empty()) return JS_UNDEFINED;
        const auto session = JS_ToBool(ctx,argv[1]) ? p->tab : StorageSession{};
        auto string = [ctx](const std::wstring& s) {
            return JS_NewStringUTF16(ctx,reinterpret_cast<const uint16_t*>(s.data()),s.size());
        };
        try {
            std::optional<std::wstring> args[2];
            for (int i = 0; i < 2 && i+2 < argc; ++i) {
                if (!JS_IsString(argv[i+2])) return JS_UNDEFINED;
                size_t length;
                auto* chars = JS_ToCStringLenUTF16(ctx,&length,argv[i+2]);
                if (!chars) return JS_EXCEPTION;
                try { args[i].emplace(reinterpret_cast<const wchar_t*>(chars),length); }
                catch (...) { JS_FreeCStringUTF16(ctx,chars); throw; }
                JS_FreeCStringUTF16(ctx,chars);
            }
            switch (op) {
            case 1: return string(p->data->cookies(p->address,false));
            case 2:
                if (args[0]) p->data->set_cookie(p->address,*args[0],false);
                return JS_UNDEFINED;
            case 3: {
                auto keys = p->data->keys(session,p->origin);
                auto array = JS_NewArray(ctx);
                if (JS_IsException(array)) return array;
                uint32_t index = 0;
                for (auto& key : keys) {
                    auto item = string(key);
                    if (JS_IsException(item) || JS_DefinePropertyValueUint32(ctx,array,index++,item,JS_PROP_C_W_E) < 0) {
                        JS_FreeValue(ctx,array);
                        return JS_EXCEPTION;
                    }
                }
                return array;
            }
            case 4: {
                if (!args[0]) return JS_NULL;
                auto value = p->data->get(session,p->origin,*args[0]);
                return value ? string(*value) : JS_NULL;
            }
            case 5: return JS_NewBool(ctx,p->data->update(session,p->origin,std::move(args[0]),std::move(args[1])));
            default: return JS_UNDEFINED;
            }
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
    }

    // Keep DOM selector matching and the native controls on the same value
    // parser. The temporary views survive until the corresponding JS releases.
    static JSValue js_css_control(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || (argc != 1 && argc != 7 && argc != 11)) return JS_FALSE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        struct Fields {
            JSContext* context;
            std::string_view args[8]{};
            ~Fields() { for (auto s : args) if (s.data()) JS_FreeCString(context, s.data()); }
        } fields{ctx};
        auto& v = fields.args;
        for (int i = 0; i < argc && i < 8; ++i) {
            if (JS_IsUndefined(argv[i]) || JS_IsNull(argv[i])) continue;
            size_t length;
            const char* text = JS_ToCStringLen(ctx, &length, argv[i]);
            if (!text) return JS_EXCEPTION;
            v[i] = {text, length};
        }
        try {
            if (argc == 1) return JS_NewBool(ctx, litehtml::defined_name(v[0]));
            if (argc == 7) return JS_NewBool(ctx, litehtml::matches_meter(v[0], v[1], v[2], v[3], v[4], v[5], v[6]));
            return JS_NewUint32(ctx, litehtml::field_validity({v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7],
                JS_ToBool(ctx, argv[8]) > 0, JS_ToBool(ctx, argv[9]) > 0, JS_ToBool(ctx, argv[10]) > 0}));
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
    }

    static JSValue js_css(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc < 1 || argc > 3) return JS_FALSE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        try {
            std::string args[3];
            const bool condition = JS_IsNull(argv[0]);
            for (int i = condition ? 1 : 0; i < argc; ++i) {
                if (!JS_IsString(argv[i])) return JS_FALSE;
                size_t n;
                const auto* chars = JS_ToCStringLen(ctx, &n, argv[i]);
                if (!chars) return JS_EXCEPTION;
                try { if (n <= 1024) args[i].assign(chars, n); }
                catch (...) { JS_FreeCString(ctx, chars); throw; }
                JS_FreeCString(ctx, chars);
                if (n > 1024) return JS_FALSE;
            }
            if (argc == 3) return JS_NewBool(ctx, supports_descriptor(args[2], args[0], args[1]));
            return JS_NewBool(ctx, condition ? supports_condition(args[1]) :
                supports_property(args[0], argc == 2 ? &args[1] : nullptr));
        } catch (...) { return JS_ThrowInternalError(ctx, "CSS query failed"); }
    }

    template<auto parse>
    static JSValue js_css_fields(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc != 2) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        try {
            std::string args[2];
            for (int i = 0; i < 2; ++i) {
                if (!JS_IsString(argv[i])) return JS_UNDEFINED;
                size_t n;
                const auto* chars = JS_ToCStringLen(ctx, &n, argv[i]);
                if (!chars) return JS_EXCEPTION;
                try { if (n <= 1024) args[i].assign(chars, n); }
                catch (...) { JS_FreeCString(ctx, chars); throw; }
                JS_FreeCString(ctx, chars);
                if (args[i].empty()) return JS_UNDEFINED;
            }
            auto props = parse(args[0], args[1]);
            if (props.empty()) return JS_UNDEFINED;
            JSValue array = JS_NewArray(ctx);
            if (JS_IsException(array)) return array;
            uint32_t i = 0;
            for (const auto& field : props) {
                auto v = JS_NewStringLen(ctx, field.data(), field.size());
                if (JS_IsException(v) || JS_DefinePropertyValueUint32(ctx, array, i++, v, JS_PROP_C_W_E) < 0) {
                    JS_FreeValue(ctx, array);
                    return JS_EXCEPTION;
                }
            }
            return array;
        } catch (...) { return JS_ThrowInternalError(ctx, "CSS value parsing failed"); }
    }

    static JSValue js_css_ident(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc != 4 || !JS_IsString(argv[0]) || !JS_IsObject(argv[3])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        int32_t index, count;
        if (JS_ToInt32(ctx,&index,argv[1]) < 0 || JS_ToInt32(ctx,&count,argv[2]) < 0) return JS_EXCEPTION;
        if (index <= 0 || count < index) return JS_UNDEFINED;
        try {
            const auto input = p->text(argv[0]);
            if (!complete_css_query(input)) return JS_UNDEFINED;
            bool failed = false;
            const auto result = litehtml::substitute_identifiers(input,index,count,[&](const std::string& name) {
                std::optional<std::string> value;
                if (failed) return value;
                auto attribute = JS_GetPropertyStr(ctx,argv[3],name.c_str());
                if (JS_IsException(attribute)) { failed = true; return value; }
                if (JS_IsString(attribute)) {
                    try { value = p->text(attribute); }
                    catch (...) { JS_FreeValue(ctx,attribute); throw; }
                    failed = JS_HasException(ctx);
                }
                JS_FreeValue(ctx,attribute);
                return value;
            });
            if (failed) return JS_EXCEPTION;
            return result ? JS_NewStringLen(ctx,result->data(),result->size()) : JS_UNDEFINED;
        } catch (...) { return JS_HasException(ctx) ? JS_EXCEPTION : JS_ThrowOutOfMemory(ctx); }
    }

    static JSValue js_easing(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc != 2 || !JS_IsString(argv[0]) || !JS_IsNumber(argv[1])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        double progress;
        if (JS_ToFloat64(ctx, &progress, argv[1]) < 0) return JS_EXCEPTION;
        size_t n;
        const auto* chars = JS_ToCStringLen(ctx, &n, argv[0]);
        if (!chars) return JS_EXCEPTION;
        std::optional<double> result;
        try { if (n <= 1024) result = css_easing(std::string(chars, n), progress); }
        catch (...) { JS_FreeCString(ctx, chars); return JS_ThrowInternalError(ctx, "Easing calculation failed"); }
        JS_FreeCString(ctx, chars);
        return result ? JS_NewFloat64(ctx, *result) : JS_UNDEFINED;
    }

    static JSValue js_css_color(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !argc || !JS_IsString(argv[0])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        size_t n;
        const auto* chars = JS_ToCStringLen(ctx, &n, argv[0]);
        if (!chars) return JS_EXCEPTION;
        std::optional<std::uint32_t> rgba;
        try { if (n <= 1024) rgba = parse_css_color(std::string(chars, n)); }
        catch (...) { JS_FreeCString(ctx, chars); return JS_ThrowInternalError(ctx, "CSS color parsing failed"); }
        JS_FreeCString(ctx, chars);
        return rgba ? JS_NewUint32(ctx, *rgba) : JS_UNDEFINED;
    }

    static JSValue js_sheet(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || !argc || !JS_IsString(argv[0])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        size_t n;
        const auto* chars = JS_ToCStringLen(ctx, &n, argv[0]);
        if (!chars) return JS_EXCEPTION;
        std::string url;
        try { if (n <= 8192) url.assign(chars, n); }
        catch (...) { JS_FreeCString(ctx, chars); return JS_ThrowOutOfMemory(ctx); }
        JS_FreeCString(ctx, chars);
        try {
            if (url.empty() || url.find('\0') != url.npos) return JS_UNDEFINED;
            const auto* sheet = p->view->loaded_stylesheet(url);
            if (!sheet) return JS_UNDEFINED;
            if (sheet->cross_origin || !same_web_origin(p->address, wide(url)) ||
                (!sheet->final_url.empty() && !same_web_origin(p->address, wide(sheet->final_url)))) return JS_NULL;
            if (sheet->text.size() > inspected_sheet_limit) return JS_UNDEFINED;
            return JS_NewStringLen(ctx, sheet->text.data(), sheet->text.size());
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
    }

    static JSValue js_css_list(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !argc || !JS_IsString(argv[0])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        try {
            size_t n;
            const auto* chars = JS_ToCStringLen(ctx, &n, argv[0]);
            if (!chars) return JS_EXCEPTION;
            std::string text;
            const auto limit = argc > 3 && JS_ToBool(ctx, argv[3]) ? inspected_sheet_limit : 1024;
            try { if (n <= limit) text.assign(chars, n); }
            catch (...) { JS_FreeCString(ctx, chars); throw; }
            JS_FreeCString(ctx, chars);
            if (argc == 1) {
                const auto match = p->view ? p->view->match_media(text) : std::nullopt;
                return match ? JS_NewBool(ctx, *match) : JS_UNDEFINED;
            }
            int32_t context = 0;
            if (argc > 2 && JS_ToInt32(ctx, &context, argv[2]) < 0) return JS_EXCEPTION;
            const auto rules = style_rules(text, JS_ToBool(ctx, argv[1]), RuleContext(context));
            JSValue array = JS_NewArray(ctx);
            if (JS_IsException(array)) return array;
            uint32_t i = 0;
            for (const auto& rule : rules) {
                for (const auto* field : {&rule.kind, &rule.prelude, &rule.body}) {
                    JSValue value = JS_NewStringLen(ctx, field->data(), field->size());
                    if (JS_IsException(value) || JS_DefinePropertyValueUint32(ctx, array, i++, value, JS_PROP_C_W_E) < 0) {
                        JS_FreeValue(ctx, array);
                        return JS_EXCEPTION;
                    }
                }
            }
            return array;
        } catch (...) { return JS_ThrowInternalError(ctx, "CSS parsing failed"); }
    }

    template<class T>
    static JSValue number_array(JSContext* ctx, const T& values) {
        JSValue arr = JS_NewArray(ctx);
        if (JS_IsException(arr)) return arr;
        for (uint32_t i = 0; i < values.size(); ++i) {
            if (JS_DefinePropertyValueUint32(ctx, arr, i, JS_NewFloat64(ctx, values[i]), JS_PROP_C_W_E) < 0) {
                JS_FreeValue(ctx, arr);
                return JS_EXCEPTION;
            }
        }
        return arr;
    }

    // Serialize just the pending measurement. The final snapshot still owns
    // its source offsets and dirty state, even if this read yields or fails.
    bool measure_box(unsigned node, unsigned mode, unsigned revision, JSValueConst element, bool fixed) {
        if (snapshot || !JS_IsObject(element)) return false;
        if (measured_node == node && measured_writes == revision) return true;
        const bool large = view->large_stylesheet();
        if (measurements >= (large ? 2u : 6u) || (large && (!fixed || mode))) return false;
        ++measurements;
        MarkupWriter writer;
        JSValue write = JS_NewCFunction(ctx, js_write, "measure", 1);
        if (JS_IsException(write)) { clear_pending(); return false; }
        JSValue args[] = {write, element, JS_NewBool(ctx, fixed && large)};
        measuring = true;
        snapshot = &writer;
        JSValue result = call_bridge("measureTree", 3, args);
        snapshot = nullptr;
        measuring = false;
        JS_FreeValue(ctx, write);
        if (JS_IsException(result)) { clear_pending(); return false; }
        JS_FreeValue(ctx, result);
        if (interrupted || !writer.size() || writer.failed()) return false;
        const auto before = std::chrono::steady_clock::now();
        measured_box = view->measure_pending(writer.take(), node);
        // Native measurement has a separate count and byte budget. Keep the
        // script's remaining CPU time unchanged without granting a fresh slice.
        deadline += std::chrono::steady_clock::now() - before;
        measured_node = node;
        measured_writes = revision;
        return true;
    }

    static JSValue js_rect(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || !argc || !JS_IsNumber(argv[0])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "layout time limit");
        uint32_t node, mode = 0, pseudo = 0;
        if (JS_ToUint32(ctx, &node, argv[0]) < 0 || (argc > 1 && JS_ToUint32(ctx, &mode, argv[1]) < 0) ||
            (argc > 2 && JS_ToUint32(ctx, &pseudo, argv[2]) < 0))
            return JS_EXCEPTION;
        try {
            if (!node) return number_array(ctx, std::array<int, 2>{p->view->scroll(), p->view->height()});
            if (pseudo > static_cast<unsigned>(Reader::PseudoBox::AfterMarker)) return JS_UNDEFINED;
            uint32_t revision = 0;
            if (argc >= 6 && JS_ToUint32(ctx, &revision, argv[3]) < 0) return JS_EXCEPTION;
            const bool pending = argc >= 6 && !pseudo && mode < 4 &&
                p->measure_box(node, mode, revision, argv[4], JS_ToBool(ctx, argv[5]) > 0);
            if (p->interrupted) return JS_ThrowInternalError(ctx, "layout interrupted");
            const auto box = pending ? p->measured_box :
                p->view->layout_box(node, mode == 2 || mode == 4, static_cast<Reader::PseudoBox>(pseudo),
                                    mode == 4, mode == 1);
            if (!box.present) return JS_UNDEFINED;
            if (!mode) return number_array(ctx, box.bounds);
            if (mode == 3) return number_array(ctx, box.layout_bounds);
            if (mode == 2 || mode == 4) {
                std::vector<double> rects;
                rects.reserve(4 * box.fragments.size());
                for (const auto& r : box.fragments) rects.insert(rects.end(), r.begin(), r.end());
                return number_array(ctx, rects);
            }
            // Keep the first four coordinates identical in both forms. The JS
            // layoutBox helper decodes the extra edges and layout flags.
            std::array<double, 38> metrics{};
            auto it = metrics.begin();
            for (const auto* r : {&box.bounds, &box.border, &box.padding, &box.margin})
                it = std::copy(r->begin(), r->end(), it);
            *it++ = box.offset_parent;
            *it++ = box.inline_box;
            *it++ = box.visible;
            *it++ = box.transparent;
            *it++ = box.fixed;
            *it++ = box.scroll_left;
            *it++ = box.scroll_top;
            *it++ = box.scroll_width;
            *it++ = box.scroll_height;
            it = std::copy(box.layout_bounds.begin(), box.layout_bounds.end(), it);
            std::copy(box.transform.begin(), box.transform.end(), it);
            return number_array(ctx, metrics);
        } catch (...) { return JS_ThrowInternalError(ctx, "layout unavailable"); }
    }

    static JSValue js_screen(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        auto* p = self(ctx);
        if (!p || !p->out) return JS_UNDEFINED;
        const auto& v = p->viewport;
        const int width = v.screen_width > 0 ? v.screen_width : v.width;
        const int height = v.screen_height > 0 ? v.screen_height : v.height;
        return number_array(ctx, std::array<int, 9>{v.screen_x, v.screen_y, v.outer_width, v.outer_height,
                                                   width, height, v.available_width > 0 ? v.available_width : width,
                                                   v.available_height > 0 ? v.available_height : height,
                                                   v.color_depth > 0 ? v.color_depth : 24});
    }

    static JSValue js_paint_opacity(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 2 || argc > 256 || argc % 2) return JS_FALSE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "animation time limit");
        try {
            std::vector<std::pair<unsigned, float>> samples;
            samples.reserve(argc / 2);
            for (int i = 0; i < argc; i += 2) {
                uint32_t node;
                double value;
                if (!JS_IsNumber(argv[i]) || !JS_IsNumber(argv[i + 1])) return JS_FALSE;
                if (JS_ToUint32(ctx, &node, argv[i]) < 0 || JS_ToFloat64(ctx, &value, argv[i + 1]) < 0)
                    return JS_EXCEPTION;
                if (!node || !(value >= 0 && value <= 1)) return JS_FALSE;
                samples.emplace_back(node, static_cast<float>(value));
            }
            RECT dirty{};
            const auto repaint = p->view->sample_opacity(samples, &dirty);
            if (!repaint) return JS_FALSE;
            if (*repaint) {
                if (!p->out->repaint) p->out->damage = {{dirty.left,dirty.top,dirty.right,dirty.bottom}};
                else if (auto& rect = p->out->damage) {
                    RECT old{(*rect)[0],(*rect)[1],(*rect)[2],(*rect)[3]};
                    UnionRect(&dirty,&old,&dirty);
                    rect = {{dirty.left,dirty.top,dirty.right,dirty.bottom}};
                }
                p->out->repaint = true;
            }
            return JS_TRUE;
        } catch (...) { return JS_ThrowInternalError(ctx, "animation paint unavailable"); }
    }

    static JSValue js_paint_pseudo(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 4 || argc > 512 || argc % 4) return JS_FALSE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "animation time limit");
        try {
            std::vector<Reader::PseudoSample> samples;
            samples.reserve(argc / 4);
            for (int i = 0; i < argc; i += 4) {
                uint32_t node, pseudo;
                double opacity;
                if (!JS_IsNumber(argv[i]) || !JS_IsNumber(argv[i + 1]) || !JS_IsNumber(argv[i + 2]) ||
                    !JS_IsString(argv[i + 3])) return JS_FALSE;
                if (JS_ToUint32(ctx, &node, argv[i]) < 0 || JS_ToUint32(ctx, &pseudo, argv[i + 1]) < 0 ||
                    JS_ToFloat64(ctx, &opacity, argv[i + 2]) < 0) return JS_EXCEPTION;
                const Utf8View transform(ctx, argv[i + 3]);
                if (!transform.data) return JS_EXCEPTION;
                if (!node || (pseudo != 1 && pseudo != 2) || !(opacity >= 0 && opacity < 1) ||
                    transform.size > 2048) return JS_FALSE;
                samples.push_back({node,static_cast<Reader::PseudoBox>(pseudo),static_cast<float>(opacity),
                                   std::string(transform.view())});
            }
            RECT dirty{};
            const auto repaint = p->view->sample_pseudo(samples, &dirty);
            if (!repaint) return JS_FALSE;
            if (*repaint) {
                if (!p->out->repaint) p->out->damage = {{dirty.left,dirty.top,dirty.right,dirty.bottom}};
                else if (auto& rect = p->out->damage) {
                    RECT old{(*rect)[0],(*rect)[1],(*rect)[2],(*rect)[3]};
                    UnionRect(&dirty,&old,&dirty);
                    rect = {{dirty.left,dirty.top,dirty.right,dirty.bottom}};
                }
                p->out->repaint = true;
            }
            return JS_TRUE;
        } catch (...) { return JS_ThrowInternalError(ctx, "animation paint unavailable"); }
    }

    static JSValue js_scroll(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 3) return JS_FALSE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "scroll time limit");
        uint32_t node;
        double x, y;
        if (JS_ToUint32(ctx, &node, argv[0]) < 0 || JS_ToFloat64(ctx, &x, argv[1]) < 0 ||
            JS_ToFloat64(ctx, &y, argv[2]) < 0) return JS_EXCEPTION;
        try {
            if (argc == 7) {
                uint32_t target, horizontal, vertical;
                if (JS_ToUint32(ctx, &target, argv[4]) < 0 || JS_ToUint32(ctx, &horizontal, argv[5]) < 0 ||
                    JS_ToUint32(ctx, &vertical, argv[6]) < 0) return JS_EXCEPTION;
                const auto pos = p->view->scroll_destination(node, x, y, JS_ToBool(ctx, argv[3]) > 0,
                                                             target, horizontal, vertical);
                return number_array(ctx, std::array<double, 4>{pos.x, pos.y, double(pos.inline_target), double(pos.block_target)});
            }
            if (!p->view->scroll_element(node, x, y)) return JS_FALSE;
            p->out->scrolled = true;
            return JS_TRUE;
        } catch (...) { return JS_ThrowInternalError(ctx, "scroll unavailable"); }
    }

    static JSValue js_interaction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->view || !p->out || argc != 2 || !JS_IsString(argv[1])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "style time limit");
        uint32_t node;
        if (JS_ToUint32(ctx, &node, argv[0]) < 0) return JS_EXCEPTION;
        size_t n;
        const auto* chars = JS_ToCStringLen(ctx, &n, argv[1]);
        if (!chars) return JS_EXCEPTION;
        std::string value;
        try { if (n <= 64) value = p->view->interaction_style(node, std::string(chars, n)); }
        catch (...) { JS_FreeCString(ctx, chars); return JS_ThrowInternalError(ctx, "style unavailable"); }
        JS_FreeCString(ctx, chars);
        return JS_NewStringLen(ctx, value.data(), value.size());
    }

    static JSValue js_selector_states(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        const auto* p = self(ctx);
        if (!p || !p->view || !p->out) return JS_UNDEFINED;
        try { return number_array(ctx, p->view->selector_states()); }
        catch (...) { return JS_ThrowInternalError(ctx, "Selector states unavailable"); }
    }

    static JSValue js_snap_states(JSContext* ctx, JSValueConst, int, JSValueConst*) {
        const auto* p = self(ctx);
        if (!p || !p->view || !p->out) return JS_NewArray(ctx);
        try { return number_array(ctx, p->view->snap_states()); }
        catch (...) { return JS_ThrowInternalError(ctx, "Scroll snap state unavailable"); }
    }

    static JSValue js_selector_locale(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !argc || !JS_IsString(argv[0])) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        try {
            if (argc == 2) return JS_NewBool(ctx,litehtml::matches_language(p->text(argv[0]), p->text(argv[1])));
            const auto direction = litehtml::first_strong(p->text(argv[0]));
            return JS_NewString(ctx, direction == litehtml::TextDirection::neutral ? "" :
                direction == litehtml::TextDirection::rtl ? "rtl" : "ltr");
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
    }

    static JSValue js_focus(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->view || !p->out || argc != 1) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "focus time limit");
        uint32_t node;
        if (JS_ToUint32(ctx, &node, argv[0]) < 0) return JS_EXCEPTION;
        try {
            if (p->view->focus_element(node)) { p->out->repaint = true; p->out->damage.reset(); }
            return JS_UNDEFINED;
        } catch (...) { return JS_ThrowInternalError(ctx, "focus unavailable"); }
    }

    bool in_transition = false;
    static JSValue js_transition(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !argc) return JS_FALSE;
        if (!p->view) return JS_TRUE;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "transition time limit");
        try {
            if (JS_IsString(argv[0])) {
                auto types = p->text(argv[0]);
                if (types.size() > text_cap) return JS_FALSE;
                p->in_transition = !types.empty();
                p->out->repaint = true;
                p->out->damage.reset();
                return JS_NewBool(ctx, p->view->transition_state(std::move(types), argc > 1 && JS_ToBool(ctx, argv[1]) > 0));
            }
            if (!p->in_transition || (argc - 1) % 5 || argc > 641) return JS_FALSE;
            std::array<double,641> args;
            for (int i = 0; i < argc; ++i) {
                if (JS_ToFloat64(ctx,&args[i],argv[i]) < 0) return JS_EXCEPTION;
                if (!std::isfinite(args[i])) return JS_FALSE;
            }
            std::vector<Reader::TransitionRegion> regions;
            regions.reserve((argc - 1) / 5);
            for (int i = 1; i < argc; i += 5)
                regions.push_back({{args[i],args[i+1],args[i+2],args[i+3]},args[i+4]});
            p->view->transition_frame(args[0],std::move(regions));
            p->out->repaint = true;
            p->out->damage.reset();
            return JS_TRUE;
        } catch (...) { return JS_ThrowInternalError(ctx, "transition unavailable"); }
    }

    static JSValue js_watch_size(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !argc || !JS_IsBool(argv[0])) return JS_UNDEFINED;
        p->watching_size = JS_ToBool(ctx, argv[0]) > 0;
        if (!p->watching_size) {
            p->layout_pending = false;
            if (p->view) p->view->prepare_observations({});
        }
        return JS_UNDEFINED;
    }

    static JSValue js_prepare_observations(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 1 || argc > 2048) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "layout time limit");
        try {
            std::vector<unsigned> ids;
            ids.reserve(argc);
            for (int i = 0; i < argc; ++i) {
                uint32_t id;
                if (!JS_IsNumber(argv[i])) return JS_UNDEFINED;
                if (JS_ToUint32(ctx, &id, argv[i]) < 0) return JS_EXCEPTION;
                if (id) ids.push_back(id);
            }
            p->view->prepare_observations(ids);
            return JS_UNDEFINED;
        } catch (...) { return JS_ThrowInternalError(ctx, "observer lookup failed"); }
    }

    static JSValue js_observation(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || (argc != 3 && argc != 8)) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "layout time limit");
        uint32_t node, root, percent = 0;
        Reader::Rect margins{};
        if (JS_ToUint32(ctx, &node, argv[0]) < 0 || JS_ToUint32(ctx, &root, argv[1]) < 0) return JS_EXCEPTION;
        if (argc == 8) {
            if (JS_ToUint32(ctx, &percent, argv[2]) < 0) return JS_EXCEPTION;
            for (unsigned i = 0; i < 4; ++i) {
                if (JS_ToFloat64(ctx, &margins[i], argv[i + 3]) < 0) return JS_EXCEPTION;
                if (!std::isfinite(margins[i])) return JS_UNDEFINED;
            }
        }
        try {
            auto box = p->view->observation(node, root, margins, percent);
            if (!box) return JS_UNDEFINED;
            const auto& b = box->bounds;
            const auto& c = box->clipped;
            // The observer consumes a single private scratch buffer before
            // the next sample. Only threshold crossings allocate JS objects.
            const double values[]{b[0],b[1],b[2],b[3],c[0],c[1],c[2],c[3],double(box->scrollport)};
            size_t size = 0;
            auto* bytes = JS_GetArrayBuffer(ctx, &size, argv[argc-1]);
            if (!bytes) return JS_EXCEPTION;
            if (size != sizeof(values)) return JS_ThrowTypeError(ctx, "Invalid observation buffer");
            std::memcpy(bytes, values, sizeof(values));
            return JS_TRUE;
        } catch (...) { return JS_ThrowInternalError(ctx, "observer geometry unavailable"); }
    }

    static JSValue js_elements_at(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 3) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "layout time limit");
        double x, y;
        if (JS_ToFloat64(ctx, &x, argv[0]) < 0 || JS_ToFloat64(ctx, &y, argv[1]) < 0) return JS_EXCEPTION;
        try { return number_array(ctx, p->view->elements_at(x, y, JS_ToBool(ctx, argv[2]) > 0)); }
        catch (...) { return JS_ThrowInternalError(ctx, "hit testing unavailable"); }
    }

    static JSValue js_text_rects(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || !p->view || argc < 3) return JS_UNDEFINED;
        if (interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "layout time limit");
        uint32_t node, start, end;
        if (JS_ToUint32(ctx, &node, argv[0]) < 0 || JS_ToUint32(ctx, &start, argv[1]) < 0 ||
            JS_ToUint32(ctx, &end, argv[2]) < 0) return JS_EXCEPTION;
        try {
            const auto runs = p->view->text_rects(node, start, end, argc > 3 && JS_ToBool(ctx, argv[3]) > 0);
            std::vector<double> rects;
            rects.reserve(6 * runs.size());
            for (const auto& run : runs) {
                rects.insert(rects.end(), run.bounds.begin(), run.bounds.end());
                rects.push_back(run.start);
                rects.push_back(run.end);
            }
            return number_array(ctx, rects);
        } catch (...) { return JS_ThrowInternalError(ctx, "text layout unavailable"); }
    }

    // Keep the fast grammar deliberately small. Escapes, non-ASCII names,
    // lists, combinators and pseudos all go through the renderer's parser.
    static bool simple_selector(std::string_view text) {
        if (text == "*") return true;
        if (text.starts_with('#') || text.starts_with('.')) text.remove_prefix(1);
        auto letter = [](char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
        if (text.empty() || !letter(text.front())) return false;
        return std::all_of(text.begin() + 1, text.end(), [&](char c) {
            return letter(c) || c == '-' || (c >= '0' && c <= '9');
        });
    }

    // Bind real DOM entry points to the per-realm tree walker. Coerce the
    // argument once, before looking up candidates (toString can edit the DOM).
    static JSValue js_query(JSContext* ctx, JSValueConst root, int argc, JSValueConst* argv,
                            int all, JSValueConst* walker) {
        if (!argc) return JS_ThrowTypeError(ctx, "Expected a selector");
        auto* p = self(ctx);
        if (!p || interrupt_cb(ctx, p)) return JS_ThrowInternalError(ctx, "CSS time limit");
        JSValue selector = JS_ToString(ctx, argv[0]);
        if (JS_IsException(selector)) return selector;
        size_t size;
        const char* chars = JS_ToCStringLen(ctx, &size, selector);
        if (!chars) { JS_FreeValue(ctx, selector); return JS_EXCEPTION; }
        const bool simple = size <= 1024 && simple_selector({chars, size});
        JS_FreeCString(ctx, chars);
        JSValue args[] = {selector, JS_NewBool(ctx, all != 0), JS_NewBool(ctx, simple)};
        JSValue result = JS_Call(ctx, walker[0], root, 3, args);
        JS_FreeValue(ctx, selector);
        return result;
    }

    static JSValue js_bind_query(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        if (argc != 2 || !JS_IsFunction(ctx, argv[0])) return JS_ThrowTypeError(ctx, "Expected a query function");
        const bool all = JS_ToBool(ctx, argv[1]) > 0;
        return JS_NewCFunctionData2(ctx, js_query, all ? "querySelectorAll" : "querySelector", 1, all, 1, argv);
    }

    void install_bridge() {
        JSValue b = JS_NewObject(ctx);
        if (document && document->navigation_start.time_since_epoch().count()) {
            const auto start = document->navigation_start;
            const auto elapsed = [start](auto time) {
                return std::chrono::duration<double,std::milli>(time - start).count();
            };
            JS_SetPropertyStr(ctx,b,"responseStart",JS_NewFloat64(ctx,elapsed(document->response_start)));
            JS_SetPropertyStr(ctx,b,"responseEnd",JS_NewFloat64(ctx,elapsed(document->response_end)));
            JS_SetPropertyStr(ctx,b,"navigationElapsed",JS_NewFloat64(ctx,elapsed(std::chrono::steady_clock::now())));
        }
        JS_SetPropertyStr(ctx, b, "animationsAPI", JS_NewCFunction(ctx, feature<animations_script>, "animationsAPI", 0));
        JS_SetPropertyStr(ctx, b, "viewAPI", JS_NewCFunction(ctx, feature<view_script>, "viewAPI", 0));
        JS_SetPropertyStr(ctx, b, "typedAPI", JS_NewCFunction(ctx, feature<typed_script>, "typedAPI", 0));
        JS_SetPropertyStr(ctx, b, "fetchAPI", JS_NewCFunction(ctx, feature<fetch_script>, "fetchAPI", 0));
        JS_SetPropertyStr(ctx, b, "intlAPI", JS_NewCFunction(ctx, feature<intl_script>, "intlAPI", 0));
        JS_SetPropertyStr(ctx, b, "fontsAPI", JS_NewCFunction(ctx, feature<fonts_script>, "fontsAPI", 0));
        JS_SetPropertyStr(ctx, b, "messagingAPI", JS_NewCFunction(ctx, feature<messaging_script>, "messagingAPI", 0));
        JS_SetPropertyStr(ctx, b, "formsAPI", JS_NewCFunction(ctx, feature<forms_script>, "formsAPI", 0));
        JS_SetPropertyStr(ctx, b, "xhrAPI", JS_NewCFunction(ctx, feature<xhr_script>, "xhrAPI", 0));
        JS_SetPropertyStr(ctx, b, "datasetAPI", JS_NewCFunction(ctx, feature<dataset_script>, "datasetAPI", 0));
        JS_SetPropertyStr(ctx, b, "intersectionsAPI", JS_NewCFunction(ctx, feature<intersections_script>, "intersectionsAPI", 0));
        JS_SetPropertyStr(ctx, b, "traversalAPI", JS_NewCFunction(ctx, feature<traversal_script>, "traversalAPI", 0));
        JS_SetPropertyStr(ctx, b, "scriptAPI", JS_NewCFunction(ctx, feature<script_elements_script>, "scriptAPI", 0));
        JS_SetPropertyStr(ctx, b, "insertScript", JS_NewCFunction(ctx, js_insert_script, "insertScript", 7));
        JS_SetPropertyStr(ctx, b, "cloneClass", JS_NewCFunction(ctx, js_clone_class, "cloneClass", 1));
        JS_SetPropertyStr(ctx, b, "postTask", JS_NewCFunction(ctx, js_post_task, "postTask", 1));
        JS_SetPropertyStr(ctx, b, "bindQuery", JS_NewCFunction(ctx, &Impl::js_bind_query, "bindQuery", 2));
        JS_SetPropertyStr(ctx, b, "parseHTML", JS_NewCFunction(ctx, &Impl::js_parse_html, "parseHTML", 4));
        JS_SetPropertyStr(ctx, b, "progress", JS_NewCFunction(ctx, &Impl::js_progress, "progress", 0));
        JS_SetPropertyStr(ctx, b, "currentScript", JS_NewCFunction(ctx, &Impl::js_current_script, "currentScript", 0));
        JS_SetPropertyStr(ctx, b, "markHTMLAll", JS_NewCFunction(ctx,
            [](JSContext* c, JSValueConst, int argc, JSValueConst* argv) -> JSValue {
                if (argc) JS_SetIsHTMLDDA(c, argv[0]);
                return JS_UNDEFINED;
            }, "markHTMLAll", 1));
        JS_SetPropertyStr(ctx, b, "styleSource", JS_NewCFunction(ctx, &Impl::js_style_source, "styleSource", 1));
        JS_SetPropertyStr(ctx, b, "storage", JS_NewCFunction(ctx, &Impl::js_storage, "storage", 2));
        JS_SetPropertyStr(ctx, b, "rect", JS_NewCFunction(ctx, &Impl::js_rect, "rect", 1));
        JS_SetPropertyStr(ctx, b, "paintOpacity", JS_NewCFunction(ctx, &Impl::js_paint_opacity, "paintOpacity", 2));
        JS_SetPropertyStr(ctx, b, "paintPseudo", JS_NewCFunction(ctx, &Impl::js_paint_pseudo, "paintPseudo", 4));
        JS_SetPropertyStr(ctx, b, "screen", JS_NewCFunction(ctx, &Impl::js_screen, "screen", 0));
        JS_SetPropertyStr(ctx, b, "scrollTo", JS_NewCFunction(ctx, &Impl::js_scroll, "scrollTo", 3));
        JS_SetPropertyStr(ctx, b, "interaction", JS_NewCFunction(ctx, &Impl::js_interaction, "interaction", 2));
        JS_SetPropertyStr(ctx, b, "focus", JS_NewCFunction(ctx, &Impl::js_focus, "focus", 1));
        JS_SetPropertyStr(ctx, b, "viewTransition", JS_NewCFunction(ctx, &Impl::js_transition, "viewTransition", 2));
        JS_SetPropertyStr(ctx, b, "watchSize", JS_NewCFunction(ctx, &Impl::js_watch_size, "watchSize", 1));
        JS_SetPropertyStr(ctx, b, "prepareObservations", JS_NewCFunction(ctx, &Impl::js_prepare_observations, "prepareObservations", 0));
        JS_SetPropertyStr(ctx, b, "observation", JS_NewCFunction(ctx, &Impl::js_observation, "observation", 3));
        JS_SetPropertyStr(ctx, b, "elementsAt", JS_NewCFunction(ctx, &Impl::js_elements_at, "elementsAt", 3));
        JS_SetPropertyStr(ctx, b, "textRects", JS_NewCFunction(ctx, &Impl::js_text_rects, "textRects", 3));
        JS_SetPropertyStr(ctx, b, "css", JS_NewCFunction(ctx, &Impl::js_css, "css", 2));
        JS_SetPropertyStr(ctx, b, "cssControl", JS_NewCFunction(ctx, &Impl::js_css_control, "cssControl", 1));
        JS_SetPropertyStr(ctx, b, "cssIdent", JS_NewCFunction(ctx, &Impl::js_css_ident, "cssIdent", 4));
        JS_SetPropertyStr(ctx, b, "cssColor", JS_NewCFunction(ctx, &Impl::js_css_color, "cssColor", 1));
        JS_SetPropertyStr(ctx, b, "easing", JS_NewCFunction(ctx, &Impl::js_easing, "easing", 2));
        JS_SetPropertyStr(ctx, b, "motion", JS_NewCFunction(ctx, &Impl::js_css_fields<css_motion_values>, "motion", 2));
        JS_SetPropertyStr(ctx, b, "selectors", JS_NewCFunction(ctx, &Impl::js_css_fields<css_selector_fields>, "selectors", 2));
        JS_SetPropertyStr(ctx, b, "selectorStates", JS_NewCFunction(ctx, &Impl::js_selector_states, "selectorStates", 0));
        JS_SetPropertyStr(ctx, b, "snapStates", JS_NewCFunction(ctx, &Impl::js_snap_states, "snapStates", 0));
        JS_SetPropertyStr(ctx, b, "selectorLocale", JS_NewCFunction(ctx, &Impl::js_selector_locale, "selectorLocale", 1));
        JS_SetPropertyStr(ctx, b, "fontData", JS_NewCFunction(ctx, &Impl::js_css_fields<css_font_values>, "fontData", 2));
        JS_SetPropertyStr(ctx, b, "cssList", JS_NewCFunction(ctx, &Impl::js_css_list, "cssList", 2));
        JS_SetPropertyStr(ctx, b, "sheetText", JS_NewCFunction(ctx, &Impl::js_sheet, "sheetText", 1));
        JS_SetPropertyStr(ctx, b, "title", JS_NewCFunction(ctx, &Impl::js_title, "title", 1));
        JS_SetPropertyStr(ctx, b, "controlWrite", JS_NewCFunction(ctx, &Impl::js_control_write, "controlWrite", 0));
        JS_SetPropertyStr(ctx, b, "timerAdd", JS_NewCFunction(ctx, &Impl::js_timer_add, "timerAdd", 3));
        JS_SetPropertyStr(ctx, b, "microtask", JS_NewCFunction(ctx, &Impl::js_microtask, "microtask", 1));
        JS_SetPropertyStr(ctx, b, "timerClear", JS_NewCFunction(ctx, &Impl::js_timer_clear, "timerClear", 1));
        JS_SetPropertyStr(ctx, b, "fetch", JS_NewCFunction(ctx, &Impl::js_fetch, "fetch", 8));
        JS_SetPropertyStr(ctx, b, "abortFetch", JS_NewCFunction(ctx, &Impl::js_abort_fetch, "abortFetch", 2));
        install_fetch_helpers(ctx, b);
        install_intl_helpers(ctx, b);
        JS_SetPropertyStr(ctx, b, "open", JS_NewCFunction(ctx, &Impl::js_open, "open", 1));
        JS_SetPropertyStr(ctx, b, "navigate", JS_NewCFunction(ctx, &Impl::js_navigate, "navigate", 3));
        JS_SetPropertyStr(ctx, b, "submitForm", JS_NewCFunction(ctx, &Impl::js_submit_form, "submitForm", 4));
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
        if (p->out) p->out->title = std::move(t);
        return JS_UNDEFINED;
    }

    static JSValue js_clone_class(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        // Symbol.toStringTag can be arbitrary page code. Use the engine's
        // internal brand, and never traverse a proxy while cloning a graph.
        if (!argc || !JS_IsObject(argv[0]) || JS_IsProxy(argv[0])) return JS_NULL;
        const auto atom = JS_GetClassName(JS_GetRuntime(ctx), JS_GetClassID(argv[0]));
        if (atom == JS_ATOM_NULL) return JS_NULL;
        JSValue name = JS_AtomToString(ctx, atom);
        JS_FreeAtom(ctx, atom);
        return name;
    }

    static JSValue js_post_task(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p) return JS_ThrowTypeError(ctx, "Inactive document");
        if (argc == 2 && JS_IsBool(argv[1]) && JS_ToBool(ctx, argv[1])) {
            if (!JS_IsFunction(ctx, argv[0]) && !JS_IsUndefined(argv[0])) return JS_ThrowTypeError(ctx, "Expected a callback");
            JS_FreeValue(ctx, std::exchange(p->intersection_task, JS_DupValue(ctx, argv[0])));
            return JS_UNDEFINED;
        }
        const auto available = task_limit - (p->tasks.size() - p->first_task);
        // The private bridge checks after evaluating getters and before
        // committing transfers. No page code runs between a check and a post
        // for the built-in message types.
        if (!argc) return JS_NewUint32(ctx, static_cast<uint32_t>(available));
        if (!JS_IsFunction(ctx, argv[0])) return JS_ThrowTypeError(ctx, "Expected a callback");
        if (!available) return JS_ThrowRangeError(ctx, "Too many queued tasks");
        try { p->tasks.push_back(argv[0]); }
        catch (...) { return JS_ThrowOutOfMemory(ctx); }
        JS_DupValue(ctx, argv[0]);
        return JS_UNDEFINED;
    }

    static JSValue run_microtask(JSContext* ctx, int, JSValueConst* argv) {
        return JS_Call(ctx, argv[0], JS_UNDEFINED, 0, nullptr);
    }

    static JSValue js_microtask(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        if (!argc || !JS_IsFunction(ctx, argv[0])) return JS_ThrowTypeError(ctx, "Expected a callback");
        return JS_EnqueueJob(ctx, run_microtask, 1, argv) < 0 ? JS_EXCEPTION : JS_UNDEFINED;
    }

    static JSValue js_timer_add(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p) return JS_UNDEFINED;
        if (argc < 3 || !JS_IsFunction(ctx, argv[2])) return JS_UNDEFINED;
        double delay = 0;
        if (JS_ToFloat64(ctx, &delay, argv[0]) < 0) return JS_EXCEPTION;
        const int repeat = JS_ToBool(ctx, argv[1]);
        if (repeat < 0) return JS_EXCEPTION;
        long long ms = 0;
        if (std::isfinite(delay) && delay > 0) ms = delay >= timer_cap_ms ? timer_cap_ms : static_cast<long long>(delay);
        // Converting the arguments can itself run page code.
        if (p->timers.size() >= timer_limit) return JS_ThrowRangeError(ctx, "too many timers");
        Timer t;
        t.frame = argc > 3 && JS_ToBool(ctx, argv[3]) > 0 && !repeat;
        t.id = p->next_timer++;
        if (t.frame && !p->frame_due) p->frame_due = clock_ms() + 16;
        t.due = t.frame ? p->frame_due : clock_ms() + ms;
        if (repeat) t.period = ms > 0 ? ms : 1;
        try { p->timers.push_back(t); }
        catch (...) { return JS_ThrowOutOfMemory(ctx); }
        p->timers.back().fn = JS_DupValue(ctx, argv[2]);
        return JS_NewUint32(ctx, t.id);
    }

    static JSValue js_timer_clear(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || argc < 1) return JS_UNDEFINED;
        int32_t id = 0;
        if (JS_ToInt32(ctx, &id, argv[0]) < 0) return JS_EXCEPTION;
        const bool frame = argc > 1 && JS_ToBool(ctx, argv[1]) > 0;
        for (std::size_t i = 0; i < p->timers.size(); ++i) {
            if (p->timers[i].frame == frame && p->timers[i].id == static_cast<unsigned>(id)) {
                JS_FreeValue(ctx, p->timers[i].fn);
                p->timers.erase(p->timers.begin() + static_cast<std::ptrdiff_t>(i));
                if (frame && std::none_of(p->timers.begin(), p->timers.end(), [](const Timer& t) { return t.frame; }))
                    p->frame_due = 0;
                break;
            }
        }
        return JS_UNDEFINED;
    }

    static JSValue js_fetch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out) return rejected(ctx, "fetch: no document");
        if (argc < 1) return rejected(ctx, "fetch: missing url");
        if (!JS_IsString(argv[0])) return rejected(ctx, "fetch: bad url");
        std::string url;
        FetchOptions options;
        auto read = [ctx](JSValueConst v, std::string& dest) {
            size_t n = 0;
            const char* s = JS_ToCStringLen(ctx,&n,v);
            if (!s) return false;
            const auto cleanup = [ctx](const char* p) { JS_FreeCString(ctx,p); };
            const std::unique_ptr<const char,decltype(cleanup)> owner(s,cleanup);
            if (n > text_cap || std::string_view(s,n).find('\0') != std::string::npos) {
                JS_ThrowTypeError(ctx,"Invalid request text");
                return false;
            }
            dest.assign(s,n);
            return true;
        };
        try {
            if (!read(argv[0],url)) return JS_EXCEPTION;
            if (argc > 5 && JS_IsString(argv[5]) && !read(argv[5],options.headers)) return JS_EXCEPTION;
            if (argc > 6 && JS_IsString(argv[6])) {
                if (!read(argv[6],options.method)) return JS_EXCEPTION;
                if (options.method != "GET" && options.method != "HEAD" && options.method != "POST")
                    return rejected(ctx,"fetch: unsupported method");
            }
            if (argc > 7 && !JS_IsNull(argv[7]) && !JS_IsUndefined(argv[7])) {
                size_t size = 0;
                const auto* bytes = JS_GetUint8Array(ctx,&size,argv[7]);
                if (!bytes && JS_HasException(ctx)) return JS_EXCEPTION;
                if (options.method != "POST" || size > 4u * 1024u * 1024u) return rejected(ctx,"fetch: request body limit");
                if (size) options.body.emplace(reinterpret_cast<const char*>(bytes),size);
                else options.body.emplace();
            }
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
        if (url.empty()) return rejected(ctx, "fetch: bad url");
        options.omit_credentials = argc > 3 && JS_ToBool(ctx,argv[3]) > 0;
        if (argc > 4 && JS_VALUE_GET_TAG(argv[4]) == JS_TAG_INT) {
            if (JS_VALUE_GET_INT(argv[4]) == 1) options.redirect = FetchOptions::Redirect::Error;
            if (JS_VALUE_GET_INT(argv[4]) == 2) options.redirect = FetchOptions::Redirect::Manual;
        }
        if (p->pending.size() >= fetch_limit || !p->requests_left) {
#ifdef SBL_TRACE_LOAD
            ++p->refused_fetches;
#endif
            return rejected(ctx, "fetch: too many requests");
        }
        JSValue funcs[2];
        JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise)) return promise;
        const unsigned id = p->next_fetch++;
        const bool abortable = argc > 2 && JS_ToBool(ctx, argv[2]) > 0;
        try {
            auto cancel = abortable ? std::stop_source{} : std::stop_source{std::nostopstate};
            // History can change again before the host receives this batch.
            p->out->fetches.push_back({id, std::move(url), argc > 1 && JS_ToBool(ctx, argv[1]) > 0,
                                       p->address, cancel.get_token(), std::move(options)});
            p->pending.push_back({id, funcs[0], funcs[1], JS_UNDEFINED, std::move(cancel)});
            if (abortable) p->pending.back().promise = JS_DupValue(ctx, promise);
            --p->requests_left;
        } catch (...) {
            if (!p->out->fetches.empty() && p->out->fetches.back().id == id) p->out->fetches.pop_back();
            JS_FreeValue(ctx, funcs[0]);
            JS_FreeValue(ctx, funcs[1]);
            JS_FreeValue(ctx, promise);
            return JS_ThrowOutOfMemory(ctx);
        }
        return promise;
    }

    static JSValue js_abort_fetch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc < 2 || !JS_IsObject(argv[0])) return JS_UNDEFINED;
        for (auto it = p->pending.begin(); it != p->pending.end(); ++it) {
            if (!JS_IsStrictEqual(ctx, it->promise, argv[0])) continue;
            auto request = std::move(*it);
            p->pending.erase(it);
            request.cancel.request_stop();
            std::erase_if(p->out->fetches, [&](const ScriptFetch& f) { return f.id == request.id; });
            auto result = JS_Call(ctx, request.reject, JS_UNDEFINED, 1, argv + 1);
            request.release(ctx);
            return result;
        }
        return JS_UNDEFINED;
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

    static JSValue js_submit_form(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
        auto* p = self(ctx);
        if (!p || !p->out || argc != 4 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) return JS_UNDEFINED;
        try {
            const Utf8View action(ctx,argv[0]), data(ctx,argv[1]);
            if (!action.data || !data.data) return JS_EXCEPTION;
            if (action.size > 8192 * 4 || data.size > 1024 * 1024) return JS_UNDEFINED;
            ScriptForm form{resolve_link(p->address,wide(action.view())),{},JS_ToBool(ctx,argv[3]) > 0};
            if (form.url.empty()) return JS_UNDEFINED;
            if (JS_ToBool(ctx,argv[2]) > 0) {
                if (!same_web_origin(p->address,form.url)) return JS_UNDEFINED;
                form.post.emplace(data.view());
            } else form.url = form_query(form.url,data.view());
            // Only the last planned submission needs to survive this turn.
            if (!form.url.empty() && form.url.size() <= 8192) p->out->form = std::move(form);
            return JS_UNDEFINED;
        } catch (...) { return JS_ThrowOutOfMemory(ctx); }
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

    JSValue settle(int status, const std::string& body, const PendingFetch& request, std::string_view type,
                   std::string_view url, bool head, bool redirected, const FetchMetadata& metadata) {
        bool ok = status > 0;
        JSValue value;
        if (ok) {
            const bool empty = metadata.opaque_redirect || head || status == 204 || status == 205 || status == 304;
            JSValue args[] = {JS_NewInt32(ctx, status), empty ? JS_NULL :
                JS_NewUint8ArrayCopy(ctx, reinterpret_cast<const uint8_t*>(body.data()), body.size()),
                JS_NewStringLen(ctx, type.empty() ? "" : type.data(), type.size()),
                JS_NewStringLen(ctx, url.empty() ? "" : url.data(), url.size()), JS_NewBool(ctx, redirected),
                JS_NewStringLen(ctx, metadata.status_text.data(),metadata.status_text.size()),
                JS_NewStringLen(ctx, metadata.headers.data(),metadata.headers.size()),JS_NewBool(ctx,metadata.opaque_redirect)};
            value = call_bridge_checked("__response", args, 8);
            if (JS_IsException(value)) { value = JS_GetException(ctx); ok = false; }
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
        JSValue r = JS_Call(ctx, ok ? request.resolve : request.reject, JS_UNDEFINED, 1, &value);
        JS_FreeValue(ctx, value);
        return r;
    }
};

Script::Script() : Script(std::make_shared<SiteData>(), {}) {}
Script::Script(std::shared_ptr<SiteData> data, StorageSession session, Reader* view, std::size_t* slots, Scheduling scheduling)
    : impl_(std::make_unique<Impl>()) {
    impl_->view = view;
    impl_->scheduling = scheduling;
    if (slots) impl_->slots = slots;
    impl_->data = std::move(data);
    impl_->tab = session ? std::move(session) : impl_->data->new_session();
}
Script::~Script() = default;
bool Script::starting() const { return impl_->startup != nullptr; }
std::optional<Script::HeapSample> Script::heap_sample() const {
    if (!impl_->rt || starting() || impl_->armed) return std::nullopt;
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(impl_->rt, &usage);
    return HeapSample{static_cast<std::size_t>(usage.malloc_size), static_cast<std::size_t>(usage.obj_size),
                      static_cast<std::size_t>(usage.prop_size), static_cast<std::size_t>(usage.str_size),
                      static_cast<std::size_t>(usage.js_func_code_size)};
}

ScriptUpdate Script::start(const std::string& url, const std::string& title, std::string nodes_json,
                           std::vector<std::string> scripts, ScriptViewport viewport,
                           const std::vector<std::pair<unsigned, std::string>>& edits, ScriptHistory history,
                           std::vector<ModuleSource> modules, std::vector<std::string> entries, bool already_rendered,
                           const Document* document, std::vector<std::string> script_urls, ImportMapPtr import_map) {
    ScriptUpdate u;
    impl_->cancel_startup();
    impl_->release();
    load_profile::mark("scripts_begin");
    impl_->viewport = viewport;
    impl_->document = document;
    impl_->import_map = std::move(import_map);
    impl_->address = wide(url);
    auto address = web_address(impl_->address);
    impl_->origin = address ? address->origin : std::wstring{};
    impl_->last_title = title;
    if (title.size() > text_cap) impl_->last_title.resize(text_cap);
    u.title = impl_->last_title;
    if (!impl_->ensure()) return u;
    impl_->local_slots = max_resources - std::min(max_resources, scripts.size() + entries.size());
    if ((!modules.empty() || !entries.empty()) && modules.size() <= max_modules)
        impl_->modules = std::make_unique<ModuleLoader>(impl_->rt, impl_->origin, impl_->import_map.get(),std::move(modules));
    impl_->begin(u);
    impl_->install_bridge();
    if (!impl_->eval_bridge(dom_script)) {
        impl_->interrupted = true;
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
        auto work = std::make_unique<Impl::Startup>();
        JSValue args[11] = {JS_NewCFunction(ctx, Impl::js_read_rows, "readRows", 0),
                           JS_NewStringLen(ctx, impl_->last_title.data(), impl_->last_title.size()),
                           JS_NewStringLen(ctx, url.data(), url.size()), JS_NewInt32(ctx, viewport.width),
                           JS_NewInt32(ctx, viewport.height), JS_NewInt32(ctx, viewport.dpi), values,
                           JS_NewUint32(ctx, history.past), JS_NewUint32(ctx, history.future),
                           history.state.empty() ? JS_NULL : JS_NewStringLen(ctx, history.state.data(), history.state.size()),
                           JS_NewBool(ctx, already_rendered)};
        work->document_url = url;
        if (impl_->create_fiber(*work, Impl::run_startup)) {
            std::copy_n(args, 11, work->build_args);
            work->nodes = std::move(nodes_json);
            work->scripts = std::move(scripts);
            work->script_urls = std::move(script_urls);
            work->entries = std::move(entries);
            work->update = std::move(u);
            impl_->out = &work->update;
            impl_->startup = std::move(work);
            return impl_->resume_startup();
        }
        for (auto arg : args) JS_FreeValue(ctx, arg);
        impl_->interrupted = true;
    }
    impl_->finish(u);
    return u;
}

ScriptUpdate Script::location(const std::string& url, ScriptHistory history, bool traversal) {
    ScriptUpdate u;
    if (starting()) return u;
    u.title = impl_->last_title;
    JSContext* ctx = impl_->ctx;
    if (!ctx || !same_web_origin(impl_->address, wide(url))) return u;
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
    if (starting()) return u;
    u.title = impl_->last_title;
    JSContext* ctx = impl_->ctx;
    if (!ctx) return u;
    impl_->viewport = viewport;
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
    if (starting()) {
        if (kind == "input" || kind == "change") impl_->defer_input(node, value, kind == "change");
        u.prevented = true;
        u.next_ms = 0;
        return u;
    }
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

bool Script::layout_changed() {
    impl_->layout_pending = impl_->watching_size;
    return impl_->layout_pending;
}

void Script::viewport_scrolled() { impl_->scroll_pending = true; }

ScriptUpdate Script::tick() {
    if (starting()) return impl_->resume_startup();
    ScriptUpdate u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    impl_->begin(u);
    return impl_->deliver(Impl::Turn::Tick, std::move(u));
}

ScriptUpdate Script::module_response(ModuleSource source, std::optional<ModuleImports> imports) {
    ScriptUpdate u;
    if (starting()) return u;
    u.title = impl_->last_title;
    auto* loader = impl_->modules.get();
    if (!impl_->ctx) return u;
    if (!loader) { u.next_ms = impl_->next_delay(); return u; }
    const auto i = loader->index(source.name,source.type);
    if (i == max_modules || !loader->loading[i]) {
        u.next_ms = impl_->next_delay();
        return u;
    }
    impl_->begin(u);
    try {
        loader->loading.reset(i);
        if (!imports || !loader->received(i, std::move(source), *imports, *impl_->slots, u)) loader->failed.set(i);
        loader->settle(impl_->ctx, impl_->interrupted);
    } catch (...) { impl_->interrupted = true; }
    return impl_->deliver(Impl::Turn::Module, std::move(u));
}

ScriptUpdate Script::script_response(unsigned id, std::string url, std::string code, bool accepted) {
    ScriptUpdate u;
    if (starting()) return u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    using Pending = Impl::PendingScript;
    const auto it = std::find_if(impl_->inserted.begin(),impl_->inserted.end(),[id](const auto& script) {
        return script.id == id && script.module == max_modules && script.state == Pending::Waiting;
    });
    if (it == impl_->inserted.end()) { u.next_ms = impl_->next_delay(); return u; }
    const load_profile::Span duration("script_element");
    impl_->begin(u);
    try {
        if (accepted && code.size() <= script_source_limit && url.size() <= 8192 && web_address(wide(url)) &&
            (!impl_->origin.starts_with(L"https://") || url.starts_with("https://"))) {
            it->state = Pending::Loaded;
            it->url = std::move(url);
            it->code = std::move(code);
        } else it->state = Pending::Error;
    } catch (...) { impl_->interrupted = true; }
    return impl_->deliver(Impl::Turn::Download, std::move(u));
}

ScriptUpdate Script::response(unsigned id, int status, const std::string& body, std::string_view type,
                              std::string_view url, bool head, bool redirected, const FetchMetadata& metadata) {
    ScriptUpdate u;
    if (starting()) return u;
    u.title = impl_->last_title;
    if (!impl_->ctx) return u;
    std::size_t idx = impl_->pending.size();
    for (std::size_t i = 0; i < impl_->pending.size(); ++i) {
        if (impl_->pending[i].id == id) {
            idx = i;
            break;
        }
    }
    if (idx == impl_->pending.size()) {
        u.next_ms = impl_->next_delay(); // Late replies must not cancel scheduled work.
        return u;
    }
    const load_profile::Span duration("script_response");
    impl_->begin(u);
    JSContext* ctx = impl_->ctx;
    auto request = std::move(impl_->pending[idx]);
    impl_->pending.erase(impl_->pending.begin() + static_cast<std::ptrdiff_t>(idx));
    JSValue r = impl_->settle(status, body, request, type, url, head, redirected, metadata);
    request.release(ctx);
    impl_->done(r);
    return impl_->deliver(Impl::Turn::Response, std::move(u));
}

} // namespace sbl
