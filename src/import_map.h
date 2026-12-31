#pragma once
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace sbl {
struct Document;
struct ImportMap;
using ImportMapPtr = std::shared_ptr<const ImportMap>;

// The loader publishes one immutable snapshot before starting discovery.
ImportMapPtr read_import_maps(const Document& document, std::wstring_view address, std::stop_token cancel = {});
ImportMapPtr add_import_map(const ImportMapPtr& previous, const std::string& text, std::wstring_view base,
                            std::stop_token cancel = {});
// Shared by compile-only discovery, linking, import() and import.meta.resolve().
std::string module_url(std::wstring_view origin, std::wstring_view base, std::string_view specifier,
                       const ImportMap* map, bool keep_fragment = false);
}
