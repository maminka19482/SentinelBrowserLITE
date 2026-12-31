#pragma once
#include <litehtml/css_tokenizer.h>
#include <litehtml/string_id.h>

namespace litehtml {
// Shared names for the renderer, the CSSOM declaration parser and the
// animation player. Keep each shorthand's longhands contiguous.
inline constexpr const char* motion_properties[] = {
    "animation", "animation-name", "animation-duration", "animation-timing-function",
    "animation-iteration-count", "animation-direction", "animation-play-state", "animation-delay",
    "animation-fill-mode", "animation-timeline", "animation-composition",
    "transition", "transition-property", "transition-duration", "transition-timing-function",
    "transition-delay", "transition-behavior",
    "scroll-timeline", "scroll-timeline-name", "scroll-timeline-axis",
    "view-timeline", "view-timeline-name", "view-timeline-axis", "view-timeline-inset",
    "timeline-scope", "animation-range", "animation-range-start", "animation-range-end", "scroll-behavior"
};
// When requested, return each longhand name and value in list order.
int motion_property_index(string_id);
bool parse_motion_property(string_id, const css_token_vector&, std::vector<std::string>* = nullptr);
}
