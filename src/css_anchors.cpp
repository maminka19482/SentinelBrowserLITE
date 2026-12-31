#include "css_anchors.h"
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <litehtml/style.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace litehtml {
namespace {
constexpr auto unnamed = string_id(0);
enum class side { unspecified, left, top, right, bottom, inside, outside, start, end, self_start, self_end,
                  percentage, horizontal, vertical };
enum class axis { either, x, y, flow };
enum class zone { before, after, middle, span_before, span_after, all };
enum class order { normal, width, height };
enum visibility { valid = 1, visible = 2, no_overflow = 4 };
enum flip { block_axis = 1, inline_axis = 2, start = 4 };
struct region {
    zone range = zone::all;
    axis direction = axis::either;
    bool logical = false, self = false;
};
struct area { region x, y; bool active = false; };
struct attempt {
    area placement;
    string_id rule = unnamed;
    unsigned flips = 0;
};
bool dashed(const css_token& t) {
    return t.type == IDENT && t.name().size() > 2 && t.name().compare(0, 2, "--") == 0;
}

const property_value* specified(const element* el, string_id prop) {
    while (const auto* tag = dynamic_cast<const html_tag*>(el)) {
        const auto* value = tag->specified_property(prop);
        if (!value || !value->is<inherit>()) return value;
        el = tag->parent().get();
    }
    return nullptr;
}

template<class T>
const T* read(const element* el, string_id prop) {
    auto* value = specified(el, prop);
    return value && value->is<T>() ? &value->get<T>() : nullptr;
}

bool parse_region(std::string_view word, region& part) {
    if (word == "center") { part.range = zone::middle; return true; }
    if (word == "span-all") return true;
    const bool span = word.substr(0, 5) == "span-";
    if (span) word.remove_prefix(5);
    bool end = false;
    if (word == "left" || word == "right") {
        part.direction = axis::x;
        end = word == "right";
    } else if (word == "top" || word == "bottom") {
        part.direction = axis::y;
        end = word == "bottom";
    } else {
        part.logical = true;
        auto prefix = [&](std::string_view token) {
            if (word.substr(0, token.size()) != token) return false;
            word.remove_prefix(token.size());
            return true;
        };
        if (word.substr(0, 2) == "x-" || word.substr(0, 2) == "y-") {
            part.direction = word.front() == 'x' ? axis::x : axis::y;
            word.remove_prefix(2);
            part.self = prefix("self-");
        } else {
            part.self = prefix("self-");
            if (prefix("inline-")) part.direction = axis::x;
            else if (prefix("block-")) part.direction = axis::y;
            else part.direction = axis::flow;
        }
        if (word != "start" && word != "end") return false;
        end = word == "end";
    }
    part.range = span ? (end ? zone::span_after : zone::span_before) : (end ? zone::after : zone::before);
    return true;
}

bool parse_area(const css_token_vector& tokens, size_t begin, size_t end, area& out) {
    if (end <= begin || end - begin > 2) return false;
    region a, b;
    if (!parse_region(tokens[begin].ident(), a)) return false;
    if (end - begin == 1) {
        if (a.direction == axis::either || a.direction == axis::flow) b = a;
    } else if (!parse_region(tokens[begin + 1].ident(), b)) return false;
    if (a.direction == axis::flow || b.direction == axis::flow) {
        if (is_one_of(a.direction, axis::x, axis::y) || is_one_of(b.direction, axis::x, axis::y)) return false;
        if (a.direction == b.direction && a.self != b.self) return false;
        std::swap(a,b); // block first, then inline
    } else {
        if (a.direction == b.direction && a.direction != axis::either) return false;
        if (a.direction == axis::y || b.direction == axis::x) std::swap(a,b);
    }
    out = {a,b,true};
    return true;
}

bool parse_try(const css_token_vector& tokens, size_t begin, size_t end, attempt& choice) {
    if (end <= begin || end - begin > 4) return false;
    if (parse_area(tokens, begin, end, choice.placement)) return true;
    for (size_t i = begin; i < end; ++i) {
        if (dashed(tokens[i]) && choice.rule == unnamed) { choice.rule = _id(tokens[i].name()); continue; }
        const auto word = tokens[i].ident();
        const unsigned bit = word == "flip-block" ? block_axis : word == "flip-inline" ? inline_axis :
                             word == "flip-start" ? start : 0;
        if (!bit || (choice.flips & bit)) return false;
        choice.flips |= bit;
    }
    return true;
}

bool parse_order(const std::string& word, order& out) {
    if (word == "normal") out = order::normal;
    else if (is_one_of(word, "most-width", "most-inline-size")) out = order::width;
    else if (is_one_of(word, "most-height", "most-block-size")) out = order::height;
    else return false;
    return true;
}

bool horizontal(string_id prop) {
    return is_one_of(prop, _left_, _right_, _width_, _min_width_, _max_width_, _margin_left_, _margin_right_);
}

bool inset(string_id prop) { return is_one_of(prop, _left_, _top_, _right_, _bottom_, _inset_); }

bool margin(string_id prop) { return is_one_of(prop, _margin_left_, _margin_top_, _margin_right_, _margin_bottom_, _margin_); }
} // namespace

struct anchor_function {
    string_id name = unnamed;
    side edge = side::unspecified;
    bool sizing = false;
    float fraction = 0;
    css_length fallback = css_length::predef_value();

    bool parse(const css_token& t, string_id prop) {
        sizing = lowcase(t.name()) == "anchor-size";
        if (!sizing && !inset(prop)) return false;
        const auto& args = t.value;
        size_t i = 0;
        for (; i < args.size() && args[i].type != COMMA; ++i) {
            if (dashed(args[i]) && name == unnamed) { name = _id(args[i].name()); continue; }
            if (edge != side::unspecified) return false;
            const auto word = args[i].ident();
            if (sizing) {
                if (is_one_of(word, "width", "inline", "self-inline")) edge = side::horizontal;
                else if (is_one_of(word, "height", "block", "self-block")) edge = side::vertical;
                else return false;
            } else if (word == "left") edge = side::left;
            else if (word == "right") edge = side::right;
            else if (word == "top") edge = side::top;
            else if (word == "bottom") edge = side::bottom;
            else if (word == "inside") edge = side::inside;
            else if (word == "outside") edge = side::outside;
            else if (word == "start") edge = side::start;
            else if (word == "end") edge = side::end;
            else if (word == "self-start") edge = side::self_start;
            else if (word == "self-end") edge = side::self_end;
            else if (word == "center") { edge = side::percentage; fraction = .5f; }
            else {
                css_length percentage;
                if (!percentage.from_token(args[i], f_percentage) || !std::isfinite(percentage.val())) return false;
                edge = side::percentage;
                fraction = percentage.calc_percent(1_px).value();
            }
        }
        if (!sizing && edge == side::unspecified) return false;
        return i == args.size() || (i + 2 == args.size() && fallback.from_token(args[i+1], f_length_percentage));
    }
};

struct anchor_options {
    std::vector<attempt> alternatives;
    area placement;
};

void style::parse_anchor_length(string_id prop, const css_token_vector& values, bool important) {
    const bool multi = prop == _margin_ || prop == _inset_;
    if (values.empty() || values.size() > (multi ? 4 : 1)) return;
    std::array<property_value, 4> parsed;
    for (size_t i = 0; i < values.size(); ++i) {
        const auto& t = values[i];
        if (t.type == CV_FUNCTION && is_one_of(lowcase(t.name()), "anchor", "anchor-size")) {
            auto value = std::make_shared<anchor_function>();
            if (!value->parse(t, prop)) return;
            parsed[i] = property_value(std::shared_ptr<const anchor_function>(std::move(value)), important);
        } else {
            css_length length;
            if (t.ident() == "auto") length.predef(0);
            else if (!length.from_token(t, f_length_percentage)) return;
            parsed[i] = property_value(length, important);
        }
    }
    if (!multi) return add_parsed_property(prop, parsed[0]);
    const std::array<string_id,4> offsets{_top_,_right_,_bottom_,_left_};
    const std::array<string_id,4> margins{_margin_top_,_margin_right_,_margin_bottom_,_margin_left_};
    for (size_t i = 0; i < 4; ++i)
        add_parsed_property((prop == _inset_ ? offsets : margins)[i], parsed[i < values.size() ? i : values.size() == 1 ? 0 : i-2]);
}

void style::parse_anchor_option(string_id prop, const css_token_vector& tokens, bool important, bool variables) {
    if (tokens.empty()) return;
    const auto& name = _s(prop);
    const auto single = tokens.size() == 1 ? tokens[0].ident() : std::string();
    const bool shorthand = name == "position-try";
    static const auto ordering = _id("position-try-order"), alternatives = _id("position-try-fallbacks");
    if (variables || single == "inherit") {
        property_value pending = variables ? property_value(tokens, important, true) : property_value(inherit{}, important);
        if (!shorthand) return add_parsed_property(prop, pending);
        if (variables) pending.m_var_shorthand = prop;
        add_parsed_property(ordering, pending);
        return add_parsed_property(alternatives, pending);
    }
    const bool reset = is_one_of(single, "initial", "unset", "revert", "revert-layer");
    if (name == "anchor-name" || name == "anchor-scope") {
        int_vector names;
        if (name == "anchor-scope" && single == "all") names.push_back(unnamed);
        else if (!reset && single != "none") {
            if (tokens.size() % 2 == 0) return;
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (i % 2) { if (tokens[i].type != COMMA) return; }
                else if (dashed(tokens[i])) names.push_back(_id(tokens[i].name()));
                else return;
            }
        }
        return add_parsed_property(prop, property_value(names, important));
    }
    if (name == "position-anchor") {
        if (reset || single == "auto" || (tokens.size() == 1 && dashed(tokens[0])))
            add_parsed_property(prop, property_value(int(reset || single == "auto" ? unnamed : _id(tokens[0].name())), important));
        return;
    }
    if (name == "position-visibility") {
        int flags = 0;
        if (!reset && single != "always") {
            for (const auto& t : tokens) {
                const auto word = t.ident();
                int bit = word == "anchors-valid" ? valid : word == "anchors-visible" ? visible : word == "no-overflow" ? no_overflow : 0;
                if (!bit || (flags & bit)) return;
                flags |= bit;
            }
        }
        return add_parsed_property(prop, property_value(flags, important));
    }
    order ordering_mode = order::normal;
    if (prop == ordering) {
        if (reset || parse_order(single, ordering_mode)) add_parsed_property(prop, property_value(int(ordering_mode), important));
        return;
    }
    auto data = std::make_shared<anchor_options>();
    if (name == "position-area") {
        if (!reset && single != "none" && !parse_area(tokens, 0, tokens.size(), data->placement)) return;
    } else {
        size_t i = shorthand && parse_order(tokens[0].ident(), ordering_mode) ? 1 : 0;
        if (i == tokens.size()) return;
        if (!reset && !(i + 1 == tokens.size() && tokens[i].ident() == "none")) {
            for (;;) {
                size_t start = i;
                while (i < tokens.size() && tokens[i].type != COMMA) ++i;
                if (!parse_try(tokens,start,i,data->alternatives.emplace_back())) return;
                if (i == tokens.size()) break;
                ++i;
            }
        }
        if (shorthand) add_parsed_property(ordering, property_value(int(ordering_mode), important));
        prop = alternatives;
    }
    add_parsed_property(prop, property_value(std::shared_ptr<const anchor_options>(std::move(data)), important));
}

