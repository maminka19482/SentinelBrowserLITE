#include <litehtml/document_container.h>
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_grid.h>
#include <litehtml/render_multicol.h>
#include <litehtml/style.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace litehtml {
// Share the renderer's grammar for a single rule with the border shorthands.
bool parse_border_width(const css_token&, css_length&);
bool parse_border_helper(const css_token_vector&, document_container*, css_length&, border_style&, web_color&);

namespace {
enum class component { width, style, color, breaks, inset, all, order };
enum class gap_break { normal, none, intersection, spanning };
struct properties { string_id width, style, color, breaks, inset; };
const properties& ids(bool columns) {
    static const properties col{_column_rule_width_, _column_rule_style_, _column_rule_color_,
                                _id("column-rule-break"), _id("column-rule-inset")};
    static const properties row{_id("row-rule-width"), _id("row-rule-style"), _id("row-rule-color"),
                                _id("row-rule-break"), _id("row-rule-inset")};
    return columns ? col : row;
}
struct group {
    // Final index in the fixed part of the list, excluding the automatic group.
    size_t end = 0;
    std::vector<css_border> entries;
};
bool repeats(const css_token& t) { return t.type == CV_FUNCTION && equal_i(t.name(), "repeat"); }

// Longhands also accept the space-separated lists from the first published draft.
bool parse_entries(const css_token_vector& tokens, size_t first, size_t end, component part,
                   document_container* container, group& out) {
    if (first == end) return false;
    while (first < end) {
        auto& value = out.entries.emplace_back();
        const auto& token = tokens[first++];
        switch (part) {
        case component::width:
            if (!parse_border_width(token, value.width)) return false;
            break;
        case component::style:
            if (!parse_keyword(token, value.style, border_style_strings)) return false;
            break;
        case component::color:
            if (!parse_color(token, value.color, container)) return false;
            break;
        case component::all: {
            size_t begin = first - 1;
            if (token.type == COMMA) return false;
            while (first < end && tokens[first].type != COMMA) ++first;
            if (first - begin > 3 || !parse_border_helper({tokens.begin() + begin, tokens.begin() + first}, container,
                                                          value.width, value.style, value.color)) return false;
            break;
        }
        default: return false;
        }
        if (first < end && tokens[first].type == COMMA && ++first == end) return false;
    }
    return true;
}
} // namespace

struct gap_pattern {
    std::vector<group> fixed;
    group automatic;
    size_t total = 0;

    bool parse(const css_token_vector& tokens, component part, document_container* container) {
        // Never expand a repeat count into copies. Even a very large integer only needs one entry.
        for (size_t i = 0; i < tokens.size();) {
            if (repeats(tokens[i])) {
                const auto& args = tokens[i++].value;
                if (args.size() < 3 || args[1].type != COMMA) return false;
                const auto& times = args.front();
                if (times.ident() == "auto") {
                    if (!automatic.entries.empty() || !parse_entries(args, 2, args.size(), part, container, automatic)) return false;
                    automatic.end = total;
                    if (i < tokens.size() && tokens[i].type == COMMA && ++i == tokens.size()) return false;
                    continue;
                }
                if (times.type != NUMBER || times.n.number_type != css_number_integer || times.n.number < 1 ||
                    !std::isfinite(times.n.number)) return false;
                auto& g = fixed.emplace_back();
                if (!parse_entries(args, 2, args.size(), part, container, g)) return false;
                // Saturate at a length beyond the maximum number of addressable tracks or children.
                const double count = double(times.n.number) * g.entries.size() + total;
                total = g.end = size_t(std::min(count, double(std::numeric_limits<int>::max())));
                if (i < tokens.size() && tokens[i].type == COMMA && ++i == tokens.size()) return false;
            } else {
                const size_t begin = i;
                while (i < tokens.size() && !repeats(tokens[i])) ++i;
                auto end = i;
                if (i < tokens.size() && tokens[i - 1].type == COMMA) --end;
                auto& g = fixed.emplace_back();
                if (!parse_entries(tokens, begin, end, part, container, g)) return false;
                total += g.entries.size();
                g.end = total;
            }
        }
        return total || !automatic.entries.empty();
    }

