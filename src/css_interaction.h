#pragma once
#include <litehtml/string_id.h>
#include <string>
#include <string_view>

namespace litehtml {
// Optional host state. An active transition is represented by its space-padded
// type list, including a single space for transitions without types.
struct view_transition_state { std::string view_types; };
// Most pages need neither a search for an initial target nor a snap pass.
// The parser flags the small subset that might, including variable references.
struct scroll_style_state { bool initial_targets = false, snap_ports = false; };
// Edge order is top, right, bottom, left, followed by the two logical pairs.
inline constexpr const char* interaction_properties[] = {
    "scroll-margin", "scroll-margin-top", "scroll-margin-right", "scroll-margin-bottom", "scroll-margin-left",
    "scroll-margin-block", "scroll-margin-block-start", "scroll-margin-block-end",
    "scroll-margin-inline", "scroll-margin-inline-start", "scroll-margin-inline-end",
    "scroll-padding", "scroll-padding-top", "scroll-padding-right", "scroll-padding-bottom", "scroll-padding-left",
    "scroll-padding-block", "scroll-padding-block-start", "scroll-padding-block-end",
    "scroll-padding-inline", "scroll-padding-inline-start", "scroll-padding-inline-end",
    "scroll-snap-type", "scroll-snap-align", "scroll-snap-stop",
    "overscroll-behavior", "overscroll-behavior-x", "overscroll-behavior-y",
    "overscroll-behavior-inline", "overscroll-behavior-block",
    "pointer-events", "user-select", "accent-color", "caret", "caret-color", "caret-shape",
    "nav-up", "nav-right", "nav-down", "nav-left",
    "spatial-navigation-action", "spatial-navigation-contain", "spatial-navigation-function",
    "fill-rule", "fill-color", "fill-opacity", "stroke", "stroke-color", "stroke-opacity", "stroke-width",
    "stroke-linecap", "stroke-linejoin", "stroke-miterlimit", "stroke-dasharray", "stroke-dashoffset",
    "stop-color", "stop-opacity", "flood-color", "flood-opacity", "lighting-color",
    "x", "y", "cx", "cy", "r", "rx", "ry", "d",
    "overflow-clip-margin", "overflow-clip-margin-top", "overflow-clip-margin-right",
    "overflow-clip-margin-bottom", "overflow-clip-margin-left", "overflow-clip-margin-block",
    "overflow-clip-margin-block-start", "overflow-clip-margin-block-end", "overflow-clip-margin-inline",
    "overflow-clip-margin-inline-start", "overflow-clip-margin-inline-end",
    "view-transition-name", "view-transition-class", "view-transition-group",
    "fill-image", "fill-origin", "fill-position", "fill-size", "fill-repeat",
    "stroke-image", "stroke-origin", "stroke-position", "stroke-size", "stroke-repeat",
    "paint-order", "shape-rendering", "stroke-align", "field-sizing",
    "overflow-anchor", "scroll-initial-target", "scroll-start-target"
};
enum class Interaction {
    margin, margin_top, margin_right, margin_bottom, margin_left,
    margin_block, margin_block_start, margin_block_end, margin_inline, margin_inline_start, margin_inline_end,
    padding, padding_top, padding_right, padding_bottom, padding_left,
    padding_block, padding_block_start, padding_block_end, padding_inline, padding_inline_start, padding_inline_end,
    snap_type, snap_align, snap_stop, overscroll, overscroll_x, overscroll_y, overscroll_inline, overscroll_block,
    pointer_events, user_select, accent_color, caret, caret_color, caret_shape,
    nav_up, nav_right, nav_down, nav_left, spatial_action, spatial_contain, spatial_function,
    fill_rule, fill_color, fill_opacity, stroke, stroke_color, stroke_opacity, stroke_width,
    linecap, linejoin, miterlimit, dasharray, dashoffset, stop_color, stop_opacity, flood_color, flood_opacity, lighting_color,
    x, y, cx, cy, r, rx, ry, d,
    clip, clip_top, clip_right, clip_bottom, clip_left,
    clip_block, clip_block_start, clip_block_end, clip_inline, clip_inline_start, clip_inline_end,
    view_name, view_class, view_group,
    fill_image, fill_origin, fill_position, fill_size, fill_repeat,
    stroke_image, stroke_origin, stroke_position, stroke_size, stroke_repeat,
    paint_order, shape_rendering, stroke_align, field_sizing,
    overflow_anchor, initial_target, start_target, count
};
static_assert(static_cast<int>(Interaction::count) == sizeof(interaction_properties) / sizeof(*interaction_properties));
int interaction_property_index(string_id);
string_id interaction_id(Interaction);
class element;
struct property_value;
struct position;
struct margins;
struct web_color;
string_id logical_interaction(string_id, bool rtl);
const property_value* interaction_value(const element*, Interaction);
std::string_view interaction_keyword(const element*, Interaction);
web_color interaction_color(const element*, Interaction, web_color fallback);
web_color shape_caret(const element*, position&, web_color fallback);
void expand_overflow_clip(const element*, position&, const margins&, const margins&);
bool accepts_pointer(const element*);
const element* selection_boundary(const element*, std::string_view);
}
