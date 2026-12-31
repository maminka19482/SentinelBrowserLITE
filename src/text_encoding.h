#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace sbl {

// Normalize HTML to UTF-8 before parsing. BOM, HTTP charset and meta declarations
// take precedence in that order. The existing UTF-8 default handles unknown labels.
// Malformed sequences use replacement characters. A size failure preserves body.
bool decode_response_text(std::string& body, std::wstring_view content_type, std::size_t max_bytes, bool sniff_meta = true);

} // namespace sbl