const style* css::position_try(string_id name) const {
    auto found = m_position_tries.find(name);
    if (found == m_position_tries.end()) return nullptr;
    for (auto it = found->second.rbegin(); it != found->second.rend(); ++it)
        if (!it->first || it->first->is_used()) return it->second.get();
    return nullptr;
}

namespace {
const element* scope_for(const element& item, string_id name) {
    static const auto scope_id = _id("anchor-scope");
    for (auto* ancestor = &item; ancestor; ancestor = ancestor->parent().get()) {
        if (const auto* list = read<int_vector>(ancestor, scope_id)) {
            if ((!list->empty() && list->front() == unnamed) || std::find(list->begin(), list->end(), name) != list->end())
                return ancestor;
        }
    }
    return nullptr;
}

position border_box(const render_item& item) {
    auto p = item.get_placement();
    p.x -= item.padding_left() + item.border_left();
    p.y -= item.padding_top() + item.border_top();
    p.width = item.content_width();
    p.height = item.content_height();
    return p;
}

zone reverse(zone z) {
    switch (z) {
    case zone::before: return zone::after;
    case zone::after: return zone::before;
    case zone::span_before: return zone::span_after;
    case zone::span_after: return zone::span_before;
    default: return z;
    }
}

struct track {
    pixel_t begin, end;
    pixel_t size() const { return end - begin; }
};
track select(zone z, pixel_t low, pixel_t high, pixel_t end) {
    const auto first = std::min(0_px, low), last = std::max(end, high);
    switch (z) {
    case zone::before: return {first, low};
    case zone::after: return {high, last};
    case zone::span_before: return {first, high};
    case zone::span_after: return {low, last};
    case zone::middle: return {low, high};
    default: return {first, last};
    }
}

pixel_t align(zone z, track bounds, pixel_t midpoint, pixel_t length, flex_align_items alignment, bool rtl) {
    switch (alignment) {
    case flex_align_items_anchor_center: return midpoint - length / 2;
    case flex_align_items_center: return bounds.begin + (bounds.size() - length) / 2;
    case flex_align_items_start: case flex_align_items_self_start: case flex_align_items_flex_start:
        return rtl ? bounds.end - length : bounds.begin;
    case flex_align_items_end: case flex_align_items_self_end: case flex_align_items_flex_end:
        return rtl ? bounds.begin : bounds.end - length;
    default: break;
    }
    if (z == zone::all) return midpoint - length / 2;
    if (z == zone::middle) return bounds.begin + (bounds.size() - length) / 2;
    return is_one_of(z, zone::before, zone::span_before) ? bounds.end - length : bounds.begin;
}
}

