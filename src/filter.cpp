#include "filter.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sbl {
namespace {

namespace fs = std::filesystem;

// Bounds. Anything larger is treated as corrupt or hostile input: whatever was
// read so far stays usable and the rest is ignored, so the filter fails open.
constexpr std::size_t max_list_bytes = 5u * 1024u * 1024u;
constexpr std::size_t max_entries = 200'000u;
constexpr std::size_t max_site_length = 253u;
constexpr std::size_t max_label_length = 63u;
constexpr std::size_t max_exception_bytes = 256u * 1024u;
constexpr std::size_t max_exceptions = 4096u;
constexpr std::size_t max_port_length = 5u;

char lower_ascii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view trimmed(std::string_view text) noexcept {
    while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
    return text;
}

bool host_char(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

// Lowercase, strip a list prefix ("||host^"), strip one trailing root dot, then
// require dotted labels of legal characters. Rejects spaces, slashes, ports and
// anything else that is not a bare ASCII host name.
bool normalize_site(std::string_view raw, std::string& out) {
    std::string_view text = trimmed(raw);
    if (text.size() > 2 && text[0] == '|' && text[1] == '|') {
        text.remove_prefix(2);
        if (!text.empty() && text.back() == '^') text.remove_suffix(1);
    }
    if (!text.empty() && text.back() == '.') text.remove_suffix(1);
    if (text.empty() || text.size() > max_site_length) return false;

    out.clear();
    out.reserve(text.size());
    std::size_t label = 0;
    for (char c : text) {
        if (c == '.') {
            if (label == 0) {
                out.clear();
                return false;
            }
            label = 0;
            out.push_back('.');
            continue;
        }
        const char lowered = lower_ascii(c);
        if (!host_char(static_cast<unsigned char>(lowered))) {
            out.clear();
            return false;
        }
        if (++label > max_label_length) {
            out.clear();
            return false;
        }
        out.push_back(lowered);
    }
    if (label == 0) {
        out.clear();
        return false;
    }
    return true;
}

bool listed(const std::string& data, const std::vector<std::uint32_t>& index, std::string_view key) {
    const auto by_content = [&data](std::uint32_t offset, std::string_view value) {
        return std::string_view(data.data() + offset) < value;
    };
    const auto it = std::lower_bound(index.begin(), index.end(), key, by_content);
    return it != index.end() && std::string_view(data.data() + *it) == key;
}

std::string read_capped(const fs::path& path, std::size_t cap) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};

    std::string raw;
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    if (!ec && size != 0)
        raw.reserve(static_cast<std::size_t>(std::min<std::uintmax_t>(size, cap)) + 1);

    char buffer[64u * 1024u];
    while (raw.size() < cap && in) {
        const std::size_t want = std::min<std::size_t>(sizeof buffer, cap - raw.size());
        in.read(buffer, static_cast<std::streamsize>(want));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        raw.append(buffer, static_cast<std::size_t>(got));
    }
    return raw;
}

void add_list(const fs::path& path, std::string& data, std::vector<std::uint32_t>& index) {
    const std::string raw = read_capped(path, max_list_bytes);
    if (raw.empty()) return;

    // One pass over the file, one reserve each for the payload and the index.
    const std::size_t entries = std::min<std::size_t>(max_entries, index.size() + raw.size() / 16u + 64u);
    if (entries > index.capacity()) index.reserve(entries);
    const std::size_t payload = std::min<std::size_t>(max_list_bytes, data.size() + raw.size() + 1u);
    if (payload > data.capacity()) data.reserve(payload);

    std::string scratch;
    std::string_view rest(raw);
    while (!rest.empty() && index.size() < max_entries) {
        const std::size_t newline = rest.find('\n');
        const std::string_view line =
            rest.substr(0, newline == std::string_view::npos ? rest.size() : newline);
        rest = newline == std::string_view::npos ? std::string_view{} : rest.substr(newline + 1);

        const std::string_view text = trimmed(line);
        if (text.empty() || text.front() == '#') continue;
        if (!normalize_site(text, scratch)) continue;
        if (data.size() + scratch.size() + 1u > max_list_bytes) break;

        index.push_back(static_cast<std::uint32_t>(data.size()));
        data.append(scratch);
        data.push_back('\0');
    }
}

