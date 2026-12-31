#pragma once
#include <litehtml/background.h>

namespace litehtml {
class render_item;

// Only valid during a single layer paint. The origin belongs to the render
// item, which can paint several fragments of a single unbroken background.
struct clipped_background {
    const background& source;
    int index;
    const background_layer& layer;
    const clipping* chain;
    const render_item& item;
    pixel_t x, y;
    const css_borders& border;
    const position& border_box;
    const position* dirty;
};
struct background_clip_host {
    virtual void draw_clipped_background(uint_ptr, const clipped_background&) = 0;
};
}
