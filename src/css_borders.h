#pragma once
#include <litehtml/borders.h>
#include <array>
#include <memory>
#include <vector>

namespace litehtml {
class html_tag;
// The first eight IDs are storage slots, like litehtml's physical x/y radii.
inline constexpr const char* border_properties[] = {
    "-litehtml-start-start-x", "-litehtml-start-end-x", "-litehtml-end-end-x", "-litehtml-end-start-x",
    "-litehtml-start-start-y", "-litehtml-start-end-y", "-litehtml-end-end-y", "-litehtml-end-start-y",
    "border-start-start-radius", "border-start-end-radius", "border-end-end-radius", "border-end-start-radius",
    "border-block-start-radius", "border-inline-end-radius", "border-block-end-radius", "border-inline-start-radius",
    "corner-top-left-shape", "corner-top-right-shape", "corner-bottom-right-shape", "corner-bottom-left-shape",
    "corner-start-start-shape", "corner-start-end-shape", "corner-end-end-shape", "corner-end-start-shape",
    "corner-top-shape", "corner-right-shape", "corner-bottom-shape", "corner-left-shape",
    "corner-block-start-shape", "corner-inline-end-shape", "corner-block-end-shape", "corner-inline-start-shape",
    "corner-shape", "border-limit", "border-clip",
    "border-top-clip", "border-right-clip", "border-bottom-clip", "border-left-clip",
    "border-clip-top", "border-clip-right", "border-clip-bottom", "border-clip-left",
    "border-image", "border-image-source", "border-image-slice", "border-image-width", "border-image-outset", "border-image-repeat",
    "mask-border", "mask-border-source", "mask-border-slice", "mask-border-width", "mask-border-outset", "mask-border-repeat", "mask-border-mode"
};
enum BorderOption { radius_x = 0, radius_y = 4, logical_radius = 8, side_radius = 12, corner = 16,
                    logical_corner = 20, side_shape = 24, logical_side_shape = 28, shape = 32,
                    limit, clip_all, clip_top, clip_alias = clip_top + 4, image_border = clip_alias + 4,
                    image_mask = image_border + 6 };
int border_property_index(string_id id);
string_id border_id(int index);
string_id logical_corner_id(string_id physical, bool rtl);

struct border_part {
    css_length length;
    float fraction = -1;
    web_color color;
};
struct border_pattern {
    enum mode { all, sides, corners, top, right, bottom, left, parts, stripes } kind = all;
    std::vector<border_part> segments;
};
using pattern_ptr = std::shared_ptr<const border_pattern>;
struct nine_slice;
using slice_ptr = std::shared_ptr<const nine_slice>;
struct border_decoration {
    pattern_ptr limit;
    std::array<pattern_ptr,4> clips, stripes;
    slice_ptr image, mask;
};
bool has_image_border(const css_borders&);
bool has_mask_border(const css_borders&);
pixel_t image_border_reach(const css_borders&, const margins&);
}

namespace sbl::paint {
// Arrays of boundaries are prepared once for each paint, including the lengths
// dependent on the current border-box size. No allocation or parsing per sample.
class BorderPaint {
    struct Run { float end; litehtml::web_color color; };
    struct Edge {
        float width = 0, length = 0;
        float from = 0, to = 0;
        bool invert = false;
        litehtml::border_style style{};
        litehtml::web_color color;
        std::vector<Run> clips, stripes;
    };
    std::array<Edge,4> edges;
    litehtml::position outer, inner;
    litehtml::border_radiuses radius, inner_radius;
public:
    BorderPaint(const litehtml::borders&, const litehtml::position&);
    const litehtml::position& hole() const { return inner; }
    const litehtml::border_radiuses& hole_radius() const { return inner_radius; }
    litehtml::web_color operator()(float x, float y) const;
};
}
