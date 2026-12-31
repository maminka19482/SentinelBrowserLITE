#include "page_names.h"
#include "css_motion.h"
#include "css_interaction.h"
#include "css_fonts.h"
#include "css_text.h"
#include "css_transform.h"
#include "css_borders.h"
#include <litehtml/stylesheet.h>

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace {
using litehtml::string_id;
constexpr int builtins = litehtml::_text_shadow_ + 1;
constexpr const char* extra_properties[] = {
    "all",
    "background-position-inline", "background-position-block",
    "counter-set",
    "math-depth", "math-style", "math-shift",
    "clip-path", "shape-outside", "shape-margin", "shape-image-threshold",
    "max-lines", "block-ellipsis", "continue", "line-clamp",
    "block-step", "block-step-size", "block-step-insert", "block-step-round", "block-step-align", "margin-trim",
    "row-rule", "row-rule-width", "row-rule-color", "row-rule-style", "rule", "rule-width", "rule-style", "rule-color",
    "rule-paint-order", "rule-break", "row-rule-break", "column-rule-break",
    "rule-outset", "row-rule-outset", "column-rule-outset", "rule-inset", "row-rule-inset", "column-rule-inset",
    "anchor-name", "anchor-scope", "position-anchor", "position-area", "position-try",
    "position-try-fallbacks", "position-try-order", "position-visibility",
    "object-fit", "object-position", "object-view-box", "image-orientation", "image-resolution", "image-rendering",
    "break-before", "break-after", "break-inside", "page",
    "page-break-before", "page-break-after", "page-break-inside", "orphans", "widows",
    "place-items", "place-self", "place-content",
    "border-top-radius", "border-right-radius", "border-bottom-radius", "border-left-radius",
    "overflow-inline", "overflow-block", "size", "min-size", "max-size",
    "contain", "content-visibility", "min-intrinsic-sizing", "contain-intrinsic-size",
    "contain-intrinsic-width", "contain-intrinsic-height", "contain-intrinsic-inline-size", "contain-intrinsic-block-size",
    "container-name", "container"
};
constexpr int first_property = builtins + 2; // The empty and universal selectors are also shared.
constexpr int first_border = first_property + static_cast<int>(std::size(extra_properties));
constexpr int first_motion = first_border + static_cast<int>(std::size(litehtml::border_properties));
constexpr int first_interaction = first_motion + static_cast<int>(std::size(litehtml::motion_properties));
constexpr int first_font = first_interaction + static_cast<int>(std::size(litehtml::interaction_properties));
constexpr int first_text = first_font + static_cast<int>(std::size(litehtml::font_properties));
constexpr int first_transform = first_text + static_cast<int>(std::size(litehtml::text_properties));
constexpr int first_local = first_transform + static_cast<int>(std::size(litehtml::transform_properties));

struct BuiltinNames {
    std::vector<std::string> names;
    std::unordered_map<std::string_view, string_id> ids;

    BuiltinNames() {
        names.reserve(first_local);
        std::string_view list(litehtml::initial_string_ids);
        while (!list.empty()) {
            const auto comma = list.find(',');
            auto token = list.substr(0, comma);
            const auto begin = token.find('_'), end = token.rfind('_');
            if (begin != token.npos && begin < end) {
                auto& name = names.emplace_back(token.substr(begin + 1, end - begin - 1));
                std::replace(name.begin(), name.end(), '_', '-');
            }
            if (comma == list.npos) break;
            list.remove_prefix(comma + 1);
        }
        if (names.size() != builtins) throw std::logic_error("litehtml string_id table changed");
        names.emplace_back("");
        names.emplace_back("*");
        for (const auto* name : extra_properties) names.emplace_back(name);
        for (const auto* name : litehtml::border_properties) names.emplace_back(name);
        for (const auto* name : litehtml::motion_properties) names.emplace_back(name);
        for (const auto* name : litehtml::interaction_properties) names.emplace_back(name);
        for (const auto* name : litehtml::font_properties) names.emplace_back(name);
        for (const auto* name : litehtml::text_properties) names.emplace_back(name);
        for (const auto* name : litehtml::transform_properties) names.emplace_back(name);
        ids.reserve(names.size());
        for (int i = 0; i < first_local; ++i) ids.emplace(names[i], static_cast<string_id>(i));
        ids.emplace("-webkit-background-clip", litehtml::_background_clip_);
    }
};

const BuiltinNames& shared() {
    static const BuiltinNames table;
    return table;
}
}

