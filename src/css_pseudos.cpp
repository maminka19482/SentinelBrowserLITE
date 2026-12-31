#include "css_pseudos.h"
#include "css_mathml.h"
#include "css_sharing.h"
#include "css_text.h"
#include <litehtml/document_container.h>
#include <litehtml/el_before_after.h>
#include <litehtml/render_inline_context.h>
#include <litehtml/render_text.h>
#include <litehtml/utf8_strings.h>
#include <algorithm>
#include <cstdlib>
#include <string_view>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace litehtml {
struct marker_context::data {
    std::string text;
    uint_ptr font = 0;
    web_color color;
    pixel_t advance{}, width{}, height{}, ascent{};
    bool shape = false;
};

struct text_pseudo_styles {
    cascaded_style line, letter, prefix, suffix;
    std::unique_ptr<marker_context::data> marker;
};

void html_tag::apply_text_rule(const css_selector& selector) {
    const auto& name = _s(selector.m_right.m_attrs.back().name);
    auto doc = get_document();
    if(name == "marker") {
        doc->has_marker_pseudos = true;
        return;
    }
    auto& styles = extra().typography;
    if(!styles) styles = std::make_shared<text_pseudo_styles>();
    auto& rule = name == "first-line" ? styles->line : name == "prefix" ? styles->prefix :
                 name == "suffix" ? styles->suffix : styles->letter;
    doc->has_text_pseudos = true;
    if(doc->sharing) doc->sharing->combine(rule, *selector.m_style);
    else rule.combine(*selector.m_style);
}

namespace {
bool text_property(string_id id) {
    if(is_one_of(id, _color_, _background_color_, _line_height_, _text_shadow_, _text_transform_,
                 text_id(TextOption::fill_color))) return true;
    const auto& name = _s(id);
    return name.compare(0, 2, "--") == 0 || name.compare(0, 5, "font-") == 0 ||
           name.compare(0, 16, "text-decoration-") == 0 || name.compare(0, 15, "text-underline-") == 0 ||
           is_one_of(name, "letter-spacing", "word-spacing", "all");
}

bool punctuation(char32_t c) {
    if(c < 128) return c && std::string_view("!\"#%&'()*,./:;?@[\\]{}").find(static_cast<char>(c)) != std::string_view::npos;
    // Dashes and connector punctuation do not form part of the initial.
    if(c > 0xffff || (c >= 0x2010 && c <= 0x2015) || c == 0x203f || c == 0x2040) return false;
    const wchar_t value = static_cast<wchar_t>(c);
    WORD category = 0;
    return GetStringTypeW(CT_CTYPE1, &value, 1, &category) && (category & C1_PUNCT);
}

bool first_in_flow(const render_item& child, const render_item& parent) {
    if(!child.src_el()->in_normal_flow() || child.src_el()->is_float() ||
       !is_one_of(child.css().get_display(), display_block, display_list_item)) return false;
    for(const auto& sibling : parent.children()) {
        if(sibling.get() == &child) return true;
        if(sibling->src_el()->in_normal_flow() && !sibling->src_el()->is_float() &&
           !sibling->src_el()->is_white_space()) break;
    }
    return false;
}
}