void sort_unique(std::string& data, std::vector<std::uint32_t>& index) {
    const auto content = [&data](std::uint32_t offset) { return std::string_view(data.data() + offset); };
    std::sort(index.begin(), index.end(),
              [&content](std::uint32_t left, std::uint32_t right) { return content(left) < content(right); });
    index.erase(std::unique(index.begin(), index.end(),
                            [&content](std::uint32_t left, std::uint32_t right) {
                                return content(left) == content(right);
                            }),
                index.end());
}

std::vector<std::string> load_exceptions(const fs::path& path) {
    std::vector<std::string> sites;
    const std::string raw = read_capped(path, max_exception_bytes);
    if (raw.empty()) return sites;

    sites.reserve(std::min<std::size_t>(max_exceptions, raw.size() / 8u + 4u));
    std::string scratch;
    std::string_view rest(raw);
    while (!rest.empty() && sites.size() < max_exceptions) {
        const std::size_t newline = rest.find('\n');
        const std::string_view line =
            rest.substr(0, newline == std::string_view::npos ? rest.size() : newline);
        rest = newline == std::string_view::npos ? std::string_view{} : rest.substr(newline + 1);

        const std::string_view text = trimmed(line);
        if (text.empty() || text.front() == '#') continue;
        if (!normalize_site(text, scratch)) continue;
        sites.push_back(scratch);
    }
    std::sort(sites.begin(), sites.end());
    sites.erase(std::unique(sites.begin(), sites.end()), sites.end());
    return sites;
}

