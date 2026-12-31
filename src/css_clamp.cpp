#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_block_context.h>
#include <litehtml/render_inline_context.h>
#include <litehtml/style.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace litehtml {
namespace {
struct clamp_ids {
    string_id shorthand = _id("line-clamp"), lines = _id("max-lines"),
              marker = _id("block-ellipsis"), continuation = _id("continue");
};
const clamp_ids& ids() {
    static const clamp_ids names;
    return names;
}

bool parse_marker(const css_token& token, std::string& text) {
    const auto keyword = token.ident();
    if (is_one_of(keyword, "none", "clip", "no-ellipsis")) return true;
    if (is_one_of(keyword, "auto", "ellipsis")) text = "\u2026";
    else if (token.type == STRING && token.str().size() <= 4096) {
        text = token.str();
        for (char& ch : text) if (ch == '\n' || ch == '\r' || ch == '\f') ch = ' ';
    } else return false;
    return true;
}
} // namespace

bool style::parse_line_clamp(string_id name, const css_token_vector& tokens, bool important, bool variables) {
    const auto& id = ids();
    const bool all = name == id.shorthand;
    if (!all && !is_one_of(name, id.lines, id.marker, id.continuation)) return false;
    if (tokens.empty()) return true;
    const auto& first = tokens.front();
    const auto word = tokens.size() == 1 ? first.ident() : std::string();
    const bool wide = is_one_of(word, "inherit", "initial", "unset", "revert", "revert-layer");
    int lines = 0, discard = 0;
    std::string marker;
    if (!wide && !variables) {
        if (name == id.continuation) {
            if (!is_one_of(word, "auto", "discard")) return true;
            discard = word == "discard";
        } else if (name == id.marker) {
            if (tokens.size() != 1 || !parse_marker(first, marker)) return true;
        } else if (word != "none") {
            if (tokens.size() > (all ? 2u : 1u) || first.type != NUMBER || first.n.number_type != css_number_integer ||
                first.n.number < 1 || !std::isfinite(first.n.number)) return true;
            lines = static_cast<int>(std::min<double>(first.n.number, std::numeric_limits<int>::max()));
            discard = 1;
            if (tokens.size() == 1) marker = "\u2026";
            else if (!parse_marker(tokens[1], marker)) return true;
        }
    }
    const auto emit = [&](string_id prop, const auto& result) {
        if (!all && prop != name) return;
        if (variables) {
            property_value pending(tokens, important, true);
            if (all) pending.m_var_shorthand = name;
            add_parsed_property(prop, pending);
        } else if (word == "inherit") add_parsed_property(prop, property_value(inherit{}, important));
        else if (wide) {
            const auto reset = word == "initial" ? css_wide::initial : word == "unset" ? css_wide::unset :
                               word == "revert" ? css_wide::revert : css_wide::revert_layer;
            add_parsed_property(prop, property_value(reset, important));
        } else add_parsed_property(prop, property_value(result, important));
    };
    emit(id.lines, lines);
    emit(id.continuation, discard);
    emit(id.marker, marker);
    return true;
}

void css_properties::compute_line_limit(const html_tag& el) {
    m_limit.reset();
    const auto& id = ids();
    const auto* lines = el.specified_property(id.lines);
    const auto* discard = el.specified_property(id.continuation);
    const auto* marker = el.specified_property(id.marker);
    const auto parent = el.parent();
    const auto* inherited = parent ? parent->css().limit() : nullptr;
    if (!lines && !discard && !marker && (!inherited || !inherited->marker)) return;
    line_clamp_style data;
    if (lines && lines->is<int>()) data.lines = lines->get<int>();
    else if (inherited && lines && lines->is<inherit>()) data.lines = inherited->lines;
    if (discard && discard->is<int>()) data.discard = discard->get<int>() != 0;
    else if (inherited && discard && discard->is<inherit>()) data.discard = inherited->discard;
    if (marker && marker->is<std::string>()) {
        const auto& text = marker->get<std::string>();
        if (!text.empty()) data.marker = std::make_shared<const std::string>(text);
    } else if (inherited && (!marker || !marker->is<css_wide>() || marker->get<css_wide>() != css_wide::initial)) {
        data.marker = inherited->marker;
    }
    if (inherited && data.lines == inherited->lines && data.discard == inherited->discard && data.marker == inherited->marker)
        m_limit = parent->css().m_limit;
    else if (data.lines || data.discard || data.marker) m_limit = std::make_shared<const line_clamp_style>(std::move(data));
}

// Keep descendant geometry and hit testing in sync when a whole block is discarded.
// Stop at independently hidden children so restoring a parent preserves their state.
void render_item::propagate_skip(bool value) {
    for (const auto& child : m_children) {
        child->m_ancestor_skipped = value;
        if (!child->m_skip && !child->m_children.empty()) child->propagate_skip(value);
    }
}

// A line limit belongs to one block formatting context. Traverse only participating blocks,
// without building a second array of lines or adding marker nodes to the document.
struct clamp_layout {
    int remaining;
    render_item_inline_context* last = nullptr;
    bool truncated = false;

    static void discard_line(line_box& line) {
        for (const auto& item : line.m_items) if (!item.is_inline_part()) item.get_el()->skip(true);
        for (const auto& box : line.m_inline_boxes) {
            box.element->trim_inline_boxes(box.index);
            if (!box.index) box.element->skip(true);
        }
    }

