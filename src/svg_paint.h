#pragma once
#include "page_data.h"
#include <litehtml/types.h>
#include <functional>

namespace litehtml { class html_tag; }
namespace sbl {
using SvgImageLookup = std::function<const Raster*(litehtml::uint_ptr)>;
// An empty result means the unmodified inline image can be used.
Raster paint_inline_svg(const Raster& source, const litehtml::html_tag& element,
                        size_t available, const SvgImageLookup& lookup);
}
