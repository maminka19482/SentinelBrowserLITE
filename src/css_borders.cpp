#include "css_borders.h"
#include "css_paint.h"
#include <litehtml/css_parser.h>
#include <litehtml/document.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace litehtml {
bool parse_two_lengths(const css_token_vector&, css_length[2], int);
namespace {
constexpr string_id colors[4] = {_border_top_color_, _border_right_color_, _border_bottom_color_, _border_left_color_};
constexpr int first_corner[4] = {0, 1, 3, 0}, second_corner[4] = {1, 2, 2, 3};
constexpr int expand_index(int i, int count) { return i < count ? i : count == 3 ? 1 : i % count; }

bool exponent(const css_token& t, float& result) {
    const auto name = t.ident();
    if(name == "round") result = 2;
    else if(name == "squircle") result = 4;
    else if(name == "bevel") result = 1;
    else if(name == "notch") result = 0;
    else if(name == "scoop") result = .5f;
    else if(name == "square") result = std::numeric_limits<float>::infinity();
    else if(t.type == CV_FUNCTION && equal_i(t.name(), "superellipse") && t.value.size() == 1) {
        const auto& parameter = t.value.front();
        if(parameter.ident() == "infinity") result = std::numeric_limits<float>::infinity();
        else if(parameter.ident() == "-infinity") result = 0;
        else {
            css_length k;
            if(!k.from_token(parameter, f_number) || !std::isfinite(k.val())) return false;
            result = std::exp2(std::clamp(k.val(), -16.f, 16.f));
        }
    } else return false;
    return true;
}

bool part(const css_token& t, border_part& out) {
    if(t.type == DIMENSION && equal_i(t.unit(), "fr")) {
        out.fraction = t.n.number;
        return std::isfinite(out.fraction) && out.fraction >= 0;
    }
    return out.length.from_token(t, f_length_percentage | f_positive);
}

pattern_ptr stripes(const css_token& t, document_container* container) {
    if(t.type != CV_FUNCTION || !equal_i(t.name(), "stripes") || t.value.empty() || t.value.size() > 192) return {};
    auto pattern = std::make_shared<border_pattern>();
    pattern->kind = border_pattern::stripes;
    for(const auto& stripe : parse_comma_separated_list(t.value)) {
        if(stripe.empty() || stripe.size() > 2 || pattern->segments.size() == 64) return {};
        auto& item = pattern->segments.emplace_back();
        const bool color_first = parse_color(stripe.front(), item.color, container);
        if(!color_first && (stripe.size() != 2 || !parse_color(stripe.back(), item.color, container))) return {};
        if(stripe.size() == 1) item.fraction = 1;
        else if(!part(stripe[color_first ? 1 : 0], item)) return {};
    }
    return pattern->segments.empty() ? nullptr : pattern;
}
}

string_id logical_corner_id(string_id physical, bool rtl) {
    if(physical >= _border_top_left_radius_x_ && physical <= _border_bottom_left_radius_y_)
        return border_id((int(physical) - int(_border_top_left_radius_x_)) ^ int(rtl));
    const int key = border_property_index(physical);
    return key >= corner && key < logical_corner ? border_id(logical_corner + ((key - corner) ^ int(rtl))) : physical;
}