    void visit(render_item& item, pixel_t available) {
        if (auto* text = dynamic_cast<render_item_inline_context*>(&item)) {
            auto& lines = text->m_line_boxes;
            size_t kept = 0;
            while (kept < lines.size() && remaining && lines[kept].bottom() <= available) {
                ++kept;
                --remaining;
                last = text;
            }
            if (kept == lines.size()) return;
            truncated = true;
            for (size_t i = kept; i < lines.size(); ++i) discard_line(lines[i]);
            lines.erase(lines.begin() + kept, lines.end());
            text->m_line_count = kept;
            item.pos().height = kept ? lines.back().bottom() : 0_px;
            return;
        }
        if (!dynamic_cast<render_item_block_context*>(&item)) return;
        pixel_t bottom = 0_px;
        for (const auto& child : item.children()) {
            if (!child->is_fragment_flow_box()) continue;
            const bool atomic = child->src_el()->is_block_formatting_context() || child->src_el()->is_replaced() ||
                                child->css().get_display() == display_table;
            if (truncated || !remaining || child->content_top() >= available || (atomic && child->content_bottom() > available)) {
                child->skip(true);
                truncated = true;
                continue;
            }
            if (!atomic) {
                child->ensure_layout();
                visit(*child, available - child->pos().y);
            }
            bottom = child->bottom();
        }
        if (truncated) item.pos().height = std::max(0_px, bottom);
    }

    void add_marker() const {
        if (!last || !truncated) return;
        const auto& style = last->css();
        if (!style.limit() || !style.limit()->marker || !style.get_font()) return;
        auto& line = last->m_line_boxes.back();
        const auto& marker = *style.limit()->marker;
        auto* container = last->src_el()->get_document()->container();
        const auto width = container->text_width(marker.c_str(), style.get_font());
        const auto measure = line.m_right - line.m_left;
        // The block ellipsis is an unbreakable anonymous inline. Give it the space of
        // the trailing words that would otherwise overrun the line's available width.
        const auto start = line.m_items.empty() ? line.m_left : line.m_items.front().left();
        size_t kept = 0;
        pixel_t extent = 0_px;
        for (size_t i = 0; i < line.m_items.size(); ++i) {
            const auto& part = line.m_items[i];
            if (part.right() - start + width > measure) break;
            if (part.is_inline_part() && part.get_type() != line_box_item::type_inline_end) continue;
            if (part.get_el()->src_el()->is_break() || part.get_el()->src_el()->is_white_space()) continue;
            kept = i + 1;
            extent = part.right() - start;
        }
        for (size_t i = kept; i < line.m_items.size(); ++i)
            if (!line.m_items[i].is_inline_part()) line.m_items[i].get_el()->skip(true);
        const bool rtl = style.get_direction() == css_direction_rtl;
        const auto align = style.line_alignment(true);
        const auto spare = std::max(0_px, measure - extent - width);
        const auto inset = align == text_align_right ? spare : align == text_align_center ? spare / 2_px : 0_px;
        const auto dx = line.m_left + inset + (rtl ? width : 0_px) - start;
        for (size_t i = 0; i < kept; ++i) line.m_items[i].shift(dx, 0_px);
        for (const auto& record : line.m_inline_boxes) {
            if (auto* box = record.element->inline_box_at(record.index)) {
                const auto end = start + extent + record.element->pos().x;
                if (box->x >= end) {
                    record.element->trim_inline_boxes(record.index);
                    if (!record.index) record.element->skip(true);
                } else {
                    box->width = std::min(box->width, end - box->x);
                    box->x += dx;
                }
            }
        }
        line.m_width = extent + width;
        last->m_marker_offset = inset + (rtl ? 0_px : extent);
        last->m_marker_width = width;
    }
};

void render_item_block::clamp_lines(const containing_block_context& size) {
    using context = containing_block_context;
    const int count = css().limit()->lines;
    pixel_t height = std::numeric_limits<float>::max();
    if (size.height.type != context::cbc_value_type_auto) height = size.height.value - box_sizing_height();
    if (size.max_height.type != context::cbc_value_type_none) height = std::min(height, size.max_height.value);
    if (size.min_height.type != context::cbc_value_type_none) height = std::max(height, size.min_height.value);
    if (!count && height.value() == std::numeric_limits<float>::max()) return;
    clamp_layout flow{count ? count : std::numeric_limits<int>::max()};
    flow.visit(*this, std::max(0_px, height));
    flow.add_marker();
}

void render_item_inline_context::draw_block_ellipsis(uint_ptr hdc, const position& origin, const clipping* clip) const {
    if (m_marker_offset < 0_px || m_line_boxes.empty()) return;
    const auto& line = m_line_boxes.back();
    const auto& fm = css().get_font_metrics();
    const position box{origin.x + line.left() + m_marker_offset,
                       origin.y + line.bottom() - line.baseline() - fm.height + fm.base_line(), m_marker_width, fm.height};
    src_el()->get_document()->container()->draw_text(hdc, css().limit()->marker->c_str(), css().get_font(),
                                                     css().get_text_fill_color(), box, clip);
}
} // namespace litehtml

