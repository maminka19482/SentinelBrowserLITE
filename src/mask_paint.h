#pragma once

#include "border_image_paint.h"
#include <litehtml/mask.h>
#include <optional>

namespace sbl::paint {
// Prepare a sampler for each mask layer once, then combine alpha in reverse
// paint order. No per-layer pixel surfaces are needed, even with many masks.
class MaskLayer {
    Layer geometry;
    TileMapping mapping;
    bool no_clip, luminance;
    litehtml::mask_composite composite;
    std::optional<ImageSampler> image;
    GradientSampler gradient;
    std::unique_ptr<BorderImagePaint> border;

    static float lum(float r, float g, float b) {
        return .2126f*r + .7152f*g + .0722f*b;
    }
    float coverage(Color color) const {
        return (color.alpha/255.f)*(luminance ? lum(color.red,color.green,color.blue)/255.f : 1.f);
    }
    float alpha(float x, float y) const {
        // A failed mask-border source is ignored, unlike a failed mask-image.
        if(border) return *border ? coverage((*border)(x,y,true)) : 1.f;
        const auto& clip = geometry.clip_box;
        if(!no_clip && (x < clip.x.value() || x >= clip.right().value() ||
                        y < clip.y.value() || y >= clip.bottom().value())) return 0;
        const auto& tile = geometry.origin_box;
        if(!mapping.wrap(x,y)) return 0;
        if(image) {
            const double row = image->row(y-tile.y.value());
            if(!image->visible(row)) return 0;
            unsigned char temp[4];
            const auto* p = image->read(x-tile.x.value(),row,temp);
            // Host pixels are already premultiplied by image alpha.
            return p ? (luminance ? lum(p[2],p[1],p[0]) : p[3])/255.f : 0;
        }
        return coverage(gradient(x,y));
    }
public:
    MaskLayer(const litehtml::mask_layer& layer, const Raster* raster)
        : mapping(layer.origin_box,layer.tile_step), no_clip(layer.no_clip),
          luminance(layer.mode==litehtml::mask_mode_luminance), composite(layer.composite) {
        if(layer.border) {
            luminance=layer.border->luminance;
            border=std::make_unique<BorderImagePaint>(*layer.border,layer.border_widths,layer.border_box,raster);
            return;
        }
        geometry.origin_box=layer.origin_box;
        geometry.clip_box=layer.clip_box;
        geometry.border_box=layer.border_box;
        const double width=geometry.origin_box.width.value(), height=geometry.origin_box.height.value();
        if(width <= 0 || height <= 0) return;
        if(layer.source.type==litehtml::image::type_url && raster && raster->width && raster->height &&
           raster->pixels.size() >= size_t(raster->width)*raster->height*4) {
            const auto& view = raster->view;
            double w=width, h=height;
            if(view.ratio > 0) {
                if((w/h > view.ratio) != view.slice) w=h*view.ratio;
                else h=w/view.ratio;
            }
            geometry.sampling=litehtml::image_sampling::smooth;
            image.emplace(*raster,geometry,(width-w)*view.align_x,(height-h)*view.align_y,w,h);
        } else if(layer.source.type==litehtml::image::type_gradient) {
            gradient.prepare(layer.source,geometry);
        }
    }
    float combine(float x, float y, float dest, bool bottom) const {
        const float src=alpha(x,y);
        if(bottom) return src;
        switch(composite) {
        case litehtml::mask_composite_subtract: return src*(1-dest);
        case litehtml::mask_composite_intersect: return src*dest;
        case litehtml::mask_composite_exclude: return src*(1-dest)+dest*(1-src);
        default: return src+dest*(1-src);
        }
    }
};
}
