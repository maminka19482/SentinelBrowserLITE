#include "svg_paint.h"
#include "svg.h"
#include "svg_style.h"
#include "css_svg.h"
#include "css_paint.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html_tag.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace sbl {
namespace {
using namespace litehtml;
using Key = Interaction;
using Layer = background_layer;
using Origin = svg_origin;
using Repeat = svg_repeat;
using Part = SvgPaint::Part;

std::string rgb(web_color c) {
    const char digits[] = "0123456789abcdef";
    std::string value = "#";
    for(auto v : {c.red,c.green,c.blue}) {
        value += digits[v >> 4];
        value += digits[v & 15];
    }
    return value;
}

const svg_layers* get_layers(const html_tag& el, Key key) {
    const auto* prop = interaction_value(&el,key);
    return prop && prop->is<svg_layer_ptr>() ? prop->get<svg_layer_ptr>().get() : nullptr;
}

// CSS images are page resources. Only the page's container can resolve or
// request them. The SVG decoder receives sanitized local paint values only.
struct Texture {
    std::vector<svg_layer> layers;
    void resolve(const html_tag& el, bool fill, const SvgImageLookup& lookup) {
        const auto* sources = get_layers(el, fill ? Key::fill_image : Key::stroke_image);
        if(!sources) return;
        const auto* origins = get_layers(el, fill ? Key::fill_origin : Key::stroke_origin);
        const auto* positions = get_layers(el, fill ? Key::fill_position : Key::stroke_position);
        const auto* sizes = get_layers(el, fill ? Key::fill_size : Key::stroke_size);
        const auto* repeats = get_layers(el, fill ? Key::fill_repeat : Key::stroke_repeat);
        const auto doc = el.get_document();
        const auto& metrics = el.css().get_font_metrics();
        for(size_t i = 0; i < sources->layers.size(); ++i) {
            const auto get = [i](const svg_layers* list) -> const svg_layer& { return list->layers[i % list->layers.size()]; };
            svg_layer layer;
            auto& img = layer.source;
            img = get(sources).source;
            if(img.type == image::type_url) {
                if(img.url.empty()) continue;
                img.image_id = doc->container()->load_image(img.url,sources->baseurl,true);
                if(!lookup(*img.image_id)) {
                    if(img.m_gradient.is_empty()) continue;
                    img.type = image::type_gradient;
                }
            }
            if(img.type == image::type_none) continue;
            if(img.type == image::type_gradient) for(auto& stop : img.m_gradient.m_colors) {
                if(stop.length) doc->cvt_units(*stop.length,metrics,0_px);
                if(stop.color.is_current_color) stop.color = el.css().get_color();
            }
            if(origins) {
                layer.origin = get(origins).origin;
                layer.clip = get(origins).clip;
            }
            if(positions) layer.position = get(positions).position;
            if(sizes) layer.size = get(sizes).size;
            if(repeats) { layer.x = get(repeats).x; layer.y = get(repeats).y; }
            for(auto p : {&layer.position.x, &layer.position.y, &layer.size.width, &layer.size.height})
                doc->cvt_units(*p,metrics,0_px);
            layers.push_back(std::move(layer));
        }
    }
};

struct Premultiplied {
    unsigned char b = 0, g = 0, r = 0, a = 0;
    static Premultiplied color(web_color c) {
        return {mul(c.blue,c.alpha), mul(c.green,c.alpha), mul(c.red,c.alpha), c.alpha};
    }
    static unsigned char mul(unsigned x, unsigned y) { return static_cast<unsigned char>((x*y+127)/255); }
    void over(unsigned char* pixel, unsigned mask = 255) const {
        const auto inverse = 255 - mul(a,mask);
        const auto add = [&](unsigned char& channel, unsigned value) {
            channel = static_cast<unsigned char>(std::min(255, mul(value,mask) + mul(channel,inverse)));
        };
        add(pixel[0],b); add(pixel[1],g); add(pixel[2],r); add(pixel[3],a);
    }
};

struct Axis {
    float start = 0, extent = 0, step = 0;
    void place(float offset, float length, float size, Repeat mode, const css_length& distance, bool reverse) {
        if(!std::isfinite(size) || size < 0.001f || length <= 0) return;
        extent = size;
        if(mode == Repeat::space && size*2 <= length) {
            start = offset;
            step = (length-size)/(std::floor(length/size)-1);
            return;
        }
        if(mode == Repeat::round) extent = length/std::max(1.f,std::round(length/size));
        if(mode == Repeat::round || mode == Repeat::repeat) step = extent;
        const auto distance_px = distance.calc_percent(pixel_t(length-extent)).value();
        start = offset + (reverse ? length - extent - distance_px : distance_px);
    }
    bool local(float& point) const {
        point -= start;
        if(step > 0) point -= std::floor(point/step)*step;
        return point >= 0 && point < extent;
    }
};

position ink_bounds(const Raster& mask, float w, float h) {
    unsigned left = mask.width, right = 0, top = mask.height, bottom = 0;
    for(unsigned y = 0; y < mask.height; ++y) for(unsigned x = 0; x < mask.width; ++x) {
        if(!mask.pixels[(size_t(y)*mask.width+x)*4+3]) continue;
        left = std::min(left,x); right = std::max(right,x+1);
        top = std::min(top,y); bottom = std::max(bottom,y+1);
    }
    if(right <= left || bottom <= top) return {};
    return {w*left/mask.width,h*top/mask.height,w*(right-left)/mask.width,h*(bottom-top)/mask.height};
}

struct Boxes {
    position fill, stroke, content, padding, border;
    position get(Origin origin) const {
        switch(origin) {
        case Origin::fill: return fill;
        case Origin::stroke: return stroke;
        case Origin::padding: return padding;
        case Origin::border: return border;
        default: return content;
        }
    }
    Boxes(const html_tag& el, float w, float h) : content(0_px,0_px,w,h) {
        const auto& p = el.css().get_padding();
        const auto& b = el.css().get_borders();
        padding = content;
        margins extra;
        extra.left = p.left.calc_percent(w); extra.right = p.right.calc_percent(w);
        extra.top = p.top.calc_percent(w); extra.bottom = p.bottom.calc_percent(w);
        padding += extra;
        border = padding;
        extra.left = b.left.width.val(); extra.right = b.right.width.val();
        extra.top = b.top.width.val(); extra.bottom = b.bottom.width.val();
        border += extra;
    }
};

void apply_image(const html_tag& el, const svg_layer& layer, const Boxes& boxes,
                 const SvgImageLookup& lookup, const Raster& mask, Raster& dest) {
    const auto box = boxes.get(layer.origin);
    if(box.width <= 0_px || box.height <= 0_px) return;
    background bg;
    bg.m_image.push_back(layer.source);
    bg.m_size.push_back(layer.size);
    Layer tile;
    if(!bg.get_layer(0,box,&el,{},tile,&box)) return;
    Axis horizontal, vertical;
    horizontal.place(box.x.value(),box.width.value(),tile.origin_box.width.value(),layer.x,layer.position.x,layer.position.right);
    vertical.place(box.y.value(),box.height.value(),tile.origin_box.height.value(),layer.y,layer.position.y,layer.position.bottom);
    if(!(horizontal.extent > 0 && vertical.extent > 0)) return;
    tile.origin_box = {0_px,0_px,horizontal.extent,vertical.extent};
    const Raster* img = nullptr;
    std::unique_ptr<Layer::linear_gradient> linear;
    std::unique_ptr<Layer::radial_gradient> radial;
    std::unique_ptr<Layer::conic_gradient> conic;
    switch(bg.get_layer_type(0)) {
    case background::type_image: img = lookup(layer.source.image_id.value_or(0)); break;
    case background::type_linear_gradient: linear = bg.get_linear_gradient_layer(0,tile); break;
    case background::type_radial_gradient: radial = bg.get_radial_gradient_layer(0,tile); break;
    case background::type_conic_gradient: conic = bg.get_conic_gradient_layer(0,tile); break;
    default: break;
    }
    if(!img && !linear && !radial && !conic) return;
    if(img && (!img->width || !img->height || img->pixels.size() < size_t(img->width)*img->height*4)) return;
    const auto clip = boxes.get(layer.clip);
    for(unsigned y = 0; y < dest.height; ++y) {
        float v = (float(y)+.5f)*boxes.content.height.value()/dest.height;
        if(v < clip.top().value() || v >= clip.bottom().value() || !vertical.local(v)) continue;
        for(unsigned x = 0; x < dest.width; ++x) {
            const auto index = (size_t(y)*dest.width+x)*4;
            // White marks inherited paint, black marks an explicit paint on
            // top. Premultiplied intensity also includes edge coverage.
            const auto coverage = mask.pixels[index];
            if(!coverage) continue;
            float u = (float(x)+.5f)*boxes.content.width.value()/dest.width;
            if(u < clip.left().value() || u >= clip.right().value() || !horizontal.local(u)) continue;
            Premultiplied color;
            if(img) {
                const auto ix = std::min(img->width-1,unsigned(u/horizontal.extent*img->width));
                const auto iy = std::min(img->height-1,unsigned(v/vertical.extent*img->height));
                const auto* p = img->pixels.data()+(size_t(iy)*img->width+ix)*4;
                color = {p[0],p[1],p[2],p[3]};
            } else if(linear) {
                const float dx = linear->end.x-linear->start.x, dy = linear->end.y-linear->start.y;
                const float length = dx*dx+dy*dy;
                color = Premultiplied::color(paint::sample(*linear,length > 0 ? ((u-linear->start.x)*dx+(v-linear->start.y)*dy)/length : 1));
            } else if(radial) {
                const auto dx = (u-radial->position.x)/radial->radius.x, dy = (v-radial->position.y)/radial->radius.y;
                color = Premultiplied::color(paint::sample(*radial,std::hypot(dx,dy)));
            } else {
                const float turns = std::atan2(u-conic->position.x,conic->position.y-v)/6.283185307f-conic->angle/360;
                color = Premultiplied::color(paint::sample(*conic,turns-std::floor(turns)));
            }
            color.over(dest.pixels.data()+index,coverage);
        }
    }
}

void set_color(SvgPaint& style, const html_tag& el, bool fill) {
    const auto* value = interaction_value(&el,fill ? Key::fill_color : Key::stroke_color);
    if(!value) return;
    const auto key = fill ? "fill" : "stroke";
    const auto opacity = fill ? "fill-opacity" : "stroke-opacity";
    const auto initial = fill ? svg_paint(web_color::black) : svg_paint::none();
    const auto& selected = value->is<svg_paint>() ? value->get<svg_paint>() : initial;
    if(selected.type == svg_paint::paint_none) style.attributes[key] = "none";
    else if(selected.type == svg_paint::paint_url) style.attributes[key] = "url(" + selected.url + ")";
    else {
        const auto color = selected.color.is_current_color ? el.css().get_color() : selected.color;
        style.attributes[key] = rgb(color);
        if(color.alpha != 255) {
            double alpha = 1;
            if(auto it = style.attributes.find(opacity); it != style.attributes.end()) {
                std::string_view text = it->second;
                svg_style::number(text,alpha);
            }
            style.attributes[opacity] = svg_style::decimal(alpha*color.alpha/255.);
        }
    }
}

// Transfer only parsed presentation properties. Keep CSS image layers in the
// page renderer and never resolve a resource from within passive SVG content.
std::string presentation(const style& properties, const html_tag& el, size_t& substitutions) {
    std::string body;
    std::optional<style> resolved;
    const auto color = [](web_color c) {
        if(c.is_current_color) return std::string("currentColor");
        auto hex = rgb(c);
        if(c.alpha != 255) {
            constexpr auto digits = "0123456789abcdef";
            hex += digits[c.alpha >> 4]; hex += digits[c.alpha & 15];
        }
        return hex;
    };
    auto append = [&](string_id id, std::string_view name) {
        const auto* raw = properties.find_property(id);
        if(!raw) return;
        if(raw->m_has_var) {
            // The embedding SVG supplies inherited custom properties. Restrict
            // substitution to SVG values independent of the target DOM node.
            if(!resolved) {
                if(!substitutions || properties.property_count() > 128) return;
                --substitutions;
                resolved.emplace();
                resolved->combine(properties,[](string_id key) {
                    const auto option = Key(interaction_property_index(key));
                    return (option >= Key::fill_rule && option <= Key::d) || option == Key::fill_image ||
                           option == Key::stroke_image || key == _color_ || key == _width_ ||
                           key == _height_ || key == _opacity_ || key == _display_ || key == _visibility_;
                });
                bool inherited = false;
                if(!resolved->element_dependent(inherited)) resolved->subst_vars(&el);
            }
            raw = resolved->find_property(id);
            if(!raw || raw->m_has_var) return;
        }
        const auto& v = *raw->for_scheme(el.css().dark_scheme());
        std::string text;
        if(v.is<svg_paint>()) {
            const auto& paint = v.get<svg_paint>();
            if(paint.type == svg_paint::paint_none) {
                const auto image_key = name == "fill" ? Key::fill_image : Key::stroke_image;
                const auto* images = (resolved ? *resolved : properties).find_property(interaction_id(image_key));
                if(images && images->is<svg_layer_ptr>()) {
                    const auto& layers = images->get<svg_layer_ptr>()->layers;
                    for(const auto& layer : layers) if(layer.source.type != image::type_none) return;
                }
                text = "none";
            }
            else if(paint.type == svg_paint::paint_color) text = color(paint.color);
            else if(paint.url.starts_with('#') && paint.url.size() <= 129) text = "url(" + paint.url + ")";
        } else if(v.is<web_color>()) text = color(v.get<web_color>());
        else if(v.is<std::string>() && v.get<std::string>().size() <= 65536) text = v.get<std::string>();
        else if(v.is<css_length>() && (id == _width_ || id == _height_)) {
            auto length = v.get<css_length>();
            if(length.is_predefined() || length.is_expression()) return;
            if(length.units() != css_units_percentage) el.get_document()->cvt_units(length,el.css().get_font_metrics(),0_px);
            text = svg_style::decimal(length.val()) + (length.units() == css_units_percentage ? "%" : "px");
        } else if(id == _opacity_ && v.is<float>()) text = svg_style::decimal(v.get<float>());
        else if(id == _display_ && v.is<int>()) text = v.get<int>() == display_none ? "none" : "inline";
        else if(id == _visibility_ && v.is<int>()) text = v.get<int>() == visibility_visible ? "visible" : "hidden";
        else if((name == "fill" || name == "stroke") && v.is<css_wide>() && v.get<css_wide>() == css_wide::initial)
            text = name == "fill" ? "black" : "none";
        if(text.empty() || text.find_first_of(";{}!") != text.npos || body.size()+text.size()+name.size()+12 > 65536) return;
        body += name; body += ':'; body += text; body += raw->m_important ? "!important;" : ";";
    };
    for(auto id : {_color_,_width_,_height_,_opacity_,_display_,_visibility_}) append(id,_s(id));
    for(int i=int(Key::fill_rule); i<=int(Key::d); ++i) {
        const auto key = Key(i);
        if(key == Key::stroke) continue;
        const auto id = interaction_id(key);
        append(id,key == Key::fill_color ? "fill" : key == Key::stroke_color ? "stroke" : interaction_properties[i]);
    }
    return body;
}

bool read_selector(const css_selector& selector, const SvgSource& source, SvgPageRule& rule) {
    for(auto p=&selector; p; p=p->m_left.get()) {
        const auto& right = p->m_right;
        const bool target = p == &selector;
        if(rule.parts.size() >= 16 || right.m_attrs.size() > 9) return false;
        if(p->m_left && p->m_combinator != combinator_child && p->m_combinator != combinator_descendant) return false;
        const auto& tag = _s(right.m_tag);
        if(right.m_tag != star_id && (tag.size()>32 || (target && !(source.tags & SvgSource::bit(tag))))) return false;
        auto& part = rule.parts.emplace_back();
        if(right.m_tag != star_id) part.type = tag;
        part.child = p->m_combinator == combinator_child;
        for(const auto& attr : right.m_attrs) {
            if(attr.type != select_id && attr.type != select_class) return false;
            const auto& name = _s(attr.name);
            if(name.empty() || name.size()>128) return false;
            if(attr.type == select_id) {
                if(!part.id.empty() || (target && !(source.ids & SvgSource::bit(name)))) return false;
                part.id = name;
            } else {
                if(part.classes.size()>=8 || (target && !(source.classes & SvgSource::bit(name)))) return false;
                part.classes.push_back(name);
            }
        }
    }
    const auto& s = selector.m_specificity;
    rule.specificity = {unsigned(s.b),unsigned(s.c),unsigned(s.d)};
    if(selector.m_layer && selector.m_layer->parent) rule.layer = selector.m_layer->order;
    return true;
}

SvgPageRules page_styles(const html_tag& el, const SvgSource& source) {
    SvgPageRules page;
    const auto doc = el.get_document();
    page.quirks = doc->mode() == quirks_mode;
    size_t scanned = 0, bytes = 0, substitutions = 32;
    for(const auto& sel : doc->author_selectors()) {
        if(++scanned > 8192 || page.rules.size() >= 256) break;
        if(!sel->m_style || sel->m_container_query || !sel->is_media_valid()) continue;
        SvgPageRule rule;
        if(!read_selector(*sel,source,rule)) continue;
        rule.body = presentation(*sel->m_style,el,substitutions);
        if(rule.body.empty()) continue;
        if((bytes += rule.body.size()) > 65536) break;
        page.rules.push_back(std::move(rule));
    }
    if(!page.rules.empty()) {
        for(const element* p=&el; p && page.ancestors.size()<48; p=p->parent().get())
            page.ancestors.push_back({_s(p->tag()),p->get_attr("id",""),p->get_attr("class","")});
        std::reverse(page.ancestors.begin(),page.ancestors.end());
    }
    return page;
}
}

