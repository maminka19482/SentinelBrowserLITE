#include "css_mathml.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_block.h>
#include <litehtml/style.h>
#include <litehtml/utf8_strings.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace litehtml {
// Install the MathML user-agent rules only when Gumbo encountered that namespace.
const char math_styles[] = R"css(
math { display:inline math; math-style:compact; math-depth:0; math-shift:normal;
       font-family:math; font-style:normal; font-weight:normal; line-height:1.2;
       letter-spacing:normal; word-spacing:normal; text-indent:0; text-align:center; white-space:nowrap }
math[display="block" i] { display:block math; math-style:normal }
math * { display:block math; font-size:math }
math mi { text-transform:math-auto }
math mi[mathvariant="normal" i] { text-transform:none }
math mphantom { visibility:hidden }
math merror { border:1px solid red; background:lightyellow }
math mfrac { padding-inline:1px }
math mfrac > * { math-depth:auto-add; math-style:compact }
math mfrac > :nth-child(2), math msub > :nth-child(2), math msubsup > :nth-child(2) { math-shift:compact }
math msub > :not(:first-child), math msup > :not(:first-child), math msubsup > :not(:first-child) {
    math-depth:add(1); math-style:compact
}
math mtable { display:inline-table; math-style:compact }
math mtr { display:table-row }
math mtd { display:table-cell; padding:.5ex .4em; text-align:center }
math semantics > :not(:first-child), math maction > :not(:first-child) { display:none }
)css";

namespace {
struct math_names {
    string_id style = _id("math-style"), shift = _id("math-shift"), depth = _id("math-depth");
};
const math_names& names() {
    static const math_names data;
    return data;
}
int depth_limit(double value) {
    return static_cast<int>(std::clamp(value, double(std::numeric_limits<int>::min()), double(std::numeric_limits<int>::max())));
}
} // namespace

bool style::parse_math_property(string_id name, const css_token_vector& tokens, bool important, bool variables) {
    const auto& ids = names();
    if (!is_one_of(name, ids.depth, ids.style, ids.shift)) return false;
    if (variables) {
        add_parsed_property(name, property_value(tokens, important, true));
        return true;
    }
    if (tokens.size() != 1) return true;
    const auto& first = tokens.front();
    const auto word = first.ident();
    if (name != ids.depth) {
        if (is_one_of(word, "normal", "compact")) add_parsed_property(name, property_value(int(word == "compact"), important));
    } else if (word == "auto-add") {
        // The empty relative list denotes the context-sensitive increment.
        add_parsed_property(name, property_value(int_vector{}, important));
    } else {
        const bool relative = first.type == CV_FUNCTION && equal_i(first.name(), "add");
        const css_token* number = &first;
        if (relative) {
            number = nullptr;
            for (const auto& part : first.value) {
                if (part.type == WHITESPACE) continue;
                if (number) return true;
                number = &part;
            }
        }
        if (!number || number->type != NUMBER || number->n.number_type != css_number_integer ||
            !std::isfinite(number->n.number)) return true;
        const int n = depth_limit(number->n.number);
        if (relative) add_parsed_property(name, property_value(int_vector{n}, important));
        else add_parsed_property(name, property_value(n, important));
    }
    return true;
}

void css_properties::compute_math(const html_tag& el) {
    const auto& ids = names();
    const auto parent = el.parent();
    const auto* inherited = parent ? &parent->css() : nullptr;
    const auto initial = [](const property_value* value) {
        return value && value->is<css_wide>() && value->get<css_wide>() == css_wide::initial;
    };
    const auto compact = [&](string_id prop, bool fallback) {
        const auto* value = el.specified_property(prop);
        return value && value->is<int>() ? value->get<int>() != 0 : !initial(value) && fallback;
    };
    m_math_compact = compact(ids.style, inherited && inherited->m_math_compact);
    m_math_cramped = compact(ids.shift, inherited && inherited->m_math_cramped);
    const auto* depth = el.specified_property(ids.depth);
    m_math_depth = inherited && !initial(depth) ? inherited->m_math_depth : 0;
    if (depth && depth->is<int>()) m_math_depth = depth->get<int>();
    else if (depth && depth->is<int_vector>()) {
        const auto& relative = depth->get<int_vector>();
        const int offset = relative.empty() ? int(inherited && inherited->m_math_compact) : relative.front();
        m_math_depth = depth_limit(double(m_math_depth) + offset);
    }
    m_math_layout = false;
    if (!is_one_of(m_display, display_math, display_inline_math)) return;
    const bool in_line = m_display == display_inline_math;
    if (!el.is_mathml()) {
        m_display = in_line ? display_inline : display_block;
        return;
    }
    const auto& tag = _s(el.tag());
    if (tag == "mtable") m_display = in_line ? display_inline_table : display_table;
    else if (tag == "mtr") m_display = display_table_row;
    else if (tag == "mtd") m_display = display_table_cell;
    else {
        m_math_layout = true;
        // Row operands act as atomic inline boxes in their parent's math context.
        m_display = in_line || (inherited && inherited->m_math_layout) ? display_inline_block : display_block;
    }
}

