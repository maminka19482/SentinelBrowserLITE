#pragma once

#include <litehtml/string_id.h>
#include <litehtml/types.h>
#include <array>
#include <memory>

namespace litehtml {
class render_item;
class document_container;
class html_tag;
class clipping;
struct transform_style;

inline constexpr const char* transform_properties[] = {
    "translate", "rotate", "scale", "transform-origin", "transform-box", "transform-style",
    "perspective", "perspective-origin", "backface-visibility", "will-change",
    "offset", "offset-position", "offset-path", "offset-distance", "offset-rotate", "offset-anchor",
    "filter", "backdrop-filter", "isolation", "background-blend-mode"
};
enum class TransformOption { translate, rotate, scale, origin, box, style, perspective, perspective_origin, backface, will_change,
                            offset, offset_position, offset_path, offset_distance, offset_rotate, offset_anchor,
                            filter, backdrop_filter, isolation, background_blend, list };
enum ChangeHint { hint_stack = 1, hint_absolute = 2, hint_fixed = 4 };
bool transforms_geometry(const transform_style&, const render_item* = nullptr);
bool has_change_hint(const transform_style*, ChangeHint);
static_assert(static_cast<int>(TransformOption::list) == std::size(transform_properties));
int transform_property_index(string_id);
std::string transform_signature(const transform_style&);
string_id transform_id(TransformOption);
std::shared_ptr<const transform_style> compute_transform(const html_tag*, const font_metrics&);

// A CSS transform maps every point of a painted z=0 plane by a homography.
// Keep it on the traversal stack, outside the style and render item of each node.
struct projection {
    std::array<double, 9> m{1,0,0, 0,1,0, 0,0,1};
    bool visible = true;
    double center_x = 0, center_y = 0;
    bool map(double& x, double& y) const;
    bool invert(projection& result) const;
    position bounds(const position& box) const;
};
projection project_item(const render_item&, pixel_t parent_x, pixel_t parent_y, bool ancestors = true);
bool unproject_point(const render_item&, pixel_t& x, pixel_t& y);

// Hosts implementing this interface draw a transformed stacking context as one unit.
struct transform_host {
    virtual bool push_transform(uint_ptr, const projection&, const projection&, const clipping*) = 0;
    virtual void pop_transform(uint_ptr) = 0;
};
class transform_scope {
    transform_host* host = nullptr;
    uint_ptr dc;
  public:
    bool visible = true;
    transform_scope(document_container*, uint_ptr, const render_item&, pixel_t, pixel_t, const clipping*);
    ~transform_scope();
    bool active() const { return host != nullptr; }
};
}


