#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace litehtml {
class element;
class css_selector;
class css_token;

// Element queries have a caller-supplied :scope, independent of the document root.
std::vector<std::shared_ptr<css_selector>> parse_dom_selector_list(const std::vector<css_token>& tokens);

// The host resolves links and fragments against its navigation state. No
// browsing history is exposed to the stylesheet or stored with the elements.
struct location_state {
    std::weak_ptr<element> fragment_target;
    bool watches_control_values = false;
    virtual bool is_local_link(const char* href) const = 0;
};

bool parse_language_ranges(const std::vector<css_token>& tokens, std::string& ranges);
bool matches_language(std::string_view language, std::string_view ranges);
bool matches_language(const element& node, std::string_view ranges);
enum class TextDirection { neutral, ltr, rtl };
TextDirection first_strong(const std::string& text);
bool right_to_left(const element& node);
bool matches_location(const element& node, std::string_view name);
} // namespace litehtml
