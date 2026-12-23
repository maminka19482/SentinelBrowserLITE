#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace sbl {
inline constexpr std::size_t document_limit = 3 * 1024 * 1024;
inline constexpr std::size_t markup_limit = 6 * 1024 * 1024;
inline constexpr std::size_t max_resources = 128;
struct Resource {
    enum Kind { Inline, ScriptFile, Style, Image, Frame } kind;
    std::string value;
};
struct Document {
    std::string title, base, markup, nodes, frames;
    std::vector<Resource> resources;
    bool append_frame(std::string_view frame);
    bool replace_markup(std::string html);
};
// Empty markup indicates an invalid or over-budget document.
Document parse_document(std::string_view html);
}
