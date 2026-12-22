#pragma once
#include <string>
#include <string_view>

namespace sbl {
inline constexpr std::size_t article_limit = 2 * 1024 * 1024;
std::string article(std::string_view input);
}
