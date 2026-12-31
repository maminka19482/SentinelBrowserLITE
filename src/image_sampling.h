#pragma once

#include "page_data.h"
#include <litehtml/background.h>
#include <algorithm>
#include <cmath>

namespace sbl::paint {
// Output coordinates run through a quarter-turn and an optional mirror. Work
// backwards to read the original premultiplied pixels without a rotated copy.
class ImageSampler {
    using Mode = litehtml::image_sampling;
    const Raster& image;
    const Mode mode;
    const unsigned orientation;
    const int width, height;
    struct Axis {
        double start, extent;
        int pixels;
        double magnify;

        Axis(double start, double extent, int size, Mode mode)
            : start(start), extent(extent), pixels(size),
              magnify(mode == Mode::pixelated ? std::max(1., std::round(extent / size)) : 1.) {}

        double coordinate(double center) const { return (center - start) * pixels / extent; }
        double sample(double pos) const {
            if (magnify == 1) return std::clamp(pos - .5, 0., pixels - 1.);
            // Bilinear resizing from a virtual nearest-neighbor integer zoom.
            const double scaled = pos * magnify - .5, index = std::floor(scaled);
            const double a = std::floor(index / magnify), b = std::floor((index + 1) / magnify);
            return std::clamp(a + (b - a) * (scaled - index), 0., pixels - 1.);
        }
    };
    Axis horizontal, vertical;

    const unsigned char* at(int x, int y) const {
        if (orientation & 4) x = width - 1 - x;
        switch (orientation & 3) {
        case 1: std::swap(x, y); y = width - 1 - y; break;
        case 2: x = width - 1 - x; y = height - 1 - y; break;
        case 3: std::swap(x, y); x = height - 1 - x; break;
        }
        return image.pixels.data() + (size_t(y) * image.width + x) * 4;
    }

    void smooth(double x, double y, unsigned char* out) const {
        const auto u = horizontal.sample(x), v = vertical.sample(y);
        const int x0 = static_cast<int>(u), y0 = static_cast<int>(v);
        const int x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
        const auto *a = at(x0, y0), *b = at(x1, y0), *c = at(x0, y1), *d = at(x1, y1);
        const double fx = u - x0, fy = v - y0;
        for (int i = 0; i < 4; ++i) {
            const auto top = a[i] + (b[i] - a[i]) * fx;
            const auto bottom = c[i] + (d[i] - c[i]) * fx;
            out[i] = static_cast<unsigned char>(top + (bottom - top) * fy + .5);
        }
    }
public:
    ImageSampler(const Raster& raster, const litehtml::background_layer& layer, double x, double y, double w, double h)
        : image(raster), mode(layer.sampling), orientation(layer.orientation),
          width(static_cast<int>(orientation & 1 ? image.height : image.width)),
          height(static_cast<int>(orientation & 1 ? image.width : image.height)),
          horizontal(x, w, width, mode), vertical(y, h, height, mode) {}

    // Take pixel centers so inverse-projected coordinates retain subpixel precision.
    double row(double y) const { return vertical.coordinate(y); }
    bool visible(double y) const { return y >= 0 && y < height; }
    const unsigned char* read(double x, double row, unsigned char (&out)[4]) const {
        const double u = horizontal.coordinate(x);
        if (!(u >= 0 && u < width)) return nullptr;
        if (mode == Mode::crisp || mode == Mode::automatic)
            return at(static_cast<int>(u), static_cast<int>(row));
        if (mode == Mode::quality && (horizontal.extent < width || vertical.extent < height)) {
            // Four bilinear taps bound the cost even at very high reduction ratios.
            const double dx = horizontal.extent < width ? width / horizontal.extent * .25 : 0;
            const double dy = vertical.extent < height ? height / vertical.extent * .25 : 0;
            unsigned char a[4], b[4], c[4], d[4];
            smooth(u - dx, row - dy, a);
            smooth(u - dx, row + dy, b);
            smooth(u + dx, row - dy, c);
            smooth(u + dx, row + dy, d);
            for (int i = 0; i < 4; ++i) out[i] = static_cast<unsigned char>((a[i] + b[i] + c[i] + d[i] + 2) / 4);
        } else smooth(u, row, out);
        return out;
    }
};
} // namespace sbl::paint
