#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace sbl {
// A precision wheel can send many small deltas for one detent. Retain only
// fractions of a device pixel. Each axis and Ctrl zoom has its own remainder.
class WheelInput {
    int vertical_ = 0, horizontal_ = 0, zoom_ = 0;
    UINT lines_ = 3, chars_ = 3;
public:
    void reset() { vertical_ = horizontal_ = zoom_ = 0; }
    void configure(UINT lines, UINT chars) {
        lines_ = lines;
        chars_ = chars;
        reset();
    }
    void system_settings() {
        UINT lines = 3, chars = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        SystemParametersInfoW(SPI_GETWHEELSCROLLCHARS, 0, &chars, 0);
        configure(lines, chars);
    }
    int zoom(short delta) {
        zoom_ += delta;
        const int ticks = zoom_ / WHEEL_DELTA;
        zoom_ %= WHEEL_DELTA;
        return ticks;
    }
    // Delta is signed in content coordinates. A page setting or an unusually
    // large count advances at most the current scrollport per detent.
    int pixels(int delta, bool horizontal, int page, int dpi) {
        const auto count = horizontal ? chars_ : lines_;
        if (!count || page <= 0) return 0;
        int& residue = horizontal ? horizontal_ : vertical_;
        const auto units = horizontal ? 12 : 30;
        const auto distance = (std::int64_t(count) * units * std::clamp(dpi, 1, 960) + 48) / 96;
        const auto step = std::min<std::int64_t>(page, count == WHEEL_PAGESCROLL ? page : distance);
        const auto total = delta * step + residue;
        const auto whole = (total + (total < 0 ? -1 : 1) * (WHEEL_DELTA / 2)) / WHEEL_DELTA;
        residue = static_cast<int>(total - whole * WHEEL_DELTA);
        return static_cast<int>(whole);
    }
};
}
