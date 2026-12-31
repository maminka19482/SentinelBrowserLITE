#pragma once
#include "css_interaction.h"
#include <litehtml/style.h>

namespace litehtml {
// A shorthand's longhands share a single immutable list. Replacing one
// longhand leaves the rest of the original declaration in the cascade.
enum class svg_origin { parent, fill, stroke, content, padding, border };
enum class svg_repeat { repeat, space, round, none };
struct svg_layer {
    image source;
    object_position_value position{css_length(0,css_units_percentage), css_length(0,css_units_percentage)};
    css_size size{css_length::predef_value(background_size_auto), css_length::predef_value(background_size_auto)};
    svg_origin origin = svg_origin::parent, clip = svg_origin::parent;
    svg_repeat x = svg_repeat::repeat, y = svg_repeat::repeat;
};
struct svg_layers {
    std::string baseurl;
    std::vector<svg_layer> layers;
};
using svg_layer_ptr = std::shared_ptr<const svg_layers>;
bool is_svg_paint_property(string_id name);
}