    const css_border& at(size_t index, size_t count) const {
        if (automatic.entries.empty()) index %= total;
        else if (index >= automatic.end && count > total) {
            const auto room = count - total;
            if (index - automatic.end < room) return automatic.entries[(index - automatic.end) % automatic.entries.size()];
            index -= room;
        }
        auto it = std::upper_bound(fixed.begin(), fixed.end(), index, [](size_t i, const group& g) { return i < g.end; });
        auto begin = it == fixed.begin() ? 0 : (it-1)->end;
        return it->entries[(index-begin) % it->entries.size()];
    }
};

bool style::parse_gap_rule(string_id name, const css_token_vector& tokens, bool important, bool variables,
                           document_container* container) {
    std::string_view key = _s(name);
    bool columns = true, rows = true;
    if (key.substr(0, 7) == "column-") { rows = false; key.remove_prefix(7); }
    else if (key.substr(0, 4) == "row-") { columns = false; key.remove_prefix(4); }
    if (key.substr(0, 4) != "rule") return false;
    component part;
    if (key == "rule") part = component::all;
    else if (key == "rule-color") part = component::color;
    else if (key == "rule-width") part = component::width;
    else if (key == "rule-style") part = component::style;
    else if (key == "rule-break") part = component::breaks;
    else if (key == "rule-inset" || key == "rule-outset") part = component::inset;
    else if (key == "rule-paint-order" && rows && columns) part = component::order;
    else return false;
    if (tokens.empty()) return true;
    const auto word = tokens.size() == 1 ? tokens.front().ident() : std::string();
    property_value value;
    if (variables) {
        value = property_value(tokens, important, true);
        if (part == component::all || (columns && rows && part != component::order) || key == "rule-outset")
            value.m_var_shorthand = name;
    } else if (word == "inherit") value = property_value(inherit{}, important);
    else if (is_one_of(word, "initial", "unset", "revert", "revert-layer")) {
        auto marker = word == "initial" ? css_wide::initial : word == "unset" ? css_wide::unset :
                      word == "revert" ? css_wide::revert : css_wide::revert_layer;
        value = property_value(marker, important);
    } else if (part == component::breaks) {
        gap_break mode;
        if (word == "none") mode = gap_break::none;
        else if (word == "spanning-item") mode = gap_break::spanning;
        else if (word == "intersection") mode = gap_break::intersection;
        else if (word == "normal") mode = gap_break::normal;
        else return true;
        value = property_value(int(mode), important);
    } else if (part == component::order) {
        if (!is_one_of(word, "row-over-column", "column-over-row")) return true;
        value = property_value(int(word == "row-over-column"), important);
    } else if (part == component::inset) {
        // Keep the sign separate so percentages and calc() retain their original basis.
        if (tokens.size() > 2 || (key == "rule-outset" && tokens.size() != 1)) return true;
        length_vector inset(3);
        if (!inset[0].from_token(tokens.front(), f_length_percentage) ||
            !inset[1].from_token(tokens.back(), f_length_percentage)) return true;
        inset[2] = key == "rule-outset" ? 1.f : -1.f;
        value = property_value(inset, important);
    } else {
        auto pattern = std::make_shared<gap_pattern>();
        if (!pattern->parse(tokens, part, container)) return true;
        value = property_value(std::shared_ptr<const gap_pattern>(std::move(pattern)), important);
    }
    auto add = [&](const properties& axis) {
        if (part == component::width || part == component::all) add_parsed_property(axis.width, value);
        if (part == component::style || part == component::all) add_parsed_property(axis.style, value);
        if (part == component::color || part == component::all) add_parsed_property(axis.color, value);
        if (part == component::breaks) add_parsed_property(axis.breaks, value);
        if (part == component::inset) add_parsed_property(axis.inset, value);
    };
    if (part == component::order) add_parsed_property(name, value);
    else {
        if (columns) add(ids(true));
        if (rows) add(ids(false));
    }
    return true;
}

