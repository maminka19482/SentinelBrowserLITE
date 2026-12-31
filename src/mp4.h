#pragma once
#include <cstddef>
#include <string_view>

namespace sbl {
inline constexpr std::size_t video_limit = 8u << 20;
bool playable_mp4(std::string_view bytes);
}
