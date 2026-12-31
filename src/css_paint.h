#pragma once
#include <litehtml/background.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sbl::paint {
using Color = litehtml::web_color;
using Layer = litehtml::background_layer;

// Map a pixel center into a repeated image. A zero step disables repetition.
// Keep the fractional step even for untransformed layers to avoid cumulative
// rounding errors across rows of spaced or resized tiles.
struct TileAxis {
    double start, length, step;

    double local(double p) const {
        double v = p - start;
        if(v >= 0 && v < length) return v;
        if(!(step > 0)) return -1;
        v -= std::floor(v/step)*step;
        return v >= 0 && v < length ? v : -1;
    }
};

struct TileMapping {
    TileAxis x, y;
    TileMapping(const litehtml::position& tile, const litehtml::size& step)
        : x{tile.x.value(),tile.width.value(),step.width.value()},
          y{tile.y.value(),tile.height.value(),step.height.value()} {}

    bool wrap(float& px, float& py) const {
        const auto u = x.local(px), v = y.local(py);
        if(u < 0 || v < 0) return false;
        px = static_cast<float>(x.start + u);
        py = static_cast<float>(y.start + v);
        return true;
    }
};

inline float gradient_position(const Layer::linear_gradient& g, float x, float y) {
    const float dx = g.end.x-g.start.x, dy = g.end.y-g.start.y, len = dx*dx+dy*dy;
    return len > 0 ? ((x-g.start.x)*dx + (y-g.start.y)*dy)/len : 1.0f;
}
inline float gradient_position(const Layer::radial_gradient& g, float x, float y) {
    const float dx = (x-g.position.x)/g.radius.x, dy = (y-g.position.y)/g.radius.y;
    return std::sqrt(dx*dx+dy*dy);
}
inline float gradient_position(const Layer::conic_gradient& g, float x, float y) {
    const float turns = std::atan2(x-g.position.x,g.position.y-y)/6.283185307f-g.angle/360;
    return turns-std::floor(turns);
}

inline void over(unsigned char* dest, Color color) {
    const unsigned a = color.alpha, k = 255-a;
    if(!a) return;
    if(a == 255) {
        dest[0] = color.blue;
        dest[1] = color.green;
        dest[2] = color.red;
        dest[3] = 0;
        return;
    }
    dest[0] = static_cast<unsigned char>((color.blue*a + dest[0]*k + 127)/255);
    dest[1] = static_cast<unsigned char>((color.green*a + dest[1]*k + 127)/255);
    dest[2] = static_cast<unsigned char>((color.red*a + dest[2]*k + 127)/255);
    dest[3] = static_cast<unsigned char>((dest[3]*k + 127)/255); // inverse coverage for isolated groups
}

inline void over_span(unsigned char* dest, int count, Color color) {
    if (!color.alpha || count <= 0) return;
    if (color.alpha == 255) {
        const std::uint32_t pixel = (color.red << 16) | (color.green << 8) | color.blue;
        std::fill_n(reinterpret_cast<std::uint32_t*>(dest), count, pixel);
    } else {
        for (int i = 0; i < count; ++i, dest += 4) over(dest, color);
    }
}

inline Color interpolate(Color a, Color b, float t) {
    const float left = (1-t)*a.alpha, right = t*b.alpha;
    const float alpha = left+right;
    if(!(alpha > 0)) return Color::transparent;
    // Channels are non-negative. Add the half in double precision so the
    // float just below a half still rounds down, exactly as with lround.
    const auto byte = [](float v) { return static_cast<unsigned char>(double(v) + .5); };
    const auto mix = [&](unsigned char u, unsigned char v) { return byte((u*left + v*right)/alpha); };
    return Color(mix(a.red,b.red),mix(a.green,b.green),mix(a.blue,b.blue),byte(alpha));
}

inline Color sample(const Layer::gradient_base& gradient, float position) {
    const auto& stops = gradient.color_points;
    if(stops.empty() || !std::isfinite(position)) return Color::transparent;
    const auto end = std::upper_bound(stops.begin(), stops.end(), position,
        [](float p, const auto& stop) { return p < stop.offset; });
    if(end == stops.begin()) return end->color;
    if(end == stops.end()) return stops.back().color;
    const auto& a = *(end-1);
    const auto& b = *end;
    const float range = b.offset-a.offset;
    if(!(range > 0) || !std::isfinite(range)) return a.color;
    float t = std::clamp((position-a.offset)/range,0.0f,1.0f);
    if(a.hint) {
        const float h = (*a.hint-a.offset)/range;
        if(h > 0 && h < 1) t = std::pow(t, std::log(0.5f)/std::log(h));
    }
    return interpolate(a.color, b.color, t);
}

