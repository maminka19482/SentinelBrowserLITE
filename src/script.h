#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sbl {
struct ScriptViewport {
    int width = 640, height = 480, dpi = 96;
    bool operator==(const ScriptViewport&) const = default;
};
struct ScriptFetch {
    unsigned id;
    std::string url;
    bool head_only;
    std::wstring document_url;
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
struct ScriptUpdate {
    std::string html, title, popup;
    bool prevented = false, close = false, interrupted = false, controls_changed = false;
    int next_ms = -1;
    std::vector<ScriptFetch> fetches;
    std::vector<ScriptNavigation> navigations;
};
class Script {
public:
    Script();
    ~Script();
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;
    // Nodes are JSON arrays [id, parentId, lowerCaseTag, {attributes}, text].
    // Text nodes have tag #text. IDs start at 1; parent 0 means document.
    ScriptUpdate start(const std::string& url, const std::string& title, const std::string& nodes_json,
                       const std::vector<std::string>& scripts, ScriptViewport viewport = {},
                       const std::vector<std::pair<unsigned, std::string>>& edits = {}, ScriptHistory history = {});
    ScriptUpdate location(const std::string& url, ScriptHistory history, bool traversal);
    ScriptUpdate resize(ScriptViewport viewport);
    ScriptUpdate event(unsigned node, const std::string& kind, const std::string& value = {}, unsigned submitter = 0);
    ScriptUpdate tick();
    ScriptUpdate response(unsigned id, int status, const std::string& body);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