void marker_context::compute(html_tag& host) {
    if(host.m_extra && host.m_extra->typography) host.m_extra->typography->marker.reset();
    const auto generator = host.tag() == __tag_before_ ? _before_ : host.tag() == __tag_after_ ? _after_ : empty_id;
    const auto parent = host.parent();
    const auto* origin = generator == empty_id ? &host : dynamic_cast<const html_tag*>(parent.get());
    if(!origin) return;
    const auto doc = host.get_document();
    std::shared_ptr<el_before> marker;
    // Reading the existing match list after computing display avoids allocating
    // extra styles on every element for a universal ::marker selector.
    for(const auto& rule : origin->m_used_styles.read()) {
        if(!rule.m_used) continue;
        const auto& attrs = rule.m_selector->m_right.m_attrs;
        if(attrs.empty() || attrs.back().type != select_pseudo_element || _s(attrs.back().name) != "marker") continue;
        const auto source = attrs.size() > 1 && attrs[attrs.size()-2].type == select_pseudo_element
            ? attrs[attrs.size()-2].name : empty_id;
        if(source != generator) continue;
        if(!marker) {
            marker = std::make_shared<el_before>(doc);
            marker->parent(host.shared_from_this());
        }
        marker->m_style.write().combine(*rule.m_selector->m_style, [](string_id id) {
            return id == _content_ || (text_property(id) && id != _background_color_);
        });
    }
    if(!marker) return;
    marker->compute_styles(false);
    const auto& css = marker->css();
    const auto& content = marker->m_style.get_property(_content_);
    const auto* value = content.is<std::string>() ? &content.get<std::string>() : nullptr;
    const auto keyword = value && value->size() <= 6 ? lowcase(*value) : std::string();
    const bool custom = value && keyword != "normal";
    if(!custom && host.css().marker_size().width > 0_px) return; // list-style-image
    auto& styles = host.extra().typography;
    if(!styles) styles = std::make_shared<text_pseudo_styles>();
    styles->marker = std::make_unique<data>();
    auto& result = *styles->marker;
    result.font = css.get_font();
    if(!result.font) return;
    const auto kind = host.css().get_list_style_type();
    if(!custom && kind < list_style_type_armenian) {
        if(kind == list_style_type_none) return;
        result.shape = true;
        result.color = css.get_color();
        result.advance = css.get_font_size();
        result.width = result.height = result.advance / 3_px;
        return;
    }
    result.color = css.get_text_fill_color();
    if(custom && (keyword == "none" || value->size() > 65536)) return;
    const auto index = [&] {
        if(!parent) return 1;
        const bool reversed = parent->get_attr("reversed") != nullptr;
        int n = 1;
        if(auto start = parent->get_attr("start")) n = std::atoi(start);
        else if(reversed) n = static_cast<int>(std::count_if(parent->children().begin(), parent->children().end(),
            [](const auto& sibling) { return sibling->tag() == _li_; }));
        for(const auto& child : parent->children()) {
            if(child->css().get_display() != display_list_item) continue;
            if(auto ordinal = child->get_attr("value")) n = std::atoi(ordinal);
            if(child.get() == &host) break;
            if(reversed) { if(n > INT_MIN) --n; }
            else if(n < INT_MAX) ++n;
        }
        return n;
    };
    if(custom) {
        int depth = 0;
        if(value->find("list-item") != std::string::npos) marker->reset_counter(_id("list-item"),index());
        marker->parse_content(*value,depth,marker->get_quotes());
        marker->get_text(result.text);
    } else {
        const int n = index();
        result.text = host.get_list_marker_text(n);
        if(result.text.empty()) result.text = std::to_string(n);
        result.text += ". ";
    }
    if(result.text.empty()) return;
    if(const auto transform = css.get_text_transform()) {
        if(transform >= text_transform_math) transform_math_text(result.text,transform);
        else doc->container()->transform_text(result.text,transform);
    }
    result.width = result.advance = doc->container()->text_width(result.text.c_str(),result.font);
    result.ascent = css.get_font_metrics().ascent;
    result.height = css.get_font_metrics().height;
}

const marker_context::data* marker_context::get(const element& host) {
    const auto* tag = dynamic_cast<const html_tag*>(&host);
    return tag && tag->m_extra && tag->m_extra->typography ? tag->m_extra->typography->marker.get() : nullptr;
}

pixel_t marker_context::advance(const element& host) {
    if(host.css().get_display() != display_list_item) return 0_px;
    if(auto marker = get(host)) return marker->advance;
    return host.css().marker_width();
}

bool marker_context::at_right(const element& host) {
    return host.css().get_direction() == css_direction_rtl && get(host);
}