void anchor_registry::include(const render_item& item) {
    static const auto name_id = _id("anchor-name");
    if (item.css().get_display() == display_none) return;
    if (const auto* names = read<int_vector>(item.src_el().get(), name_id)) {
        for (const auto name : *names) {
            const auto id = static_cast<string_id>(name);
            named[id][scope_for(*item.src_el(), id)] = &item;
        }
    }
    for (const auto& child : item.children())
        if (!is_one_of(child->css().get_position(), element_position_absolute, element_position_fixed)) include(*child);
}

const render_item* anchor_registry::find(const element& subject, string_id name) const {
    auto entry = named.find(name);
    if (entry == named.end()) return nullptr;
    auto scope = entry->second.find(scope_for(subject, name));
    return scope != entry->second.end() && scope->second->src_el().get() != &subject ? scope->second : nullptr;
}

anchor_layout::anchor_layout(const anchor_registry& registry, const render_item& parent, render_item& item,
                             const position& cb, const position& view)
    : anchors(registry), block(parent), subject(item), tag(dynamic_cast<const html_tag*>(item.src_el().get())),
      bounds(cb), viewport(view) {
    static const auto anchor_id = _id("position-anchor");
    if (const auto* name = read<int>(tag, anchor_id); name && *name != unnamed) primary = lookup(static_cast<string_id>(*name));
}

