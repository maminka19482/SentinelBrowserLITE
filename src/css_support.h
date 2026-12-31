#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sbl {
bool supports_property(const std::string& name, const std::string* value);
bool supports_condition(const std::string& text);
std::optional<std::uint32_t> parse_css_color(const std::string& text);
std::optional<double> css_easing(const std::string& text, double progress);
std::vector<std::string> css_motion_values(const std::string& name, const std::string& value);
std::vector<std::string> css_selector_fields(const std::string& context, const std::string& text);
struct StyleRule {
    std::string kind, prelude, body;
};
// Read-only inspection of a document sheet has a separate bound from individual CSS queries.
inline constexpr std::size_t inspected_sheet_limit = 64u * 1024;
enum class RuleContext { sheet, nested, page, keyframes, features };
std::vector<StyleRule> style_rules(const std::string& text, bool top_level, RuleContext context = RuleContext::sheet);
bool supports_descriptor(const std::string& kind, const std::string& name, const std::string& value);
bool complete_css_query(const std::string& text);
std::vector<std::string> css_font_values(const std::string& kind, const std::string& text);
}