namespace {
template<class T>
const T* specified(const element* el, string_id prop) {
    while (auto* tag = dynamic_cast<const html_tag*>(el)) {
        const auto* v = tag->specified_property(prop);
        if (!v) return nullptr;
        if (!v->is<inherit>()) return v->is<T>() ? &v->get<T>() : nullptr;
        el = tag->parent().get();
    }
    return nullptr;
}
bool rows_over_columns(const element* el) {
    static const auto prop = _id("rule-paint-order");
    const auto* value = specified<int>(el, prop);
    return value && *value;
}

struct rule_axis {
    using pattern = std::shared_ptr<const gap_pattern>;
    const gap_pattern* widths = nullptr;
    const gap_pattern* styles = nullptr;
    const gap_pattern* colors = nullptr;
    const length_vector* inset = nullptr;
    gap_break mode = gap_break::normal;
    bool columns;

    rule_axis(const element* el, bool vertical) : columns(vertical) {
        const auto& props = ids(columns);
        if (const auto* list = specified<pattern>(el, props.style)) styles = list->get();
        if (!styles) return;
        if (const auto* list = specified<pattern>(el, props.width)) widths = list->get();
        if (const auto* list = specified<pattern>(el, props.color)) colors = list->get();
        if (const auto* value = specified<int>(el, props.breaks)) mode = gap_break(*value);
        inset = specified<length_vector>(el, props.inset);
    }
};

struct interval {
    pixel_t start = 0_px, end = 0_px;
    pixel_t center() const { return (start + end) / 2; }
    pixel_t size() const { return std::max(0_px, end - start); }
};

class rule_painter {
    const render_item& item;
    const rule_axis& axis;
    document& doc;
    uint_ptr dc;
    pixel_t x, y;
    const clipping* chain;
    interval along, across;
    border brush;
    pixel_t middle;

    pixel_t length(const css_length& value, pixel_t percent) const {
        const auto px = doc.to_pixels(value, item.css().get_font_metrics(), percent).value();
        const auto limit = css_length::max_math_pixels;
        return std::isfinite(px) ? pixel_t(std::clamp(px, -limit, limit)) : 0_px;
    }
    void fill(pixel_t a, pixel_t b, pixel_t low, pixel_t high, web_color color, bool dot = false) const {
        if (b <= a || high <= low) return;
        background_layer layer;
        layer.border_box = axis.columns ? position{x + low, y + a, high - low, b - a}
                                        : position{x + a, y + low, b - a, high - low};
        if (dot) {
            auto& r = layer.border_radius;
            const auto radius = std::min(high-low, b-a) / 2;
            r.top_left_x = r.top_left_y = r.top_right_x = r.top_right_y = radius;
            r.bottom_left_x = r.bottom_left_y = r.bottom_right_x = r.bottom_right_y = radius;
        }
        doc.container()->draw_solid_fill(dc, layer, color, chain);
    }
public:
    rule_painter(const render_item& owner, const rule_axis& rules, uint_ptr hdc, pixel_t origin_x, pixel_t origin_y,
                 const position* clip, const clipping* clip_chain)
        : item(owner), axis(rules), doc(*owner.src_el()->get_document()), dc(hdc),
          x(origin_x - owner.get_scroll_left()), y(origin_y - owner.get_scroll_top()), chain(clip_chain) {
        position view;
        if (clip) view = *clip;
        else doc.container()->get_viewport(view);
        along = {view.left() - x, view.right() - x};
        across = {view.top() - y, view.bottom() - y};
        if (axis.columns) std::swap(along, across);
    }
    bool select(size_t i, size_t count, pixel_t center) {
        brush.style = axis.styles->at(i, count).style;
        if (brush.style <= border_style_hidden) return false;
        brush.color = axis.colors ? axis.colors->at(i, count).color : web_color::current_color;
        if (brush.color.is_current_color) brush.color = item.css().get_color();
        if (!brush.color.alpha) return false;
        auto width = axis.widths ? length(axis.widths->at(i, count).width, 0_px) : pixel_t(border_width_medium_value);
        if (width <= 0_px) return false;
        brush.width = pixel_t(std::max(1.f, std::round(width.value())));
        middle = center;
        return center + brush.width / 2 > across.start && center - brush.width / 2 < across.end;
    }
    void line(pixel_t start, pixel_t end, pixel_t start_gap = 0_px, pixel_t end_gap = 0_px) const {
        if (axis.inset) {
            auto sign = (*axis.inset)[2].val();
            start -= length((*axis.inset)[0], start_gap) * sign;
            end += length((*axis.inset)[1], end_gap) * sign;
        }
        if (end <= start || end <= along.start || start >= along.end) return;
        auto left = middle - brush.width / 2, right = middle + brush.width / 2;
        auto color = brush.color;
        if (brush.style == border_style_dashed || brush.style == border_style_dotted) {
            const bool dots = brush.style == border_style_dotted;
            const double dash = brush.width.value() * (dots ? 1.0 : 3.0);
            const double period = 2 * dash;
            // Start at the first visible dash, retaining the phase of the unclipped line.
            auto first = std::max(0., std::floor((along.start - start).value() / period));
            auto limit = std::min(end, along.end).value();
            for (double a = start.value() + first * period; a < limit && a + period > a; a += period)
                fill(pixel_t(float(a)), std::min(end, pixel_t(float(a + dash))), left, right, color, dots);
        } else if (brush.style == border_style_double && brush.width >= 3_px) {
            auto band = pixel_t(std::round(brush.width.value() / 3));
            fill(start, end, left, left + band, color);
            fill(start, end, right - band, right, color);
        } else if (is_one_of(brush.style, border_style_ridge, border_style_groove, border_style_outset, border_style_inset)) {
            auto dark = color, light = color;
            dark.red /= 2; dark.green /= 2; dark.blue /= 2;
            light.red = (255+light.red)/2; light.green = (255+light.green)/2; light.blue = (255+light.blue)/2;
            if (brush.style == border_style_ridge || brush.style == border_style_inset) std::swap(dark, light);
            fill(start, end, left, middle, dark);
            fill(start, end, middle, right, light);
        } else fill(start, end, left, right, color);
    }
};
} // namespace

