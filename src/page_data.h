#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace sbl {
struct Raster {
    unsigned width = 0, height = 0;
    unsigned original_width = 0, original_height = 0;
    std::vector<unsigned char> pixels; // top-down premultiplied BGRA
};
inline constexpr std::size_t image_budget = 8'000'000;
struct Stylesheet {
    std::string text, final_url;
};
struct PageData {
    std::wstring base;
    // An empty raster reserves the URL through loading, failure or blocking.
    std::unordered_map<std::string, Raster> images;
    std::unordered_map<std::string, Stylesheet> styles;
    std::size_t pixel_bytes = 0, image_slots = 0;
    std::string resource_key(const std::string& ref, const std::string& sheet = {}) const;
};
struct Action {
    std::string href, target, method, body, value;
    unsigned node = 0, submitter = 0;
    int image_x = -1, image_y = -1;
    bool input = false;
};
}