void style::parse_border_option(string_id name, const css_token_vector& value, bool important, bool vars,
                                document_container* container) {
    const int key = border_property_index(name);
    if(value.empty() || value.size() > 128 || (key >= 0 && key < logical_radius)) return;
    const auto keyword = value.size() == 1 ? value.front().ident() : std::string();
    const bool wide = is_one_of(keyword, "inherit", "initial", "unset", "revert", "revert-layer");
    const auto emit = [&](string_id target, property_value parsed) {
        if(vars) {
            parsed = property_value(value, important, true);
            if(target != name) parsed.m_var_shorthand = name;
        } else if(wide) {
            if(keyword == "inherit") parsed = property_value(inherit{}, important);
            else parsed = property_value(keyword == "revert" ? css_wide::revert : keyword == "revert-layer" ?
                                         css_wide::revert_layer : css_wide::initial, important);
        }
        add_parsed_property(target, parsed);
    };
    if(key < 0) {
        // Let the standard parser validate widths, styles and colors together.
        // Put the parsed stripe pattern back into each corresponding color slot.
        if(vars) return add_parsed_property(name, property_value(value, important, true));
        if(value.size() > 4) return;
        css_token_vector normalized = value;
        pattern_ptr patterns[4];
        for(size_t i = 0; i < value.size(); ++i) {
            const auto& t = value[i];
            if(t.type != CV_FUNCTION || !equal_i(t.name(), "stripes")) continue;
            patterns[i] = stripes(t, container);
            if(!patterns[i]) return;
            normalized[i] = css_token(IDENT, "currentcolor");
        }
        style parsed;
        parsed.add_property(name, normalized, "", important, container);
        for(auto id : parsed.ordered_property_names()) {
            auto side = std::find(std::begin(colors),std::end(colors),id);
            if(side != std::end(colors)) {
                auto index = name == _border_color_ ? expand_index(int(side-colors),int(value.size())) : 0;
                if(name != _border_color_) while(index < int(value.size()) && !patterns[index]) ++index;
                if(index < int(value.size()) && patterns[index]) {
                    emit(id,property_value(patterns[index],important));
                    continue;
                }
            }
            emit(id,parsed.m_properties.at(id));
        }
        return;
    }
    if(key < corner) {
        const bool side = key >= side_radius;
        css_length rx[2], ry[2];
        if(!vars && !wide) {
            constexpr int flags = f_length_percentage | f_positive;
            if(!side) {
                if(!parse_two_lengths(value,rx,flags)) return;
                ry[0] = rx[1];
            } else {
                const auto slash = std::find_if(value.begin(),value.end(),[](const auto& t) {return t.ch == '/';});
                if(!parse_two_lengths(css_token_vector(value.begin(),slash),rx,flags)) return;
                if(slash == value.end()) { ry[0] = rx[0]; ry[1] = rx[1]; }
                else if(!parse_two_lengths(css_token_vector(slash+1,value.end()),ry,flags)) return;
            }
        }
        for(int i=0; i < (side ? 2 : 1); ++i) {
            const int idx = side ? (i ? second_corner : first_corner)[key-side_radius] : key-logical_radius;
            emit(border_id(radius_x+idx),property_value(rx[i],important));
            emit(border_id(radius_y+idx),property_value(ry[i],important));
        }
    } else if(key <= shape) {
        const int count = key == shape ? 4 : key >= side_shape ? 2 : 1;
        float powers[4]{};
        if(!wide && !vars) {
            if(value.size() > size_t(count)) return;
            for(size_t i=0; i<value.size(); ++i) if(!exponent(value[i],powers[i])) return;
        }
        for(int i=0;i<count;++i) {
            int target = key;
            if(count == 4) target = corner+i;
            else if(count == 2) target = (key >= logical_side_shape ? logical_corner : corner) +
                                         (i ? second_corner : first_corner)[(key-side_shape)%4];
            emit(border_id(target),property_value(powers[expand_index(i,int(value.size()))],important));
        }
    } else {
        std::shared_ptr<border_pattern> pattern;
        if(!wide && !vars && key == limit) {
            constexpr std::string_view kinds[] = {"all","sides","corners","top","right","bottom","left"};
            const auto word = value.front().ident();
            const auto found = std::find(std::begin(kinds),std::end(kinds),word);
            if(found == std::end(kinds) || value.size() > 2) return;
            const auto kind = static_cast<border_pattern::mode>(found-kinds);
            if((kind == border_pattern::all && value.size() > 1) || (kind >= border_pattern::top && value.size() != 2)) return;
            if(kind != border_pattern::all) {
                pattern = std::make_shared<border_pattern>();
                pattern->kind = kind;
                if(value.size() == 2 && !pattern->segments.emplace_back().length.from_token(value[1],f_length_percentage|f_positive)) return;
            }
        } else if(!wide && !vars && !is_one_of(keyword,"normal","none")) {
            pattern = std::make_shared<border_pattern>();
            pattern->kind = border_pattern::parts;
            for(const auto& t : value) if(!part(t,pattern->segments.emplace_back())) return;
        }
        if(key == clip_all) for(int i=0;i<4;++i) emit(border_id(clip_top+i),property_value(pattern_ptr(pattern),important));
        else emit(border_id(key >= clip_alias ? key-4 : key),property_value(pattern_ptr(pattern),important));
    }
}

