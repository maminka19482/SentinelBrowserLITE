#include "css_images.h"
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>
#include <litehtml/style.h>
#include <algorithm>
#include <cmath>

namespace litehtml {
namespace {
enum class fit { fill, contain, cover, none, down, cover_down };

// CSS Images properties are only consumed by image layout and paint. Keep the
// typed data on the existing shared declarations, outside of per-node state.
template<class T>
const T* get(const element& el, string_id key, bool inherited = false) {
    auto* current = dynamic_cast<const html_tag*>(&el);
    while (current) {
        const auto* v = current->specified_property(key);
        if (v && v->is<T>()) return &v->get<T>();
        if (v ? !v->is<inherit>() : !inherited) break;
        current = dynamic_cast<const html_tag*>(current->parent().get());
    }
    return nullptr;
}

bool object_position(const css_token_vector& tokens, object_position_value& out) {
    if (tokens.size() <= 2) {
        int i = 0;
        return parse_bg_position(tokens, i, out.x, out.y, true) && i == static_cast<int>(tokens.size());
    }
    if (tokens.size() != 4) return false;
    bool horizontal = false, vertical = false;
    for (size_t i = 0; i < tokens.size(); i += 2) {
        const auto word = tokens[i].ident();
        const bool x = is_one_of(word, "left", "right");
        if (x ? horizontal : vertical || !is_one_of(word, "top", "bottom")) return false;
        (x ? horizontal : vertical) = true;
        (x ? out.right : out.bottom) = is_one_of(word, "right", "bottom");
        if (!(x ? out.x : out.y).from_token(tokens[i+1], f_length_percentage)) return false;
    }
    return true;
}

}

bool parse_rectangle(const css_token& token, object_view_value& out, length_vector* radii) {
    if (token.type != CV_FUNCTION) return false;
    const auto name = lowcase(token.name());
    if (name == "inset") out.shape = object_view_value::inset;
    else if (name == "rect") out.shape = object_view_value::rect;
    else if (name == "xywh") out.shape = object_view_value::xywh;
    else return false;
    const auto& args = token.value;
    size_t i = 0;
    for (; i < args.size() && args[i].ident() != "round"; ++i) {
        if (i == 4) return false;
        auto& edge = out.edges.emplace_back();
        if (out.shape == object_view_value::rect && args[i].ident() == "auto") edge.predef(0);
        else if (!edge.from_token(args[i], f_length_percentage | (i >= 2 && out.shape == object_view_value::xywh ? f_positive : 0)))
            return false;
    }
    if (i == 0 || (out.shape != object_view_value::inset && i != 4)) return false;
    if (i == 1) out.edges.push_back(out.edges[0]);
    if (out.edges.size() == 2) out.edges.push_back(out.edges[0]);
    if (out.edges.size() == 3) out.edges.push_back(out.edges[1]);
    if (i == args.size()) return true;
    // Object view boxes only use the bounds. Motion paths, clipping and float
    // contours also need the four horizontal and four vertical corner radii.
    const auto expand = [&](size_t first) {
        if(!radii) return;
        while(radii->size() < first + 4)
            radii->push_back((*radii)[first + (radii->size()==first+3 ? 1 : 0)]);
    };
    bool slash = false;
    int count = 0;
    for (++i; i < args.size(); ++i) {
        if (args[i].ch == '/') {
            if (!count || slash) return false;
            expand(0);
            slash = true;
            count = 0;
        } else {
            css_length radius;
            if (++count > 4 || !radius.from_token(args[i], f_length_percentage | f_positive)) return false;
            if(radii) radii->push_back(std::move(radius));
        }
    }
    if(!count) return false;
    expand(slash ? 4 : 0);
    if(radii && !slash) {
        radii->reserve(8);
        for(size_t j=0;j<4;++j) radii->push_back((*radii)[j]);
    }
    return true;
}

namespace {
float bounded(float n) {
    return std::isfinite(n) ? std::clamp(n, -css_length::max_math_pixels, css_length::max_math_pixels) : 0;
}

size natural_size(const element& el, uint_ptr id, background_layer* layer, float density, bool svg = false) {
    static const auto rotation = _id("image-orientation"), resolution = _id("image-resolution"),
                      sampling = _id("image-rendering");
    auto* host = el.get_document()->container();
    litehtml::size result;
    if (svg) result = host->svg_size(id);
    else host->get_image_size(id, result);
    if (result.width <= 0_px || result.height <= 0_px || density <= 0) return {};
    const auto metadata = host->get_image_metadata(id);
    const auto* angle = get<int>(el, rotation, true);
    const unsigned orientation = angle && *angle >= 0 ? static_cast<unsigned>(*angle) : metadata.orientation;
    if (layer) {
        layer->orientation = orientation;
        if (const auto* mode = get<int>(el, sampling, true)) layer->sampling = static_cast<image_sampling>(*mode);
    }
    if (orientation & 1) std::swap(result.width, result.height);
    if (!svg && !metadata.vector) {
        if (const auto* d = get<image_density>(el, resolution, true)) {
            const float preferred = d->metadata && metadata.resolution > 0 ? metadata.resolution : d->resolution;
            const float scale = d->snap ? std::max(1.f, std::round(1 / preferred)) : 1 / preferred;
            result.width = bounded(result.width.value() * scale);
            result.height = bounded(result.height.value() * scale);
        }
    }
    result.width = bounded(result.width.value() / density);
    result.height = bounded(result.height.value() / density);
    return result;
}

position view_box(const element& el, const size& natural) {
    static const auto view = _id("object-view-box");
    const auto* shape = get<object_view_value>(el, view);
    const auto w = natural.width, h = natural.height;
    if (!shape || shape->shape == object_view_value::none) return {0_px, 0_px, w, h};
    const auto doc = el.get_document();
    auto value = [&](size_t index, pixel_t base, pixel_t fallback = 0_px) {
        const auto& edge = shape->edges[index];
        return edge.is_predefined() ? fallback : pixel_t(bounded(doc->to_pixels(edge, el.css().get_font_metrics(), base).value()));
    };
    if (shape->shape == object_view_value::xywh)
        return {value(0, w), value(1, h), value(2, w), value(3, h)};
    const auto top = value(0, h), left = value(3, w);
    const bool inset = shape->shape == object_view_value::inset;
    const auto right = inset ? w - value(1, w) : value(1, w, w);
    const auto bottom = inset ? h - value(2, h) : value(2, h, h);
    return {left, top, std::max(0_px, right - left), std::max(0_px, bottom - top)};
}
}

void style::parse_image_option(string_id id, const css_token_vector& tokens, bool important, bool variables) {
    if (variables) return add_parsed_property(id, property_value(tokens, important, true));
    const auto& name = _s(id);
    const auto single = tokens.size() == 1 ? tokens[0].ident() : std::string();
    if (single == "inherit" || (single == "unset" && name.compare(0, 6, "image-") == 0))
        return inherit_property(id, important);
    const bool initial = is_one_of(single, "initial", "unset", "revert", "revert-layer");
    const auto emit = [&](const auto& v) { add_parsed_property(id, property_value(v, important)); };
    if (name == "object-fit") {
        if (initial || single == "fill") return emit(int(fit::fill));
        if (single == "none") return emit(int(fit::none));
        if (single == "contain") return emit(int(fit::contain));
        if (single == "cover") return emit(int(fit::cover));
        if (single == "scale-down") return emit(int(fit::down));
        if (tokens.size() == 2) {
            const auto a = tokens[0].ident(), b = tokens[1].ident();
            if (a == "scale-down" || b == "scale-down") {
                const auto& fit_mode = a == "scale-down" ? b : a;
                if (fit_mode == "contain") return emit(int(fit::down));
                if (fit_mode == "cover") return emit(int(fit::cover_down));
            }
        }
    } else if (name == "object-position") {
        object_position_value position;
        if (initial || object_position(tokens, position)) emit(position);
    } else if (name == "object-view-box") {
        object_view_value view;
        if (initial || single == "none" || (tokens.size() == 1 && parse_rectangle(tokens.front(), view))) emit(view);
    } else if (name == "image-rendering") {
        if (initial || single == "auto") return emit(int(image_sampling::automatic));
        if (single == "smooth") return emit(int(image_sampling::smooth));
        if (single == "high-quality") return emit(int(image_sampling::quality));
        if (single == "crisp-edges") return emit(int(image_sampling::crisp));
        if (single == "pixelated") return emit(int(image_sampling::pixelated));
    } else if (name == "image-orientation") {
        if (initial || single == "from-image") return emit(-1);
        if (single == "none") return emit(0);
        bool rotated = false, flipped = false;
        float degrees = 0;
        for (const auto& token : tokens) {
            if (token.ident() == "flip" && !flipped) flipped = true;
            else if (!rotated && parse_angle(token, degrees) && std::isfinite(degrees)) rotated = true;
            else return;
        }
        const int quarter = static_cast<int>(std::floor(std::fmod(degrees, 360.f) / 90 + .5f));
        emit((quarter + 4) % 4 + (flipped ? 4 : 0));
    } else if (name == "image-resolution") {
        image_density density;
        bool explicit_resolution = false;
        if (!initial) {
            for (const auto& token : tokens) {
                if (token.ident() == "snap" && !density.snap) density.snap = true;
                else if (token.ident() == "from-image" && !density.metadata) density.metadata = true;
                else if (!explicit_resolution && parse_resolution(token, density.resolution) && density.resolution > 0)
                    explicit_resolution = true;
                else return;
            }
            if (!density.metadata && !explicit_resolution) return;
        }
        emit(density);
    }
}

size background_image_size(const element& el, uint_ptr id, background_layer& layer, float density) {
    return natural_size(el, id, &layer, density);
}

// Resolve background and mask images against the positioning area. The clip may
// extend beyond that area, so preserve the origin and the actual tile pitch.
void position_tile(position& area, size& step, background_repeat repeat, const css_size& specified,
                   const css_length& x, const css_length& y, size natural) {
    const auto horizontal = static_cast<tile_mode>(repeat >> 2);
    const auto vertical = static_cast<tile_mode>(repeat & 3);
    const float w = std::max(0.f,area.width.value()), h = std::max(0.f,area.height.value());
    const bool has_ratio = natural.width > 0_px && natural.height > 0_px;
    const float ratio = has_ratio ? natural.width.value()/natural.height.value() : 0;
    const auto& sx = specified.width;
    const auto& sy = specified.height;
    const bool auto_x = sx.is_predefined() && sx.predef() == background_size_auto;
    const bool auto_y = sy.is_predefined() && sy.predef() == background_size_auto;
    float width = w, height = h;
    if(sx.is_predefined() && !auto_x) {
        if(has_ratio) {
            if((w > h*ratio) == (sx.predef() == background_size_contain)) width = h*ratio;
            else height = w/ratio;
        }
    } else {
        if(!auto_x) width = sx.calc_percent(area.width).value();
        if(!auto_y) height = sy.calc_percent(area.height).value();
        if(has_ratio) {
            if(auto_x && auto_y) {
                width = natural.width.value();
                height = natural.height.value();
            } else if(auto_x) width = height*ratio;
            else if(auto_y) height = width/ratio;
        }
    }
    // Rounding changes the size before percentage positioning. Only a single
    // rounded axis coupled to an automatic opposite side restores the ratio.
    const auto rounded = [](float span, float tile) {
        return tile > 0 ? span/std::max(1.f,std::round(span/tile)) : 0.f;
    };
    if(horizontal == tile_mode::round) width = rounded(w,width);
    if(vertical == tile_mode::round) height = rounded(h,height);
    if(has_ratio && horizontal == tile_mode::round && vertical != tile_mode::round && auto_y) height = width/ratio;
    if(has_ratio && vertical == tile_mode::round && horizontal != tile_mode::round && auto_x) width = height*ratio;
    const auto place = [](pixel_t& start, pixel_t& span, pixel_t& pitch, tile_mode mode, const css_length& pos, float tile) {
        tile = std::max(0.f,bounded(tile));
        const float free = span.value()-tile;
        const float count = mode == tile_mode::space && tile > 0 ? std::floor(span.value()/tile) : 0;
        if(count >= 2) pitch = free/(count-1);
        else {
            start += bounded(pos.calc_percent(pixel_t(free)).value());
            pitch = mode == tile_mode::round || mode == tile_mode::repeat ? tile : 0.f;
        }
        span = tile;
    };
    place(area.x,area.width,step.width,horizontal,x,width);
    place(area.y,area.height,step.height,vertical,y,height);
}

size image_object(const element& el, uint_ptr id, background_layer* layer, bool svg) {
    const auto natural = natural_size(el, id, layer, 1, svg);
    const auto box = view_box(el, natural);
    if (layer && box.width > 0_px && box.height > 0_px) {
        static const auto mode = _id("object-fit"), position_id = _id("object-position");
        const auto* specified = get<int>(el, mode);
        const fit sizing = specified ? static_cast<fit>(*specified) : fit::fill;
        auto& target = layer->origin_box;
        float sx = target.width.value() / box.width.value(), sy = target.height.value() / box.height.value();
        if (sizing != fit::fill) {
            float scale = is_one_of(sizing, fit::cover, fit::cover_down) ? std::max(sx, sy) : std::min(sx, sy);
            if (sizing == fit::none) scale = 1;
            if (is_one_of(sizing, fit::down, fit::cover_down)) scale = std::min(1.f, scale);
            sx = sy = scale;
        }
        const auto* offset = get<object_position_value>(el, position_id);
        const auto align = [&](pixel_t space, bool x) {
            if (!offset) return space * .5f;
            const auto used = el.get_document()->to_pixels(x ? offset->x : offset->y, el.css().get_font_metrics(), space);
            return (x ? offset->right : offset->bottom) ? space - used : used;
        };
        target.x += bounded(align(target.width - box.width * sx, true).value() - box.x.value() * sx);
        target.y += bounded(align(target.height - box.height * sy, false).value() - box.y.value() * sy);
        target.width = bounded(natural.width.value() * sx);
        target.height = bounded(natural.height.value() * sy);
    } else if (layer) layer->origin_box = {};
    return {box.width, box.height};
}
} // namespace litehtml
