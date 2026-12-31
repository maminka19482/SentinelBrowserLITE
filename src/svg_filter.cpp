#include "svg.h"
#include "svg_style.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace sbl {
// The passive image decoder has no layout engine or document container. Parse
// colors before applying declarations so an invalid override keeps the old ink.
bool svg_filter_color(std::string_view token, SvgColor& result) {
    if (token == "transparent") { result = {}; return true; }
    if (token.starts_with('#')) {
        token.remove_prefix(1);
        const size_t count = token.size();
        if (count != 3 && count != 4 && count != 6 && count != 8) return false;
        unsigned int packed = 0;
        const auto end = std::from_chars(token.data(),token.data()+count,packed,16);
        if (end.ec != std::errc{} || end.ptr != token.data()+count) return false;
        const int shift = count < 5 ? 4 : 8;
        auto channel = [&] {
            const unsigned value = packed & ((1u<<shift)-1);
            packed >>= shift;
            return static_cast<unsigned char>(shift == 4 ? 17*value : value);
        };
        result[3] = count == 4 || count == 8 ? channel() : 255;
        for (int i=0; i<3; ++i) result[i] = channel();
        return true;
    }
    const bool hsl = token.starts_with("hsl(") || token.starts_with("hsla(");
    if (hsl || token.starts_with("rgb(") || token.starts_with("rgba(")) {
        if (!token.ends_with(')')) return false;
        token.remove_suffix(1);
        token = svg_style::strip(token.substr(token.find('(')+1));
        const bool commas = token.find(',') != token.npos;
        bool percent = false;
        double v[4]{0,0,0,1};
        for (int i=0; i<4; ++i) {
            if (!svg_style::number(token,v[i])) return false;
            const bool pct = token.starts_with('%');
            if (pct) token.remove_prefix(1);
            if (hsl && !i) {
                if (pct) return false;
                if (token.starts_with("deg")) token.remove_prefix(3);
                else if (token.starts_with("turn")) { token.remove_prefix(4); v[0] *= 360; }
                else if (token.starts_with("grad")) { token.remove_prefix(4); v[0] *= .9; }
                else if (token.starts_with("rad")) { token.remove_prefix(3); v[0] *= 180/std::numbers::pi; }
                if (!std::isfinite(v[0])) return false;
                v[0] = std::fmod(v[0],360.);
                if (v[0]<0) v[0]+=360;
            } else {
                if (i<3 && ((hsl && !pct) || (!hsl && commas && i && pct!=percent))) return false;
                percent = pct;
                v[i] = std::clamp(v[i]/(pct ? 100. : i == 3 ? 1. : 255.),0.,1.);
            }
            const auto rest = svg_style::strip(token);
            if (i>=2 && rest.empty()) break;
            if (i==3) return false;
            if (commas || i==2) {
                if (!rest.starts_with(commas ? ',' : '/')) return false;
                token = svg_style::strip(rest.substr(1));
            } else {
                if (rest.size() == token.size()) return false;
                token = rest;
            }
        }
        if (hsl) {
            const double hue = v[0]/30, light = v[2], amplitude = v[1]*std::min(light,1-light);
            const auto channel = [&](double n) {
                const double k = std::fmod(n+hue,12.);
                return light-amplitude*std::clamp(std::min(k-3,9-k),-1.,1.);
            };
            v[0] = channel(0); v[1] = channel(8); v[2] = channel(4);
        }
        for (int i=0; i<4; ++i) result[i == 3 ? 3 : 2-i] = static_cast<unsigned char>(std::lround(v[i]*255));
        return true;
    }
    // CSS named colors. Keep these in read-only storage, with no runtime map.
    static constexpr struct { std::string_view name; unsigned rgb; } colors[] = {
        {"aliceblue",0xF0F8FF}, {"antiquewhite",0xFAEBD7}, {"aqua",0x00FFFF}, {"aquamarine",0x7FFFD4},
        {"azure",0xF0FFFF}, {"beige",0xF5F5DC}, {"bisque",0xFFE4C4}, {"black",0x000000},
        {"blanchedalmond",0xFFEBCD}, {"blue",0x0000FF}, {"blueviolet",0x8A2BE2}, {"brown",0xA52A2A},
        {"burlywood",0xDEB887}, {"cadetblue",0x5F9EA0}, {"chartreuse",0x7FFF00}, {"chocolate",0xD2691E},
        {"coral",0xFF7F50}, {"cornflowerblue",0x6495ED}, {"cornsilk",0xFFF8DC}, {"crimson",0xDC143C},
        {"cyan",0x00FFFF}, {"darkblue",0x00008B}, {"darkcyan",0x008B8B}, {"darkgoldenrod",0xB8860B},
        {"darkgray",0xA9A9A9}, {"darkgreen",0x006400}, {"darkgrey",0xA9A9A9}, {"darkkhaki",0xBDB76B},
        {"darkmagenta",0x8B008B}, {"darkolivegreen",0x556B2F}, {"darkorange",0xFF8C00}, {"darkorchid",0x9932CC},
        {"darkred",0x8B0000}, {"darksalmon",0xE9967A}, {"darkseagreen",0x8FBC8F}, {"darkslateblue",0x483D8B},
        {"darkslategray",0x2F4F4F}, {"darkslategrey",0x2F4F4F}, {"darkturquoise",0x00CED1}, {"darkviolet",0x9400D3},
        {"deeppink",0xFF1493}, {"deepskyblue",0x00BFFF}, {"dimgray",0x696969}, {"dimgrey",0x696969},
        {"dodgerblue",0x1E90FF}, {"firebrick",0xB22222}, {"floralwhite",0xFFFAF0}, {"forestgreen",0x228B22},
        {"fuchsia",0xFF00FF}, {"gainsboro",0xDCDCDC}, {"ghostwhite",0xF8F8FF}, {"gold",0xFFD700},
        {"goldenrod",0xDAA520}, {"gray",0x808080}, {"green",0x008000}, {"greenyellow",0xADFF2F},
        {"grey",0x808080}, {"honeydew",0xF0FFF0}, {"hotpink",0xFF69B4}, {"indianred",0xCD5C5C},
        {"indigo",0x4B0082}, {"ivory",0xFFFFF0}, {"khaki",0xF0E68C}, {"lavender",0xE6E6FA},
        {"lavenderblush",0xFFF0F5}, {"lawngreen",0x7CFC00}, {"lemonchiffon",0xFFFACD}, {"lightblue",0xADD8E6},
        {"lightcoral",0xF08080}, {"lightcyan",0xE0FFFF}, {"lightgoldenrodyellow",0xFAFAD2}, {"lightgray",0xD3D3D3},
        {"lightgreen",0x90EE90}, {"lightgrey",0xD3D3D3}, {"lightpink",0xFFB6C1}, {"lightsalmon",0xFFA07A},
        {"lightseagreen",0x20B2AA}, {"lightskyblue",0x87CEFA}, {"lightslategray",0x778899}, {"lightslategrey",0x778899},
        {"lightsteelblue",0xB0C4DE}, {"lightyellow",0xFFFFE0}, {"lime",0x00FF00}, {"limegreen",0x32CD32},
        {"linen",0xFAF0E6}, {"magenta",0xFF00FF}, {"maroon",0x800000}, {"mediumaquamarine",0x66CDAA},
        {"mediumblue",0x0000CD}, {"mediumorchid",0xBA55D3}, {"mediumpurple",0x9370DB}, {"mediumseagreen",0x3CB371},
        {"mediumslateblue",0x7B68EE}, {"mediumspringgreen",0x00FA9A}, {"mediumturquoise",0x48D1CC}, {"mediumvioletred",0xC71585},
        {"midnightblue",0x191970}, {"mintcream",0xF5FFFA}, {"mistyrose",0xFFE4E1}, {"moccasin",0xFFE4B5},
        {"navajowhite",0xFFDEAD}, {"navy",0x000080}, {"oldlace",0xFDF5E6}, {"olive",0x808000},
        {"olivedrab",0x6B8E23}, {"orange",0xFFA500}, {"orangered",0xFF4500}, {"orchid",0xDA70D6},
        {"palegoldenrod",0xEEE8AA}, {"palegreen",0x98FB98}, {"paleturquoise",0xAFEEEE}, {"palevioletred",0xD87093},
        {"papayawhip",0xFFEFD5}, {"peachpuff",0xFFDAB9}, {"peru",0xCD853F}, {"pink",0xFFC0CB},
        {"plum",0xDDA0DD}, {"powderblue",0xB0E0E6}, {"purple",0x800080}, {"rebeccapurple",0x663399},
        {"red",0xFF0000}, {"rosybrown",0xBC8F8F}, {"royalblue",0x4169E1}, {"saddlebrown",0x8B4513},
        {"salmon",0xFA8072}, {"sandybrown",0xF4A460}, {"seagreen",0x2E8B57}, {"seashell",0xFFF5EE},
        {"sienna",0xA0522D}, {"silver",0xC0C0C0}, {"skyblue",0x87CEEB}, {"slateblue",0x6A5ACD},
        {"slategray",0x708090}, {"slategrey",0x708090}, {"snow",0xFFFAFA}, {"springgreen",0x00FF7F},
        {"steelblue",0x4682B4}, {"tan",0xD2B48C}, {"teal",0x008080}, {"thistle",0xD8BFD8},
        {"tomato",0xFF6347}, {"turquoise",0x40E0D0}, {"violet",0xEE82EE}, {"wheat",0xF5DEB3},
        {"white",0xFFFFFF}, {"whitesmoke",0xF5F5F5}, {"yellow",0xFFFF00}, {"yellowgreen",0x9ACD32},
    };
    const auto it = std::lower_bound(std::begin(colors),std::end(colors),token,
        [](const auto& c, std::string_view key) { return c.name < key; });
    if (it == std::end(colors) || it->name != token) return false;
    result = {static_cast<unsigned char>(it->rgb),static_cast<unsigned char>(it->rgb>>8),
              static_cast<unsigned char>(it->rgb>>16),255};
    return true;
}

