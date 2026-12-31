#include "import_map.h"
#include "document.h"
#include "http.h"
#include "navigation.h"
#include <quickjs.h>
#include <chrono>
#include <cstring>
#include <map>
#include <optional>

namespace sbl {
// Reverse lexical order visits a longer matching prefix before its parent.
// An empty target is a blocking entry, distinct from a missing key.
struct ImportMap {
    using Entries = std::map<std::string, std::string, std::greater<>>;
    Entries imports;
    std::map<std::string, Entries, std::greater<>> scopes;
    std::size_t count = 0, input = 0, entries = 0, bytes = 0;
};

namespace {
constexpr std::size_t url_limit = 8192;
constexpr std::size_t entry_limit = 512, scope_limit = 64;
// A short relative path can expand to include a very long document base.
constexpr std::size_t expanded_limit = 256 * 1024;

bool url_like(std::string_view name) {
    return name.starts_with("./") || name.starts_with("../") || name.starts_with('/') ||
           (name.size() >= 7 && !_strnicmp(name.data(),"http://",7)) ||
           (name.size() >= 8 && !_strnicmp(name.data(),"https://",8));
}

std::string absolute(std::wstring_view base, std::string_view name) {
    if (name.size() > url_limit || name.find('\0') != name.npos) return {};
    auto url = utf8(resolve_link(base,wide(name)));
    return url.size() > url_limit ? std::string{} : url;
}

struct Value {
    JSContext* ctx;
    JSValue value;
    ~Value() { JS_FreeValue(ctx,value); }
    bool object() const { return JS_IsObject(value) && !JS_IsArray(value); }
};

struct Parser {
    std::stop_token cancel;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
    bool stopped() const { return cancel.stop_requested() || std::chrono::steady_clock::now() >= deadline; }
    static int interrupt(JSContext*, void* opaque) { return static_cast<Parser*>(opaque)->stopped(); }

    template<class Visit>
    bool members(const Value& object, std::size_t limit, Visit visit) const {
        if (!object.object()) return false;
        auto* ctx = object.ctx;
        struct Names {
            JSContext* ctx;
            JSPropertyEnum* list = nullptr;
            uint32_t count = 0;
            ~Names() { if (list) JS_FreePropertyEnum(ctx,list,count); }
        } names{ctx};
        if (JS_GetOwnPropertyNames(ctx,&names.list,&names.count,object.value,JS_GPN_STRING_MASK) < 0 ||
            names.count > limit) return false;
        for (uint32_t i = 0; i < names.count; ++i) {
            if (stopped()) return false;
            const auto atom = names.list[i].atom;
            const Value key{ctx,JS_AtomToString(ctx,atom)}, item{ctx,JS_GetProperty(ctx,object.value,atom)};
            if (JS_IsException(key.value) || JS_IsException(item.value)) return false;
            std::string name;
            if (!string(key,name)) {
                if (JS_HasException(ctx)) return false;
                continue; // An oversized scope must not become an empty, base-relative scope.
            }
            if (!visit(name,item)) return false;
        }
        return !JS_HasException(ctx);
    }

    static bool string(const Value& item, std::string& out) {
        if (!JS_IsString(item.value)) return false;
        std::size_t length = 0;
        const auto release = [&](const char* text) { JS_FreeCString(item.ctx,text); };
        std::unique_ptr<const char,decltype(release)> text(JS_ToCStringLen(item.ctx,&length,item.value),release);
        if (!text || length > url_limit) return false;
        out.assign(text.get(),length);
        return true;
    }