pixel_t css_properties::math_size(const element* parent, pixel_t inherited) const {
    // MathML Core §4.5. Use the font's MATH constants at the first two script
    // levels, and the geometric fallback beyond them or for a non-math font.
    const int previous = parent ? parent->css().m_math_depth : 0;
    if (previous == m_math_depth || inherited == 0_px) return inherited;
    const int low = std::min(previous, m_math_depth), high = std::max(previous, m_math_depth);
    double levels = double(high) - low, scale = 1;
    if (parent) {
        const auto& fm = parent->css().get_font_metrics();
        if (fm.math_script && fm.math_script_script) {
            if (low <= 0 && high >= 2) { scale = fm.math_script_script / 100.; levels -= 2; }
            else if (low == 1) { scale = double(fm.math_script_script) / fm.math_script; --levels; }
            else if (high == 1) { scale = fm.math_script / 100.; --levels; }
        }
    }
    scale *= std::pow(.71, std::min(256., levels));
    const double size = inherited.value() * (previous > m_math_depth ? 1. / scale : scale);
    return static_cast<float>(std::clamp(size, 0., double(css_length::max_math_pixels)));
}

namespace {
// Unicode Mathematical Alphanumeric Symbols and Arabic Mathematical Alphabetic
// Symbols. A zero base leaves that alphabet unchanged. Arabic blocks have holes,
// so record the assigned offsets as a bit set indexed in Abjad order.
struct alphabet {
    std::string_view name;
    char32_t latin, greek = 0, digit = 0, arabic = 0;
    unsigned assigned = 0;
};
constexpr alphabet alphabets[] = {
    {"math-auto", 0x1d434, 0x1d6e2},
    {"math-bold", 0x1d400, 0x1d6a8, 0x1d7ce},
    {"math-italic", 0x1d434, 0x1d6e2},
    {"math-bold-italic", 0x1d468, 0x1d71c},
    {"math-script", 0x1d49c}, {"math-bold-script", 0x1d4d0}, {"math-fraktur", 0x1d504},
    {"math-double-struck", 0x1d538, 0, 0x1d7d8, 0x1eea0, 0x0ffffbee},
    {"math-bold-fraktur", 0x1d56c}, {"math-sans-serif", 0x1d5a0, 0, 0x1d7e2},
    {"math-bold-sans-serif", 0x1d5d4, 0x1d756, 0x1d7ec},
    {"math-sans-serif-italic", 0x1d608}, {"math-sans-serif-bold-italic", 0x1d63c, 0x1d790},
    {"math-monospace", 0x1d670, 0, 0x1d7f6},
    {"math-initial", 0, 0, 0, 0x1ee20, 0x0af7fe96}, {"math-tailed", 0, 0, 0, 0x1ee40, 0xaa96ea84},
    {"math-stretched", 0, 0, 0, 0x1ee60, 0x5ef7f796}, {"math-looped", 0, 0, 0, 0x1ee80, 0x0ffffbff}
};
static_assert(std::size(alphabets) * text_transform_math == text_transform_math_last);

char32_t map_symbol(char32_t c, const alphabet& set) {
    if (set.latin && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
        const char32_t result = set.latin + (c < 'a' ? c - 'A' : 26 + c - 'a');
        // The pre-existing letterlike symbols were excluded from the SMP blocks.
        switch (result) {
        case 0x1d455: return 0x210e;
        case 0x1d49d: return 0x212c; case 0x1d4a0: return 0x2130; case 0x1d4a1: return 0x2131;
        case 0x1d4a3: return 0x210b; case 0x1d4a4: return 0x2110; case 0x1d4a7: return 0x2112;
        case 0x1d4a8: return 0x2133; case 0x1d4ad: return 0x211b; case 0x1d4ba: return 0x212f;
        case 0x1d4bc: return 0x210a; case 0x1d4c4: return 0x2134;
        case 0x1d506: return 0x212d; case 0x1d50b: return 0x210c; case 0x1d50c: return 0x2111;
        case 0x1d515: return 0x211c; case 0x1d51d: return 0x2128;
        case 0x1d53a: return 0x2102; case 0x1d53f: return 0x210d; case 0x1d545: return 0x2115;
        case 0x1d547: return 0x2119; case 0x1d548: return 0x211a; case 0x1d549: return 0x211d;
        case 0x1d551: return 0x2124;
        default: return result;
        }
    }
    if (set.digit && c >= '0' && c <= '9') return set.digit + c - '0';
    if (set.greek) {
        if (c >= 0x391 && c <= 0x3a9 && c != 0x3a2) return set.greek + c - 0x391;
        if (c >= 0x3b1 && c <= 0x3c9) return set.greek + 26 + c - 0x3b1;
        if (c == 0x3f4) return set.greek + 17;
        if (c == 0x2207) return set.greek + 25;
        constexpr std::u32string_view variants = U"∂ϵϑϰϕϱϖ";
        if (const auto i = variants.find(c); i != variants.npos) return set.greek + 51 + static_cast<char32_t>(i);
    }
    if (set.latin == 0x1d434) {
        if (c == 0x131) return 0x1d6a4;
        if (c == 0x237) return 0x1d6a5;
    } else if (set.latin == 0x1d400) {
        if (c == 0x3dc) return 0x1d7ca;
        if (c == 0x3dd) return 0x1d7cb;
    } else if (set.latin == 0x1d538) {
        constexpr std::u32string_view extra = U"πγΓΠ∑";
        if (const auto i = extra.find(c); i != extra.npos) return 0x213c + static_cast<char32_t>(i);
    }
    if (set.arabic) {
        constexpr std::u32string_view abjad = U"ابجدهوزحطيكلمنسعفصقرشتثخذضظغٮںڡٯ";
        static_assert(abjad.size() == 32);
        const auto i = abjad.find(c);
        if (i != abjad.npos && (set.assigned & (1u << i))) return set.arabic + static_cast<char32_t>(i);
    }
    return c;
}
} // namespace

