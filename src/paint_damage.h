#pragma once

#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace sbl {
// A fixed toolbar and the newly exposed strip often touch opposite edges.
// Painting their enclosing rectangle would rasterize the entire viewport.
// Keep only small, simple update regions and bound repeated tree traversals.
class PaintDamage {
    std::array<RECT, 32> rects_{};
    unsigned count_ = 0;
    RECT bounds_{};

    static std::int64_t area(const RECT& r) {
        return (std::int64_t(r.right) - r.left) * (std::int64_t(r.bottom) - r.top);
    }
public:
    void read(HRGN region) {
        count_ = 0;
        alignas(RGNDATA) unsigned char data[sizeof(RGNDATAHEADER) + sizeof(rects_)];
        auto* result = reinterpret_cast<RGNDATA*>(data);
        const DWORD bytes = GetRegionData(region, sizeof(data), result);
        if(bytes < sizeof(RGNDATAHEADER) || result->rdh.iType != RDH_RECTANGLES ||
           result->rdh.nCount < 2 || result->rdh.nCount > rects_.size() ||
           bytes < sizeof(RGNDATAHEADER) + result->rdh.nCount * sizeof(RECT)) return;
        count_ = result->rdh.nCount;
        bounds_ = result->rdh.rcBound;
        std::memcpy(rects_.data(), data + sizeof(RGNDATAHEADER), count_ * sizeof(RECT));

        // GDI splits even a straight side bar at every horizontal edge of
        // another invalid rectangle. Rejoin adjacent bands and small gaps.
        const auto total = area(bounds_);
        while(count_ > 1) {
            auto best = total;
            unsigned first = 0, second = 1;
            for(unsigned i = 0; i < count_; ++i) for(unsigned j = i + 1; j < count_; ++j) {
                RECT box;
                UnionRect(&box, &rects_[i], &rects_[j]);
                const auto cost = area(box) - area(rects_[i]) - area(rects_[j]);
                if(cost < best) { best = cost; first = i; second = j; }
            }
            if(count_ <= 4 && best > total / 32) break;
            UnionRect(&rects_[first], &rects_[first], &rects_[second]);
            rects_[second] = rects_[--count_];
        }
        std::int64_t pixels = 0;
        for(unsigned i = 0; i < count_; ++i) pixels += area(rects_[i]);
        if(pixels > total * 3 / 4) count_ = 0;
    }

    std::span<const RECT> regions(const RECT& dirty) const {
        if(!count_ || !EqualRect(&bounds_, &dirty)) return {&dirty, 1};
        return {rects_.data(), count_};
    }
};
}
