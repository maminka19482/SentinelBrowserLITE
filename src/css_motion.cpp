#include "css_motion.h"
#include "css_easing.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>

#include <array>
#include <cmath>

namespace litehtml {
namespace {
enum Property {
    animation, animation_name, duration, easing, iterations, direction, playing, delay, fill, timeline, composition,
    transition, transition_property, transition_duration, transition_easing, transition_delay, behavior,
    scroll_timeline, scroll_name, scroll_axis, view_timeline, view_name, view_axis, view_inset,
    scope, range, range_start, range_end, scroll_behavior, count
};
static_assert(count == std::size(motion_properties));
constexpr const char* initial[] = {
    "", "none", "auto", "ease", "1", "normal", "running", "0s", "none", "auto", "replace",
    "", "all", "0s", "ease", "0s", "normal", "", "none", "block", "", "none", "block", "auto",
    "none", "", "normal", "normal", "auto"
};
static_assert(count == std::size(initial));
using Tokens = css_token_vector;
using Token = css_token;

bool wide(const std::string& id) { return is_one_of(id, "initial", "inherit", "unset", "revert", "revert-layer"); }
bool dashed(const Token& t) { return t.type == IDENT && t.name().size() > 2 && t.name().compare(0,2,"--") == 0; }
bool axis(const Token& t) { return is_one_of(t.ident(), "x", "y", "inline", "block"); }
bool length(const Token& t) { return css_length().from_token(t, f_length_percentage); }
bool inset(const Token& t) { return t.ident() == "auto" || length(t); }
bool time_value(const Token& t) {
    return t.type == DIMENSION && std::isfinite(t.n.number) && is_one_of(lowcase(t.unit()), "s", "ms");
}
bool timeline_value(const Token& t) {
    if (t.type == IDENT) return t.ident() != "default" && !wide(t.ident());
    if (t.type != CV_FUNCTION) return false;
    const bool view = equal_i(t.name(), "view");
    if (!view && !equal_i(t.name(), "scroll")) return false;
    bool has_axis = false;
    int other = 0;
    for (const auto& item : t.value) {
        if (axis(item) && !has_axis && !(view && other && &item != &t.value.back())) has_axis = true;
        else if (view && inset(item) && other < 2) ++other;
        else if (!view && !other && is_one_of(item.ident(), "nearest", "self", "root")) ++other;
        else return false;
    }
    return true;
}

bool one(Property p, const Token& t) {
    const auto id = t.ident();
    if (wide(id)) return false;
    switch (p) {
    case animation_name: return t.type == STRING || (t.type == IDENT && id != "default");
    case duration: return id == "auto" || (time_value(t) && t.n.number >= 0);
    case transition_duration: return time_value(t) && t.n.number >= 0;
    case delay: case transition_delay: return time_value(t);
    case easing: case transition_easing: return sample_easing(t, 0).has_value();
    case iterations: return id == "infinite" || (t.type == NUMBER && std::isfinite(t.n.number) && t.n.number >= 0);
    case direction: return is_one_of(id, "normal", "reverse", "alternate", "alternate-reverse");
    case playing: return is_one_of(id, "running", "paused");
    case fill: return is_one_of(id, "none", "forwards", "backwards", "both");
    case timeline: return timeline_value(t);
    case composition: return is_one_of(id, "replace", "add", "accumulate");
    case transition_property: return t.type == IDENT && id != "default";
    case behavior: return is_one_of(id, "normal", "allow-discrete");
    case scroll_axis: case view_axis: return axis(t);
    case scroll_name: case view_name: return id == "none" || dashed(t);
    case scope: return is_one_of(id, "none", "all") || dashed(t);
    case scroll_behavior: return is_one_of(id, "auto", "smooth");
    default: return false;
    }
}

size_t range_boundary(const Tokens& v, size_t i) {
    if (i == v.size()) return i;
    if (is_one_of(v[i].ident(), "entry", "exit", "cover", "contain", "entry-crossing", "exit-crossing")) {
        ++i;
        if (i < v.size() && length(v[i])) ++i;
    } else if (length(v[i]) || v[i].ident() == "normal") ++i;
    return i;
}

// Keep syntax and expansion together. A failed list item rejects the whole
// declaration, so partially parsed shorthands never overwrite a fallback.
bool group(Property p, const Tokens& v, bool multiple, const std::string& global, std::vector<std::string>* out) {
    if (v.empty()) return false;
    auto emit = [&](Property key, const std::string& value) {
        if (out) {
            out->emplace_back(motion_properties[key]);
            out->push_back(global.empty() ? value : global);
        }
    };
    if (p == range || p == range_start || p == range_end) {
        size_t split = global.empty() ? range_boundary(v, 0) : v.size();
        if (!split || (split < v.size() && (p != range || range_boundary(v, split) != v.size()))) return false;
        if (out) {
            emit(p == range_end ? range_end : range_start, get_repr(v, 0, static_cast<int>(split), true));
            if (p == range) emit(range_end, split < v.size() ? get_repr(v, static_cast<int>(split), -1, true) :
                (v[0].type == IDENT ? v[0].ident() : "normal"));
        }
        return true;
    }
    if (p == view_inset) {
        if (global.empty() && (v.size() > 2 || !inset(v[0]) || (v.size() > 1 && !inset(v[1])))) return false;
        if (out) emit(p, get_repr(v, 0, -1, true));
        return true;
    }
    if (is_one_of(p, scroll_timeline, view_timeline)) {
        const Property name = p == scroll_timeline ? scroll_name : view_name;
        const Property dir = p == scroll_timeline ? scroll_axis : view_axis;
        if (global.empty() && (v.size() > 2 || !one(name, v[0]) || (v.size() > 1 && !axis(v[1])))) return false;
        if (out) {
            emit(name, v.front().name());
            emit(dir, v.size() == 2 ? v[1].ident() : initial[dir]);
        }
        return true;
    }
    if (p != animation && p != transition) {
        if (global.empty() && (v.size() != 1 || !one(p, v[0]))) return false;
        if (multiple && ((p == transition_property && v.front().ident() == "none") ||
                         (p == scope && !dashed(v.front())))) return false;
        if (out) emit(p, v.front().get_repr(true));
        return true;
    }
    const bool anim = p == animation;
    const Property first = anim ? animation_name : transition_property, last = anim ? timeline : behavior;
    const Property dur = anim ? duration : transition_duration, de = anim ? delay : transition_delay;
    std::array<const Token*, count> fields{};
    if (global.empty()) for (const auto& t : v) {
        if (time_value(t)) {
            const auto k = !fields[dur] ? dur : de;
            if (fields[k] || !one(k, t)) return false;
            fields[k] = &t;
            continue;
        }
        if (anim && !fields[timeline] && (t.type == CV_FUNCTION || t.ident() == "auto" ||
            (fields[first] && dashed(t))) && one(timeline, t)) {
            fields[timeline] = &t;
            continue;
        }
        bool found = false;
        for (int i = dur + 1; i <= last; ++i) {
            if (i == de || i == timeline || fields[i] || !one(Property(i), t)) continue;
            fields[i] = &t;
            found = true;
            break;
        }
        if (!found) {
            if (fields[first] || !one(first, t)) return false;
            fields[first] = &t;
        }
    }
    if (!anim && multiple && fields[first] && fields[first]->ident() == "none") return false;
    if (out) for (int i = first; i <= last; ++i)
        emit(Property(i), fields[i] ? fields[i]->get_repr(true) : initial[i]);
    return true;
}
}

bool parse_motion_property(string_id id, const Tokens& value, std::vector<std::string>* out) {
    const int index = motion_property_index(id);
    if (index < 0 || value.empty() || value.size() > 512) return false;
    const auto global = value.size() == 1 && wide(value.front().ident()) ? value.front().ident() : "";
    const auto items = parse_comma_separated_list(value);
    for (const auto& item : items)
        if (!group(Property(index), item, items.size() > 1, global, out)) return false;
    return true;
}
}
