#include "css_filters.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace litehtml {
namespace {
using RGB = std::array<float,3>;

// Compositing and Blending 1, sections 10.1 and 10.2. The non-separable
// modes use the specified luminance function rather than HSL lightness.
float luminosity(const RGB& c) { return .3f*c[0]+.59f*c[1]+.11f*c[2]; }
float saturation(const RGB& c) {
    const auto bounds = std::minmax_element(c.begin(),c.end());
    return *bounds.second - *bounds.first;
}
RGB set_luminosity(RGB c, float target) {
    const float delta = target-luminosity(c);
    for(auto& component : c) component += delta;
    const auto bounds = std::minmax_element(c.begin(),c.end());
    const float low = *bounds.first, high = *bounds.second;
    if(low < 0) for(auto& component : c) component = target+(component-target)*target/(target-low);
    if(high > 1) for(auto& component : c) component = target+(component-target)*(1-target)/(high-target);
    return c;
}
RGB set_saturation(RGB c, float target) {
    const auto bounds = std::minmax_element(c.begin(),c.end());
    const float low = *bounds.first, range = *bounds.second-low;
    if(range <= 0) return {};
    for(auto& component : c) component = (component-low)*target/range;
    return c;
}
float blend_component(mix_blend_mode mode, float b, float s) {
    switch(mode) {
    case mix_blend_mode_multiply: return b*s;
    case mix_blend_mode_screen: return b+s-b*s;
    case mix_blend_mode_overlay: return b <= .5f ? 2*s*b : 1-2*(1-s)*(1-b);
    case mix_blend_mode_darken: return std::min(b,s);
    case mix_blend_mode_lighten: return std::max(b,s);
    case mix_blend_mode_color_dodge: return b <= 0 ? 0 : s >= 1 ? 1 : std::min(1.f,b/(1-s));
    case mix_blend_mode_color_burn: return b >= 1 ? 1 : s <= 0 ? 0 : 1-std::min(1.f,(1-b)/s);
    case mix_blend_mode_hard_light: return s <= .5f ? 2*s*b : 1-2*(1-s)*(1-b);
    case mix_blend_mode_soft_light: {
        if(s <= .5f) return b-(1-2*s)*b*(1-b);
        const float d = b <= .25f ? ((16*b-12)*b+4)*b : std::sqrt(b);
        return b+(2*s-1)*(d-b);
    }
    case mix_blend_mode_difference: return std::abs(b-s);
    case mix_blend_mode_exclusion: return b+s-2*b*s;
    default: return s;
    }
}
RGB blend_color(mix_blend_mode mode, const RGB& b, const RGB& s) {
    switch(mode) {
    case mix_blend_mode_hue: return set_luminosity(set_saturation(s,saturation(b)),luminosity(b));
    case mix_blend_mode_saturation: return set_luminosity(set_saturation(b,saturation(s)),luminosity(b));
    case mix_blend_mode_color: return set_luminosity(s,luminosity(b));
    case mix_blend_mode_luminosity: return set_luminosity(b,luminosity(s));
    default: return {blend_component(mode,b[0],s[0]),blend_component(mode,b[1],s[1]),blend_component(mode,b[2],s[2])};
    }
}
}

void composite_blended(unsigned char* pixel, const unsigned char* backdrop, mix_blend_mode mode) {
    const int source = 255 - pixel[3], base = 255 - backdrop[3];
    if(!source) {
        std::copy_n(backdrop,4,pixel);
        return;
    }
    if(!base) return;
    if(mode == mix_blend_mode_plus_lighter || mode == mix_blend_mode_plus_darker) {
        // Add premultiplied channels, using their complements for the dark
        // variant. The sum also supplies alpha for an isolated crossfade.
        const int alpha = std::min(255,source+base);
        const int shift = mode == mix_blend_mode_plus_darker ? alpha-source-base : 0;
        for(int i=0; i<3; ++i)
            pixel[i] = static_cast<unsigned char>(std::clamp(pixel[i]+backdrop[i]+shift,0,alpha));
        pixel[3] = static_cast<unsigned char>(255-alpha);
        return;
    }
    if(mode == mix_blend_mode_normal) {
        for(int i=0; i<3; ++i)
            pixel[i] = static_cast<unsigned char>(pixel[i] + (backdrop[i]*pixel[3]+127)/255);
    } else {
        const auto unpack = [](const unsigned char* data, float a) -> RGB { return {data[2]/a,data[1]/a,data[0]/a}; };
        const auto mixed = blend_color(mode,unpack(backdrop,float(base)),unpack(pixel,float(source)));
        for(int i=0; i<3; ++i) {
            const float channel = (pixel[i]*backdrop[3] + backdrop[i]*pixel[3] + source*base*mixed[2-i])/255.f;
            pixel[i] = static_cast<unsigned char>(std::lround(std::clamp(channel,0.f,255.f)));
        }
    }
    pixel[3] = static_cast<unsigned char>((pixel[3]*backdrop[3]+127)/255);
}
}