    bool parse(JSContext* ctx, ImportMap& map, const std::string& text, std::wstring_view base) const {
        const Value root{ctx,JS_ParseJSON(ctx,text.c_str(),text.size(),"<importmap>")};
        if (!root.object() || stopped()) return false;
        const auto entries = [&](const Value& object, ImportMap::Entries& target) {
            return members(object,entry_limit,[&](const std::string& name, const Value& item) {
                if (name.empty() || name.find('\0') != name.npos) return true;
                auto key = url_like(name) ? absolute(base,name) : name;
                if (key.empty() || target.contains(key)) return true;
                std::string raw;
                auto address = string(item,raw) && url_like(raw) ? absolute(base,raw) : std::string{};
                if (key.ends_with('/') && !address.ends_with('/')) address.clear();
                map.bytes += key.size() + address.size();
                if (++map.entries > entry_limit || map.bytes > expanded_limit) return false;
                target.emplace(std::move(key),std::move(address));
                return true;
            });
        };
        const Value imports{ctx,JS_GetPropertyStr(ctx,root.value,"imports")};
        if (!JS_IsUndefined(imports.value) && !entries(imports,map.imports)) return false;
        const Value scopes{ctx,JS_GetPropertyStr(ctx,root.value,"scopes")};
        if (JS_IsUndefined(scopes.value)) return true;
        return members(scopes,scope_limit,[&](const std::string& name, const Value& object) {
            if (!object.object()) return false;
            const auto scope = absolute(base,name);
            if (scope.empty()) return true;
            auto [it,added] = map.scopes.try_emplace(scope);
            if (added) map.bytes += scope.size();
            return map.scopes.size() <= scope_limit && map.bytes <= expanded_limit && entries(object,it->second);
        });
    }
};

std::optional<std::string> match(const ImportMap::Entries& entries, std::string_view name) {
    if (const auto exact = entries.find(name); exact != entries.end()) return exact->second;
    if (name.find('/') == name.npos) return std::nullopt;
    for (const auto& [key,target] : entries) {
        if (!key.ends_with('/') || !name.starts_with(key)) continue;
        if (target.empty()) return std::string{};
        // resolve_link normalizes literal and encoded URL dot segments.
        auto result = absolute(wide(target),name.substr(key.size()));
        if (!result.starts_with(target)) result.clear();
        return result;
    }
    return std::nullopt;
}

ImportMapPtr parse_map(Parser& parser, const ImportMapPtr& previous, const std::string& text, std::wstring_view base) {
    if (parser.stopped() || text.empty() || base.empty() || base.size() > url_limit ||
        (previous && previous->count >= import_map_count) ||
        text.size() > import_map_bytes - (previous ? previous->input : 0)) return {};
    // Use an isolated JSON parser so page code and prototypes cannot take
    // part in reading an inserted map. Publish only fully validated maps.
    std::unique_ptr<JSRuntime,decltype(&JS_FreeRuntime)> rt(JS_NewRuntime(),JS_FreeRuntime);
    if (!rt) return {};
    JS_SetMemoryLimit(rt.get(),4 * 1024 * 1024);
    JS_SetMaxStackSize(rt.get(),512 * 1024);
    JS_SetInterruptHandler(rt.get(),Parser::interrupt,&parser);
    std::unique_ptr<JSContext,decltype(&JS_FreeContext)> ctx(JS_NewContextRaw(rt.get()),JS_FreeContext);
    if (!ctx || JS_AddIntrinsicBaseObjects(ctx.get()) < 0) return {};
    auto map = previous ? std::make_shared<ImportMap>(*previous) : std::make_shared<ImportMap>();
    if (!parser.parse(ctx.get(),*map,text,base) || parser.stopped()) return {};
    ++map->count;
    map->input += text.size();
    return map;
}
}

ImportMapPtr add_import_map(const ImportMapPtr& previous, const std::string& text, std::wstring_view base,
                            std::stop_token cancel) {
    Parser parser{cancel};
    return parse_map(parser,previous,text,base);
}

ImportMapPtr read_import_maps(const Document& document, std::wstring_view address, std::stop_token cancel) {
    if (document.import_maps.empty()) return {};
    Parser parser{cancel}; // One cooperative deadline for the entire document's maps.
    const auto base = resolve_link(address,wide(document.base));
    ImportMapPtr map;
    for (const auto& source : document.import_maps) {
        if (parser.stopped()) return {};
        const auto& text = document.dom_sources.at(source.source-1).owned;
        const auto from = source.after_base && !base.empty() && base.size() <= url_limit ? std::wstring_view(base) : address;
        if (auto next = parse_map(parser,map,text,from)) map = std::move(next);
    }
    return parser.stopped() ? ImportMapPtr{} : map;
}

std::string module_url(std::wstring_view origin, std::wstring_view base, std::string_view specifier,
                       const ImportMap* map, bool keep_fragment) {
    if (specifier.empty() || specifier.size() > url_limit || specifier.find('\0') != specifier.npos) return {};
    std::string url;
    if (url_like(specifier)) {
        url = absolute(base,specifier);
        if (url.empty()) return {};
        specifier = url;
    }
    if (map) {
        std::optional<std::string> mapped;
        if (!map->scopes.empty()) {
            const auto referrer = utf8(base);
            for (const auto& [scope,entries] : map->scopes) {
                if (referrer != scope && !(scope.ends_with('/') && referrer.starts_with(scope))) continue;
                mapped = match(entries,specifier);
                if (mapped) break;
            }
        }
        if (!mapped) mapped = match(map->imports,specifier);
        if (mapped) url = std::move(*mapped);
    }
    if (!keep_fragment) if (const auto hash = url.find('#'); hash != url.npos) url.resize(hash);
    const auto target = web_address(wide(url));
    const auto page = web_address(origin);
    if (url.empty() || !target || !page || (page->secure && !target->secure)) return {};
    return url;
}
}
