#pragma once
#include "page_data.h"
#include <chrono>
#include <span>
#include <string>
#include <string_view>
#include <stop_token>
#include <vector>

namespace sbl {
// Hydration data can dwarf the article. Bound the response independently
// from the visible document and from each executable script.
inline constexpr std::size_t document_limit = 10 * 1024 * 1024;
inline constexpr std::size_t script_source_limit = 16 * 1024 * 1024;
inline constexpr std::size_t inline_script_limit = 1024 * 1024;
inline constexpr std::size_t stylesheet_limit = 8 * 1024 * 1024;
inline constexpr std::size_t markup_limit = 6 * 1024 * 1024;
inline constexpr std::size_t max_resources = 128;
inline constexpr unsigned requests_per_page = 4;
inline constexpr std::size_t max_modules = 2 * max_resources;
inline constexpr std::size_t import_map_bytes = 64 * 1024;
inline constexpr std::size_t import_map_count = 16;
struct Resource {
    enum Kind { Inline, ScriptFile, Module, ModuleFile, Style, Image, Frame } kind;
    std::string value;
    std::string script_url{}; // Final URL for relative import() in external classic scripts.
};
// Inert JSON and templates own their bytes. Large styles normally point into
// the current markup by offset, so moving a Document cannot dangle a view.
struct DomSource {
    std::string owned;
    std::size_t offset = std::string::npos, length = 0;
    std::string_view view(std::string_view markup) const noexcept {
        if (offset == std::string::npos) return owned;
        return offset <= markup.size() && length <= markup.size() - offset ? markup.substr(offset, length) : std::string_view{};
    }
};
struct Document {
    // Reference the same inert source that backs script.text in the DOM.
    struct MapSource { unsigned source; bool after_base; };
    std::string title, base, markup, nodes, frames;
    std::vector<DomSource> dom_sources;
    std::vector<MapSource> import_maps;
    std::vector<Resource> resources;
    std::unordered_map<std::string, Raster> inline_images;
    std::chrono::steady_clock::time_point navigation_start{}, response_start{}, response_end{};
    void install_inline_images(PageData& data);
    bool append_frame(std::string_view frame);
    bool replace_markup(std::string html, std::span<const std::size_t> source_offsets = {});
};
// Empty markup indicates an invalid or over-budget document.
Document parse_document(std::string_view html, std::stop_token cancel = {});
// Inert DOM construction for HTML fragments and DOMParser. The empty context
// requests a full document. No loads, SVG decoding or script execution.
std::string parse_dom_html(std::string_view html, std::string_view context, unsigned namespace_id);
}
