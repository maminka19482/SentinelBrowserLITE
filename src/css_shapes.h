#pragma once

#include "css_paths.h"

namespace litehtml {
class document_container;
class element;
class html_tag;
class render_item;

namespace shapes {
struct Image {
    const unsigned char* pixels = nullptr;
    unsigned width = 0, height = 0;
};

struct Host {
    virtual int push_path(uint_ptr dc, const Curve&, Point origin, bool evenodd) = 0;
    virtual void pop_path(uint_ptr dc, int saved) = 0;
    virtual Image shape_image(const std::string& url, const std::string& base) = 0;
};

bool has_clip(const html_tag&);
bool has_contour(const element&);
bool inside_clip(const render_item&, pixel_t x, pixel_t y);

struct Clip {
    Clip(document_container*, uint_ptr, const render_item&, pixel_t x, pixel_t y);
    ~Clip();
    Clip(const Clip&) = delete;
    Clip& operator=(const Clip&) = delete;
  private:
    Host* host = nullptr;
    uint_ptr dc;
    int saved = 0;
};

struct Contour;
std::shared_ptr<const Contour> float_contour(const render_item&, pixel_t containing_width);
// Return the float exclusion width from its outer edge, constrained to its margin box.
pixel_t exclusion(const floated_box&, pixel_t top, pixel_t height);
}
}
