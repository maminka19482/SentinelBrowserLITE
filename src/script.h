#pragma once
#include "http.h"
#include "import_map.h"
#include "module.h"
#include "site_data.h"
#include <array>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sbl {
class Reader;
struct Document;
inline constexpr std::size_t module_limit = 1024 * 1024;
std::optional<ModuleImports> module_imports(const std::string& code, std::wstring_view origin,
                                           std::wstring_view base, std::stop_token cancel = {},
                                           const ImportMap* map = nullptr);
struct ModuleSource {
    std::string name, code, base{};
    bool failed = false;
    ModuleType type = ModuleType::JavaScript;
    bool include_credentials = false;
    const std::string& url() const { return base.empty() ? name : base; }
};
// Two siblings share a resource slot. The host starts the second only after
// the first has completed, even when that download failed.
struct ModuleRequest {
    ModuleKey target, next;
    // Dynamically inserted inline modules only need a worker scan. Use a
    // distinct name in the module map even if two have identical source.
    unsigned inline_id = 0;
    std::string code{};
    bool include_credentials = false;
};
inline std::string inserted_module_name(unsigned id) { return "<inline-inserted-" + std::to_string(id) + ">"; }
struct ScriptRequest {
    unsigned id;
    std::string url;
};
struct ScriptViewport {
    int width = 640, height = 480, dpi = 96;
    int screen_x = 0, screen_y = 0, outer_width = 0, outer_height = 0;
    int screen_width = 0, screen_height = 0, available_width = 0, available_height = 0, color_depth = 0;
    bool operator==(const ScriptViewport&) const = default;
};
struct ScriptFetch {
    unsigned id;
    std::string url;
    bool head_only;
    std::wstring document_url;
    std::stop_token cancel{};
    FetchOptions options{};
};
struct ScriptHistory {
    unsigned past = 0, future = 0;
    std::string_view state;
};
struct ScriptNavigation {
    enum Mode { Assign, Replace, Reload, PushState, ReplaceState } mode;
    std::wstring url;
    std::string state;
};
struct ScriptForm {
    std::wstring url;
    std::optional<std::string> post;
    bool blank;
};
struct ScriptUpdate {
    enum class Stop { None, Time, Startup, Document, Snapshot, Input, Runtime };
    std::string html, title, popup;
    // Offsets of verbatim inline styles in html, indexed by DOM source.
    std::vector<std::size_t> source_offsets;
    bool prevented = false, close = false, interrupted = false, controls_changed = false;
    Stop stop = Stop::None;
    bool scrolled = false, repaint = false;
    // An absent rectangle on a repaint means the whole viewport changed.
    std::optional<std::array<long, 4>> damage;
    int next_ms = -1;
    std::vector<ScriptFetch> fetches;
    std::vector<ScriptRequest> scripts;
    std::vector<ModuleRequest> modules;
    ImportMapPtr import_map; // Newly registered before the first module request.
    std::vector<ScriptNavigation> navigations;
    std::optional<ScriptForm> form;
};
class Script {
public:
    enum class Scheduling { Batch, Interactive };
    struct HeapSample {
        std::size_t allocated, objects, properties, strings, bytecode;
    };
    Script();
    // The optional page view and shared resource budget must outlive the context.
    Script(std::shared_ptr<SiteData> data, StorageSession session, Reader* view = nullptr,
           std::size_t* resource_slots = nullptr, Scheduling scheduling = Scheduling::Batch);
    ~Script();
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;
    // Rows are [id, parentId, tag, {attributes}, text, optional metadata].
    // A numeric attributes field reuses a preceding HTML element's dictionary.
    // A null script body marks a parser element that has not started.
    // Metadata holds the root doctype, or 1 for SVG and 2 for MathML.
    // Leaves are #text or #comment. IDs start at 1, parent 0 is document.
    // Numeric leaves reference document->dom_sources (one-based). When
    // supplied, the document must outlive this context, like the page view.
    ScriptUpdate start(const std::string& url, const std::string& title, std::string nodes_json,
                       std::vector<std::string> scripts, ScriptViewport viewport = {},
                       const std::vector<std::pair<unsigned, std::string>>& edits = {}, ScriptHistory history = {},
                       std::vector<ModuleSource> modules = {}, std::vector<std::string> entries = {},
                       bool already_rendered = false, const Document* document = nullptr,
                       std::vector<std::string> script_urls = {}, ImportMapPtr import_map = {});
    // While a script or callback is suspended, only tick() may reenter the runtime.
    bool starting() const;
    // A point-in-time diagnostic. Never inspect a suspended QuickJS stack.
    std::optional<HeapSample> heap_sample() const;
    ScriptUpdate location(const std::string& url, ScriptHistory history, bool traversal);
    ScriptUpdate resize(ScriptViewport viewport);
    // Queue one observation pass after layout, only when a target is being watched.
    bool layout_changed();
    void viewport_scrolled();
    ScriptUpdate event(unsigned node, const std::string& kind, const std::string& value = {}, unsigned submitter = 0);
    ScriptUpdate tick();
    // The loader validates MIME and CORS and discovers dependencies before
    // delivery. A missing dependency list represents a failed download or scan.
    ScriptUpdate module_response(ModuleSource source, std::optional<ModuleImports> imports);
    // A valid empty script still fires load. The loader checks every hop
    // and the final MIME type before passing a successful response here.
    ScriptUpdate script_response(unsigned id, std::string url, std::string code, bool accepted);
    ScriptUpdate response(unsigned id, int status, const std::string& body,
                          std::string_view type = {}, std::string_view url = {}, bool head = false, bool redirected = false,
                          const FetchMetadata& metadata = {});
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