void css_properties::compute_border_decoration(const html_tag& el, css_borders& borders) {
    std::shared_ptr<border_decoration> data;
    const auto parent = el.parent();
    const auto* inherited = parent ? parent->css().get_borders().decoration.get() : nullptr;
    const auto resolve = [&](string_id name, const pattern_ptr* fallback) -> pattern_ptr {
        const auto* specified = el.specified_property(name);
        if(!specified) return {};
        if(specified->is<inherit>() && fallback) return *fallback;
        if(!specified->is<pattern_ptr>() || !specified->get<pattern_ptr>()) return {};
        auto resolved = std::make_shared<border_pattern>(*specified->get<pattern_ptr>());
        for(auto& part : resolved->segments) {
            if(part.fraction < 0) el.get_document()->cvt_units(part.length,el.css().get_font_metrics(),0_px);
            if(part.color.is_current_color) part.color = el.css().get_color();
        }
        return resolved;
    };
    if(auto restriction = resolve(border_id(BorderOption::limit),inherited ? &inherited->limit : nullptr)) {
        data = std::make_shared<border_decoration>();
        data->limit = std::move(restriction);
    }
    for(int i = 0;i<4;++i) {
        auto& power = borders.radius.exponents[i];
        power = 2;
        if(auto* value = el.specified_property(border_id(corner+i))) {
            if(value->is<float>()) power = value->get<float>();
            else if(value->is<inherit>() && parent) power = parent->css().get_borders().radius.exponents[i];
        }
        auto clip = resolve(border_id(clip_top+i),inherited ? &inherited->clips[i] : nullptr);
        auto stripe = resolve(colors[i],inherited ? &inherited->stripes[i] : nullptr);
        if(!clip && !stripe) continue;
        if(!data) data = std::make_shared<border_decoration>();
        data->clips[i] = std::move(clip);
        data->stripes[i] = std::move(stripe);
    }
    auto picture = compute_nine_slice(el, image_border, inherited ? inherited->image : nullptr);
    auto mask = compute_nine_slice(el, image_mask, inherited ? inherited->mask : nullptr);
    if(picture || mask) {
        if(!data) data = std::make_shared<border_decoration>();
        data->image = std::move(picture);
        data->mask = std::move(mask);
    }
    borders.decoration = std::move(data);
}
}