int math_transform_keyword(std::string_view keyword) {
    if (keyword.substr(0, 5) != "math-") return 0;
    for (int i = 0; i < int(std::size(alphabets)); ++i)
        if (keyword == alphabets[i].name) return (i + 1) * text_transform_math;
    return 0;
}

void transform_math_text(std::string& text, int transform) {
    if (transform < text_transform_math || transform > text_transform_math_last) return;
    const auto& set = alphabets[transform / text_transform_math - 1];
    std::string result;
    for (int i = 0; i < int(text.size());) {
        const auto c = read_utf8_char(text, i);
        if (transform == text_transform_math && i != int(text.size())) return;
        append_char(result, map_symbol(c, set));
    }
    text = std::move(result);
}

namespace {
class math_box final : public render_item_block {
public:
    enum kind { fraction, subscript, superscript, both };
    math_box(const element::ptr& source, kind type) : render_item_block(source), type(type) {}
    std::shared_ptr<render_item> clone() override { return std::make_shared<math_box>(src_el(), type); }
    pixel_t get_first_baseline() override { ensure_layout(); return baseline + content_offset_top(); }
    pixel_t get_last_baseline() override { return get_first_baseline(); }
    bool has_in_flow_line_boxes() const override { return true; }
    std::optional<pixel_t> get_first_in_flow_baseline() override { return get_first_baseline(); }

    void draw_gap_rules(uint_ptr dc, pixel_t x, pixel_t y, const position*, const clipping* clip) const override {
        if (type != fraction || rule.height <= 0_px) return;
        background_layer layer;
        layer.border_box = rule;
        layer.border_box.x += x;
        layer.border_box.y += y;
        layer.clip_box = layer.origin_box = layer.border_box;
        layer.repeat = background_repeat_no_repeat;
        src_el()->get_document()->container()->draw_solid_fill(dc, layer, css().get_color(), clip);
    }

private:
    const kind type;
    pixel_t baseline = 0_px;
    position rule;

