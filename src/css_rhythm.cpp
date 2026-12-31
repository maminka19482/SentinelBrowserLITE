#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <litehtml/style.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace litehtml {
namespace {
using spacing = block_spacing;
struct spacing_ids {
    string_id all = _id("block-step"), size = _id("block-step-size"), insert = _id("block-step-insert"),
              align = _id("block-step-align"), round = _id("block-step-round"), trim = _id("margin-trim");
};
const spacing_ids& ids() {
    static const spacing_ids keys;
    return keys;
}

bool parse_trim(const css_token_vector& tokens, int& edges) {
    if (tokens.size() == 1 && tokens.front().ident() == "none") return true;
    bool axes = false;
    for (const auto& t : tokens) {
        const auto word = t.ident();
        int side = 0;
        const bool axis = word == "block" || word == "inline";
        if (edges && axis != axes) return false;
        axes = axis;
        if (word == "block") side = trim_top | trim_bottom;
        else if (word == "inline") side = trim_left | trim_right;
        else if (word == "block-start") side = trim_top;
        else if (word == "block-end") side = trim_bottom;
        else if (word == "inline-start") side = trim_left;
        else if (word == "inline-end") side = trim_right;
        else return false;
        if (edges & side) return false;
        edges |= side;
    }
    return edges != 0;
}
} // namespace

bool style::parse_block_spacing(string_id name, const css_token_vector& tokens, bool important, bool variables) {
    const auto& id = ids();
    if (!is_one_of(name, id.all, id.size, id.insert, id.align, id.round, id.trim)) return false;
    const auto word = tokens.size() == 1 ? tokens.front().ident() : std::string();
    const auto wide = is_one_of(word, "inherit", "initial", "unset", "revert", "revert-layer");
    const auto emit = [&](string_id prop, const auto& parsed) {
        if (name != prop && name != id.all) return;
        if (variables) {
            property_value value(tokens, important, true);
            if (name != prop) value.m_var_shorthand = name;
            add_parsed_property(prop, value);
        } else if (word == "inherit") add_parsed_property(prop, property_value(inherit{}, important));
        else if (wide) {
            const auto reset = word == "initial" ? css_wide::initial : word == "unset" ? css_wide::unset :
                               word == "revert" ? css_wide::revert : css_wide::revert_layer;
            add_parsed_property(prop, property_value(reset, important));
        } else add_parsed_property(prop, property_value(parsed, important));
    };
    if (name == id.trim) {
        int edges = 0;
        if (variables || wide || parse_trim(tokens, edges)) emit(name, edges);
        return true;
    }
    css_length step = css_length::predef_value();
    spacing options;
    if (!variables && !wide) {
        int seen = 0;
        for (const auto& token : tokens) {
            const auto keyword = token.ident();
            string_id prop;
            int bit;
            if (is_one_of(keyword, "margin-box", "padding-box", "content-box", "margin", "padding")) {
                // The original CSS Rhythmic Sizing draft used the shorter margin and padding names.
                prop = id.insert;
                bit = 1;
                options.insert = keyword == "content-box" ? spacing::content :
                                 is_one_of(keyword, "padding", "padding-box") ? spacing::padding : spacing::margin;
            } else if (is_one_of(keyword, "auto", "center", "start", "end")) {
                prop = id.align;
                bit = 2;
                options.align = keyword == "start" ? spacing::start : keyword == "end" ? spacing::end :
                                keyword == "center" ? spacing::center : spacing::automatic;
            } else if (is_one_of(keyword, "up", "down", "nearest")) {
                prop = id.round;
                bit = 4;
                options.round = keyword == "up" ? spacing::up : keyword == "down" ? spacing::down : spacing::nearest;
            } else {
                prop = id.size;
                bit = 8;
                if (keyword != "none" && (!step.from_token(token, f_length | f_positive) || !std::isfinite(step.val())))
                    return true;
            }
            if ((name != id.all && name != prop) || (seen & bit)) return true;
            seen |= bit;
        }
        if (!seen) return true;
    }
    emit(id.size, step);
    emit(id.insert, int(options.insert));
    emit(id.align, int(options.align));
    emit(id.round, int(options.round));
    return true;
}

