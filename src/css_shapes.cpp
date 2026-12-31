#include "css_shapes.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/formatting_context.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <litehtml/style.h>
#include <algorithm>
#include <limits>

namespace litehtml {
struct shape_value {
    shapes::Path path;
    std::string url, base;
};
using shape_ptr = std::shared_ptr<const shape_value>;

void style::parse_shape_option(string_id id, const css_token_vector& tokens, const std::string& base,
                               bool important, bool variables) {
    if(variables) return add_parsed_property(id,property_value(tokens,important,true));
    const auto& name = _s(id);
    const auto put = [&](const auto& value) { add_parsed_property(id,property_value(value,important)); };
    if(name == "shape-margin" || name == "shape-image-threshold") {
        if(tokens.size() != 1) return;
        css_length v;
        if(name == "shape-margin") {
            if(v.from_token(tokens.front(),f_length_percentage | f_positive)) put(v);
        } else if(v.from_token(tokens.front(),f_number | f_percentage) && std::isfinite(v.val())) {
            put(std::clamp(v.units() == css_units_percentage ? v.val()/100.f : v.val(),0.f,1.f));
        }
        return;
    }
    if(tokens.empty() || tokens.size() > 2) return;
    if(tokens.size() == 1 && tokens.front().ident() == "none") return put(shape_ptr{});
    auto value = std::make_shared<shape_value>();
    auto& path = value->path;
    if(name == "shape-outside") {
        if(tokens.size() == 1 && parse_url(tokens.front(),value->url)) {
            value->base = base;
            return put(shape_ptr(value));
        }
        for(const auto& t : tokens)
            if(is_one_of(t.ident(),"view-box","fill-box","stroke-box")) return;
        path.box = shapes::Box::margin;
    }
    int i = 0, end = static_cast<int>(tokens.size());
    if(shapes::read_path(tokens,i,end,path) && i == end && path.shape != shapes::Shape::ray) put(shape_ptr(value));
}

namespace shapes {
namespace {
template<class T>
const T* specified(const element& el, string_id key) {
    auto tag = dynamic_cast<const html_tag*>(&el);
    while(tag) {
        const auto* entry = tag->specified_property(key);
        if(!entry) break;
        if(entry->is<T>()) return &entry->get<T>();
        if(!entry->is<inherit>()) break;
        tag = dynamic_cast<const html_tag*>(tag->parent().get());
    }
    return nullptr;
}

const Path* clip_path(const element& el) {
    static const auto key = _id("clip-path");
    const auto* value = specified<shape_ptr>(el,key);
    return value && *value ? &(*value)->path : nullptr;
}

position reference_box(const render_item& item, Box box) {
    if(item.css().get_display() == display_inline) {
        position bounds;
        bool first = true;
        item.for_inline_boxes([&](const position& fragment, bool, bool) {
            if(first) bounds = fragment;
            else bounds.add_bounds(fragment);
            first = false;
            return true;
        });
        if(box == Box::margin) bounds += margins{item.margin_left(),item.margin_right(),item.margin_top(),item.margin_bottom()};
        if(box == Box::padding || box == Box::content) bounds -= item.get_borders();
        if(box == Box::content) bounds -= margins{item.padding_left(),item.padding_right(),item.padding_top(),item.padding_bottom()};
        return bounds;
    }
    if(box == Box::margin) return {item.left(),item.top(),item.width(),item.height()};
    if(box == Box::content) return item.pos();
    position border{item.content_left(),item.content_top(),item.content_width(),item.content_height()};
    if(box == Box::padding) border -= item.get_borders();
    return border;
}

// Box-only shapes follow the corners of the selected edge. Inner radii
// shrink by the border (and padding) between the two edges.
void box_radii(const render_item& item, const position& box, Path& path) {
    const auto border = reference_box(item,Box::border);
    const auto r = item.css().get_borders().radius.calc_percents(border.width,border.height);
    const pixel_t left = border.left()-box.left(), top = border.top()-box.top();
    const pixel_t right = box.right()-border.right(), bottom = box.bottom()-border.bottom();
    const auto adjust = [](pixel_t r, pixel_t d) {
        if(r <= 0_px) return 0.f;
        if(d > r) {
            const float t = 1-r.value()/d.value();
            return r.value()+d.value()*(1-t*t*t);
        }
        return std::max(0.f,(r+d).value());
    };
    path.radii = {adjust(r.top_left_x,left),adjust(r.top_right_x,right),
                  adjust(r.bottom_right_x,right),adjust(r.bottom_left_x,left),
                  adjust(r.top_left_y,top),adjust(r.top_right_y,top),
                  adjust(r.bottom_right_y,bottom),adjust(r.bottom_left_y,bottom)};
}

// SVG curves are shared by every use of their declaration. The remaining
// outlines depend on the font and the dimensions of the selected box.
Curve outline(const render_item& item, const position& box, Path path) {
    const auto doc = item.src_el()->get_document();
    const auto& metrics = item.css().get_font_metrics();
    const auto resolve = [&](css_length& v) { if(!v.is_predefined()) doc->cvt_units(v,metrics,0_px); };
    for(auto& v : path.values) resolve(v);
    for(auto& v : path.radii) resolve(v);
    const double w = box.width.value(), h = box.height.value();
    if(path.shape == Shape::circle || path.shape == Shape::ellipse) {
        resolve(path.center.x);
        resolve(path.center.y);
        const auto center = point(path.center,{0_px,0_px,box.width,box.height});
        const auto [rx,ry] = ellipse_radii(path,center,w,h);
        if(!rx || !ry) return {};
        Curve curve;
        constexpr int steps = 96;
        curve.points.reserve(steps);
        for(int i=0; i<steps; ++i) {
            const double angle = 2*pi*i/steps;
            if(!curve.append(center + Point{rx*std::cos(angle),ry*std::sin(angle)})) return {};
        }
        return curve;
    }
    if(path.box_only) box_radii(item,box,path);
    return polygon(path,w,h);
}

template<class F>
void edges(const Curve& curve, F visit) {
    size_t first = 0;
    for(size_t k=0; k<=curve.starts.size(); ++k) {
        const size_t end = k == curve.starts.size() ? curve.points.size() : curve.starts[k];
        if(end-first >= 3) {
            Point prev = curve.points[end-1].point;
            for(size_t i=first; i<end; ++i) {
                const Point p = curve.points[i].point;
                visit(prev,p);
                prev = p;
            }
        }
        first = end;
    }
}
}

bool has_clip(const html_tag& el) { return clip_path(el) != nullptr; }
bool has_contour(const element& el) {
    static const auto key = _id("shape-outside");
    const auto* shape = specified<shape_ptr>(el,key);
    return shape && *shape;
}

bool inside_clip(const render_item& item, pixel_t x, pixel_t y) {
    const auto* path = clip_path(*item.src_el());
    if(!path) return true;
    const auto box = reference_box(item,path->box);
    const double u = (x-box.x).value(), v = (y-box.y).value();
    int winding = 0;
    const auto cross = [&](Point a, Point b) {
        if((a.y > v) == (b.y > v)) return;
        if(a.x+(v-a.y)*(b.x-a.x)/(b.y-a.y) > u) winding += b.y>a.y ? 1 : -1;
    };
    if(path->curve) edges(*path->curve,cross);
    else edges(outline(item,box,*path),cross);
    return path->evenodd ? winding%2 != 0 : winding != 0;
}

Clip::Clip(document_container* container, uint_ptr hdc, const render_item& item, pixel_t x, pixel_t y) : dc(hdc) {
    if(!item.css().has_clip_path()) return;
    const auto* path = clip_path(*item.src_el());
    if(!path || !(host = dynamic_cast<Host*>(container))) return;
    const auto box = reference_box(item,path->box);
    const Point origin{(box.x+x).value(),(box.y+y).value()};
    if(path->curve) saved = host->push_path(dc,*path->curve,origin,path->evenodd);
    else saved = host->push_path(dc,outline(item,box,*path),origin,path->evenodd);
}
Clip::~Clip() { if(saved) host->pop_path(dc,saved); }

struct Contour {
    std::shared_ptr<const Curve> curve;
    Point origin;
    double margin = 0;
    // One outer edge per raster row. Zero indicates no visible pixels.
    std::vector<unsigned> rows;
    unsigned columns = 0;
};

std::shared_ptr<const Contour> float_contour(const render_item& item, pixel_t containing_width) {
    static const auto key = _id("shape-outside"), margin = _id("shape-margin"), threshold = _id("shape-image-threshold");
    const auto* el = item.src_el().get();
    const auto* shape = specified<shape_ptr>(*el,key);
    if(!shape || !*shape) return {};
    auto out = std::make_shared<Contour>();
    const auto doc = el->get_document();
    if(const auto* value = specified<css_length>(*el,margin))
        out->margin = std::max(0.f,doc->to_pixels(*value,el->css().get_font_metrics(),containing_width).value());
    const auto& path = (*shape)->path;
    if(path.shape == Shape::none) {
        auto* host = dynamic_cast<Host*>(doc->container());
        if(!host) return {};
        const auto img = host->shape_image((*shape)->url,(*shape)->base);
        if(!img.pixels || !img.width || !img.height) return {};
        const auto* alpha = specified<float>(*el,threshold);
        const float cutoff = alpha ? 255.f * *alpha : 0.f;
        const bool left = item.css().get_float() == float_left;
        out->rows.resize(img.height);
        out->columns = img.width;
        for(unsigned y=0; y<img.height; ++y) {
            const auto* row = img.pixels+4*size_t(y)*img.width;
            for(unsigned x=0; x<img.width; ++x) {
                if(row[4*(left ? img.width-1-x : x)+3] > cutoff) {
                    out->rows[y] = img.width-x;
                    break;
                }
            }
        }
    } else {
        const auto box = reference_box(item,path.box);
        out->origin = {(box.x-item.left()).value(),(box.y-item.top()).value()};
        out->curve = path.curve ? path.curve : std::make_shared<Curve>(outline(item,box,path));
    }
    return out;
}

pixel_t exclusion(const floated_box& fb, pixel_t top, pixel_t height) {
    const auto& shape = *fb.contour;
    const double w = fb.pos.width.value(), h = fb.pos.height.value(), r = shape.margin;
    const double a = std::max(0.f,(top-fb.pos.top()).value())-shape.origin.y;
    const double b = std::min(fb.pos.height,(top+height)-fb.pos.top()).value()-shape.origin.y;
    if(b <= a || w <= 0 || h <= 0) return 0_px;
    double width = 0;
    const auto grow = [&](double gap) { return gap <= 0 ? r : std::sqrt(std::max(0.,r*r-gap*gap)); };
    if(shape.columns) {
        const double dy = h/shape.rows.size();
        for(size_t i=0; i<shape.rows.size(); ++i) {
            if(!shape.rows[i] || (i+1)*dy+r<=a || i*dy-r>=b) continue;
            const double gap = std::max(a-(i+1)*dy,i*dy-b);
            width = std::max(width,w*shape.rows[i]/shape.columns+grow(gap));
        }
    } else {
        // The outer exclusion is the extremum of the closed path across the
        // whole line band, expanded by a disk with radius shape-margin.
        const bool left = fb.float_side == float_left;
        const auto x = [&](double v) { return left ? v+shape.origin.x : w-v-shape.origin.x; };
        double inner = std::numeric_limits<double>::infinity();
        edges(*shape.curve,[&](Point p, Point q) {
            if(p.y > q.y) std::swap(p,q);
            if(q.y+r <= a || p.y-r >= b) return;
            const double start = x(p.x), end = x(q.x);
            const double slope = q.y == p.y ? 0. : (end-start)/(q.y-p.y);
            const auto sample = [&](double y, double pos) {
                const double pad = grow(std::max(a-y,y-b));
                width = std::max(width,pos+pad);
                inner = std::min(inner,pos-pad);
            };
            if(p.y >= a-r) sample(p.y,start);
            if(q.y <= b+r) sample(q.y,end);
            if(q.y == p.y) return;
            const auto at = [&](double y) {
                if(y > p.y && y < q.y) sample(y,start+slope*(y-p.y));
            };
            at(a); at(b);
            if(r > 0) {
                const double dy = r*std::abs(slope)/std::hypot(1.,slope);
                at(a-dy); at(b+dy);
            }
        });
        if(inner >= w || inner >= width) return 0_px;
    }
    return pixel_t(float(std::min(w,width)));
}
}

formatting_context::new_position formatting_context::place_inline_line(const el_position& el, pixel_t line_height) const {
    if(!m_has_shapes || !has_floats()) return place_to_left(el);
    // Shape exclusions shorten inline lines. Float placement, block layout
    // and clear continue to use the rectangular outer box.
    const auto height = std::max(1_px,line_height);
    const auto first = el.el_pos.y + m_current_top;
    auto top = first;
    for(unsigned attempt=0;; ++attempt) {
        auto left = m_current_left, right = left+el.container_width;
        pixel_t next = 0_px;
        const auto scan = [&](const std::list<floated_box>& floats, bool from_left) {
            for(const auto& fb : floats) {
                if(top >= fb.pos.bottom() || top+height <= fb.pos.top()) continue;
                const auto width = fb.contour ? shapes::exclusion(fb,top,height) : fb.pos.width;
                if(width <= 0_px) continue;
                if(from_left) left = std::max(left,fb.pos.left()+width);
                else right = std::min(right,fb.pos.right()-width);
                const auto below = fb.contour && attempt < 512 ? std::min(top+height,fb.pos.bottom()) : fb.pos.bottom();
                if(next <= top || below < next) next = below;
            }
        };
        scan(m_floats_left,true);
        scan(m_floats_right,false);
        if(next <= top || right-left >= el.el_pos.width)
            return {top!=first || left!=m_current_left,top!=first,top-m_current_top,left-m_current_left,
                    std::max(0_px,right-left)};
        top = next;
    }
}
}
