#include "css_color_scheme.h"
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <algorithm>
#include <string_view>

namespace litehtml {
namespace {
struct system_entry {
    const char* name;
    web_color light, dark;
};

const system_entry palette[] = {
    {"Canvas",          {255,255,255}, dark_canvas},
    {"CanvasText",      {0,0,0},       dark_canvas_text},
    {"LinkText",        {0,0,238},     {158,193,255}},
    {"VisitedText",     {85,26,139},   {207,158,255}},
    {"ActiveText",      {255,0,0},     {255,128,128}},
    {"ButtonFace",      {239,239,239}, {59,59,59}},
    {"ButtonText",      {0,0,0},       {255,255,255}},
    {"ButtonBorder",    {118,118,118}, {143,143,143}},
    {"Field",           {255,255,255}, {43,43,43}},
    {"FieldText",       {0,0,0},       {255,255,255}},
    {"Highlight",       {178,215,255}, {37,82,137}},
    {"HighlightText",   {0,0,0},       {255,255,255}},
    {"GrayText",        {119,119,119}, {170,170,170}},
    {"Mark",            {255,255,0},   {255,255,0}},
    {"MarkText",        {0,0,0},       {0,0,0}},
    {"SelectedItem",    {178,215,255}, {37,82,137}},
    {"SelectedItemText",{0,0,0},       {255,255,255}},
    {"AccentColor",     {0,120,215},   {125,179,255}},
    {"AccentColorText", {255,255,255}, {0,0,0}},
};

// Never reinterpret an identifier used as a family name, counter, custom
// property, etc. A variable is resolved by the destination property's parser.
bool accepts_color(string_id name) {
    if (is_one_of(name, _background_, _background_color_, _background_image_, _color_, _box_shadow_,
            _box_shadow_color_, _text_shadow_, _text_decoration_, _text_decoration_color_, _text_emphasis_,
            _text_emphasis_color_, _outline_, _outline_color_, _column_rule_, _column_rule_color_, _fill_,
            _list_style_, _list_style_image_, _mask_, _mask_image_, _border_, _border_color_) ||
        (name >= _border_top_ && name <= _border_left_) ||
        (name >= _border_top_color_ && name <= _border_left_color_)) return true;
    if (name <= _text_shadow_ || !is_css_property(name)) return false;
    const std::string_view key = _s(name);
    return (key.size() >= 6 && key.substr(key.size() - 6) == "-color") ||
           key.substr(0, 7) == "border-" || key.substr(0, 5) == "mask-" ||
           key == "row-rule" || key == "rule" || key == "caret" || key == "stroke" ||
           key == "fill-image" || key == "stroke-image";
}

bool conditional(const css_token& token) {
    if (token.type == IDENT) return system_color(token.name(), false) != nullptr;
    return token.type == CV_FUNCTION && (equal_i(token.name(), "light-dark") ||
           std::any_of(token.value.begin(), token.value.end(), conditional));
}

bool select_colors(css_token& token, bool dark, document_container* container) {
    if (token.type == CV_FUNCTION && equal_i(token.name(), "light-dark")) {
        // Validate both branches before either can become a declaration.
        web_color unused;
        if (!parse_color(token, unused, container)) return false;
        auto selected = std::move(token.value[dark ? 2 : 0]);
        token = std::move(selected);
        return select_colors(token, dark, container);
    }
    if (token.type == IDENT) {
        if (const auto* color = system_color(token.name(), dark))
            token = css_token(HASH, color->to_string());
    } else if (token.type == CV_FUNCTION) {
        for (auto& child : token.value) if (!select_colors(child, dark, container)) return false;
    }
    return true;
}
} // namespace

const web_color* system_color(const std::string& name, bool dark) {
    if (name.size() < 4 || name.size() > 16) return nullptr;
    for (const auto& entry : palette)
        if (equal_i(name, entry.name)) return dark ? &entry.dark : &entry.light;
    return nullptr;
}

void style::parse_color_scheme(const css_token_vector& values, bool important) {
    bool light = false, dark = false, only = false;
    for (const auto& token : values) {
        if (token.type != IDENT) return;
        const auto key = token.ident();
        if (key == "normal") {
            if (values.size() != 1) return;
        } else if (key == "only") {
            if (only || values.size() == 1 || (&token != &values.front() && &token != &values.back())) return;
            only = true;
        } else if (key == "light") light = true;
        else if (key == "dark") dark = true;
        else if (is_one_of(key, "initial", "inherit", "unset", "revert", "revert-layer", "default")) return;
        // Other custom identifiers represent schemes this reader doesn't know.
    }
    if (!values.empty()) add_parsed_property(_color_scheme_, property_value(dark && !light, important));
}

bool style::parse_scheme_colors(string_id name, const css_token_vector& value, const std::string& baseurl,
                                bool important, document_container* container) {
    if (!accepts_color(name) || !std::any_of(value.begin(), value.end(), conditional)) return false;
    // Parse each scheme with the normal grammar. This also handles shorthand
    // expansion, gradients, nested mixes and relative colors. Only declarations
    // with scheme-dependent colors need extra storage, shared across elements.
    style alternatives[2];
    for (int dark = 0; dark < 2; ++dark) {
        auto tokens = value;
        for (auto& token : tokens) if (!select_colors(token, dark != 0, container)) return true;
        alternatives[dark].add_property(name, tokens, baseurl, important, container);
        if (alternatives[dark].empty()) return true;
    }
    auto& light = alternatives[0];
    auto& dark = alternatives[1];
    const auto names = light.ordered_property_names();
    if (names.size() != dark.m_properties.size()) return true;
    for (auto id : names) if (!dark.m_properties.count(id)) return true;
    for (auto id : names) {
        auto& a = light.m_properties.at(id);
        auto& b = dark.m_properties.at(id);
        if (a.is<int>() || a.is<float>() || a.is<css_length>() || a.is<length_vector>() ||
            a.is<int_vector>() || a.is<size_vector>() || a.is<std::string>()) {
            add_parsed_property(id, a);
        } else {
            scheme_pair_ptr pair = std::make_shared<scheme_pair>(scheme_pair{std::move(a), std::move(b)});
            add_parsed_property(id, property_value(pair, important));
        }
    }
    return true;
}
} // namespace litehtml
