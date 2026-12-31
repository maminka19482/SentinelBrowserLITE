#include "css_offset.h"
#include "css_images.h"
#include "css_paths.h"
#include "svg_style.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/render_item.h>
#include <litehtml/style.h>

#include <algorithm>
#include <cmath>

namespace litehtml {
using Key = TransformOption;
namespace shapes {
// Flatten a CSS path once, at parse time. A move creates a zero-length gap,
// preserving the length and heading across disjoint SVG subpaths.
bool svg_curve(std::string_view data, Curve& curve) {
    using namespace sbl::svg_style;
    if(data.size()>65536 || !path(data)) return false;
    data = strip(data);
    Point p, start, control;
    char prev = 0;
    while(!data.empty()) {
        const char letter = data.front();
        char cmd = letter | 32;
        const bool relative = cmd == letter;
        data = strip(data.substr(1));
        curve.closed = cmd == 'z';
        if(curve.closed) {
            if(!curve.append(p=start)) return false;
            prev = cmd;
            continue;
        }
        // Arc flags are single digits. Adjacent flags need no separator.
        const int count = cmd == 'a' ? 7 : cmd == 'c' ? 6 : cmd == 'q' || cmd == 's' ? 4 : cmd == 'h' || cmd == 'v' ? 1 : 2;
        do {
            double n[7]{};
            for(int i=0; i<count; ++i) {
                if(!data.empty() && data.front()==',') data=strip(data.substr(1));
                if(cmd=='a' && (i==3 || i==4)) { n[i] = data.front()-'0'; data.remove_prefix(1); }
                else if(!number(data,n[i]) || std::abs(n[i]) > css_length::max_math_pixels) return false;
                data = strip(data);
            }
            const auto origin = relative ? p : Point{};
            const auto pair = [&](int i) { return origin + Point{n[i],n[i+1]}; };
            const auto end = cmd == 'h' ? Point{origin.x+n[0],p.y} : cmd == 'v' ? Point{p.x,origin.y+n[0]} : pair(count-2);
            if(cmd=='m') {
                start = end;
                if(!curve.append(end,true)) return false;
                cmd = 'l';
            } else if(cmd=='c' || cmd=='s' || cmd=='q' || cmd=='t') {
                const bool cubic = cmd=='c' || cmd=='s';
                const bool smooth = cubic ? prev=='c' || prev=='s' : prev=='q' || prev=='t';
                const Point c1 = cmd=='c' || cmd=='q' ? pair(0) : smooth ? p*2-control : p;
                const Point c2 = cubic ? pair(count-4) : c1;
                control = c2;
                for(int i=1;i<=32;++i) {
                    const double t=i/32., u=1-t;
                    if(!curve.append(cubic ? p*(u*u*u)+c1*(3*u*u*t)+c2*(3*u*t*t)+end*(t*t*t) :
                                             p*(u*u)+c1*(2*u*t)+end*(t*t))) return false;
                }
            } else if(cmd=='a' && n[0]>0 && n[1]>0 && (end.x!=p.x || end.y!=p.y)) {
                // SVG endpoint-to-center conversion. Enlarge radii that cannot
                // span the two endpoints, then sample the requested sweep.
                const double phi = n[2]*pi/180, c=std::cos(phi), s=std::sin(phi);
                const auto delta=(p-end)*.5;
                double rx=n[0], ry=n[1];
                const double x=c*delta.x+s*delta.y, y=c*delta.y-s*delta.x;
                const double scale=std::max(1.,std::hypot(x/rx,y/ry));
                rx*=scale; ry*=scale;
                const double norm=(x/rx)*(x/rx)+(y/ry)*(y/ry);
                const double k=(n[3]==n[4]?-1.:1.)*std::sqrt(std::max(0.,(1-norm)/norm));
                const double cx=k*rx*y/ry, cy=-k*ry*x/rx;
                const Point center=(p+end)*.5+Point{c*cx-s*cy,s*cx+c*cy};
                const double a=std::atan2((y-cy)/ry,(x-cx)/rx);
                double sweep=std::atan2((-y-cy)/ry,(-x-cx)/rx)-a;
                if(n[4] && sweep<0) sweep+=2*pi;
                if(!n[4] && sweep>0) sweep-=2*pi;
                for(int i=1;i<48;++i) {
                    const double theta=a+sweep*i/48, dx=rx*std::cos(theta), dy=ry*std::sin(theta);
                    if(!curve.append(center+Point{c*dx-s*dy,s*dx+c*dy})) return false;
                }
                if(!curve.append(end)) return false;
            } else if(!curve.append(end)) return false;
            prev = cmd;
            p = end;
        } while(!data.empty() && (data.front() | 32) < 'a');
    }
    return !curve.points.empty();
}

bool coordinate(const Tokens& tokens, int& i, Coord& out) {
    if(i+3 < int(tokens.size())) {
        const auto a=tokens[i].ident(), b=tokens[i+2].ident();
        const bool x=is_one_of(a,"left","right"), y=is_one_of(a,"top","bottom");
        if((x && is_one_of(b,"top","bottom")) || (y && is_one_of(b,"left","right"))) {
            if(!out.x.from_token(tokens[i+(x?1:3)],f_length_percentage) ||
               !out.y.from_token(tokens[i+(y?1:3)],f_length_percentage)) return false;
            out.from_end_x=(x?a:b)=="right";
            out.from_end_y=(y?a:b)=="bottom";
            i+=4;
            return out.specified=true;
        }
    }
    if(i>=int(tokens.size()) || !parse_bg_position(tokens,i,out.x,out.y,true)) return false;
    out.specified=true;
    return true;
}
bool angle_value(const css_token& token, double& result) {
    float angle=0;
    if(token.type==NUMBER || !parse_angle(token,angle) || !std::isfinite(angle)) return false;
    result=std::remainder(angle,360.)*pi/180;
    return true;
}
bool parse_shape(const css_token& token, Path& path) {
    if(token.type!=CV_FUNCTION) return false;
    const auto name=lowcase(token.name());
    const auto& args=token.value;
    const int size=int(args.size());
    int i=0;
    if(name=="path" || name=="polygon") {
        if(size>1 && is_one_of(args[0].ident(),"evenodd","nonzero") && args[1].type==COMMA) {
            path.evenodd=args[0].ident()=="evenodd";
            i=2;
        }
        if(name=="path") {
            if(size!=i+1 || args[i].type!=STRING) return false;
            auto curve=std::make_shared<Curve>();
            if(!svg_curve(args[i].str(),*curve)) return false;
            path.shape=Shape::path;
            path.curve=std::move(curve);
            return true;
        }
        if(size-i<2 || size-i>3*1024 || (size-i)%3!=2) return false;
        path.shape=Shape::polygon;
        for(;i<size;i+=3) {
            if(!path.values.emplace_back().from_token(args[i],f_length_percentage) ||
               !path.values.emplace_back().from_token(args[i+1],f_length_percentage) ||
               (i+2<size && args[i+2].type!=COMMA)) return false;
        }
        return true;
    }
    if(is_one_of(name,"inset","rect","xywh")) {
        object_view_value rect;
        if(!parse_rectangle(token,rect,&path.radii)) return false;
        path.shape=name=="rect" ? Shape::rect : name=="xywh" ? Shape::xywh : Shape::inset;
        path.values=std::move(rect.edges);
        return true;
    }
    if(name=="ray") {
        path.shape=Shape::ray;
        bool angle=false, extent=false;
        while(i<size) {
            const auto& arg=args[i++];
            const auto word=arg.ident();
            if(word=="at" && !path.center.specified) {
                if(!coordinate(args,i,path.center)) return false;
            } else if(word=="contain" && !path.contain) path.contain=true;
            else if(!angle && angle_value(arg,path.bearing)) angle=true;
            else if(!extent) {
                extent=true;
                if(word=="closest-side") path.size=RaySize::closest;
                else if(word=="farthest-side") path.size=RaySize::farthest;
                else if(word=="closest-corner") path.size=RaySize::near_corner;
                else if(word=="farthest-corner") path.size=RaySize::far_corner;
                else if(word=="sides") path.size=RaySize::sides;
                else return false;
            } else return false;
        }
        return angle;
    }
    if(name!="circle" && name!="ellipse") return false;
    path.shape=name=="circle"?Shape::circle:Shape::ellipse;
    if(i<size && args[i].ident()!="at") {
        const int count=name=="circle"?1:2;
        if(size<count) return false;
        while(i<count) {
            auto& r=path.values.emplace_back();
            const auto word=args[i].ident();
            if(is_one_of(word,"closest-side","farthest-side")) r.predef(word=="closest-side"?0:1);
            else if(!r.from_token(args[i],f_length_percentage|f_positive)) return false;
            ++i;
        }
    }
    return i==size || (args[i++].ident()=="at" && coordinate(args,i,path.center) && i==size);
}

bool read_path(const Tokens& tokens, int& i, int end, Path& path) {
    if(i>=end) return false;
    if(tokens[i].ident()=="none") { ++i; return true; }
    bool box=false, shape=false;
    for(;i<end;++i) {
        const auto word=tokens[i].ident();
        if(!box && is_one_of(word,"margin-box","border-box","padding-box","content-box","fill-box","stroke-box","view-box")) {
            box=true;
            if(is_one_of(word,"content-box","fill-box")) path.box=Box::content;
            else if(word=="padding-box") path.box=Box::padding;
            else if(word=="margin-box") path.box=Box::margin;
            else path.box=Box::border;
        } else if(!shape && parse_shape(tokens[i],path)) shape=true;
        else break;
    }
    if(box && !shape) { path.box_only=true; path.shape=Shape::inset; path.values=length_vector(4,css_length(0)); }
    return box || shape;
}
}

using namespace shapes;

struct offset_values {
    Coord position, anchor;
    Path path;
    css_length distance{0};
    double rotation=0;
    bool follow=true, automatic=false;
};

offset_ptr parse_offset(TransformOption key, const Tokens& tokens) {
    auto out=std::make_shared<offset_values>();
    int i=0, end=int(tokens.size());
    if(!end || end>16) return {};
    const auto anchor=[&]() {
        if(i>=end) return false;
        if(tokens[i].ident()=="auto") { ++i; return true; }
        return coordinate(tokens,i,out->anchor);
    };
    const auto position=[&]() {
        const auto word=tokens[i].ident();
        if(is_one_of(word,"auto","normal")) { ++i; out->automatic=word=="auto"; return true; }
        return coordinate(tokens,i,out->position);
    };
    const auto rotate=[&]() {
        bool flag=false, angle=false, reverse=false;
        while(i<end) {
            const auto word=tokens[i].ident();
            if(!flag && is_one_of(word,"auto","reverse")) { flag=true; reverse=word=="reverse"; }
            else if(!angle && angle_value(tokens[i],out->rotation)) angle=true;
            else break;
            ++i;
        }
        out->follow=flag;
        if(reverse) out->rotation+=pi;
        return flag || angle;
    };
    if(key==Key::offset_anchor) { if(!anchor()) return {}; }
    else if(key==Key::offset_position) { if(!position()) return {}; }
    else if(key==Key::offset_distance) { if(!out->distance.from_token(tokens[i++],f_length_percentage)) return {}; }
    else if(key==Key::offset_rotate) { if(!rotate()) return {}; }
    else if(key==Key::offset_path) { if(!read_path(tokens,i,end,out->path)) return {}; }
    else if(key==Key::offset) {
        bool placed=position();
        if(!placed || (i<end && tokens[i].ch!='/')) {
            if(!read_path(tokens,i,end,out->path)) return {};
            bool distance=false, rotation=false;
            while(i<end && tokens[i].ch!='/') {
                if(!distance && out->distance.from_token(tokens[i],f_length_percentage)) { ++i; distance=true; }
                else if(!rotation && rotate()) rotation=true;
                else return {};
            }
        }
        if(i<end) { ++i; if(!anchor()) return {}; }
    } else return {};
    return i==end && out->path.box != Box::margin ? out : offset_ptr{};
}

offset_ptr compute_offset(const html_tag* el, const font_metrics& metrics, const offset_parts& parts) {
    if(!parts[1] || parts[1]->path.shape==Shape::none) return {};
    auto out=std::make_shared<offset_values>();
    out->path=parts[1]->path;
    if(parts[0]) { out->position=parts[0]->position; out->automatic=parts[0]->automatic; }
    if(parts[2]) out->distance=parts[2]->distance;
    if(parts[3]) { out->follow=parts[3]->follow; out->rotation=parts[3]->rotation; }
    if(parts[4]) out->anchor=parts[4]->anchor;
    const auto doc=el->get_document();
    const auto resolve=[&](css_length& v) { if(!v.is_predefined()) doc->cvt_units(v,metrics,0_px); };
    for(auto* p:{&out->position,&out->anchor,&out->path.center}) { resolve(p->x); resolve(p->y); }
    resolve(out->distance);
    for(auto& v:out->path.values) resolve(v);
    for(auto& v:out->path.radii) resolve(v);
    return out;
}

namespace shapes {
double length(const css_length& value, double base) {
    if(value.units()==css_units_percentage && !value.is_expression()) return base*(value.val()/100.);
    return value.calc_percent(pixel_t(float(base))).value();
}
Point point(const Coord& at, const position& box) {
    const auto dx=length(at.x,box.width.value()), dy=length(at.y,box.height.value());
    return {at.from_end_x ? box.right().value()-dx : box.left().value()+dx,
            at.from_end_y ? box.bottom().value()-dy : box.top().value()+dy};
}
position reference(const render_item& item, Box box) {
    auto parent=item.parent();
    const auto pos=item.css().get_position();
    const bool fixed=pos==element_position_fixed, absolute=pos==element_position_absolute;
    // The offset is in the same local coordinates as item.pos(). Cross any
    // intervening wrappers when the positioning ancestor is farther up.
    position result;
    while(parent && (absolute || fixed) && !parent->establishes_positioning_context(fixed) &&
          (fixed || parent->css().get_position()==element_position_static)) {
        result.x-=parent->pos().x;
        result.y-=parent->pos().y;
        parent=parent->parent();
    }
    if(!parent) {
        position viewport;
        item.src_el()->get_document()->container()->get_viewport(viewport);
        result.width=viewport.width;
        result.height=viewport.height;
    } else {
        result.width=parent->pos().width;
        result.height=parent->pos().height;
        if(box!=Box::content) result+=parent->get_paddings();
        if(box==Box::border || box==Box::margin) result+=parent->get_borders();
        if(box==Box::margin) result+=parent->get_margins();
    }
    return result;
}
double used_distance(const css_length& distance, double total, bool loop) {
    if(!total) return 0;
    const double d=length(distance,total);
    if(!loop) return std::clamp(d,0.,total);
    double result=std::fmod(d,total);
    return result<0 ? result+total : result;
}
Point interpolate(const Curve& curve, const css_length& distance, double& heading) {
    const double total=curve.length();
    if(!total) return curve.points.front().point;
    const double d=used_distance(distance,total,curve.closed);
    auto it=std::upper_bound(curve.points.begin(),curve.points.end(),d,[](double v,const Vertex& p){ return v<p.distance; });
    if(it==curve.points.end()) {
        --it;
        while(it!=curve.points.begin() && (it-1)->distance==it->distance) --it;
    }
    const auto& prev=*(it-1);
    const Point delta=it->point-prev.point;
    heading=std::atan2(delta.y,delta.x);
    return prev.point+delta*((d-prev.distance)/(it->distance-prev.distance));
}
Point sample_ray(const Path& path, const css_length& distance, const render_item& item, Point center,
                 double width, double height, double& heading) {
    heading=path.bearing-pi/2;
    const Point direction{std::cos(heading),std::sin(heading)};
    const bool far=path.size==RaySize::farthest || path.size==RaySize::far_corner;
    const auto choose=[&](double a, double b) { return far ? std::max(std::abs(a),std::abs(b)) : std::min(std::abs(a),std::abs(b)); };
    const double x=choose(center.x,width-center.x), y=choose(center.y,height-center.y);
    double total=choose(x,y);
    if(path.size==RaySize::near_corner || path.size==RaySize::far_corner) total=std::hypot(x,y);
    else if(path.size==RaySize::sides) {
        const auto edge=[](double p, double size, double v) {
            if(p<=0 || p>=size) return 0.;
            if(!v) return double(css_length::max_math_pixels);
            return v>0 ? (size-p)/v : -p/v;
        };
        total=std::min(edge(center.x,width,direction.x),edge(center.y,height,direction.y));
    }
    if(path.contain) total=std::max(0.,total-.5*std::max(item.content_width().value(),item.content_height().value()));
    const double d=length(distance,total);
    return center+direction*(path.contain ? std::clamp(d,0.,total) : d);
}
Point ellipse_radii(const Path& path, Point center, double w, double h) {
    const auto radius=[&](int i, double size, double p) {
        const bool circle=path.shape==Shape::circle;
        const auto* r=path.values.empty() ? nullptr : &path.values[i];
        if(r && !r->is_predefined()) return length(*r,circle ? std::hypot(w,h)/std::sqrt(2.) : size);
        const auto choose=[&](double a, double b) {
            return r && r->predef() ? std::max(std::abs(a),std::abs(b)) : std::min(std::abs(a),std::abs(b));
        };
        return circle ? choose(choose(center.x,w-center.x),choose(center.y,h-center.y)) : choose(p,size-p);
    };
    const double rx=radius(0,w,center.x), ry=path.shape==Shape::circle ? rx : radius(1,h,center.y);
    return {std::max(0.,rx),std::max(0.,ry)};
}
Point sample_ellipse(const Path& path, const css_length& distance, Point center, double w, double h, double& heading) {
    const auto [rx,ry]=ellipse_radii(path,center,w,h);
    double theta=0;
    if(rx==ry) {
        if(rx) theta=used_distance(distance,2*pi*rx,true)/rx;
    } else {
        // Integrate the ellipse speed over a quadrant and reuse symmetry.
        constexpr int steps=64;
        constexpr double dt=pi/(2*steps);
        double arc[steps+1]{};
        for(int j=0;j<steps;++j) {
            const double angle=(j+.5)*dt;
            arc[j+1]=arc[j]+dt*std::hypot(rx*std::sin(angle),ry*std::cos(angle));
        }
        const double quarter=arc[steps], d=used_distance(distance,4*quarter,true);
        const int quadrant=std::min(3,int(d/quarter));
        const double part=quadrant%2 ? (quadrant+1)*quarter-d : d-quadrant*quarter;
        const int j=std::clamp(int(std::upper_bound(arc,arc+steps+1,part)-arc)-1,0,steps-1);
        const double t=dt*(j+(part-arc[j])/(arc[j+1]-arc[j]));
        theta=quadrant*pi/2+(quadrant%2 ? pi/2-t : t);
    }
    const double c=std::cos(theta), s=std::sin(theta);
    heading=std::atan2(ry*c,-rx*s);
    return center+Point{rx*c,ry*s};
}

Curve polygon(const Path& path, double w, double h) {
    const auto& v=path.values;
    const auto len=[&](size_t i, double scale, double fallback=0) {
        return v[i].is_predefined() ? fallback : length(v[i],scale);
    };
    Curve curve;
    if(path.shape==Shape::polygon) {
        curve.points.reserve(v.size()/2+1);
        for(size_t i=0;i<v.size();i+=2) if(!curve.append({len(i,w),len(i+1,h)})) return {};
    } else {
        double left, right, top, bottom;
        if(path.shape==Shape::xywh) {
            left=len(0,w); top=len(1,h); right=left+len(2,w); bottom=top+len(3,h);
        } else {
            left=len(3,w); top=len(0,h);
            if(path.shape==Shape::rect) {
                right=len(1,w,w); bottom=len(2,h,h);
            } else {
                right=len(1,w); bottom=len(2,h);
                if(left+right>w && left+right>0) { left*=w/(left+right); right=w-left; }
                if(top+bottom>h && top+bottom>0) { top*=h/(top+bottom); bottom=h-top; }
                right=w-right; bottom=h-bottom;
            }
        }
        right=std::max(left,right); bottom=std::max(top,bottom);
        const double width=right-left, height=bottom-top;
        // Adjacent corner radii shrink together until all four sides fit.
        Point radii[4]{};
        if(path.radii.size()==8) {
            for(int i=0;i<4;++i) radii[i]={std::max(0.,length(path.radii[i],width)),std::max(0.,length(path.radii[i+4],height))};
            double factor=1;
            const auto fit=[&](double x,double y) { if(x>y) factor=std::min(factor,y/x); };
            fit(radii[0].x+radii[1].x,width); fit(radii[2].x+radii[3].x,width);
            fit(radii[1].y+radii[2].y,height); fit(radii[3].y+radii[0].y,height);
            for(auto& r:radii) r=r*factor;
        }
        curve.points.reserve(path.radii.empty() ? 5 : 70);
        if(!curve.append({left+radii[0].x,top})) return {};
        for(int i=1;i<=4;++i) {
            const Point corner{i<3 ? right : left,i==2 || i==3 ? bottom : top};
            const auto r=radii[i%4];
            if(!r.x || !r.y) {
                if(i<4 && !curve.append(corner)) return {};
                continue;
            }
            const auto center=corner+Point{i<3 ? -r.x : r.x,i==2 || i==3 ? -r.y : r.y};
            for(int j=0;j<=16;++j) {
                const double angle=(i-2+j/16.)*pi/2;
                if(!curve.append(center+Point{r.x*std::cos(angle),r.y*std::sin(angle)})) return {};
            }
        }
    }
    if(!curve.points.empty()) curve.append(curve.points.front().point);
    curve.closed=true;
    return curve;
}
}

offset_sample sample_offset(const render_item& item, const position& box, double origin_x, double origin_y,
                            const offset_values& style) {
    const auto& path=style.path;
    const auto ref=reference(item,path.box);
    const Point top_left{ref.x.value(),ref.y.value()};
    const double w=ref.width.value(), h=ref.height.value();
    const auto anchor=style.anchor.specified ? point(style.anchor,box) : Point{origin_x,origin_y};
    const auto center=path.center.specified ? point(path.center,ref) : style.automatic ?
        Point{item.content_left().value(),item.content_top().value()} : point(style.position,ref);
    double heading=0;
    Point target;
    switch(path.shape) {
        case Shape::ray: target=sample_ray(path,style.distance,item,center-top_left,w,h,heading); break;
        case Shape::ellipse:
        case Shape::circle: target=sample_ellipse(path,style.distance,center-top_left,w,h,heading); break;
        case Shape::polygon:
        case Shape::rect:
        case Shape::xywh:
        case Shape::inset: {
            auto curve=polygon(path,w,h);
            if(!curve.points.empty()) target=interpolate(curve,style.distance,heading);
            break;
        }
        case Shape::path: target=interpolate(*path.curve,style.distance,heading); break;
        default: return {};
    }
    target=target+top_left;
    return {target.x,target.y,anchor.x,anchor.y,style.rotation+(style.follow ? heading : 0)};
}

void append_offset_signature(std::string& out, const offset_values& style) {
    const auto& path=style.path;
    const auto add=[&](const css_length& l) { out+=l.to_string(); out+=' '; };
    out+='P'; out+=char(path.shape); out+=char(path.box); out+=char(path.size);
    out+=char(path.contain+2*style.follow+4*style.automatic);
    out+=std::to_string(path.bearing)+' '+std::to_string(style.rotation)+' ';
    for(auto* c:{&style.position,&style.anchor,&path.center}) {
        out+=char(c->specified+2*c->from_end_x+4*c->from_end_y);
        add(c->x); add(c->y);
    }
    add(style.distance);
    for(const auto& v:path.values) add(v);
    for(const auto& v:path.radii) add(v);
    if(path.curve) {
        out+=char(path.curve->closed);
        for(const auto& p:path.curve->points) {
            out.append(reinterpret_cast<const char*>(&p.point),sizeof(p.point));
            out.append(reinterpret_cast<const char*>(&p.distance),sizeof(p.distance));
        }
    }
}
}