namespace sbl {
thread_local PageNames* PageNames::current = nullptr;

void PageNames::reset() {
    decltype(names){}.swap(names);
    decltype(ids){}.swap(ids);
}

std::optional<string_id> PageNames::builtin(std::string_view name) {
    const auto& fixed = shared().ids;
    const auto found = fixed.find(name);
    if (found != fixed.end()) return found->second;
    return std::nullopt;
}

string_id PageNames::intern(const std::string& name) {
    if (auto fixed = builtin(name)) return *fixed;
    if (!current) throw std::logic_error("litehtml name outside a document");
    auto& table = *current;
    const auto id = static_cast<string_id>(first_local + table.names.size());
    const auto [it, inserted] = table.ids.try_emplace(name, id);
    // Rehashing preserves references to the keys, including short strings.
    if (inserted) {
        try { table.names.push_back(&it->first); }
        catch (...) {
            table.ids.erase(it);
            throw;
        }
    }
    return it->second;
}

const std::string& PageNames::lookup(string_id id) {
    if (id < first_local) return shared().names.at(id);
    if (!current) throw std::logic_error("litehtml lookup outside a document");
    return *current->names.at(id - first_local);
}
}

namespace litehtml {
int border_property_index(string_id id) {
    return id >= first_border && id < first_motion ? static_cast<int>(id) - first_border : -1;
}
string_id border_id(int index) { return static_cast<string_id>(first_border + index); }
int motion_property_index(string_id id) {
    return id >= first_motion && id < first_interaction ? static_cast<int>(id) - first_motion : -1;
}
int interaction_property_index(string_id id) {
    return id >= first_interaction && id < first_font ? static_cast<int>(id) - first_interaction : -1;
}
int font_property_index(string_id id) {
    return id >= first_font && id < first_text ? static_cast<int>(id) - first_font : -1;
}
int text_property_index(string_id id) {
    return id >= first_text && id < first_transform ? static_cast<int>(id) - first_text : -1;
}
int transform_property_index(string_id id) {
    if (id == _transform_) return static_cast<int>(TransformOption::list);
    return id >= first_transform && id < first_local ? static_cast<int>(id) - first_transform : -1;
}
string_id transform_id(TransformOption property) {
    return property == TransformOption::list ? _transform_ : static_cast<string_id>(first_transform + static_cast<int>(property));
}
string_id text_id(TextOption property) {
    return static_cast<string_id>(first_text + static_cast<int>(property));
}
string_id font_id(FontOption property) {
    return static_cast<string_id>(first_font + static_cast<int>(property));
}
string_id interaction_id(Interaction property) {
    return static_cast<string_id>(first_interaction + static_cast<int>(property));
}
bool is_css_property(string_id id) {
    if (id == _background_image_baseurl_ || id == _background_gradient_ ||
        id == __litehtml_border_spacing_x_ || id == __litehtml_border_spacing_y_ ||
        id == _border_radius_x_ || id == _border_radius_y_ ||
        (id >= _border_top_left_radius_x_ && id <= _border_bottom_left_radius_y_) ||
        (id >= first_border && id < first_border + logical_radius) ||
        id == _list_style_image_baseurl_ || id == _mask_image_baseurl_) return false;
    return id == _aspect_ratio_ || (id >= _background_ && id <= _counter_increment_) ||
           (id >= _grid_ && id <= _border_block_end_color_) ||
           (id >= _column_count_ && id <= _text_shadow_) ||
           (id >= first_property && id < first_local);
}

const string_id empty_id = static_cast<string_id>(builtins);
const string_id star_id = static_cast<string_id>(builtins + 1);
string_id _id(const std::string& name) { return sbl::PageNames::intern(name); }
const std::string& _s(string_id id) { return sbl::PageNames::lookup(id); }
}