bool save_exceptions(const fs::path& path, const std::vector<std::string>& sites) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);

    fs::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        for (const std::string& site : sites) {
            out.write(site.data(), static_cast<std::streamsize>(site.size()));
            out.put('\n');
        }
        out.flush();
        if (!out) {
            out.close();
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::rename(temp, path, ec);
    if (ec) {
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

bool exception_less(const std::string& left, std::string_view right) noexcept {
    return std::string_view(left) < right;
}

bool port_ok(std::wstring_view port) noexcept {
    if (port.size() > max_port_length) return false;
    for (wchar_t c : port) {
        if (c < L'0' || c > L'9') return false;
    }
    return true;
}

bool wide_space(wchar_t c) noexcept {
    const unsigned int value = static_cast<unsigned int>(c);
    return value <= 0x20u || value == 0x7fu;
}

} // namespace

SiteFilter::SiteFilter(const std::filesystem::path& list, const std::filesystem::path& profile)
    : exceptions_(profile / "allow-sites.txt") {
    const auto size_of = [](const fs::path& path) -> std::size_t {
        std::error_code ec;
        const std::uintmax_t size = fs::file_size(path, ec);
        return ec ? 0u : static_cast<std::size_t>(std::min<std::uintmax_t>(size, max_list_bytes));
    };
    const std::size_t estimate =
        std::min<std::size_t>(max_list_bytes, size_of(list) + size_of(profile / "block-domains.txt")) + 1u;
    data_.reserve(estimate);

    // A pinned base list plus the user's own additions; either may be missing.
    add_list(list, data_, index_);
    add_list(profile / "block-domains.txt", data_, index_);
    sort_unique(data_, index_);
    allowed_ = load_exceptions(exceptions_);
}

std::string SiteFilter::host(std::wstring_view url) {
    std::size_t begin = 0;
    std::size_t end = url.size();
    while (begin < end && wide_space(url[begin])) ++begin;
    while (end > begin && wide_space(url[end - 1])) --end;
    const std::wstring_view text = url.substr(begin, end - begin);

    const auto has_prefix = [&text](std::wstring_view prefix) {
        if (text.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i) {
            const unsigned int value = static_cast<unsigned int>(text[i]);
            if (value > 0x7fu) return false;
            if (lower_ascii(static_cast<char>(value)) != static_cast<char>(prefix[i])) return false;
        }
        return true;
    };

    std::size_t offset = 0;
    if (has_prefix(L"https://"))
        offset = 8u;
    else if (has_prefix(L"http://"))
        offset = 7u;
    else
        return {}; // about:, data:, file:, blob: and friends have no web host.

    std::size_t authority_end = offset;
    while (authority_end < text.size()) {
        const wchar_t c = text[authority_end];
        if (c == L'/' || c == L'\\' || c == L'?' || c == L'#') break;
        ++authority_end;
    }
    std::wstring_view authority = text.substr(offset, authority_end - offset);

    // Optional userinfo: everything up to the last '@'.
    const std::size_t at = authority.rfind(L'@');
    if (at != std::wstring_view::npos) {
        if (at + 1 >= authority.size()) return {};
        authority = authority.substr(at + 1);
    }

    std::string out;
    if (!authority.empty() && authority.front() == L'[') {
        // Bracketed IPv6 literal: keep it as-is, lowercase, colon included.
        const std::size_t close = authority.find(L']');
        if (close == std::wstring_view::npos || close < 2) return {};
        const std::wstring_view inner = authority.substr(1, close - 1);
        const std::wstring_view rest = authority.substr(close + 1);
        if (!rest.empty() && (rest.front() != L':' || !port_ok(rest.substr(1)))) return {};

        out.reserve(inner.size());
        for (wchar_t c : inner) {
            const unsigned int value = static_cast<unsigned int>(c);
            if (value > 0x7fu) return {};
            const char lowered = lower_ascii(static_cast<char>(value));
            const unsigned char byte = static_cast<unsigned char>(lowered);
            if (!host_char(byte) && lowered != ':' && lowered != '.') return {};
            out.push_back(lowered);
        }
        if (out.empty() || out.size() > max_site_length) return {};
        return out;
    }

    const std::size_t colon = authority.rfind(L':');
    if (colon != std::wstring_view::npos) {
        if (!port_ok(authority.substr(colon + 1))) return {}; // a bare ':' can only be a port here
        authority = authority.substr(0, colon);
    }

    out.reserve(authority.size());
    for (wchar_t c : authority) {
        const unsigned int value = static_cast<unsigned int>(c);
        if (value > 0x7fu) return {};
        out.push_back(lower_ascii(static_cast<char>(value)));
    }
    if (!out.empty() && out.back() == '.') out.pop_back();

    std::size_t label = 0;
    for (char c : out) {
        if (c == '.') {
            if (label == 0) return {}; // leading or doubled dot
            label = 0;
            continue;
        }
        if (!host_char(static_cast<unsigned char>(c))) return {};
        if (++label > max_label_length) return {};
    }
    if (label == 0 || out.size() > max_site_length) return {};
    return out;
}

bool SiteFilter::enabled(std::string_view site) const {
    std::string key;
    if (!normalize_site(site, key)) return true; // no exception can name an invalid host
    const auto it = std::lower_bound(allowed_.begin(), allowed_.end(), std::string_view{key}, exception_less);
    return it == allowed_.end() || std::string_view{*it} != key;
}

bool SiteFilter::toggle(std::string_view site) {
    std::string key;
    if (!normalize_site(site, key)) return false;

    // Work on a copy read back from disk so several instances agree, then replace
    // the file atomically. A failure leaves both disk and memory untouched.
    std::vector<std::string> next = load_exceptions(exceptions_);
    const auto it = std::lower_bound(next.begin(), next.end(), std::string_view{key}, exception_less);
    const bool present = it != next.end() && std::string_view{*it} == key;
    if (present) {
        next.erase(it);
    } else {
        if (next.size() >= max_exceptions) return false;
        next.insert(it, key);
    }
    if (!save_exceptions(exceptions_, next)) return false;

    allowed_ = std::move(next);
    return true;
}

bool SiteFilter::blocks(std::string_view site, std::wstring_view resource) const {
    std::string top;
    if (!normalize_site(site, top)) return false; // empty or not a host
    if (!enabled(top)) return false;               // blocking switched off for this site

    const std::string target = host(resource);
    if (target.empty() || target == top) return false; // same origin is never blocked

    std::string_view suffix = target;
    while (!suffix.empty()) {
        if (listed(data_, index_, suffix)) return true;
        const std::size_t dot = suffix.find('.');
        if (dot == std::string_view::npos) break;
        suffix.remove_prefix(dot + 1);
    }
    return false;
}

} // namespace sbl