namespace sbl::paint {
using namespace litehtml;
BorderPaint::BorderPaint(const borders& b, const position& box) : outer(box), inner(box), radius(b.radius), inner_radius(b.radius) {
    margins widths{b.left.width,b.right.width,b.top.width,b.bottom.width};
    inner -= widths;
    inner_radius -= widths;
    const border* faces[] = {&b.top,&b.right,&b.bottom,&b.left};
    const pixel_t starts[] = {radius.top_left_x,radius.top_right_y,radius.bottom_left_x,radius.top_left_y};
    const pixel_t ends[] = {radius.top_right_x,radius.bottom_right_y,radius.bottom_right_x,radius.bottom_left_y};
    const auto segments = [](const border_pattern& pattern,float extent,std::vector<Run>& runs) {
        double fixed = 0, fr = 0;
        runs.reserve(pattern.segments.size());
        for(const auto& part : pattern.segments) {
            if(part.fraction < 0) fixed += part.length.calc_percent(pixel_t(extent)).value();
            else fr += part.fraction;
        }
        const double unit = fr > 0 ? std::max(0.,extent-fixed)/fr : 0;
        double distance = 0;
        for(const auto& part : pattern.segments) {
            distance += part.fraction >= 0 ? part.fraction * unit : part.length.calc_percent(pixel_t(extent)).value();
            runs.push_back({float(distance),part.color});
        }
    };
    for(int i = 0;i<4;++i) {
        auto& edge = edges[i];
        edge.width = faces[i]->width.value();
        edge.style = faces[i]->style;
        edge.color = faces[i]->color;
        edge.to = edge.length = (i%2 ? box.height : box.width).value();
        if(!b.decoration || !edge.width) continue;
        const auto& data = *b.decoration;
        if(data.clips[i]) segments(*data.clips[i],edge.length,edge.clips);
        if(data.stripes[i]) segments(*data.stripes[i],edge.width,edge.stripes);
        if(!data.limit) continue;
        const auto& rule = *data.limit;
        const auto size = rule.segments.empty() ? css_length(0) : rule.segments[0].length;
        const float distance = size.calc_percent(pixel_t(edge.length)).value();
        const float first = starts[i].value(), last = ends[i].value();
        const float start = size.units() == css_units_percentage ? distance : first+distance;
        const float end = size.units() == css_units_percentage ? distance : last+distance;
        if(rule.kind == border_pattern::sides) {
            const float margin = rule.segments.empty() ? 0 : (edge.length-distance)*.5f;
            edge.from = std::max(first,margin);
            edge.to = edge.length-std::max(last,margin);
        } else if(rule.kind == border_pattern::corners) {
            edge.from = start;
            edge.to = edge.length-end;
            edge.invert = true;
        } else {
            const int selected = int(rule.kind)-border_pattern::top;
            if(selected == (i+2)%4) edge.to = 0;
            else if(selected != i) {
                if(selected == 0 || selected == 3) edge.to = start;
                else edge.from = edge.length-end;
            }
        }
    }
}

Color BorderPaint::operator()(float x,float y) const {
    if(distance(outer,radius,x,y) > 0) return Color::transparent;
    if(inner.width > 0_px && inner.height > 0_px && distance(inner,inner_radius,x,y) <= 0) return Color::transparent;
    const float u = x-outer.x.value(), v = y-outer.y.value();
    const float depths[] = {v,outer.width.value()-u,outer.height.value()-v,u};
    float ratio = std::numeric_limits<float>::max();
    int side = -1;
    for(int i=0;i<4;++i) if(edges[i].width>0 && depths[i] < edges[i].width*ratio) {
        ratio = depths[i]/edges[i].width;
        side = i;
    }
    if(side < 0) return Color::transparent;
    const auto& edge = edges[side];
    const float along = side%2 ? v : u;
    if(edge.style == border_style_none || edge.style == border_style_hidden ||
        ((along >= edge.from && along < edge.to) == edge.invert)) return Color::transparent;
    const auto compare = [](float coordinate,const Run& run) { return coordinate < run.end; };
    if(!edge.clips.empty()) {
        const auto clip = std::upper_bound(edge.clips.begin(),edge.clips.end(),along,compare);
        if((clip-edge.clips.begin())%2) return Color::transparent;
    }
    // Measure curved corners between the outer and inner contours as a
    // fraction of this side's width, so decorative bands follow the curve.
    if(!edge.stripes.empty() || edge.style == border_style_double || edge.style == border_style_dotted) {
        const float a = -distance(outer,radius,x,y), b = distance(inner,inner_radius,x,y);
        if(a+b > 0) ratio = a/(a+b);
    }
    if(edge.style == border_style_double && edge.width >= 3 && ratio > 1.f/3 && ratio < 2.f/3) return Color::transparent;
    if(edge.style == border_style_dashed && std::fmod(along,edge.width*6) >= edge.width*3) return Color::transparent;
    if(edge.style == border_style_dotted) {
        const float dx = std::fmod(along/edge.width,2.f)-.5f, dy = ratio-.5f;
        if(dx*dx+dy*dy > .25f) return Color::transparent;
    }
    if(edge.stripes.empty()) return edge.color;
    const auto stripe = std::upper_bound(edge.stripes.begin(),edge.stripes.end(),edge.width*ratio,compare);
    return stripe == edge.stripes.end() ? Color::transparent : stripe->color;
}
}
