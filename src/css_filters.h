#pragma once

#include <litehtml/types.h>
#include <litehtml/css_values.h>
#include <vector>

namespace litehtml {
class background;
class clipping;
class document_container;
class render_item;
struct border_radiuses;

// The color-only Filter Effects functions operate on unpremultiplied sRGB.
// Clamp between primitives, so e.g. brightness(2) brightness(.5) can clip.
struct color_filter {
    float matrix[3][3]{{1,0,0},{0,1,0},{0,0,1}};
    float bias = 0, opacity = 1;
};
using color_filters = std::vector<color_filter>;
void composite_filtered(unsigned char* pixel, const unsigned char* backdrop, const color_filters& filters);

void composite_blended(unsigned char* pixel, const unsigned char* backdrop, mix_blend_mode mode);

// Backgrounds form an isolated group. The last image blends with the
// background color and each remaining image blends with the result.
class background_blend_scope {
    document_container* host = nullptr;
    uint_ptr dc;
    const int_vector* modes = nullptr;
    int images = 0;
    bool active = false;
  public:
    background_blend_scope(document_container*, uint_ptr, const render_item&, const background&);
    ~background_blend_scope();
    background_blend_scope(const background_blend_scope&) = delete;
    background_blend_scope& operator=(const background_blend_scope&) = delete;
    void begin(int index);
    void end();
};

struct filter_host {
    virtual void paint_backdrop(uint_ptr, const color_filters&, const position&, const border_radiuses&, const clipping*) = 0;
    virtual void push_filter(uint_ptr, const color_filters&) = 0;
    virtual void pop_filter(uint_ptr) = 0;
};

class filter_scope {
    filter_host* host = nullptr;
    uint_ptr dc;
  public:
    filter_scope(document_container*, uint_ptr, const render_item&, pixel_t, pixel_t, const clipping*);
    ~filter_scope();
    filter_scope(const filter_scope&) = delete;
    filter_scope& operator=(const filter_scope&) = delete;
};
}
