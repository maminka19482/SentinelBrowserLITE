#pragma once
#include "document.h"
#include "navigation.h"
#include "reader.h"
#include <psapi.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace snapshot {
using Clock = std::chrono::steady_clock;
inline constexpr int width = 1510, height = 650;

inline double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

inline std::string read_file(const std::filesystem::path& file, std::size_t limit) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < 0 || static_cast<std::size_t>(size) > limit)
        throw std::runtime_error("Missing or oversized snapshot file " + file.string());
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!input.seekg(0).read(text.data(), size)) throw std::runtime_error("Snapshot read failed");
    return text;
}

inline PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX p{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof(p)))
        throw std::runtime_error("Unable to read memory counters");
    return p;
}

struct Page {
    std::string url;
    sbl::PageData data;
    sbl::Document doc;
    int missing_css = 0;

    explicit Page(const std::filesystem::path& folder) {
        url = read_file(folder / "url", 16384);
        url.resize(url.find_last_not_of("\r\n \t") + 1);
        doc = sbl::parse_document(read_file(folder / "page.html", sbl::document_limit));
        if (url.empty() || doc.markup.empty()) throw std::runtime_error("Invalid snapshot");
        data.document_url = sbl::wide(url);
        data.base = sbl::resolve_link(data.document_url, sbl::wide(doc.base));
        if (data.base.empty() || data.base.size() > 8192) data.base = data.document_url;
        data.resource_slots = sbl::max_resources - doc.resources.size();
        int index = 0;
        for (const auto& res : doc.resources) if (res.kind == sbl::Resource::Style) {
            auto key = data.resource_key(res.value);
            const auto sheet = folder / (std::to_string(index++) + ".css");
            std::string text;
            if (std::filesystem::exists(sheet)) text = read_file(sheet, 1024 * 1024);
            else ++missing_css;
            data.styles[key] = {std::move(text), key};
        }
        doc.install_inline_images(data);
    }
};
}