Raster paint_inline_svg(const Raster& source, const litehtml::html_tag& el,
                        size_t available, const SvgImageLookup& lookup) {
    if(!source.inline_svg || !source.width || !source.height) return {};
    const auto& retained = *source.inline_svg;
    SvgPaint style;
    const auto current = [&] {
        const auto color = el.css().get_color();
        style.attributes["color"] = rgb(color);
        style.current = {color.blue,color.green,color.red,color.alpha};
    };
    if(retained.uses_current_color) current();
    const auto rendering = interaction_keyword(&el,Key::shape_rendering);
    style.aliased = rendering.empty() ? retained.aliased : rendering == "crispedges" || rendering == "optimizespeed";
    const auto order = interaction_keyword(&el,Key::paint_order);
    const bool reverse = order.find("stroke") < order.find("fill");
    const auto align = interaction_keyword(&el,Key::stroke_align);
    const bool align_stroke = align == "inset" || align == "outset";
    for(const auto key : {Key::fill_rule, Key::linecap, Key::linejoin, Key::fill_opacity, Key::stroke_opacity,
                          Key::stroke_width, Key::miterlimit, Key::dasharray, Key::dashoffset}) {
        const auto token = interaction_keyword(&el,key);
        if(token.empty()) continue;
        const auto& name = _s(interaction_id(key));
        if(key == Key::fill_rule || key == Key::linecap || key == Key::linejoin) style.attributes[name] = token;
        else {
            std::string normalized;
            if(svg_style::numeric(name,lowcase(std::string(token)),normalized,retained.width,retained.height))
                style.attributes[name] = std::move(normalized);
        }
    }
    if(align_stroke) {
        double width = 1;
        std::string_view text = style.attributes["stroke-width"];
        svg_style::number(text,width);
        style.attributes["stroke-width"] = svg_style::decimal(2*width);
    }
    set_color(style,el,true);
    set_color(style,el,false);
    Texture fill, stroke;
    fill.resolve(el,true,lookup);
    stroke.resolve(el,false,lookup);
    const bool split = reverse || align_stroke || !fill.layers.empty() || !stroke.layers.empty();
    const bool root_style = !style.attributes.empty() || split || !rendering.empty();
    SvgSource rebuilt;
    if(!retained.fragment.empty()) {
        auto page = page_styles(el,retained);
        if(!root_style && page.rules.empty()) return {};
        if(!parse_svg(retained.fragment,rebuilt,page.rules.empty() ? nullptr : &page)) {
            if(!root_style || page.rules.empty() || !parse_svg(retained.fragment,rebuilt)) return {};
        }
        if(!root_style && !page.matched) return {};
        if(rebuilt.uses_current_color && !retained.uses_current_color) current();
    } else if(!root_style) return {};
    const auto& svg = retained.fragment.empty() ? retained : rebuilt;
    // Reserve space for the destination, independent paint pass and a mask,
    // including the transient native bitmap. Limit work on huge source images.
    const auto count = split ? 4u : 2u;
    if(available < count*4u) return {};
    const auto scale = std::min(1.,std::sqrt(double(available)/(count*4.*source.width*source.height)));
    const auto w = std::max(1u,unsigned(source.width*scale)), h = std::max(1u,unsigned(source.height*scale));
    if(size_t(w)*h*4*count > available) return {};
    const auto draw = [&](Part part) { style.part = part; return render_svg(svg,w,h,&style); };
    if(!split) return draw(Part::both);
    Boxes boxes(el,float(svg.width),float(svg.height));
    Raster result;
    for(bool is_fill : {!reverse,reverse}) {
        auto component = draw(is_fill ? Part::fill : Part::stroke);
        if(component.pixels.empty()) return {};
        const auto& texture = is_fill ? fill : stroke;
        if(!texture.layers.empty()) {
            auto mask = draw(is_fill ? Part::fill_mask : Part::stroke_mask);
            if(mask.pixels.empty()) return {};
            auto& active = is_fill ? boxes.fill : boxes.stroke;
            active = ink_bounds(mask,float(svg.width),float(svg.height));
            const auto opposite = is_fill ? Origin::stroke : Origin::fill;
            bool need_other = false;
            for(const auto& layer : texture.layers) need_other |= layer.origin == opposite || layer.clip == opposite;
            if(need_other) {
                // Release the working mask before drawing the other bounding box.
                mask = {};
                auto other = draw(is_fill ? Part::stroke_mask : Part::interior);
                if(other.pixels.empty()) return {};
                (is_fill ? boxes.stroke : boxes.fill) = ink_bounds(other,float(svg.width),float(svg.height));
                other = {};
                mask = draw(is_fill ? Part::fill_mask : Part::stroke_mask);
                if(mask.pixels.empty()) return {};
            }
            for(auto i = texture.layers.rbegin(); i != texture.layers.rend(); ++i)
                apply_image(el,*i,boxes,lookup,mask,component);
        }
        if(align_stroke && !is_fill) {
            const auto interior = draw(Part::interior);
            if(interior.pixels.empty()) return {};
            for(size_t i = 0; i < component.pixels.size(); i += 4) {
                const unsigned inside = interior.pixels[i+3];
                for(unsigned c = 0; c < 4; ++c)
                    component.pixels[i+c] = Premultiplied::mul(component.pixels[i+c],align == "inset" ? inside : 255-inside);
            }
        }
        if(result.pixels.empty()) result = std::move(component);
        else for(size_t i = 0; i < result.pixels.size(); i += 4) {
            auto* p = component.pixels.data()+i;
            Premultiplied{p[0],p[1],p[2],p[3]}.over(result.pixels.data()+i);
        }
    }
    return result;
}
}