namespace {
// Three separable box passes approximate a Gaussian. Fractional end taps
// preserve variance even below one pixel. A scan line is the only scratch
// storage, regardless of radius. Samples outside the image are transparent.
using Pixel = std::array<unsigned char,4>;
void blur(unsigned char* data, int length, int lines, int step, int next, double sigma) {
    if (!(sigma > .03)) return;
    sigma = std::min(sigma, 4096.);
    const int r = int((std::sqrt(4*sigma*sigma+1)-1)/2);
    const double variance = sigma*sigma/3;
    const int edge = int(std::lround(128*(2*r+1)*(variance-r*(r+1)/3.)/((r+1)*(r+1)-variance)));
    const int divisor = (2*r+1)*256 + 2*edge;
    std::vector<Pixel> line(length);
    for (int pass=0; pass<3; ++pass) for (int j=0; j<lines; ++j) {
        auto* dest = data+j*next;
        for (int i=0; i<length; ++i) std::memcpy(line[i].data(),dest+i*step,4);
        int sum[4]{};
        for (int i=0; i<=r && i<length; ++i) for (int c=0; c<4; ++c) sum[c] += line[i][c];
        for (int i=0; i<length; ++i, dest+=step) {
            const auto left = i-r, right = i+r+1;
            for (int c=0; c<4; ++c) {
                const int prev = left>0 ? line[left-1][c] : 0;
                const int next_pixel = right<length ? line[right][c] : 0;
                dest[c] = static_cast<unsigned char>((sum[c]*256+(prev+next_pixel)*edge+divisor/2)/divisor);
                sum[c] += next_pixel - (left>=0 ? line[left][c] : 0);
            }
        }
    }
}

double linearize(double x) { return x <= .04045 ? x/12.92 : std::pow((x+.055)/1.055,2.4); }
double encode(double x) { return x <= .0031308 ? x*12.92 : 1.055*std::pow(x,1/2.4)-.055; }

Pixel remap(const unsigned char* p, const SvgEffect& filter) {
    const auto& m = filter.matrix;
    double values[4]{0,0,0,p[3]/255.};
    if (p[3] && !filter.alpha_only) {
        for (int c=0; c<3; ++c) {
            const auto v = p[2-c]/double(p[3]);
            values[c] = filter.linear ? linearize(v) : v;
        }
    }
    Pixel result;
    for (int c=3; c>=0; --c) {
        double value = m[5*c+4];
        for (int k=0; k<4; ++k) value += m[5*c+k]*values[k];
        value = std::clamp(value,0.,1.);
        if (c == 3) result[3] = static_cast<unsigned char>(std::lround(value*255));
        else result[2-c] = static_cast<unsigned char>(std::lround((filter.linear ? encode(value) : value)*result[3]));
    }
    return result;
}

struct Bounds { int x, y, right, bottom; };

Bounds bounds(const SvgSurface& s, const unsigned char* data, int width, int height, int stride) {
    Bounds box{0,0,width,height};
    if (s.object_box) {
        // Estimate the bounding box from the raster before applying the chain.
        box = {width,height,0,0};
        for (int j=0; j<height; ++j) for (int i=0; i<width; ++i) {
            if (!data[j*stride+i*4+3]) continue;
            box.x = std::min(box.x,i); box.y = std::min(box.y,j);
            box.right = std::max(box.right,i+1); box.bottom = std::max(box.bottom,j+1);
        }
        if (!box.right) return {};
    }
    const auto axis = [&](int i, int size, int& start, int& end) {
        const auto length = end-start;
        const double left = start + length*s.region[i], extent = length*s.region[i+2];
        const double x = s.specified & (1u<<i) ? s.primitive[i]*size : left;
        const double w = s.specified & (4u<<i) ? s.primitive[i+2]*size : extent;
        start = int(std::clamp(std::ceil(std::max(x,left)-.5),0.,double(size)));
        end = int(std::clamp(std::ceil(std::min(x+w,left+extent)-.5),double(start),double(size)));
    };
    axis(0,width,box.x,box.right); axis(1,height,box.y,box.bottom);
    return box;
}

using Vector = std::array<double,3>;
double dot(const Vector& a, const Vector& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
void normalize(Vector& v) {
    if (const double length = std::sqrt(dot(v,v)); length>0) for (auto& n : v) n /= length;
}

double intensity(const SvgSurface& s, Vector normal, double x, double y, double z) {
    normalize(normal);
    auto light = s.source;
    double amount = s.constant;
    if (s.light != SvgSurface::Light::distant) {
        light[0] -= x; light[1] -= y; light[2] -= z;
        normalize(light);
        if (s.light == SvgSurface::Light::spot) {
            const double cosine = -dot(light,s.target);
            if (cosine <= 0 || cosine < s.cone) return 0;
            amount *= std::pow(std::min(1.,cosine),s.focus);
        }
    }
    if (s.kind == SvgSurface::Kind::diffuse) return amount*std::max(0.,dot(normal,light));
    light[2] += 1;
    normalize(light);
    return amount*std::pow(std::max(0.,dot(normal,light)),s.exponent);
}

void paint_surface(const SvgEffect& effect, Bounds b, unsigned char* data, int width, int height, int stride, SvgColor current) {
    const auto& s = effect.surface;
    const auto& ink = s.current ? current : s.ink;
    const bool flood = s.kind == SvgSurface::Kind::flood;
    const double dx = s.width/width, dy = s.height/height;
    Vector color;
    for (int c=0; c<3; ++c) {
        color[c] = ink[c]/255.;
        if (!flood && effect.linear) color[c] = linearize(color[c]);
    }
    // The normal uses the previous, current and next alpha scan lines. Save
    // them in a ring before overwriting the source with the lighting result.
    const int length = b.right-b.x;
    std::vector<unsigned char> rows(flood ? 0 : 3*length);
    auto row = [&](int y) { return rows.data() + (y%3)*length; };
    auto read = [&](int y) {
        if (!flood && length && y<b.bottom) for (int x=0; x<length; ++x) row(y)[x] = data[y*stride+(x+b.x)*4+3];
    };
    read(b.y);
    for (int j=0; j<height; ++j) {
        auto* dest = data+j*stride;
        if (j<b.y || j>=b.bottom || !length) { std::memset(dest,0,width*4); continue; }
        std::memset(dest,0,b.x*4);
        std::memset(dest+b.right*4,0,(width-b.right)*4);
        read(j+1);
        for (int i=0; i<length; ++i) {
            auto* p = dest+(i+b.x)*4;
            double alpha = ink[3]*s.opacity/255.;
            auto rgb = color;
            if (!flood) {
                const auto* above = j>b.y ? row(j-1) : nullptr;
                const auto* here = row(j);
                const auto* below = j+1<b.bottom ? row(j+1) : nullptr;
                const int left = std::max(0,i-1), right = std::min(length-1,i+1);
                // Sobel derivatives use one-sided differences at the edges.
                auto delta = [&](const unsigned char* line) { return line ? int(line[right])-line[left] : 0; };
                auto sum = [&](const unsigned char* line) {
                    return 2*line[i] + (i ? line[left] : 0) + (i+1<length ? line[right] : 0);
                };
                const double gx = (delta(above)+2*delta(here)+delta(below))*(left==i || right==i ? 2. : 1.) /
                    ((2+bool(above)+bool(below))*255*dx);
                const double gy = (sum(below ? below : here)-sum(above ? above : here))*(above && below ? 1. : 2.) /
                    ((2+(i>0)+(i+1<length))*255*dy);
                const double amount = intensity(s,{-gx*s.scale,-gy*s.scale,1},s.left+(i+b.x+.5)*dx,
                                                s.top+(j+.5)*dy,here[i]*s.scale/255.);
                for (auto& channel : rgb) channel = std::min(1.,amount*channel);
                alpha = s.kind == SvgSurface::Kind::diffuse ? 1. : std::max({rgb[0],rgb[1],rgb[2]});
                if (effect.linear) for (auto& channel : rgb) channel = encode(channel);
            }
            if (s.mask) alpha *= p[3]/255.;
            p[3] = static_cast<unsigned char>(std::lround(alpha*255));
            for (int c=0; c<3; ++c) p[c] = static_cast<unsigned char>(std::lround(rgb[c]*p[3]));
        }
    }
}
}

void SvgEffect::apply(unsigned char* data, int width, int height, int stride, SvgColor current) const {
    const bool surface_active = surface.kind != SvgSurface::Kind::none;
    const auto box = surface_active ? bounds(surface,data,width,height,stride) : Bounds{};
    const int dx = int(std::round(std::clamp(x,-1.,1.)*width));
    const int dy = int(std::round(std::clamp(y,-1.,1.)*height));
    if (dx || dy) {
        for (int i=0; i<height; ++i) {
            const auto row = dy>0 ? height-1-i : i;
            auto* dest = data+row*stride;
            if (row-dy<0 || row-dy>=height) std::memset(dest,0,width*4);
            else {
                const int bytes = (width-std::abs(dx))*4;
                std::memmove(dest+4*std::max(dx,0),dest-dy*stride+4*std::max(-dx,0),bytes);
                std::memset(dest+(dx<0 ? bytes : 0),0,4*std::abs(dx));
            }
        }
    }
    blur(data,width,height,4,stride,sigma_x*width);
    blur(data,height,width,stride,4,sigma_y*height);
    if (surface_active) return paint_surface(*this,box,data,width,height,stride,current);
    if (!color && !alpha_only) return;
    std::array<Pixel,256> tint{};
    if (alpha_only) for (int i=0; i<256; ++i) {
        Pixel p{0,0,0,static_cast<unsigned char>(i)};
        tint[i] = color ? remap(p.data(),*this) : p;
    }
    for (int j=0; j<height; ++j) for (int i=0; i<width; ++i) {
        auto* p = data+j*stride+i*4;
        const auto pixel = alpha_only ? tint[p[3]] : remap(p,*this);
        std::memcpy(p,pixel.data(),4);
    }
}
}
