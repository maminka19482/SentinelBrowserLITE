#pragma once
#include <cstdint>
#include <string_view>

namespace sbl {
// Only snapshot hosts opt in. Changes to the HTML tree, IDs or classes
// publish a fresh document. Inline SVG descendants live outside that tree,
// so include their name fingerprints when rejecting impossible selectors.
struct SelectorSnapshot {
    std::uint64_t svg_tags = 0, svg_classes = 0, svg_ids = 0;
    static std::uint64_t bit(std::string_view word) {
        unsigned hash = 2166136261u;
        for (unsigned char c : word) hash = (hash^(c>='A' && c<='Z' ? c+32 : c))*16777619u;
        return std::uint64_t{1} << (hash%64);
    }
};
}