    void calc_intrinsic_size() override {
        const auto& base = m_children.front()->get_intrinsic_max_size();
        size script = m_children[1]->get_intrinsic_max_size();
        if (type == both) {
            const auto& upper = m_children[2]->get_intrinsic_max_size();
            script.width = std::max(script.width, upper.width);
            script.height += upper.height;
        }
        const auto width = type == fraction ? std::max(base.width, script.width) : base.width + script.width;
        m_intrinsic_max_size = size(width + content_offset_width(), base.height + script.height + content_offset_height());
        m_intrinsic_min_size = m_intrinsic_max_size;
    }

    pixel_t _render_content(pixel_t, pixel_t, bool, const containing_block_context& context, formatting_context*) override {
        for (const auto& child : m_children) {
            auto available = context;
            if (child->css().get_width().is_auto_or_none())
                available.width.value = available.render_width.value = child->get_intrinsic_max_size().width;
            child->render(0_px, 0_px, available, nullptr);
        }
        auto& base = *m_children.front();
        auto& script = *m_children[1];
        const auto em = css().get_font_size();
        pixel_t width;
        if (type == fraction) {
            const auto gap = em * (css().math_compact() ? .08f : .2f);
            const auto line = std::max(1_px, pixel_t(std::round(em.value() / 20.f)));
            width = std::max(base.width(), script.width());
            base.pos().x += (width - base.width()) / 2_px;
            script.pos().x += (width - script.width()) / 2_px;
            rule = position(0_px, base.height() + gap, width, line);
            const auto lower = rule.bottom() + gap;
            script.pos().y += lower;
            m_pos.height = lower + script.height();
            baseline = rule.y + line / 2_px + css().get_font_metrics().x_height / 2_px;
        } else {
            const bool rtl = css().get_direction() == css_direction_rtl;
            const auto lower = type == superscript ? nullptr : &script;
            const auto upper = type == subscript ? nullptr : m_children.back().get();
            const auto base_line = base.get_last_baseline();
            const auto above = em * (css().math_cramped() ? .32f : .44f);
            const auto below = em * .23f;
            auto upper_top = upper ? base_line - above - upper->get_last_baseline() : 0_px;
            auto lower_top = lower ? base_line + below - lower->get_last_baseline() : 0_px;
            if (upper && lower) {
                const auto overlap = upper_top + upper->height() + em * .08f - lower_top;
                if (overlap > 0_px) { upper_top -= overlap / 2_px; lower_top += overlap / 2_px; }
            }
            const auto top = std::min({0_px, upper_top, lower_top});
            const auto column = std::max(upper ? upper->width() : 0_px, lower ? lower->width() : 0_px);
            width = base.width() + column;
            base.pos().y -= top;
            if (rtl) base.pos().x += column;
            m_pos.height = base.height() - top;
            baseline = base_line - top;
            const auto place = [&](render_item* item, pixel_t offset) {
                if (!item) return;
                item->pos().x += rtl ? column - item->width() : base.width();
                item->pos().y += offset - top;
                m_pos.height = std::max(m_pos.height, offset - top + item->height());
            };
            place(lower, lower_top);
            place(upper, upper_top);
        }
        m_pos.width = context.render_width;
        if (css().get_display() == display_block && m_pos.width > width) {
            const auto start = (m_pos.width - width) / 2_px;
            for (const auto& child : m_children) child->pos().x += start;
            rule.x += start;
        }
        return width;
    }
};
} // namespace

std::shared_ptr<render_item> init_math_layout(render_item_block& source) {
    const auto& tag = _s(source.src_el()->tag());
    math_box::kind type;
    if (tag == "mfrac") type = math_box::fraction;
    else if (tag == "msup") type = math_box::superscript;
    else if (tag == "msub") type = math_box::subscript;
    else if (tag == "msubsup") type = math_box::both;
    else return nullptr;
    // Malformed operands fall back to row layout. Indentation between tags
    // does not participate in script counting or intrinsic-size measurement.
    size_t count = 0;
    for (const auto& item : source.children()) {
        if (item->src_el()->is_white_space()) continue;
        if (!item->src_el()->is_inline_box() || !item->src_el()->in_normal_flow()) return nullptr;
        ++count;
    }
    if (count != (type == math_box::both ? 3 : 2)) return nullptr;
    auto result = std::make_shared<math_box>(source.src_el(), type);
    result->parent(source.parent());
    for (const auto& item : source.children()) if (!item->src_el()->is_white_space()) result->add_child(item);
    return result->render_item::init();
}
} // namespace litehtml