position marker_context::bounds(const element& host, const position& origin, render_item& box) {
    const auto marker = get(host);
    const auto& css = host.css();
    const auto width = advance(host);
    if(width <= 0_px) return {};
    const bool outside = css.get_list_style_position() == list_style_position_outside;
    auto x = outside ? origin.x - box.get_paddings().left - box.get_borders().left - width : origin.x;
    if(css.get_direction() == css_direction_rtl && marker)
        x = outside ? origin.right() + box.get_paddings().right + box.get_borders().right + width - marker->width
                    : origin.right() - marker->width;
    if(!marker) {
        const auto image = css.marker_size();
        if(image.width > 0_px && image.height > 0_px)
            return {x,origin.y + std::max(0_px,(css.line_height().computed_value - image.height) / 2_px),image.width,image.height};
        if(css.get_list_style_type() < list_style_type_armenian) {
            const auto dimension = css.get_font_size() / 3_px;
            return {x,origin.y + (css.line_height().computed_value - dimension) / 2_px,dimension,dimension};
        }
        return {x,origin.y,width,css.line_height().computed_value};
    }
    const auto y = marker->shape ? origin.y + (css.line_height().computed_value - marker->height) / 2_px :
        origin.y + box.get_first_baseline() - box.content_offset_top() - marker->ascent;
    return {x,y,marker->width,marker->height};
}

bool marker_context::paint(const element& host, uint_ptr hdc, const position& origin, const clipping* clip, render_item& box) {
    const auto marker = get(host);
    if(!marker) return false;
    if(marker->advance <= 0_px || !marker->color.alpha) return true;
    auto rect = bounds(host,origin,box);
    rect.round();
    const auto doc = host.get_document();
    if(marker->shape) {
        list_marker shape{};
        shape.marker_type = host.css().get_list_style_type();
        shape.pos = rect;
        shape.color = marker->color;
        shape.font = marker->font;
        doc->container()->draw_list_marker(hdc,shape,clip);
    } else doc->container()->draw_text(hdc,marker->text.c_str(),marker->font,marker->color,rect,clip);
    return true;
}

text_pseudo_context::text_pseudo_context(render_item_inline_context& root) : box(root) {
    if(!box.src_el()->get_document()->has_text_pseudos) return;
    // The first formatted line can belong to a nested block or to an
    // anonymous wrapper generated around a run of mixed inline content.
    for(auto* block = static_cast<render_item*>(&box); block; ) {
        if(!is_one_of(block->css().get_display(), display_block, display_list_item, display_inline_block,
                      display_table_cell, display_table_caption)) break;
        const auto* tag = dynamic_cast<const html_tag*>(block->src_el().get());
        if(tag && tag->m_extra && tag->m_extra->typography) {
            const auto& styles = *tag->m_extra->typography;
            if(!line && styles.line.storage()) line = tag;
            if(!letter && (styles.letter.storage() || styles.prefix.storage() || styles.suffix.storage())) letter = tag;
        }
        const auto parent = block->parent();
        if(!parent || (line && letter) || !first_in_flow(*block, *parent)) break;
        block = parent.get();
    }
}

