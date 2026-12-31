#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace sbl {
struct SvgSource;
struct Raster {
    unsigned width = 0, height = 0;
    unsigned original_width = 0, original_height = 0;
    std::vector<unsigned char> pixels; // top-down premultiplied BGRA
    struct ViewBox {
        double ratio = 0; // zero means ordinary stretching, including preserveAspectRatio="none"
        double align_x = .5, align_y = .5;
        bool slice = false;
    } view{};
    unsigned orientation = 0; // EXIF orientation as quarter-turns, then optional horizontal flip
    float resolution = 0; // image pixels per CSS pixel, zero when no density was encoded
    bool vector = false;
    std::shared_ptr<const SvgSource> inline_svg;
    bool cross_origin = false; // Never expose the alpha contour to a page through text layout.
};
inline constexpr std::size_t image_budget = 8'000'000;
struct Stylesheet {
    std::string text, final_url;
    bool cross_origin = false; // Includes intermediate redirects, even if the last hop returns to the page.
};
struct PageData {
    std::wstring base;
    // An empty raster reserves the URL through loading, failure or blocking.
    std::unordered_map<std::string, Raster> images;
    std::unordered_map<std::string, Stylesheet> styles;
    std::size_t pixel_bytes = 0, resource_slots = 0;
    // A <base> element changes URL resolution but not the document's own address.
    std::wstring document_url;
    std::string resource_key(const std::string& ref, const std::string& sheet = {}) const;
};
struct Action {
    std::string href, target, method, body, value;
    unsigned node = 0, submitter = 0;
    int image_x = -1, image_y = -1;
    bool input = false, video = false, muted = false, loop = false;
};
}
