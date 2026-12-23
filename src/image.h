#pragma once
#include "page_data.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace sbl {

// PNG export scales during decoding, then encodes the result as WebP.
struct WebpImage {
    std::vector<unsigned char> bytes;
    unsigned width=0, height=0;
};
WebpImage shrink_png(std::span<const unsigned char> png, unsigned max_edge);

// Decodes one frame of PNG, JPEG, BMP, GIF, ICO or a static WebP into a compact
// top-down premultiplied BGRA raster that fits inside max_edge with the aspect
// preserved and never enlarged. original_width/height keep the source size.
//
// Refused, all of them reported as an empty Raster: inputs over 16 MiB,
// sources over 8192 px on an axis or over 24 M pixels, max_edge or max_bytes of
// zero, and any target whose pixel bytes would exceed max_bytes, which is a
// hard bound on the returned vector.
Raster decode_image(std::span<const unsigned char> data, unsigned max_edge, std::size_t max_bytes);

// Non-interactive export: reads a PNG, shrinks it to max_edge (1..1536) and
// writes a new WebP. The destination must not exist (CREATE_NEW) and is deleted
// again if the write fails; the input is only ever opened for reading.
bool export_webp(const std::filesystem::path& input, const std::filesystem::path& output,
                 unsigned max_edge);

}  // namespace sbl