void render_item_multicol::draw_gap_rules(uint_ptr hdc, pixel_t x, pixel_t y, const position* clip, const clipping* chain) const {
    if (m_column_sets.empty()) return;
    rule_axis rules(src_el().get(), true);
    if (!rules.styles) return;
    rule_painter paint(*this, rules, hdc, x, y, clip, chain);
    const auto step = m_column_width + m_column_gap;
    for (const auto& set : m_column_sets) {
        for (int i = 1; i < set.columns; ++i) {
            if (paint.select(i-1, set.columns-1, step * i - m_column_gap / 2))
                paint.line(set.top, set.top + set.height);
        }
    }
}

void render_item_grid::draw_gap_rules(uint_ptr hdc, pixel_t x, pixel_t y, const position* clip, const clipping* chain) const {
    if (!m_positioned_columns || !m_positioned_rows) return;
    const auto* tag = src_el().get();
    const bool rtl = css().get_direction() == css_direction_rtl;
    auto draw = [&](bool columns) {
        const auto& main = columns ? *m_positioned_columns : *m_positioned_rows;
        const auto& cross = columns ? *m_positioned_rows : *m_positioned_columns;
        const auto tracks = int(main.starts.size()) - 1, perpendicular = int(cross.starts.size()) - 1;
        if (tracks < 2 || perpendicular < 1) return;
        rule_axis rules(tag, columns);
        if (!rules.styles) return;
        rule_painter paint(*this, rules, hdc, x, y, clip, chain);
        // Sweep spanning rectangles at their two edges. No grid-sized occupancy bitmap is needed.
        struct span_edge { int gap, begin, end, change; };
        std::vector<span_edge> edges;
        if (rules.mode != gap_break::none) {
            for (const auto& area : m_placed_areas) {
                const int first = (columns ? area.column_start : area.row_start) - main.first_track;
                const int last = (columns ? area.column_end : area.row_end) - main.first_track;
                if (last - first < 2) continue;
                const int begin = (columns ? area.row_start : area.column_start) - cross.first_track;
                const int end = (columns ? area.row_end : area.column_end) - cross.first_track;
                if (begin < 0 || end > perpendicular || begin >= end) continue;
                edges.push_back({first+1, begin, end, 1});
                edges.push_back({last, begin, end, -1});
            }
            std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) { return a.gap < b.gap; });
        }
        auto next = edges.begin();
        std::vector<int> covered;
        if (!edges.empty()) covered.resize(perpendicular + 1);
        for (int i = 1; i < tracks; ++i) {
            while (next != edges.end() && next->gap <= i) {
                covered[next->begin] += next->change;
                covered[next->end] -= next->change;
                ++next;
            }
            auto middle = (main.ends[i] + main.starts[i]) / 2;
            if (columns && rtl) middle = pos().width - middle;
            if (!paint.select(i-1, tracks-1, middle)) continue;
            auto segment = [&](int a, int b) {
                auto start = cross.starts[a], end = cross.ends[b];
                auto before = a == 0 ? 0_px : start - cross.ends[a];
                auto after = b == perpendicular ? 0_px : cross.starts[b] - end;
                if (!columns && rtl) paint.line(pos().width - end, pos().width - start, after, before);
                else paint.line(start, end, before, after);
            };
            if (covered.empty() && rules.mode != gap_break::intersection) {
                segment(0, perpendicular);
                continue;
            }
            int active = 0, start = 0;
            for (int j = 0; j < perpendicular; ++j) {
                if (!covered.empty()) active += covered[j];
                if (active) {
                    if (j > start) segment(start, j);
                    start = j + 1;
                } else if (rules.mode == gap_break::intersection) {
                    segment(j,j+1);
                    start = j + 1;
                }
            }
            if (start < perpendicular) segment(start, perpendicular);
        }
    };
    const bool columns_first = rows_over_columns(tag);
    draw(columns_first);
    draw(!columns_first);
}