void css_properties::compute_spacing(const html_tag& el, const std::shared_ptr<document>& doc) {
    const auto& id = ids();
    m_spacing = {};
    if (const auto* prop = el.specified_property(id.size)) {
        if (prop->is<inherit>() && el.parent()) m_spacing.step = el.parent()->css().spacing().step;
        else if (prop->is<css_length>() && !prop->get<css_length>().is_predefined()) {
            const auto used = doc->to_pixels(prop->get<css_length>(), m_font_metrics, 0_px);
            m_spacing.step = std::clamp(used.value(), 0.f, css_length::max_math_pixels);
        }
    }
    const auto read = [&](string_id name, auto member) {
        if (const auto* prop = el.specified_property(name)) {
            if (prop->is<inherit>() && el.parent()) m_spacing.*member = el.parent()->css().spacing().*member;
            else if (prop->is<int>()) m_spacing.*member = static_cast<std::decay_t<decltype(m_spacing.*member)>>(prop->get<int>());
        }
    };
    read(id.insert, &block_spacing::insert);
    read(id.align, &block_spacing::align);
    read(id.round, &block_spacing::round);
    read(id.trim, &block_spacing::trim);
}

void render_item::apply_block_step() {
    const auto& options = css().spacing();
    const auto step = options.step;
    const float outer = height().value();
    if (!std::isfinite(outer)) return;
    // Work with a remainder so division by tiny CSS lengths cannot overflow.
    float remainder = std::fmod(outer, step);
    if (remainder < 0) remainder += step;
    if (remainder == 0 && (outer != 0 || options.round != spacing::up)) return;
    const bool grow = options.round == spacing::up || (options.round == spacing::nearest && remainder >= step / 2);
    const pixel_t delta = grow ? step - remainder : -remainder;
    if (options.insert == spacing::content) {
        m_pos.height = std::max(0_px, m_pos.height + delta);
        return;
    }
    const bool margin = options.insert == spacing::margin;
    auto alignment = options.align;
    if (alignment == spacing::automatic && margin) {
        if (css().get_flex_align_self() == flex_align_items_start) alignment = spacing::start;
        if (css().get_flex_align_self() == flex_align_items_end) alignment = spacing::end;
    }
    pixel_t before = alignment == spacing::start ? 0_px : alignment == spacing::end ? delta : delta / 2_px;
    if (margin) {
        if (trimmed(trim_top) && trimmed(trim_bottom)) return;
        if (trimmed(trim_top)) before = 0_px;
        if (trimmed(trim_bottom)) before = delta;
        set_margin_top(margin_top() + before);
        set_margin_bottom(margin_bottom() + (delta - before));
    } else {
        // Padding never goes negative. Remove available padding on the other edge first.
        auto padding = get_paddings();
        const auto change = std::max(delta, -padding.height());
        before = std::clamp(before, -padding.top, change + padding.bottom);
        padding.top += before;
        padding.bottom += change - before;
        set_paddings(padding);
    }
    m_pos.y += before;
}

void render_item::trim_margins(int sides) {
    if (m_trimmed_margins == sides) return;
    // Intrinsic sizes include margins resolved against zero. Keep those contributions in sync
    // as wrapping or a new grid placement changes the edges an item touches.
    const auto& m = css().get_margins();
    const auto change = [&](int edge, const css_length& value) {
        return pixel_t(int(trimmed(edge)) - int((sides & edge) != 0)) * value.calc_percent(0_px);
    };
    const auto width = change(trim_left, m.left) + change(trim_right, m.right);
    const auto height = change(trim_top, m.top) + change(trim_bottom, m.bottom);
    m_intrinsic_min_size.width += width;
    m_intrinsic_max_size.width += width;
    m_intrinsic_min_size.height += height;
    m_intrinsic_max_size.height += height;
    m_trimmed_margins = static_cast<unsigned char>(sides);
    m_layout_cache.reset();
    m_layout_stale = false;
}
} // namespace litehtml
