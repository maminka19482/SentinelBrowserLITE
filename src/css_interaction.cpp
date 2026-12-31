#include "css_interaction.h"
#include "svg_style.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>

#include <array>

namespace litehtml {
namespace {
using Key = Interaction;
constexpr Key next(Key p, int n) { return static_cast<Key>(static_cast<int>(p) + n); }

bool inherits(Key p) {
    return p == Key::pointer_events || p == Key::accent_color || p == Key::caret_color || p == Key::caret_shape ||
           (p >= Key::fill_rule && p <= Key::dashoffset) || (p >= Key::fill_image && p <= Key::stroke_align);
}

int sides(Key p) {
    switch(p) {
    case Key::margin: case Key::padding: case Key::clip: return 4;
    case Key::margin_inline: case Key::margin_block: case Key::padding_inline: case Key::padding_block:
    case Key::overscroll: case Key::caret: case Key::clip_inline: case Key::clip_block: return 2;
    default: return 0;
    }
}
}

string_id logical_interaction(string_id id, bool rtl) {
    switch(static_cast<Key>(interaction_property_index(id))) {
    case Key::margin_top: return interaction_id(Key::margin_block_start);
    case Key::margin_bottom: return interaction_id(Key::margin_block_end);
    case Key::margin_left: return interaction_id(rtl ? Key::margin_inline_end : Key::margin_inline_start);
    case Key::margin_right: return interaction_id(rtl ? Key::margin_inline_start : Key::margin_inline_end);
    case Key::padding_top: return interaction_id(Key::padding_block_start);
    case Key::padding_bottom: return interaction_id(Key::padding_block_end);
    case Key::padding_left: return interaction_id(rtl ? Key::padding_inline_end : Key::padding_inline_start);
    case Key::padding_right: return interaction_id(rtl ? Key::padding_inline_start : Key::padding_inline_end);
    case Key::overscroll_x: return interaction_id(Key::overscroll_inline);
    case Key::overscroll_y: return interaction_id(Key::overscroll_block);
    case Key::clip_top: return interaction_id(Key::clip_block_start);
    case Key::clip_bottom: return interaction_id(Key::clip_block_end);
    case Key::clip_left: return interaction_id(rtl ? Key::clip_inline_end : Key::clip_inline_start);
    case Key::clip_right: return interaction_id(rtl ? Key::clip_inline_start : Key::clip_inline_end);
    default: return id;
    }
}

void style::parse_interaction(string_id name, const css_token_vector& v, bool important, bool vars,
                              document_container* container) {
    if(v.empty()) return;
    const auto key = static_cast<Key>(interaction_property_index(name));
    if(key == Key::snap_type || key == Key::initial_target || key == Key::start_target) {
        if(auto* state = dynamic_cast<scroll_style_state*>(container)) {
            if(key == Key::snap_type) state->snap_ports = true;
            else state->initial_targets = true;
        }
    }
    const int count = sides(key);
    const auto id = v.front().ident();
    const auto emit = [&](Key k, const auto& value) { add_parsed_property(interaction_id(k), property_value(value, important)); };
    if(vars || (v.size() == 1 && is_one_of(id, "initial", "inherit", "unset", "revert", "revert-layer"))) {
        for(int i = count ? 1 : 0; i <= count; ++i) {
            const auto k = next(key, i);
            if(vars) {
                property_value pending(v, important, true);
                if(count) pending.m_var_shorthand = name;
                add_parsed_property(interaction_id(k), pending);
            } else if(id == "inherit" || (id != "initial" && inherits(k))) emit(k, inherit{});
            else emit(k, invalid{});
        }
        return;
    }
    if(key >= Key::view_name && key <= Key::view_group) {
        if(v.size() != 1 && key != Key::view_class) return;
        if(v.size() == 1 && key != Key::view_group && id == "none") emit(key, id);
        else {
            for(const auto& t : v) {
                if(t.type != IDENT || is_one_of(t.ident(), "none", "default", "initial", "inherit", "unset",
                                                "revert", "revert-layer")) return;
            }
            emit(key, get_repr(v, 0, -1, true));
        }
        return;
    }
    if(key >= Key::clip && key <= Key::clip_inline_end) {
        if(v.size() > 2) return;
        int box = -1;
        bool length = false;
        css_length distance(0);
        for(const auto& token : v) {
            if(token.type == IDENT && box < 0) {
                if(!parse_keyword(token, box, background_box_strings)) return;
            } else if(!length && distance.from_token(token, f_length | f_positive)) length = true;
            else return;
        }
        const length_vector pair{distance, css_length::predef_value(box < 0 ? background_box_padding : box)};
        for(int i = count ? 1 : 0; i <= count; ++i) emit(next(key, i), pair);
        return;
    }
    if(key <= Key::padding_inline_end || (key >= Key::overscroll && key <= Key::overscroll_block)) {
        if(v.size() > static_cast<size_t>(count ? count : 1)) return;
        std::array<css_length, 4> lengths{};
        const bool overscroll = key >= Key::overscroll, padding = key >= Key::padding;
        for(size_t i = 0; i < v.size(); ++i) {
            if(overscroll) {
                if(!is_one_of(v[i].ident(), "auto", "contain", "none")) return;
            } else if(padding && v[i].ident() == "auto") lengths[i].predef(0);
            else if(!lengths[i].from_token(v[i], padding ? f_length_percentage | f_positive : f_length)) return;
        }
        constexpr unsigned expansion[][4] = {{0,0,0,0}, {0,1,0,1}, {0,1,2,1}, {0,1,2,3}};
        for(int i = 0; i < (count ? count : 1); ++i) {
            const auto index = expansion[v.size()-1][i];
            const auto k = count ? next(key, i+1) : key;
            if(overscroll) emit(k, v[index].ident());
            else emit(k, lengths[index]);
        }
        return;
    }
    if(key >= Key::accent_color && key <= Key::caret_shape) {
        if(v.size() > (key == Key::caret ? 2u : 1u)) return;
        web_color color;
        bool has_color = false;
        std::string shape;
        for(const auto& t : v) {
            const auto s = t.ident();
            if(s == "auto") continue;
            if((key == Key::caret || key == Key::caret_shape) && shape.empty() && is_one_of(s, "bar", "block", "underscore"))
                shape = s;
            else if(key != Key::caret_shape && !has_color && parse_color(t, color, container)) has_color = true;
            else return;
        }
        if(key != Key::caret_shape) {
            const auto k = key == Key::accent_color ? key : Key::caret_color;
            if(has_color) emit(k, color);
            else emit(k, invalid{});
        }
        if(key == Key::caret || key == Key::caret_shape) emit(Key::caret_shape, shape);
        return;
    }
    if(key >= Key::nav_up && key <= Key::nav_left) {
        if(v.size() == 1 && id == "auto") emit(key, id);
        else if(v.front().type == HASH && v.front().hash_type == css_hash_id &&
                (v.size() == 1 || (v.size() == 2 && (v[1].type == STRING || is_one_of(v[1].ident(), "root", "current")))))
            emit(key, get_repr(v, 0, -1, true));
        return;
    }
    if(key == Key::snap_type) {
        if(v.size() == 1 && id == "none") emit(key, id);
        else if(is_one_of(id, "x", "y", "block", "inline", "both") &&
                (v.size() == 1 || (v.size() == 2 && is_one_of(v[1].ident(), "mandatory", "proximity"))))
            emit(key, id + (v.size() == 2 ? " " + v[1].ident() : ""));
        return;
    }
    if(key == Key::snap_align) {
        if(v.size() > 2) return;
        for(const auto& t : v) if(!is_one_of(t.ident(), "none", "start", "center", "end")) return;
        emit(key, id + (v.size() == 2 ? " " + v[1].ident() : ""));
        return;
    }
    if(key >= Key::fill_rule && key <= Key::d) {
        if(v.size() != 1 && key != Key::dasharray) return;
        const auto& t = v.front();
        if(key == Key::stop_color || key == Key::flood_color || key == Key::lighting_color) {
            web_color color;
            if(parse_color(t, color, container)) emit(key, color);
        } else if(key == Key::d) {
            const auto* token = &t;
            if(t.type == CV_FUNCTION && equal_i(t.name(), "path") && t.value.size() == 1) token = &t.value.front();
            if(id == "none" || (token->type == STRING && sbl::svg_style::path(token->str()))) emit(key, t.get_repr());
        } else if((key == Key::fill_rule && is_one_of(id, "nonzero", "evenodd")) ||
                  (key == Key::linecap && is_one_of(id, "butt", "round", "square")) ||
                  (key == Key::linejoin && is_one_of(id, "miter", "bevel", "round"))) emit(key, id);
        else {
            const auto text = get_repr(v, 0, -1, true);
            std::string normalized;
            if(sbl::svg_style::numeric(_s(name), lowcase(text), normalized)) emit(key, text);
        }
        return;
    }
    if(v.size() != 1) return;
    if((key == Key::overflow_anchor && is_one_of(id, "auto", "none")) ||
       (key == Key::initial_target && is_one_of(id, "nearest", "none")) ||
       (key == Key::start_target && is_one_of(id, "auto", "none")) ||
       (key == Key::field_sizing && is_one_of(id, "fixed", "content")) ||
       (key == Key::snap_stop && is_one_of(id, "normal", "always")) ||
       (key == Key::pointer_events && is_one_of(id, "auto", "none")) ||
       (key == Key::user_select && is_one_of(id, "auto", "none", "text", "contain", "all")) ||
       (key == Key::spatial_action && is_one_of(id, "auto", "focus", "scroll")) ||
       (key == Key::spatial_contain && is_one_of(id, "auto", "contain")) ||
       (key == Key::spatial_function && is_one_of(id, "normal", "grid"))) emit(key, id);
}

// Read infrequently used interaction styles on demand. No fields are added to
// the computed style of ordinary text runs or elements.
const property_value* interaction_value(const element* el, Interaction key) {
    const auto id = interaction_id(key);
    for(; el; el = el->parent().get()) {
        const auto* tag = dynamic_cast<const html_tag*>(el);
        if(!tag) continue;
        if(const auto* value = tag->specified_property(id)) {
            if(value->is<inherit>() || (inherits(key) && value->is<css_wide>() && value->get<css_wide>() == css_wide::unset)) continue;
            if(!value->is<invalid>() && !value->m_has_var) return value;
        } else if(inherits(key)) continue;
        break;
    }
    return nullptr;
}

std::string_view interaction_keyword(const element* el, Interaction key) {
    const auto* value = interaction_value(el, key);
    if(value && value->is<std::string>()) return value->get<std::string>();
    return {};
}

web_color interaction_color(const element* el, Interaction key, web_color fallback) {
    const auto* value = interaction_value(el, key);
    if(!value || !value->is<web_color>()) return fallback;
    const auto& c = value->get<web_color>();
    return c.is_current_color ? el->css().get_color() : c;
}

web_color shape_caret(const element* el, position& rect, web_color fallback) {
    const auto shape = interaction_keyword(el, Key::caret_shape);
    if(shape == "block" || shape == "underscore") rect.width = std::max(1_px, rect.height / 2_px);
    if(shape == "underscore") {
        rect.y = rect.bottom() - 1_px;
        rect.height = 1_px;
    }
    auto color = interaction_color(el, Key::caret_color, fallback);
    if(shape == "block") color.alpha = static_cast<byte>(color.alpha * 2 / 3);
    return color;
}

bool accepts_pointer(const element* el) {
    return el && el->css().get_visibility() == visibility_visible && interaction_keyword(el, Key::pointer_events) != "none";
}

void expand_overflow_clip(const element* el, position& box, const margins& padding, const margins& borders) {
    const auto side = [&](Key key, pixel_t pad, pixel_t border) {
        const auto* value = interaction_value(el, key);
        if(!value || !value->is<length_vector>()) return 0_px;
        const auto& pair = value->get<length_vector>();
        auto edge = el->get_document()->to_pixels(pair.front(), el->css().get_font_metrics(), 0_px);
        if(pair.back().predef() == background_box_border) edge += border;
        if(pair.back().predef() == background_box_content) edge -= pad;
        return edge;
    };
    margins margin{};
    if(el->css().get_overflow_x() == overflow_clip) {
        margin.left = side(Key::clip_left, padding.left, borders.left);
        margin.right = side(Key::clip_right, padding.right, borders.right);
    }
    if(el->css().get_overflow_y() == overflow_clip) {
        margin.top = side(Key::clip_top, padding.top, borders.top);
        margin.bottom = side(Key::clip_bottom, padding.bottom, borders.bottom);
    }
    box += margin;
}

const element* selection_boundary(const element* el, std::string_view boundary) {
    for(; el; el = el->parent().get()) {
        const auto keyword = interaction_keyword(el, Key::user_select);
        if(keyword == boundary) return el;
        if(boundary == "none" && !keyword.empty() && keyword != "auto") break;
    }
    return nullptr;
}
}
