#pragma once
#include <litehtml/css_length.h>
#include <litehtml/css_tokenizer.h>
#include <litehtml/types.h>
#include <cmath>
#include <memory>

namespace litehtml::shapes {
using Tokens = css_token_vector;
constexpr double pi = 3.14159265358979323846;
struct Point {
    double x = 0, y = 0;
    Point operator+(Point p) const { return {x+p.x,y+p.y}; }
    Point operator-(Point p) const { return {x-p.x,y-p.y}; }
    Point operator*(double k) const { return {x*k,y*k}; }
};
struct Vertex { Point point; double distance; };
struct Curve {
    std::vector<Vertex> points;
    std::vector<unsigned> starts;
    bool closed = false;
    double length() const { return points.empty() ? 0 : points.back().distance; }
    bool append(Point p, bool move = false) {
        if(points.size() >= 4096 || !(std::abs(p.x) <= css_length::max_math_pixels && std::abs(p.y) <= css_length::max_math_pixels)) return false;
        const auto d = move || points.empty() ? Point{} : p-points.back().point;
        if(move && !points.empty()) starts.push_back(static_cast<unsigned>(points.size()));
        points.push_back({p,length()+std::hypot(d.x,d.y)});
        return true;
    }
};
struct Coord {
    css_length x{50,css_units_percentage}, y{50,css_units_percentage};
    bool specified = false, from_end_x = false, from_end_y = false;
};
enum class Shape { none, ray, circle, ellipse, inset, rect, xywh, polygon, path };
enum class Box { border, padding, content, margin };
enum class RaySize { closest, farthest, near_corner, far_corner, sides };
struct Path {
    Shape shape = Shape::none;
    Box box = Box::border;
    Coord center;
    RaySize size = RaySize::closest;
    bool contain = false, evenodd = false, box_only = false;
    double bearing = 0;
    length_vector values, radii;
    std::shared_ptr<const Curve> curve;
};

bool read_path(const Tokens&, int& index, int end, Path&);
double length(const css_length&, double base);
Point point(const Coord&, const position&);
Point ellipse_radii(const Path&, Point center, double width, double height);
Curve polygon(const Path&, double width, double height);
}
