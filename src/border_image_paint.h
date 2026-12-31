#pragma once
#include "css_border_images.h"
#include "css_paint.h"
#include "image_sampling.h"
#include <optional>

namespace sbl::paint {
// Prepare the color stops in image coordinates once, even when the image
// will be sliced into nine independently scaled and repeated regions.
class GradientSampler {
    std::unique_ptr<Layer::linear_gradient> linear;
    std::unique_ptr<Layer::radial_gradient> radial;
    std::unique_ptr<Layer::conic_gradient> conic;
public:
    void prepare(const litehtml::image& source, const Layer& geometry) {
        litehtml::background bg;
        bg.m_image.push_back(source);
        switch(bg.get_layer_type(0)) {
        case litehtml::background::type_linear_gradient: linear=bg.get_linear_gradient_layer(0,geometry); break;
        case litehtml::background::type_radial_gradient: radial=bg.get_radial_gradient_layer(0,geometry); break;
        case litehtml::background::type_conic_gradient: conic=bg.get_conic_gradient_layer(0,geometry); break;
        default: break;
        }
    }
    explicit operator bool() const { return linear || radial || conic; }
    Color operator()(float x, float y) const {
        if(linear) return sample(*linear,gradient_position(*linear,x,y));
        if(radial) return sample(*radial,gradient_position(*radial,x,y));
        if(conic) return sample(*conic,gradient_position(*conic,x,y));
        return Color::transparent;
    }
};

class BorderImagePaint {
    using Image = litehtml::nine_slice;
    using Mode = Image::repetition;
    struct Axis {
        double offset = 0, scale = 0;
        TileAxis tile{};
        void prepare(double from, double to, double start, double end, double factor, Mode mode) {
            const double src = to-from, dest = end-start;
            if(!(src > 0 && dest > 0)) return;
            offset = from;
            double length = src*factor;
            if(mode == Mode::stretch) length = dest;
            if(!(length > 0) || !std::isfinite(length)) return;
            if(mode == Mode::round) length = dest/std::max(1.,std::round(dest/length));
            double step = length;
            if(mode == Mode::repeat) start += (dest-length)/2;
            if(mode == Mode::space) {
                // Unlike spaced backgrounds, borders also have an outer gap.
                const double count = std::floor(dest/length);
                if(count < 1) return;
                const double gap = (dest-count*length)/(count+1);
                start += gap;
                step += gap;
            }
            tile = {start, length, step};
            scale = src/length;
        }
        double map(double p) const {
            const auto u = tile.local(p);
            return u < 0 ? -1 : offset+scale*u;
        }
    };
    struct Region { Axis x,y; } regions[3][3];
    double horizontal[4]{}, vertical[4]{};
    bool fill;
    std::optional<ImageSampler> image;
    GradientSampler gradient;
public:
    litehtml::position area;
    BorderImagePaint(const Image& value, const litehtml::margins& widths, const litehtml::position& box,
                     const Raster* raster) : fill(value.fill), area(box) {
        area += value.overhang(widths);
        const double w = area.width.value(), h = area.height.value();
        if(!(w > 0 && h > 0)) return;
        Layer geometry;
        double sw = w, sh = h, pixel_x = 1, pixel_y = 1;
        const bool bitmap = value.source.type == litehtml::image::type_url;
        if(bitmap) {
            if(!raster || !raster->width || !raster->height || raster->width > raster->pixels.size()/4/raster->height) return;
            sw = value.natural.width.value();
            sh = value.natural.height.value();
            if(!(sw > 0 && sh > 0)) return;
            double columns = raster->original_width ? raster->original_width : raster->width;
            double rows = raster->original_height ? raster->original_height : raster->height;
            if(value.orientation & 1) std::swap(columns,rows);
            pixel_x = sw/columns;
            pixel_y = sh/rows;
            geometry.orientation = value.orientation;
            geometry.sampling = value.sampling;
            image.emplace(*raster,geometry,0,0,sw,sh);
        } else if(value.source.type == litehtml::image::type_gradient) {
            geometry.origin_box.width = area.width;
            geometry.origin_box.height = area.height;
            gradient.prepare(value.source,geometry);
        } else return;
        const double borders[] = {widths.top.value(),widths.right.value(),widths.bottom.value(),widths.left.value()};
        double slice[4], width[4];
        for(int i=0; i<4; ++i) {
            const auto& s = value.slice[i];
            const double extent = i%2 ? sw : sh;
            const double distance = s.units() == litehtml::css_units_percentage ? extent*s.val()/100 : s.val()*(i%2 ? pixel_x : pixel_y);
            slice[i] = std::clamp(distance,0.,extent);
            const auto& a = value.width[i];
            if(a.is_predefined()) width[i] = bitmap ? slice[i] : borders[i];
            else if(a.units() == litehtml::css_units_none) width[i] = a.val()*borders[i];
            else width[i] = a.calc_percent(i%2 ? area.width : area.height).value();
            width[i] = std::clamp(width[i],0.,double(litehtml::css_length::max_math_pixels));
        }
        // If either pair overlaps, reduce all four widths by a common factor.
        const double reduction = std::max({1.,(width[1]+width[3])/w,(width[0]+width[2])/h});
        double scale[4];
        for(int i=0; i<4; ++i) {
            width[i] /= reduction;
            scale[i] = slice[i] > 0 ? width[i]/slice[i] : 0;
        }
        const double sx[] = {0,slice[3],sw-slice[1],sw}, sy[] = {0,slice[0],sh-slice[2],sh};
        horizontal[1] = width[3]; horizontal[2] = w-width[1]; horizontal[3] = w;
        vertical[1] = width[0]; vertical[2] = h-width[2]; vertical[3] = h;
        const double kx[] = {scale[0],scale[0] ? scale[0] : scale[2] ? scale[2] : 1,scale[2]};
        const double ky[] = {scale[3],scale[3] ? scale[3] : scale[1] ? scale[1] : 1,scale[1]};
        for(int j=0; j<3; ++j) for(int i=0; i<3; ++i) {
            auto& piece = regions[j][i];
            piece.x.prepare(sx[i],sx[i+1],horizontal[i],horizontal[i+1],kx[j],i == 1 ? value.x : Mode::stretch);
            piece.y.prepare(sy[j],sy[j+1],vertical[j],vertical[j+1],ky[i],j == 1 ? value.y : Mode::stretch);
        }
    }
    explicit operator bool() const { return image || gradient; }
    Color operator()(float px, float py, bool mask = false) const {
        const double x = px-area.x.value(), y = py-area.y.value();
        if(x < 0 || x >= horizontal[3] || y < 0 || y >= vertical[3]) return Color::transparent;
        const int i = x < horizontal[1] ? 0 : x >= horizontal[2] ? 2 : 1;
        const int j = y < vertical[1] ? 0 : y >= vertical[2] ? 2 : 1;
        if(i == 1 && j == 1 && !fill) return mask ? Color::white : Color::transparent;
        const auto& piece = regions[j][i];
        const double u = piece.x.map(x), v = piece.y.map(y);
        if(!(u >= 0 && v >= 0)) return Color::transparent;
        if(!image) return gradient(float(u),float(v));
        const auto row = image->row(v);
        if(!image->visible(row)) return Color::transparent;
        unsigned char temp[4];
        const auto* p = image->read(u,row,temp);
        if(!p || !p[3]) return Color::transparent;
        if(p[3] == 255) return Color(p[2],p[1],p[0]);
        const auto channel = [&](int index) {
            return static_cast<unsigned char>(std::min(255,(p[index]*255+p[3]/2)/p[3]));
        };
        return Color(channel(2),channel(1),channel(0),p[3]);
    }
};
} // namespace sbl::paint