const render_item* anchor_layout::lookup(string_id name) const {
    return name == unnamed ? primary : tag ? anchors.find(*tag, name) : nullptr;
}

position anchor_layout::box(const render_item& ref) const {
    auto p = border_box(ref);
    if (subject.is_viewport_fixed()) {
        p.x -= viewport.x;
        p.y -= viewport.y;
    } else if (!block.is_root() || block.src_el()->is_positioned() || block.establishes_positioning_context()) {
        const auto origin = block.get_placement();
        p.x -= origin.x - block.padding_left() - block.get_scroll_left();
        p.y -= origin.y - block.padding_top() - block.get_scroll_top();
    }
    p.x -= bounds.x;
    p.y -= bounds.y;
    return p;
}

css_length anchor_layout::evaluate(const anchor_function& fn, string_id prop) {
    const auto* ref = lookup(fn.name);
    const bool x = horizontal(prop), trailing = prop == _right_ || prop == _bottom_;
    const auto base = x || margin(prop) ? bounds.width : bounds.height;
    if (!ref || (x && is_one_of(fn.edge, side::top, side::bottom)) || (!x && is_one_of(fn.edge, side::left, side::right))) {
        invalid = true;
        if (fn.fallback.is_predefined()) return margin(prop) ? css_length(0) : css_length::predef_value();
        auto px = tag->get_document()->to_pixels(fn.fallback, tag->css().get_font_metrics(), base);
        return css_length((inset(prop) || margin(prop) ? px : std::max(0_px, px)).value());
    }
    if (!explicit_ref && fn.name != unnamed) explicit_ref = ref;
    const auto p = box(*ref);
    if (fn.sizing) {
        const bool width = fn.edge == side::unspecified ? x : fn.edge == side::horizontal;
        return css_length((width ? p.width : p.height).value());
    }
    const bool self = fn.edge == side::self_start || fn.edge == side::self_end;
    const bool reverse = x && (self ? subject : block).css().get_direction() == css_direction_rtl;
    float fraction = 0;
    switch (fn.edge) {
    case side::right: case side::bottom: fraction = 1; break;
    case side::inside: fraction = trailing ? 1.f : 0.f; break;
    case side::outside: fraction = trailing ? 0.f : 1.f; break;
    case side::self_start: case side::start: fraction = reverse ? 1.f : 0.f; break;
    case side::self_end: case side::end: fraction = reverse ? 0.f : 1.f; break;
    case side::percentage: fraction = reverse ? 1.f - fn.fraction : fn.fraction; break;
    default: break;
    }
    const auto point = x ? p.x + p.width * fraction : p.y + p.height * fraction;
    return css_length(std::clamp((trailing ? base - point : point).value(), -css_length::max_math_pixels, css_length::max_math_pixels));
}

