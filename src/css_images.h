#pragma once
#include <litehtml/css_length.h>
#include <litehtml/css_position.h>
#include <litehtml/types.h>

namespace litehtml {
class element;
class background_layer;
class css_token;
struct object_view_value;
bool parse_rectangle(const css_token&, object_view_value&, length_vector* radii = nullptr);

// Resolve image metadata and CSS in the same order for intrinsic sizing and paint.
size image_object(const element&, uint_ptr image_id, background_layer* layer = nullptr, bool svg = false);
size background_image_size(const element&, uint_ptr image_id, background_layer& layer, float density);
void position_tile(position& area, size& step, background_repeat, const css_size&,
                   const css_length& x, const css_length& y, size natural);
} // namespace litehtml