void render_item_flex::draw_gap_rules(uint_ptr hdc, pixel_t x, pixel_t y, const position* clip, const clipping* chain) const {
    if (m_lines.empty()) return;
    const auto* tag = src_el().get();
    const bool row_flow = m_row_flow;
    const pixel_t main_size = row_flow ? pos().width : pos().height;
    auto item_gaps = [&](const placed_line& line, auto visit) {
        for (size_t index = 1; index < line.count; ++index) {
            const auto& prior = m_ordered_items[line.first + index - 1];
            const auto& item = m_ordered_items[line.first + index];
            interval space = row_flow ? interval{prior->right(), item->left()}
                                      : interval{prior->bottom(), item->top()};
            if (space.end >= space.start)
                visit(space, m_reverse_main ? line.count - 1 - index : index - 1);
        }
    };
    auto draw = [&](bool columns) {
        rule_axis rules(tag, columns);
        if (!rules.styles) return;
        rule_painter paint(*this, rules, hdc, x, y, clip, chain);
        const placed_line* previous = nullptr;
        size_t index = 0;
        for (auto current = m_lines.begin(); current != m_lines.end(); ++current) {
            const auto& line = *current;
            if (row_flow == columns) {
                // Each flex line starts a new sequence of rules along the main axis.
                auto begin = line.cross_start, end = line.cross_start + line.cross_size;
                auto next = std::next(current);
                auto before = previous ? begin - previous->cross_start - previous->cross_size : 0_px;
                auto after = next != m_lines.end() ? next->cross_start - end : 0_px;
                if (rules.mode == gap_break::none || rules.mode == gap_break::spanning) {
                    begin -= before / 2;
                    end += after / 2;
                }
                item_gaps(line, [&](interval gap, size_t i) {
                    if (paint.select(i, line.count-1, gap.center())) paint.line(begin, end, before, after);
                });
            } else if (previous) {
                interval space{previous->cross_start + previous->cross_size, line.cross_start};
                auto i = m_reverse_cross ? m_lines.size()-2-index : index;
                ++index;
                if (paint.select(i, m_lines.size()-1, space.center())) {
                    // Adjacent lines can have different item counts and differently aligned gaps.
                    if (rules.mode != gap_break::intersection) paint.line(0_px, main_size);
                    else {
                        std::vector<interval> cuts;
                        auto collect = [&](interval gap, size_t) { cuts.push_back(gap); };
                        item_gaps(*previous, collect);
                        item_gaps(line, collect);
                        std::sort(cuts.begin(), cuts.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
                        pixel_t start = 0_px, before = 0_px;
                        for (const auto& gap : cuts) {
                            if (start < gap.start) paint.line(start, gap.start, before, gap.size());
                            start = std::max(start, gap.end);
                            before = gap.size();
                        }
                        if (start < main_size) paint.line(start, main_size, before);
                    }
                }
            }
            previous = &line;
        }
    };
    const bool columns_first = rows_over_columns(tag);
    draw(columns_first);
    draw(!columns_first);
}

} // namespace litehtml