bool anchor_layout::resolve_one(string_id prop, css_length& value, const style* rule) {
    const auto* p = rule ? rule->find_property(prop, tag->css().get_direction()) : specified(tag, prop);
    if (!p) return false;
    if (p->is<std::shared_ptr<const anchor_function>>()) {
        value = evaluate(*p->get<std::shared_ptr<const anchor_function>>(), prop);
        return true;
    }
    if (!rule || !p->is<css_length>()) return false;
    value = p->get<css_length>();
    tag->get_document()->cvt_units(value, tag->css().get_font_metrics(), 0_px);
    return true;
}

void anchor_layout::resolve(css_length& left, css_length& right, css_length& top, css_length& bottom,
                             css_length& width, css_length& height) {
    if (!tag) return;
    resolve_one(_left_, left);
    resolve_one(_right_, right);
    resolve_one(_top_, top);
    resolve_one(_bottom_, bottom);
    resolve_one(_width_, width);
    sized_height = resolve_one(_height_, height) && !height.is_predefined();
    auto m = subject.get_margins();
    const auto margin_size = [&](string_id prop, pixel_t& used) {
        css_length value;
        if (resolve_one(prop, value)) used = value.calc_percent(bounds.width);
    };
    margin_size(_margin_left_, m.left);
    margin_size(_margin_right_, m.right);
    margin_size(_margin_top_, m.top);
    margin_size(_margin_bottom_, m.bottom);
    subject.set_margins(m);
}

css_length anchor_layout::size_limit(string_id prop, css_length value) {
    if (tag) resolve_one(prop, value);
    return value;
}

