#include "css_text.h"
#include "css_mathml.h"
#include "css_fonts.h"
#include <litehtml/html.h>
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include <litehtml/document_container.h>
#include <litehtml/el_text.h>
#include <litehtml/render_inline_context.h>
#include <litehtml/render_text.h>
#include <litehtml/utf8_strings.h>
#include <algorithm>
#include <cmath>
#include <string_view>

namespace litehtml {
namespace {
using Key = TextOption;
using Decoration = DecorationOptions;
bool resets_text(const property_value* prop) {
    return prop && prop->is<css_wide>() && prop->get<css_wide>() == css_wide::initial;
}

struct OverflowEdge {
    enum Kind { clip, marker, fade } kind = clip;
    std::string text;
    css_length distance;
    bool parse(const css_token& token) {
        const auto id = token.ident();
        if(id == "clip") return true;
        if(id == "ellipsis" || token.type == STRING) {
            kind = marker;
            if(id == "ellipsis") text = "\u2026";
            else {
                if(token.str().size() > 4096) return false;
                for(const auto ch : token.str()) {
                    if(ch == '\n' || ch == '\r' || ch == '\f') {
                        if(text.empty() || text.back() != ' ') text += ' ';
                    } else text += ch;
                }
            }
            return true;
        }
        kind = fade;
        if(id == "fade") { distance = css_length(1, css_units_em); return true; }
        return token.type == CV_FUNCTION && lowcase(token.name()) == "fade" && token.value.size() == 1 &&
               distance.from_token(token.value.front(), f_length_percentage) && std::isfinite(distance.val());
    }
};
using Layout = text_layout;
constexpr int match_parent = 6;
constexpr int automatic = -1;
constexpr std::string_view collapse_modes[] = {"collapse", "discard", "preserve", "preserve-breaks", "preserve-spaces", "break-spaces"};
constexpr std::string_view trim_edges[] = {"discard-before", "discard-after", "discard-inner"};
constexpr std::string_view wrap_modes[] = {"wrap", "nowrap"};
constexpr std::string_view wrap_styles[] = {"auto", "balance", "stable", "pretty"};
constexpr std::string_view alignments[] = {"left", "right", "center", "justify", "start", "end", "match-parent"};
constexpr std::string_view justifications[] = {"auto", "none", "inter-word", "inter-character"};
constexpr std::string_view separators[] = {"none", "space", "ideographic-space"};
constexpr std::string_view word_breaks[] = {"normal", "keep-all", "break-all"};
constexpr std::string_view overflow_wraps[] = {"normal", "break-word", "anywhere"};
constexpr std::string_view line_breaks[] = {"auto", "loose", "normal", "strict", "anywhere"};
constexpr std::string_view hyphen_modes[] = {"manual", "none"};
constexpr std::string_view position_names[] = {"under", "from-font", "left", "right"};
constexpr std::string_view skip_names[] = {"objects", "leading-spaces", "trailing-spaces", "spaces", "edges", "box-decoration"};
constexpr std::string_view skip_parts[] = {"skip-underline", "skip-overline", "skip-line-through"};
constexpr std::string_view skip_sides[] = {"start", "end"};

template<size_t N> int keyword(const std::string_view (&names)[N], std::string_view id) {
    const auto it = std::find(std::begin(names), std::end(names), id);
    return it == std::end(names) ? -1 : static_cast<int>(it - names);
}

text_align physical(int alignment, css_direction direction) {
    if(alignment == text_align_start) return direction == css_direction_rtl ? text_align_right : text_align_left;
    if(alignment == text_align_end) return direction == css_direction_rtl ? text_align_left : text_align_right;
    return static_cast<text_align>(alignment);
}
}

struct text_overflow_style {
    OverflowEdge left, right;
    bool parse(const css_token_vector& tokens, bool rtl) {
        if(tokens.size() == 1) return (rtl ? left : right).parse(tokens.front());
        return tokens.size() == 2 && left.parse(tokens.front()) && right.parse(tokens.back());
    }
};

void append_overflow_hash(std::string& hash, const text_overflow_style& style) {
    for(const auto* edge : {&style.left, &style.right}) {
        hash += ":overflow=" + std::to_string(edge->kind) + ':' + edge->distance.to_string();
        hash += ':' + std::to_string(edge->text.size()) + ':' + edge->text;
    }
}

void style::parse_text_option(string_id name, const css_token_vector& value, bool important, bool vars,
                              document_container* container) {
    if(value.empty()) return;
    const auto single = value.size() == 1 ? value[0].ident() : std::string();
    const bool wide = is_one_of(single, "inherit", "initial", "unset", "revert", "revert-layer");
    const auto emit = [&](string_id id, const auto& result) {
        if(vars) {
            property_value pending(value, important, true);
            if(name != id) pending.m_var_shorthand = name;
            add_parsed_property(id, pending);
        } else if(wide && (single == "inherit" || (single != "initial" && id != text_id(Key::trim)))) {
            add_parsed_property(id, property_value(inherit{}, important));
        } else add_parsed_property(id, property_value(result, important));
    };
    const auto key = static_cast<Key>(text_property_index(name));
    if(key == Key::hyphenate_character) {
        if(vars || wide || single == "auto") emit(name, -1);
        else if(value.size() == 1 && value.front().type == STRING && value.front().str().size() <= 4096)
            emit(name, value.front().str());
        return;
    }
    if(key == Key::fill_color) {
        auto color = web_color::current_color;
        if(vars || wide || (value.size() == 1 && parse_color(value[0],color,container))) emit(name,color);
        return;
    }
    if(key >= Key::skip && key <= Key::underline_position) {
        const auto combine = [&](const auto& names) {
            int flags = 0;
            for(const auto& token : value) {
                const int index = keyword(names,token.ident());
                if(index < 0 || (flags & (1 << index))) return -1;
                flags |= 1 << index;
            }
            return flags;
        };
        const bool reset = wide || vars || single == "auto";
        if(key == Key::skip) {
            const int flags = reset ? DecorationOptions{}.skip : single == "none" ? 0 : combine(skip_names);
            if(flags < 0 || ((flags & Decoration::spaces) && (flags & (Decoration::leading_spaces | Decoration::trailing_spaces)))) return;
            emit(name,int(flags & (Decoration::edges | Decoration::box)));
            emit(text_id(Key::skip_box),int(flags & Decoration::objects));
            emit(text_id(Key::skip_spaces),int(flags & (Decoration::leading_spaces | Decoration::trailing_spaces | Decoration::spaces)));
            emit(text_id(Key::skip_self),0);
            return emit(text_id(Key::skip_ink),int(single != "none"));
        }
        if(key == Key::skip_box || key == Key::skip_ink) {
            if(wide || vars || is_one_of(single,"none","all") || (key == Key::skip_ink && single == "auto"))
                emit(name,int(single != "none"));
            return;
        }
        if(key == Key::skip_self) {
            const int flags = reset || single == "no-skip" ? 0 : single == "skip-all" ? 7 : combine(skip_parts);
            if(flags >= 0) emit(name,flags);
            return;
        }
        if(key == Key::skip_spaces) {
            const int flags = wide || vars ? 3 : single == "none" ? 0 : single == "all" ? 4 : combine(skip_sides);
            if(flags >= 0) emit(name,flags << 1);
            return;
        }
        if(key == Key::underline_position) {
            const int flags = reset ? 0 : combine(position_names);
            if(flags >= 0 && (flags & 3) != 3 && (flags & 12) != 12) emit(name,flags);
            return;
        }
        if(key == Key::underline_offset) {
            auto length = css_length::predef_value(0);
            if(reset || (value.size() == 1 && length.from_token(value[0],f_length_percentage) && std::isfinite(length.val())))
                emit(name,length);
            return;
        }
        if(!reset && (value.size() > 2 || !std::all_of(value.begin(),value.end(),[](const css_token& t) {
            css_length distance;
            return distance.from_token(t,f_length) && std::isfinite(distance.val());
        }))) return;
        return emit(name,reset ? css_token_vector{} : value);
    }
    if(key == Key::overflow) {
        if(vars) add_parsed_property(name, property_value(value, important, true));
        else if(single == "inherit") add_parsed_property(name, property_value(inherit{}, important));
        else if(wide || text_overflow_style{}.parse(value, false))
            add_parsed_property(name, property_value(wide ? css_token_vector{} : value, important));
        return;
    }
    if(name == _white_space_ || key == Key::collapse || key == Key::trim || key == Key::wrap ||
       key == Key::wrap_mode || key == Key::wrap_style) {
        const bool white = name == _white_space_;
        const bool collapse = white || key == Key::collapse;
        const bool trim = white || key == Key::trim;
        const bool mode = white || key == Key::wrap_mode || key == Key::wrap;
        const bool style = key == Key::wrap_style || key == Key::wrap;
        int spaces = 0, edges = 0, nowrap = 0, wrapping = 0;
        if(!vars && !wide) {
            if(white && is_one_of(single, "normal", "pre", "pre-line", "pre-wrap")) {
                spaces = single == "normal" ? Layout::collapse : single == "pre-line" ? Layout::preserve_breaks : Layout::preserve;
                nowrap = single == "pre";
            } else {
                bool got_spaces = false, got_mode = false, got_style = false, none = false;
                for(const auto& token : value) {
                    const auto id = token.ident();
                    if(const int val = keyword(collapse_modes, id); collapse && val >= 0 && !got_spaces) {
                        got_spaces = true;
                        spaces = val;
                    } else if(const int wrap_mode = keyword(wrap_modes, id); mode && wrap_mode >= 0 && !got_mode) {
                        got_mode = true;
                        nowrap = wrap_mode;
                    } else if(const int wrap_style = keyword(wrap_styles, id); style && wrap_style >= 0 && !got_style) {
                        got_style = true;
                        wrapping = wrap_style;
                    } else if(trim && !none && !edges && id == "none") none = true;
                    else if(const int bit = keyword(trim_edges, id); trim && !none && bit >= 0 && !(edges & (1 << bit)))
                        edges |= 1 << bit;
                    else return;
                }
            }
        }
        if(collapse) emit(text_id(Key::collapse), spaces);
        if(trim) emit(text_id(Key::trim), edges);
        if(mode) emit(text_id(Key::wrap_mode), nowrap);
        if(style) emit(text_id(Key::wrap_style), wrapping);
        return;
    }
    if(name == _text_align_ || key == Key::align || key == Key::last) {
        int all = text_align_start, last = automatic;
        if(!vars && !wide) {
            if(name == _text_align_ && single == "justify-all") all = last = text_align_justify;
            else if(key != Key::last || single != "auto") {
                const int alignment = keyword(alignments, single);
                if(alignment < 0) return;
                if(key == Key::last) last = alignment;
                else all = alignment;
            }
        }
        if(key != Key::last) emit(text_id(Key::align), all);
        if(key != Key::align) emit(text_id(Key::last), last);
        return;
    }
    if(name == _text_indent_) {
        text_indent_value indent;
        if(!vars && !wide) {
            bool length = false;
            for(const auto& token : value) {
                if(token.ident() == "hanging" && !indent.hanging) indent.hanging = true;
                else if(token.ident() == "each-line" && !indent.each_line) indent.each_line = true;
                else if(!length && indent.distance.from_token(token, f_length_percentage)) length = true;
                else return;
            }
            if(!length) return;
        }
        return emit(name, indent);
    }
    if(name == _text_transform_) {
        int transform = text_transform_none;
        if(!vars && !wide && single != "none") {
            if(const int math = math_transform_keyword(single)) return emit(name, math);
            for(const auto& token : value) {
                const auto id = token.ident();
                if(id == "full-width" && !(transform & text_transform_full_width)) transform |= text_transform_full_width;
                else if(id == "full-size-kana" && !(transform & text_transform_full_size_kana)) transform |= text_transform_full_size_kana;
                else if(!(transform & text_transform_case_mask) && is_one_of(id, "capitalize", "uppercase", "lowercase"))
                    transform |= id == "capitalize" ? text_transform_capitalize : id == "uppercase" ? text_transform_uppercase : text_transform_lowercase;
                else return;
            }
        }
        return emit(name, transform);
    }
    if(key == Key::tab || key == Key::step || key == Key::padding || key == Key::letter_spacing || key == Key::word_spacing) {
        const bool spacing = key == Key::letter_spacing || key == Key::word_spacing;
        css_length length = key == Key::tab ? css_length(8, css_units_none) : css_length(0);
        if(!vars && !wide && !(key == Key::step && single == "none") && !(spacing && single == "normal")) {
            const int flags = spacing ? f_length_percentage : f_positive | f_length | (key == Key::tab ? f_number : 0);
            if(value.size() != 1 || !length.from_token(value[0], flags) || !std::isfinite(length.val())) return;
        }
        return emit(name, length);
    }
    const auto choice = [&](const auto& names, string_id id) {
        const int result = vars || wide ? 0 : keyword(names, single);
        if(result >= 0) emit(id, result);
    };
    switch(key) {
    case Key::justify: return choice(justifications, name);
    case Key::word_space_transform: return choice(separators, name);
    case Key::word_break: return choice(word_breaks, name);
    case Key::word_wrap:
    case Key::overflow_wrap: return choice(overflow_wraps, text_id(Key::overflow_wrap));
    case Key::line_break: return choice(line_breaks, name);
    case Key::hyphens: return choice(hyphen_modes, name);
    default: return;
    }
}

void css_properties::compute_text(const html_tag& el, const std::shared_ptr<document>& doc) {
    const auto parent = el.parent();
    if(parent) {
        m_text = parent->css().text();
        m_css_text_indent = parent->css().get_text_indent();
        m_text_align = parent->css().m_text_align;
    } else {
        m_text = {};
        m_css_text_indent = 0;
        m_text_align = text_align_start;
    }
    m_text.decoration_edges = m_font_description.decoration_line && m_font_description.options &&
        m_font_description.options->decoration.needs_edges();
    const auto number = [&](Key key, int inherited) {
        const auto* prop = el.specified_property(text_id(key));
        if(resets_text(prop)) return key == Key::align ? text_align_start : key == Key::last ? automatic : 0;
        return prop && prop->is<int>() ? prop->get<int>() : inherited;
    };
    m_text_overflow.reset();
    if(const auto* prop = el.specified_property(text_id(Key::overflow))) {
        if(prop->is<inherit>() && parent) m_text_overflow = parent->css().m_text_overflow;
        else if(prop->is<css_token_vector>()) {
            text_overflow_style data;
            if(data.parse(prop->get<css_token_vector>(), get_direction() == css_direction_rtl) &&
               (data.left.kind != OverflowEdge::clip || data.right.kind != OverflowEdge::clip)) {
                for(auto* edge : {&data.left, &data.right}) if(edge->kind == OverflowEdge::fade)
                    doc->cvt_units(edge->distance, m_font_metrics, 0_px);
                m_text_overflow = std::make_shared<text_overflow_style>(std::move(data));
            }
        }
    }
    const auto* trim = el.specified_property(text_id(Key::trim));
    if(!trim || !trim->is<inherit>()) m_text.trim = static_cast<unsigned char>(number(Key::trim, 0));
    m_text.whitespace = static_cast<Layout::collapse_mode>(number(Key::collapse, m_text.whitespace));
    m_text.nowrap = number(Key::wrap_mode, m_text.nowrap) != 0;
    m_text.wrap = static_cast<Layout::wrap_style>(number(Key::wrap_style, m_text.wrap));
    m_text.justify = static_cast<Layout::justification>(number(Key::justify, m_text.justify));
    m_text.word_space = static_cast<Layout::separator>(number(Key::word_space_transform, m_text.word_space));
    m_text.word_break = static_cast<Layout::word_break_mode>(number(Key::word_break, m_text.word_break));
    m_text.overflow_wrap = static_cast<Layout::overflow_wrap_mode>(number(Key::overflow_wrap, m_text.overflow_wrap));
    m_text.line_break = static_cast<Layout::line_break_mode>(number(Key::line_break, m_text.line_break));
    m_text.no_hyphens = number(Key::hyphens, m_text.no_hyphens) != 0;
    if(const auto* prop = el.specified_property(text_id(Key::hyphenate_character))) {
        if(resets_text(prop) || prop->is<int>()) m_text.hyphen_character = -1;
        else if(prop->is<std::string>()) m_text.hyphen_character = _id(prop->get<std::string>());
    }
    const int align = number(Key::align, m_text_align);
    m_text_align = align == match_parent ? (parent ? parent->css().get_text_align() : text_align_start) : static_cast<text_align>(align);
    int last = number(Key::last, m_text.align_last);
    if(last == match_parent) {
        last = parent ? parent->css().text().align_last : automatic;
        if(last != automatic) last = physical(last, parent->css().get_direction());
    }
    m_text.align_last = static_cast<signed char>(last);
    switch(m_text.whitespace) {
    case Layout::preserve_breaks: m_white_space = white_space_pre_line; break;
    case Layout::preserve:
    case Layout::preserve_spaces: m_white_space = m_text.nowrap ? white_space_pre : white_space_pre_wrap; break;
    case Layout::break_spaces: m_white_space = m_text.nowrap ? white_space_pre : white_space_break_spaces; break;
    default: m_white_space = m_text.nowrap ? white_space_nowrap : white_space_normal; break;
    }
    if(const auto* prop = el.specified_property(_text_indent_); resets_text(prop)) {
        m_css_text_indent = 0;
        m_text.hanging = m_text.each_line = false;
    } else if(prop && prop->is<text_indent_value>()) {
        const auto& indent = prop->get<text_indent_value>();
        m_css_text_indent = indent.distance;
        m_text.hanging = indent.hanging;
        m_text.each_line = indent.each_line;
    }
    for(const auto key : {Key::tab, Key::step, Key::padding}) {
        const auto* prop = el.specified_property(text_id(key));
        if(resets_text(prop)) {
            if(key == Key::step) m_text.line_step = 0;
            else if(key == Key::padding) m_text.line_padding = 0;
            else {
                m_text.tab_size = 8;
                m_text.tab_number = true;
            }
            continue;
        }
        if(!prop || !prop->is<css_length>()) continue;
        const auto& length = prop->get<css_length>();
        const bool units = length.units() != css_units_none;
        const float px = std::clamp(units || length.is_expression() ? doc->to_pixels(length, m_font_metrics, 0_px).value() : length.val(),
                                    0.f, css_length::max_math_pixels);
        if(key == Key::step) m_text.line_step = px;
        else if(key == Key::padding) m_text.line_padding = px;
        else {
            m_text.tab_size = px;
            m_text.tab_number = !units;
        }
    }
}

text_align css_properties::line_alignment(bool last) const {
    int align = m_text_align;
    if(last && m_text.align_last != automatic) align = m_text.align_last;
    else if(last && align == text_align_justify) align = text_align_start;
    if(align == text_align_justify && m_text.justify == Layout::none) align = text_align_start;
    return physical(align, get_direction());
}

void compute_text_spacing(const html_tag& el, font_description& descr) {
    std::shared_ptr<FontOptions> changed;
    const auto modify = [&]() -> FontOptions& {
        if(!changed) changed = descr.options ? std::make_shared<FontOptions>(*descr.options) : std::make_shared<FontOptions>();
        return *changed;
    };
    const auto distance = [&](const css_length& length) {
        const auto parent = el.parent();
        auto metrics = parent ? parent->css().get_font_metrics() : font_metrics{};
        metrics.font_size = descr.size;
        return std::clamp(el.get_document()->to_pixels(length,metrics,descr.size).value(),-16384.f,16384.f);
    };
    if(descr.decoration_line && !descr.decoration_thickness.is_predefined())
        descr.decoration_thickness = distance(descr.decoration_thickness);
    for(const auto key : {Key::letter_spacing, Key::word_spacing}) {
        const auto* prop = el.specified_property(text_id(key));
        if(!prop || (!prop->is<css_length>() && !resets_text(prop))) continue;
        if(resets_text(prop) && !descr.options && !changed) continue;
        auto& value = key == Key::letter_spacing ? modify().letters : modify().words;
        value = resets_text(prop) ? 0 : distance(prop->get<css_length>());
    }
    for(const auto key : {Key::skip,Key::skip_box,Key::skip_ink,Key::skip_self,Key::skip_spaces,
                          Key::decoration_trim,Key::underline_offset,Key::underline_position}) {
        const auto* prop = el.specified_property(text_id(key));
        if(!prop || prop->is<inherit>() || (resets_text(prop) && !descr.options && !changed)) continue;
        auto& d = modify().decoration;
        const unsigned value = prop->is<int>() ? unsigned(prop->get<int>()) : 0u;
        const auto change = [&](unsigned mask) {
            d.skip = (d.skip & ~mask) | (mask & (resets_text(prop) ? Decoration{}.skip : value));
        };
        switch(key) {
        case Key::skip: change(Decoration::edges | Decoration::box); break;
        case Key::skip_box: change(Decoration::objects); break;
        case Key::skip_spaces: change(Decoration::spaces | Decoration::leading_spaces | Decoration::trailing_spaces); break;
        case Key::skip_ink: d.skip_ink = resets_text(prop) || value; break;
        case Key::skip_self: d.suppressed = value; break;
        case Key::underline_position: d.position = value; break;
        case Key::underline_offset:
            d.offset_auto = !prop->is<css_length>() || prop->get<css_length>().is_predefined();
            d.offset_percent = !d.offset_auto && prop->get<css_length>().units() == css_units_percentage;
            d.offset = d.offset_auto ? 0 : d.offset_percent ? prop->get<css_length>().val() : distance(prop->get<css_length>());
            break;
        case Key::decoration_trim:
            d.trim_start = d.trim_end = 0;
            if(prop->is<css_token_vector>() && !prop->get<css_token_vector>().empty()) {
                const auto& tokens = prop->get<css_token_vector>();
                css_length first, last;
                if(first.from_token(tokens.front(),f_length)) d.trim_start = distance(first);
                if(last.from_token(tokens.back(),f_length)) d.trim_end = distance(last);
            }
            break;
        default: break;
        }
    }
    // Skip-self suppresses lines from an ancestor. A new local decoration
    // can start a line of the same type within the skipped subtree.
    if(descr.decoration_line && (changed ? changed.get() : descr.options.get())) {
        const auto& d = (changed ? changed.get() : descr.options.get())->decoration;
        const auto* own = el.specified_property(_text_decoration_line_);
        const int local = own && own->is<int>() ? own->get<int>() : 0;
        descr.decoration_line &= ~(d.suppressed & ~local);
        if(d.suppressed & local) modify().decoration.suppressed &= ~local;
    }
    if(changed) descr.options = std::move(changed);
}

// Keep combining marks, emoji modifiers, variation selectors, joined emoji
// and regional-indicator pairs on the same side of a soft wrap.
int next_text_cluster(const std::string& text, int at, unsigned& units) {
    const auto first = read_utf8_char(text, at);
    units += first > 0xffff ? 2 : 1;
    bool joined = false, regional = first >= 0x1f1e6 && first <= 0x1f1ff;
    while(at < static_cast<int>(text.size())) {
        int next = at;
        const auto ch = read_utf8_char(text, next);
        if(!joined && ch != 0x200d && ch != 0x3099 && ch != 0x309a && !(ch >= 0x300 && ch <= 0x36f) &&
           !(ch >= 0xfe00 && ch <= 0xfe0f) && !(ch >= 0x1f3fb && ch <= 0x1f3ff) &&
           !(ch >= 0xe0100 && ch <= 0xe01ef) && !(regional && ch >= 0x1f1e6 && ch <= 0x1f1ff)) break;
        joined = ch == 0x200d;
        regional = false;
        units += ch > 0xffff ? 2 : 1;
        at = next;
    }
    return at;
}

namespace {
bool cjk(char32_t c) {
    return (c >= 0x3040 && c <= 0x30ff) || (c >= 0x3400 && c <= 0x9fff) ||
           (c >= 0xac00 && c <= 0xd7af) || (c >= 0x20000 && c <= 0x323af);
}
}

bool decorate_atomic_box(const css_properties& parent, const css_properties& child) {
    const auto& decoration = parent.get_font_description();
    if(!decoration.decoration_line || !decoration.options) return false;
    const auto& options = child.get_font_description().options;
    const auto& d = options ? options->decoration : decoration.options->decoration;
    return !(d.skip & Decoration::objects) && (decoration.decoration_line & ~d.suppressed);
}

void place_decoration_edges(line_box& line) {
    const auto visible = [](const auto& item) {
        return item.get_type() == line_box_item::type_text_part && !item.get_el()->skip() &&
               !item.get_el()->src_el()->is_break();
    };
    const line_box_item *first = nullptr, *last = nullptr;
    for(auto& item : line.items()) if(visible(item) && !item.get_el()->src_el()->is_space()) {
        if(!first) first = &item;
        last = &item;
    }
    // Use the optional overflow record only when a run has a special edge.
    // This keeps regular links and interior words free of per-run allocations.
    const auto mark = [](render_text* run, unsigned bits) {
        if(!bits) return;
        if(!run->overflow_paint) run->overflow_paint = std::make_unique<text_overflow_paint>();
        run->overflow_paint->decoration_edges |= bits;
    };
    render_text* previous = nullptr;
    const Decoration* group = nullptr;
    bool leading = true, trailing = !last;
    const auto finish = [&] {
        if(group && (group->trim_end || (group->skip & Decoration::edges))) mark(previous,Decoration::end);
        group = nullptr;
    };
    for(auto& item : line.items()) {
        if(!visible(item)) continue;
        if(&item == first) leading = false;
        const bool after = trailing;
        if(&item == last) trailing = true;
        auto* run = dynamic_cast<render_text*>(item.get_el().get());
        if(!run) { finish(); continue; }
        if(run->overflow_paint) run->overflow_paint->decoration_edges = 0;
        const auto owner = run->src_el()->parent();
        if(!owner) { finish(); continue; }
        const auto* part = dynamic_cast<const render_text_part*>(run);
        const auto& style = part && part->formatting ? *part->formatting : owner->css();
        if(!style.text().decoration_edges) { finish(); continue; }
        const auto& d = style.get_font_description().options->decoration;
        if(group != &d) {
            finish();
            if(d.trim_start || (d.skip & Decoration::edges)) mark(run,Decoration::start);
            group = &d;
        }
        if(run->src_el()->is_space()) {
            if(d.skip & Decoration::spaces) mark(run,Decoration::space);
            if(leading && (d.skip & Decoration::leading_spaces)) mark(run,Decoration::leading);
            if(after && (d.skip & Decoration::trailing_spaces)) mark(run,Decoration::trailing);
        }
        previous = run;
    }
    finish();
}

// Preserve the line's measured content for scrolling, hit testing and selection.
// Only the runs intersecting the overflow indicators receive paint overrides.
void place_overflow_markers(line_box& line, const css_properties& block, pixel_t available) {
    const float left = std::max(0.f, line.left().value());
    const float right = std::min(available.value(), line.line_right().value());
    const float width = right - left;
    if(width <= 0 || line.items().empty()) return;
    const auto* style = block.text_overflow();
    const auto first = line.get_first_text_part(), last = line.get_last_text_part();
    if(!first || !last) return;
    const bool begin = first->left().value() < left && style->left.kind != OverflowEdge::clip;
    const bool end = last->right().value() > right && style->right.kind != OverflowEdge::clip;
    if(!begin && !end) return;
    const auto doc = first->src_el()->get_document();
    const auto measure = [&](const std::string& value, uint_ptr font) {
        return value.empty() ? 0.f : doc->container()->text_width(value.c_str(), font).value();
    };
    const auto marker_width = [&](const OverflowEdge& edge) {
        return edge.kind == OverflowEdge::marker ? measure(edge.text, block.get_font()) : 0.f;
    };
    const auto fade_width = [&](const OverflowEdge& edge) {
        return edge.kind == OverflowEdge::fade ? std::clamp(edge.distance.calc_percent(pixel_t(width)).value(), 0.f, width) : 0.f;
    };
    const float lfade = begin ? fade_width(style->left) : 0.f;
    const float rfade = end ? fade_width(style->right) : 0.f;
    const float lw = begin ? marker_width(style->left) : 0.f;
    const float rw = end ? marker_width(style->right) : 0.f;
    const bool lmark = begin && style->left.kind == OverflowEdge::marker && lw < width;
    const bool rmark = end && style->right.kind == OverflowEdge::marker && rw + (lmark ? lw : 0) < width;
    const float start = left + (lmark ? lw : 0), stop = right - (rmark ? rw : 0);
    for(auto& item : line.items()) {
        if(item.get_type() != line_box_item::type_text_part || item.get_el()->skip()) continue;
        auto* run = dynamic_cast<render_text*>(item.get_el().get());
        if(!run || run->src_el()->is_break()) continue;
        const float x = item.left().value(), y = item.right().value();
        if(x >= right || y <= left) continue;
        const bool cut_left = lmark && x < start;
        const bool cut_right = rmark && y > stop;
        const bool fading = (lfade && x < left + lfade) || (rfade && y > right - rfade);
        if(!cut_left && !cut_right && !fading) continue;
        auto& paint = run->overflow_paint = std::make_unique<text_overflow_paint>();
        paint->left = left;
        paint->right = right;
        paint->fade_left = lfade;
        paint->fade_right = rfade;
        if(!cut_left && !cut_right) continue;
        const auto* part = dynamic_cast<render_text_part*>(run);
        const auto* text = part ? &part->value : run->src_el()->rendered_text();
        if(!text || text->empty() || text->size() > 65536) continue;
        std::string visible;
        if(text->find("\u00ad") != std::string::npos) {
            visible = visible_word(*text, part && part->hyphenated ? &part->run_css() : nullptr);
            text = &visible;
            if(text->empty()) continue;
        }
        paint->replace = true;
        if(y <= start || x >= stop) {
            // The run carrying the marker can itself be fully elided.
            if(cut_left && y == start) { paint->replacement = style->left.text; paint->shift = left - x; }
            if(cut_right && x == stop) paint->replacement = style->right.text;
            continue;
        }
        std::vector<int> boundaries{0};
        unsigned units = 0;
        while(boundaries.back() < static_cast<int>(text->size()))
            boundaries.push_back(next_text_cluster(*text, boundaries.back(), units));
        const auto font = run->run_css().get_font();
        const auto prefix = [&](int offset) { return measure(text->substr(0, offset), font); };
        size_t from = 0, to = boundaries.size() - 1;
        if(cut_left) {
            const auto point = std::lower_bound(boundaries.begin(), boundaries.end(), start - x,
                                                [&](int at, float target) { return prefix(at) < target; });
            from = std::min(to, static_cast<size_t>(point - boundaries.begin()));
        }
        if(cut_right) {
            const auto point = std::upper_bound(boundaries.begin(), boundaries.end(), stop - x,
                                                [&](float target, int at) { return target < prefix(at); });
            to = static_cast<size_t>(point - boundaries.begin()) - 1;
        }
        // Clip the first cluster if even it cannot fit beside the marker.
        if((run == first.get() && cut_right && !to) ||
           (run == last.get() && cut_left && from + 1 == boundaries.size())) {
            paint->replace = false;
            continue;
        }
        if(cut_left) {
            paint->replacement = style->left.text;
            paint->shift = std::max(left, x + prefix(boundaries[from]) - lw) - x;
        }
        if(to > from) paint->replacement.append(*text, boundaries[from], boundaries[to] - boundaries[from]);
        if(cut_right) paint->replacement += style->right.text;
    }
}

bool allow_text_break(const element& left, const element& right) {
    if(!left.is_text() || !right.is_text() || left.is_space() || right.is_space()) return true;
    const auto& t = right.css().text();
    if(t.line_break == Layout::anywhere_line || t.word_break == Layout::break_all) return true;
    if(&left == &right) return t.overflow_wrap != Layout::normal_wrap;
    if(t.word_break != Layout::keep_all && t.line_break == Layout::auto_line) return true;
    const auto* l = left.rendered_text();
    const auto* r = right.rendered_text();
    if(!l || !r || l->empty() || r->empty()) return true;
    int i = static_cast<int>(l->size()), j = 0;
    prev_utf8_char(*l, i);
    const auto first = read_utf8_char(*l, i), second = read_utf8_char(*r, j);
    if(t.word_break == Layout::keep_all && cjk(first) && cjk(second)) return false;
    if(std::u32string_view(U"「『（【《〈").find(first) != std::u32string_view::npos ||
       std::u32string_view(U"、。，．」』）】》〉").find(second) != std::u32string_view::npos) return false;
    if(t.line_break == Layout::strict && std::u32string_view(U"ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮー").find(second) != std::u32string_view::npos) return false;
    if(t.line_break != Layout::loose && std::u32string_view(U"々〻ゝゞヽヾ").find(second) != std::u32string_view::npos) return false;
    return true;
}

std::string visible_word(std::string_view text, const css_properties* ending) {
    std::string result;
    result.reserve(text.size());
    size_t first = 0;
    for(size_t at = text.find("\u00ad"); at != text.npos; at = text.find("\u00ad", first)) {
        result.append(text.data() + first, at - first);
        first = at + 2;
    }
    result.append(text.data() + first, text.size() - first);
    if(ending) {
        const int marker = ending->text().hyphen_character;
        if(marker < 0) result += '-';
        else result += _s(static_cast<string_id>(marker));
    }
    return result;
}

manual_breaks::manual_breaks(const std::string& text) : word(text) {
    // Treat adjacent soft hyphens as one opportunity, and discard initial
    // and terminal ones. No break should create an empty line of its own.
    unsigned units = 0;
    bool letters = false;
    int at = 0;
    while(at < static_cast<int>(word.size())) {
        const auto ch = read_utf8_char(word, at);
        units += ch > 0xffff ? 2 : 1;
        if(ch != 0xad) letters = true;
        else if(letters && word.compare(at, 2, "\u00ad") != 0 && at < static_cast<int>(word.size()))
            points.push_back({at, units, true});
    }
    points.push_back({at, units, false});
}

manual_breaks::point manual_breaks::fit(point start, const css_properties& style, document_container& container,
                                        pixel_t space, bool occupied) const {
    const auto first = std::upper_bound(points.begin(), points.end(), start.byte,
        [](int at, const point& p) { return at < p.byte; });
    const auto fits = [&](const point& stop, bool marked) {
        const auto part = std::string_view(word).substr(start.byte, stop.byte - start.byte);
        const auto value = visible_word(part, marked ? &style : nullptr);
        return container.text_width(value.c_str(), style.get_font()) <= space;
    };
    // Grow the search window locally. Re-measuring the entire remainder on
    // each line would be quadratic for long, heavily hyphenated words.
    auto high = first;
    const auto last = points.end() - 1;
    while(high < last && fits(*high, false)) high += std::min(high - first + 1, last - high);
    // The unmarked last syllable can be narrower than a custom marker.
    if(high == last && fits(*last, false)) return *last;
    const auto stop = std::partition_point(first, high, [&](const point& p) { return fits(p, true); });
    if(stop != first) return *(stop - 1);
    if(occupied) return start;
    if(style.text().overflow_wrap == Layout::normal_wrap) return *first;

    // Emergency wrapping is only needed when a syllable cannot fit on a
    // fresh line. Do not paint a hyphen for an arbitrary cluster boundary.
    point result = start;
    float used = 0;
    while(result.byte < first->byte) {
        unsigned units = result.units;
        const int next = next_text_cluster(word, result.byte, units);
        const auto cluster = visible_word(std::string_view(word).substr(result.byte, next - result.byte));
        const auto width = container.text_width(cluster.c_str(), style.get_font()).value();
        if(used > 0 && used + width > space.value()) break;
        result = {next, units, false};
        used += width;
    }
    return result;
}

pixel_t min_word_width(const element& source, pixel_t width) {
    const auto& t = source.css().text();
    if(t.nowrap || !source.is_text() || source.is_space()) return width;
    const bool anywhere = t.word_break == Layout::break_all || t.overflow_wrap == Layout::anywhere ||
        t.line_break == Layout::anywhere_line;
    const bool soft = static_cast<const el_text&>(source).has_soft_hyphen();
    if(!anywhere && (!soft || t.no_hyphens)) return width;
    const auto* word = source.rendered_text();
    if(!word || word->size() > 65536) return width;
    const auto doc = source.get_document();
    const auto font = source.css().get_font();
    pixel_t max = 0_px;
    if(!anywhere) {
        const manual_breaks breaks(*word);
        int start = 0;
        for(const auto& stop : breaks.points) {
            const auto part = std::string_view(*word).substr(start, stop.byte - start);
            const auto visible = visible_word(part, stop.marked ? &source.css() : nullptr);
            max = std::max(max, doc->container()->text_width(visible.c_str(), font));
            if(max >= width) return width;
            start = stop.byte;
        }
        return max;
    }
    std::string visible;
    if(soft) {
        visible = visible_word(*word);
        word = &visible;
    }
    unsigned units = 0;
    for(int at = 0; at < static_cast<int>(word->size());) {
        const int next = next_text_cluster(*word, at, units);
        max = std::max(max, doc->container()->text_width(word->substr(at, next-at).c_str(), font));
        at = next;
    }
    return max;
}

bool render_item_inline_context::split_word(const std::shared_ptr<render_item>& item, const size& measured,
                                            const containing_block_context& self_size, formatting_context* fmt_ctx) {
    const auto& source = static_cast<const el_text&>(*item->src_el());
    const auto& t = source.css().text();
    const bool characters = css().text().justify == Layout::inter_character &&
        (css().line_alignment(false) == text_align_justify || css().line_alignment(true) == text_align_justify);
    const bool cut = !t.nowrap && (t.word_break == Layout::break_all || t.line_break == Layout::anywhere_line);
    const bool soft = source.has_soft_hyphen();
    const bool manual = soft && !t.no_hyphens && !t.nowrap && !cut;
    const auto full = self_size.render_width.value.value() - 2 * css().text().line_padding;
    if(manual && !characters && m_line_count && measured.width <= last_line().remaining_width(m_wrap_width)) {
        const auto previous = last_line().get_last_text_part();
        if(!previous || !previous->src_el()->is_break()) return false;
    }
    float available = full;
    if(cut && m_line_count) available = last_line().remaining_width(m_wrap_width).value();
    if(!manual && !characters && (t.nowrap || measured.width.value() <= available ||
       (!cut && t.overflow_wrap == Layout::normal_wrap))) return false;
    const auto* word = source.rendered_text();
    if(!word || word->size() < 2 || word->size() > 65536 || full <= 0) return false;
    const auto doc = source.get_document();
    const auto font = source.css().get_font();
    const auto measure = [&](const std::string& run) { return doc->container()->text_width(run.c_str(), font); };
    const auto append = [&](int start, int end, unsigned from, unsigned to, bool marked = false) {
        auto part = std::make_shared<render_text_part>(item->src_el(), word->substr(start, end-start), from, to);
        part->hyphenated = marked;
        part->pos().width = soft ? measure(visible_word(part->value, marked ? &source.css() : nullptr)) : measure(part->value);
        part->pos().height = measured.height;
        item->add_child(part);
        place_inline(line_box_item(part), self_size, fmt_ctx);
    };
    item->pos() = position{};
    item->skip(false);
    if(manual) {
        const auto previous = m_line_count ? last_line().get_last_text_part() : nullptr;
        const manual_breaks breaks(*word);
        manual_breaks::point start{};
        const auto next_line = [&] {
            // Supply the first syllable as the minimum required space when
            // the new line has to fit beside a float or a shaped exclusion.
            const auto first = std::upper_bound(breaks.points.begin(), breaks.points.end(), start.byte,
                [](int at, const manual_breaks::point& p) { return at < p.byte; });
            const auto prefix = std::string_view(*word).substr(start.byte, first->byte - start.byte);
            item->pos().width = measure(visible_word(prefix, first->marked ? &source.css() : nullptr));
            item->pos().height = measured.height;
            new_box(line_box_item(item), self_size, fmt_ctx);
            item->pos() = position{};
        };
        if(!m_line_count || (previous && previous->src_el()->is_break())) next_line();
        if(measured.width <= last_line().remaining_width(m_wrap_width) && !characters) return false;
        while(start.byte < static_cast<int>(word->size())) {
            const auto stop = item->children().size() >= 1023 ? breaks.points.back() :
                breaks.fit(start, source.css(), *doc->container(), last_line().remaining_width(m_wrap_width),
                           bool(last_line().get_last_text_part()));
            if(stop.byte != start.byte) {
                // Keep each visible cluster available for justification, with
                // intervening soft hyphens attached to its source range.
                if(characters) {
                    bool visible = false;
                    unsigned units = start.units;
                    for(int at = start.byte; at < stop.byte && item->children().size() < 1022;) {
                        const auto before = units;
                        const int next = next_text_cluster(*word, at, units);
                        if(word->compare(at, next-at, "\u00ad") != 0) {
                            if(visible) {
                                append(start.byte, at, start.units, before);
                                start = {at, before, false};
                            }
                            visible = true;
                        }
                        at = next;
                    }
                }
                append(start.byte, stop.byte, start.units, stop.units, stop.marked);
                start = stop;
                if(start.byte == static_cast<int>(word->size())) break;
            }
            next_line();
        }
        return true;
    }
    unsigned first = 0, units = 0;
    int start = 0;
    float width = 0;
    for(int at = 0; at < static_cast<int>(word->size());) {
        const unsigned before = units;
        const int next = next_text_cluster(*word, at, units);
        if(soft && word->compare(at, next-at, "\u00ad") == 0) { at = next; continue; }
        const float advance = measure(word->substr(at, next-at)).value();
        if(at == 0 && advance > available) available = full;
        if(at != start && (!soft || width > 0) && (characters || width + advance > available) && item->children().size() < 1023) {
            append(start, at, first, before);
            available = full;
            start = at;
            first = before;
            width = 0;
        }
        width += advance;
        at = next;
    }
    append(start, static_cast<int>(word->size()), first, units);
    return true;
}
}