// Negative inside, positive outside. Elliptical corners use the smaller radius
// as the distance scale; the sign is exact even for noncircular corners.
inline float distance(const litehtml::position& box, const litehtml::border_radiuses& r,
                      float x, float y, float spread = 0) {
    const float w = box.width.value()/2, h = box.height.value()/2;
    const float dx = x-box.x.value()-w, dy = y-box.y.value()-h;
    const float rx = std::clamp((dy < 0 ? (dx < 0 ? r.top_left_x : r.top_right_x) :
        (dx < 0 ? r.bottom_left_x : r.bottom_right_x)).value()+spread,0.0f,std::max(0.0f,w+spread));
    const float ry = std::clamp((dy < 0 ? (dx < 0 ? r.top_left_y : r.top_right_y) :
        (dx < 0 ? r.bottom_left_y : r.bottom_right_y)).value()+spread,0.0f,std::max(0.0f,h+spread));
    const float u = std::abs(dx)-w-spread, v = std::abs(dy)-h-spread;
    if(rx <= 0 || ry <= 0 || u <= -rx || v <= -ry) return std::max(u,v);
    const float a = u/rx+1, b = v/ry+1;
    const float n = r.exponents[dy < 0 ? (dx < 0 ? 0 : 1) : (dx < 0 ? 3 : 2)];
    const float scale = std::min(rx,ry);
    if(n == 2) return (std::sqrt(a*a+b*b)-1)*scale;
    if(n == 1) return (a+b-1)*scale*.70710678f;
    if(n == 0) return std::min(u+rx,v+ry);
    if(n >= 1024) return std::max(u,v);
    if(n == .5f) return (std::sqrt(a)+std::sqrt(b)-1)*scale;
    if(n == 4) return (std::sqrt(std::sqrt(a*a*a*a+b*b*b*b))-1)*scale;
    const float high = std::max(a,b), low = std::min(a,b);
    return (high*std::pow(1+std::pow(low/high,n),1/n)-1)*scale;
}

// The center cross of a rounded box is entirely inside. Evaluate the
// corner equation only where both coordinates reach a curved edge.
class BoxClip {
    const litehtml::position& box;
    const litehtml::border_radiuses& radii;
    float left, top, right, bottom, inner_left, inner_top, inner_right, inner_bottom;
public:
    BoxClip(const litehtml::position& b, const litehtml::border_radiuses& r)
        : box(b), radii(r), left(b.left().value()), top(b.top().value()),
          right(b.right().value()), bottom(b.bottom().value()),
          inner_left(left + std::max(r.top_left_x.value(),r.bottom_left_x.value())),
          inner_top(top + std::max(r.top_left_y.value(),r.top_right_y.value())),
          inner_right(right - std::max(r.top_right_x.value(),r.bottom_right_x.value())),
          inner_bottom(bottom - std::max(r.bottom_left_y.value(),r.bottom_right_y.value())) {}

    bool contains(float x, float y) const {
        if(x < left || x > right || y < top || y > bottom) return false;
        if((x >= inner_left && x <= inner_right) || (y >= inner_top && y <= inner_bottom)) return true;
        return distance(box,radii,x,y) <= 0;
    }

    // Every corner profile is monotone from the side to the center of the
    // box. Locate its first and last covered pixel once per row, including
    // fractional positions and asymmetric radii. Straight rows need no search.
    bool trim(int y, int& start, int& end) const {
        const float py = y + .5f;
        if (py < top || py > bottom || end <= start) return false;
        const auto inside = [&](int x) { return contains(x + .5f, py); };
        if (!inside(start)) {
            int lo = start, hi = end;
            while (lo < hi) {
                const int mid = lo + (hi - lo) / 2;
                if (mid + .5f >= left + box.width.value() / 2 || inside(mid)) hi = mid;
                else lo = mid + 1;
            }
            start = lo;
            if (start == end || !inside(start)) return false;
        }
        if (!inside(end - 1)) {
            int lo = start, hi = end - 1;
            while (lo < hi) {
                const int mid = lo + (hi - lo) / 2;
                if (inside(mid)) lo = mid + 1;
                else hi = mid;
            }
            end = lo;
        }
        return true;
    }
};
}