bool anchor_layout::place() {
    if (!tag) return false;
    static const auto area_id = _id("position-area"), visibility_id = _id("position-visibility"),
                      choices_id = _id("position-try-fallbacks"), order_id = _id("position-try-order"),
                      anchor_id = _id("position-anchor");
    using options = std::shared_ptr<const anchor_options>;
    const auto* area_value = read<options>(tag, area_id);
    const auto* choices = read<options>(tag, choices_id);
    const auto* visibility_value = read<int>(tag, visibility_id);
    const int flags = visibility_value ? *visibility_value : 0;
    if (!primary && !area_value && !choices && !flags) return false;
    const auto* order_value = read<int>(tag, order_id);
    const auto sort = order_value ? order(*order_value) : order::normal;
    const auto normal_area = area_value ? (*area_value)->placement : area{};
    const auto original = subject.pos();
    const auto offsets = subject.css().get_offsets();
    const auto original_margin = subject.get_margins();
    const auto* original_anchor = primary;
    const auto* original_explicit = explicit_ref;
    const bool original_invalid = invalid;
    const bool rtl = block.css().get_direction() == css_direction_rtl;
    struct candidate {
        position content;
        margins margin;
        const render_item* ref;
        pixel_t available;
        bool fits, invalid, fixed_height;
    };
    std::optional<candidate> best;
    auto attempt_position = [&](const attempt& attempt) {
        primary = original_anchor;
        explicit_ref = original_explicit;
        invalid = original_invalid;
        const style* rule = nullptr;
        auto target = attempt.placement.active ? attempt.placement : normal_area;
        if (attempt.rule != unnamed) {
            rule = tag->get_document()->position_try(attempt.rule);
            if (!rule) return false;
            if (auto* a = rule->find_property(area_id); a && a->is<options>()) target = a->get<options>()->placement;
            if (auto* a = rule->find_property(anchor_id); a && a->is<int>()) primary = lookup(string_id(a->get<int>()));
        }
        if (target.active && !primary && best) return false;
        auto align_x = subject.css().get_grid_justify_self(), align_y = subject.css().get_flex_align_self();
        if (auto parent = subject.parent()) {
            if (align_x == flex_align_items_auto) align_x = parent->css().get_grid_justify_items();
            if (align_y == flex_align_items_auto) align_y = parent->css().get_flex_align_items();
        }
        const auto anchor_box = primary ? box(*primary) : position{};
        const auto mid_x = anchor_box.x + anchor_box.width / 2, mid_y = anchor_box.y + anchor_box.height / 2;
        auto x_zone = target.x.range, y_zone = target.y.range;
        if (target.x.logical && (target.x.self ? subject : block).css().get_direction() == css_direction_rtl) x_zone = reverse(x_zone);
        if (attempt.flips & start) std::swap(x_zone, y_zone);
        if (attempt.flips & inline_axis) x_zone = reverse(x_zone);
        if (attempt.flips & block_axis) y_zone = reverse(y_zone);
        const bool use_area = primary && target.active;
        auto x = use_area ? select(x_zone, anchor_box.left(), anchor_box.right(), bounds.width) : track{0_px, bounds.width};
        auto y = use_area ? select(y_zone, anchor_box.top(), anchor_box.bottom(), bounds.height) : track{0_px, bounds.height};
        position p = original;
        auto m = original_margin;
        bool exact_height = sized_height;
        auto left = offsets.left, top = offsets.top, right = offsets.right, bottom = offsets.bottom;
        if (rule) {
            auto read_align = [&](string_id id, flex_align_items& value) {
                if (auto* a = rule->find_property(id); a && a->is<int>()) value = flex_align_items(a->get<int>());
            };
            read_align(_justify_self_, align_x);
            read_align(_align_self_, align_y);
            auto read_margin = [&](string_id id, pixel_t& out) {
                css_length value;
                if (resolve_one(id, value, rule)) out = value.is_predefined() ? 0_px : value.calc_percent(x.size());
            };
            read_margin(_margin_left_, m.left);
            read_margin(_margin_right_, m.right);
            read_margin(_margin_top_, m.top);
            read_margin(_margin_bottom_, m.bottom);
        }
        auto resolve = [&](string_id prop, css_length& length) {
            if (rule && resolve_one(prop, length, rule)) return true;
            return resolve_one(prop, length);
        };
        if (rule || use_area) {
            auto width = subject.css().get_width(), height = subject.css().get_height();
            if ((resolve(_width_, width) || width.has_percentage()) && !width.is_predefined())
                p.width = std::max(0_px, width.calc_percent(x.size()) - subject.box_sizing_width());
            if ((resolve(_height_, height) || height.has_percentage()) && !height.is_predefined()) {
                p.height = std::max(0_px, height.calc_percent(y.size()) - subject.box_sizing_height());
                exact_height = true;
            }
            auto limit = [&](string_id id, css_length constraint, pixel_t size, pixel_t adjustment, pixel_t& value, bool minimum) {
                resolve(id, constraint);
                if (constraint.is_predefined()) return;
                auto limit_value = std::max(0_px, constraint.calc_percent(size) - adjustment);
                value = minimum ? std::max(value, limit_value) : std::min(value, limit_value);
            };
            limit(_max_width_, subject.css().get_max_width(), x.size(), subject.box_sizing_width(), p.width, false);
            limit(_min_width_, subject.css().get_min_width(), x.size(), subject.box_sizing_width(), p.width, true);
            limit(_max_height_, subject.css().get_max_height(), y.size(), subject.box_sizing_height(), p.height, false);
            limit(_min_height_, subject.css().get_min_height(), y.size(), subject.box_sizing_height(), p.height, true);
        }
        const auto width = p.width + subject.get_paddings().width() + subject.get_borders().width() + m.width();
        const auto height = p.height + subject.get_paddings().height() + subject.get_borders().height() + m.height();
        const auto dx = subject.padding_left() + subject.border_left() + m.left;
        const auto dy = subject.padding_top() + subject.border_top() + m.top;
        const bool left_change = resolve(_left_, left), top_change = resolve(_top_, top);
        const bool horizontal_change = resolve(_right_, right) || left_change;
        const bool vertical_change = resolve(_bottom_, bottom) || top_change;
        if (use_area || horizontal_change || (primary && align_x == flex_align_items_anchor_center)) {
            if (!left.is_predefined()) p.x = x.begin + left.calc_percent(x.size()) + dx;
            else if (!right.is_predefined()) p.x = x.end - right.calc_percent(x.size()) - width + dx;
            else if (primary) p.x = align(x_zone, x, mid_x, width, align_x, rtl) + dx;
        }
        if (use_area || vertical_change || (primary && align_y == flex_align_items_anchor_center)) {
            if (!top.is_predefined()) p.y = y.begin + top.calc_percent(y.size()) + dy;
            else if (!bottom.is_predefined()) p.y = y.end - bottom.calc_percent(y.size()) - height + dy;
            else if (primary) p.y = align(y_zone, y, mid_y, height, align_y, false) + dy;
        }
        if (!use_area && primary) {
            if (attempt.flips & start) {
                auto delta = p.x - dx - mid_x;
                p.x = mid_x + p.y - dy - mid_y + dx;
                p.y = mid_y + delta + dy;
            }
            if (attempt.flips & inline_axis) p.x = 2 * mid_x - (p.x - dx) - width + dx;
            if (attempt.flips & block_axis) p.y = 2 * mid_y - (p.y - dy) - height + dy;
        }
        const bool fits = p.x - dx >= 0_px && p.y - dy >= 0_px && p.x - dx + width <= bounds.width &&
                          p.y - dy + height <= bounds.height;
        const auto available = sort == order::height ? y.size() : x.size();
        if (!best || (fits && (!best->fits || available > best->available)))
            best = candidate{p, m, primary ? primary : explicit_ref, available, fits, invalid, exact_height};
        return fits && sort == order::normal;
    };
    if (!attempt_position({}) && choices) {
        for (const auto& attempt : (*choices)->alternatives) if (attempt_position(attempt)) break;
    }
    subject.pos() = best->content;
    subject.set_margins(best->margin);
    sized_height = best->fixed_height;
    if ((flags & no_overflow) && !best->fits) return true;
    if ((flags & valid) && (best->invalid || !best->ref)) return true;
    if ((flags & visible) && (!best->ref || !best->ref->is_visible() || !border_box(*best->ref).does_intersect(&viewport)))
        return true;
    return false;
}
} // namespace litehtml
