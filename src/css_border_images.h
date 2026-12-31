#pragma once
#include "css_borders.h"
#include <litehtml/background.h>

namespace litehtml {
// The border-image and mask-border shorthands share one nine-slice grammar.
// A declaration stores one immutable value shared by the longhands it sets.
struct nine_slice {
    enum class repetition { stretch, repeat, round, space } x{}, y{};
    using sides = std::array<css_length, 4>;
    sides slice, width, outset;
    bool fill = false, luminance = false;
    image source;
    std::string baseurl;
    size natural;
    image_sampling sampling = image_sampling::automatic;
    unsigned orientation = 0;

    explicit nine_slice(bool mask);
    margins overhang(const margins& widths) const;
};
}