bool text_pseudo_context::place(const std::shared_ptr<render_item>& item, const containing_block_context& size,
                                formatting_context* flow) {
    const auto& source = item->src_el();
    if(source->is_float()) return false;
    if(box.m_line_count > 1 || source->is_break()) {
        line = letter = nullptr;
        return false;
    }
    if(!source->is_text()) {
        letter = nullptr;
        return false;
    }
    const auto* rendered = source->rendered_text();
    if(!rendered || rendered->empty()) return false;
    if(source->is_space()) {
        if(seen_letter) letter = nullptr;
        if(!line) return false;
    }
    const auto doc = source->get_document();
    const auto owner = source->parent();
    if(!owner) return false;
    const auto compute = [&](const cascaded_style& rule, const element::ptr& parent, const html_tag* origin) {
        auto node = std::make_shared<html_tag>(doc);
        node->parent(parent);
        node->m_style.write().combine(rule.read(), [&](string_id id) {
            if(!text_property(id)) return false;
            // Inline descendants retain their own explicitly specified
            // inherited properties over those inherited from ::first-line.
            if(origin && id != _background_color_) {
                for(auto el = owner; el && el.get() != origin; el = el->parent()) {
                    const auto* tag = dynamic_cast<const html_tag*>(el.get());
                    const auto* value = tag ? tag->specified_property(id) : nullptr;
                    if(value && !value->is<inherit>()) return false;
                }
            }
            return true;
        });
        node->m_style.subst_vars(node.get());
        node->m_css = std::make_shared<css_properties>();
        node->m_css->compute(node.get(), doc);
        node->css().set_display(display_inline_text);
        return node;
    };
    if(line && previous != owner.get()) {
        line_style = compute(line->m_extra->typography->line, owner, line);
        previous = owner.get();
    }
    std::string raw;
    if(source->is_space()) raw = *rendered;
    else source->get_text(raw);
    if(raw.empty()) return false;
    const bool soft = raw.find("\u00ad") != std::string::npos;
    const auto end = static_cast<int>(raw.size());
    unsigned units = 0;
    int at = 0;
    item->children().clear();
    item->pos() = position{};
    item->skip(false);
    bool force_wrap = false;
    const auto append = [&](int begin, int stop, unsigned from, unsigned to,
                            const html_tag::ptr& style, unsigned char flags, bool hyphenated = false) {
        auto part = std::make_shared<pseudo_text_part>(source, raw.substr(begin, stop - begin), from, to);
        part->hyphenated = hyphenated;
        if(flags & 1) part->line_origin = line;
        if(flags & 2) part->letter_origin = letter;
        if(style) part->formatting = style->m_css;
        part->pseudo_flags = flags;
        const auto& format = part->run_css();
        const auto transform = format.get_text_transform();
        if(!source->is_space() && transform && !(begin && transform == text_transform_capitalize)) {
            if(transform >= text_transform_math) transform_math_text(part->value, transform);
            else doc->container()->transform_text(part->value, transform);
        }
        const auto measure = [&] {
            const auto& css = part->run_css();
            if(!soft) return doc->container()->text_width(part->value.c_str(), css.get_font());
            const auto visible = visible_word(part->value, hyphenated ? &css : nullptr);
            return doc->container()->text_width(visible.c_str(), css.get_font());
        };
        part->pos().width = measure();
        part->pos().height = format.get_font_metrics().height;
        if(force_wrap) {
            box.new_box(line_box_item(part), size, flow);
            force_wrap = false;
        } else if(style && line && box.m_line_count == 1 &&
           !box.last_line().can_hold(line_box_item(part), source->css().get_white_space(), box.m_wrap_width)) {
            // Test the candidate with first-line metrics. Once it overflows,
            // restore the normal font before positioning it on the next line.
            line = letter = nullptr;
            box.new_box(line_box_item(part), size, flow);
            part->formatting.reset();
            part->line_origin = part->letter_origin = nullptr;
            part->pseudo_flags = 0;
            part->value = raw.substr(begin, stop - begin);
            if(!begin && stop == end) part->value = *rendered;
            part->pos().width = measure();
            part->pos().height = source->css().get_font_metrics().height;
        }
        item->add_child(part);
        box.place_inline(line_box_item(part), size, flow);
    };
    if(letter && !source->is_space()) {
        const auto& rules = *letter->m_extra->typography;
        auto initial = compute(rules.letter, line ? element::ptr(line_style) : owner, nullptr);
        if(line && !initial->css().get_bg().m_color.alpha && line_style->css().get_bg().m_color.alpha)
            initial->css().set_bg(line_style->css().get_bg());
        const auto affix = [&](const cascaded_style& rule, unsigned char flags) {
            const auto from = units;
            const int begin = at;
            while(at < end) {
                int cursor = at;
                if(!punctuation(read_utf8_char(raw, cursor))) break;
                at = next_text_cluster(raw, at, units);
            }
            if(begin == at) return;
            auto style = rule.storage() ? compute(rule, initial, nullptr) : initial;
            if(!style->css().get_bg().m_color.alpha && initial->css().get_bg().m_color.alpha)
                style->css().set_bg(initial->css().get_bg());
            append(begin, at, from, units, style, flags | 3);
        };
        if(!seen_letter) {
            affix(rules.prefix, 4);
            if(at < end) {
                const int begin = at;
                const auto from = units;
                at = next_text_cluster(raw, at, units);
                append(begin, at, from, units, initial, 3);
                seen_letter = true;
            }
        }
        if(seen_letter) affix(rules.suffix, 8);
        if(at < end) letter = nullptr;
    }
    if(at < end) {
        const auto& layout = source->css().text();
        const bool anywhere = !layout.nowrap && (layout.word_break == text_layout::break_all ||
            layout.line_break == text_layout::anywhere_line || layout.overflow_wrap != text_layout::normal_wrap);
        const auto full = size.render_width.value.value() - 2 * box.css().text().line_padding;
        if(soft && !layout.nowrap && !layout.no_hyphens && end <= 65536 &&
           layout.word_break != text_layout::break_all && layout.line_break != text_layout::anywhere_line) {
            const manual_breaks breaks(raw);
            manual_breaks::point start{at, units, false};
            while(start.byte < end) {
                const auto previous = !force_wrap && box.m_line_count ? box.last_line().get_last_text_part() : nullptr;
                const auto room = !force_wrap && box.m_line_count ? box.last_line().remaining_width(box.m_wrap_width) :
                    pixel_t(full) - box.line_indent(box.m_line_count, size);
                const auto& css = line ? line_style->css() : source->css();
                const auto stop = item->children().size() >= 1023 ? breaks.points.back() :
                    breaks.fit(start, css, *doc->container(), room, previous && previous->src_el() != source);
                if(stop.byte != start.byte) {
                    append(start.byte, stop.byte, start.units, stop.units, line ? line_style : nullptr,
                           line ? 1 : 0, stop.marked);
                    start = stop;
                    if(start.byte == end) break;
                }
                force_wrap = true;
                line = letter = nullptr;
            }
            return true;
        }
        int begin = at;
        unsigned from = units;
        float width = 0;
        float remaining = box.m_line_count ? box.last_line().line_right().value() - box.last_line().right().value() : full;
        if(anywhere && layout.overflow_wrap != text_layout::normal_wrap && layout.word_break != text_layout::break_all &&
           layout.line_break != text_layout::anywhere_line && !at) remaining = full;
        while(at < end) {
            const auto before = units;
            const int next = next_text_cluster(raw, at, units);
            if(soft && raw.compare(at, next-at, "\u00ad") == 0) { at = next; continue; }
            if(anywhere && end <= 65536 && item->children().size() < 1023) {
                const auto cluster = raw.substr(at, next - at);
                auto font = line ? line_style->css().get_font() : source->css().get_font();
                float advance = doc->container()->text_width(cluster.c_str(), font).value();
                if(width + advance > remaining && (at != begin || (remaining < full && box.m_line_count &&
                   box.last_line().get_last_text_part()))) {
                    if(at != begin) append(begin, at, from, before, line ? line_style : nullptr, line ? 1 : 0);
                    // The next cluster starts a new line even if its normal
                    // font is narrow enough to fit the previous line.
                    force_wrap = true;
                    if(line) {
                        line = letter = nullptr;
                        advance = doc->container()->text_width(cluster.c_str(),source->css().get_font()).value();
                    }
                    remaining = full;
                    begin = at;
                    from = before;
                    width = 0;
                }
                width += advance;
            }
            at = next;
        }
        append(begin, end, from, units, line ? line_style : nullptr, line ? 1 : 0);
    }
    return true;
}
}
