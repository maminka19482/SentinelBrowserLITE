#include "navigation.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

namespace sbl {
namespace {

constexpr std::size_t max_entries = 200;
constexpr std::size_t max_url_chars = 8192;
constexpr std::size_t max_title_chars = 512;
constexpr std::size_t max_line_bytes = max_url_chars * 4 + max_title_chars * 4;
constexpr std::uintmax_t max_file_bytes = max_entries * (max_line_bytes + 2);

bool is_space(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\v' || c == L'\f';
}

bool has_control(std::wstring_view text) {
    for (const wchar_t c : text) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

bool has_space_or_control(std::wstring_view text) {
    for (const wchar_t c : text) {
        if (c < 0x20 || c == 0x7F || is_space(c)) return true;
    }
    return false;
}

std::wstring trim(std::wstring_view text) {
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && is_space(text[first])) ++first;
    while (last > first && is_space(text[last - 1])) --last;
    return std::wstring(text.substr(first, last - first));
}

bool is_alpha(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

bool is_digit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

wchar_t lower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

std::wstring lower_ascii(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t c : text) out.push_back(lower(c));
    return out;
}

bool equals_ci(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

bool is_http_scheme(std::wstring_view scheme) {
    return equals_ci(scheme, L"http") || equals_ci(scheme, L"https");
}

bool is_scheme_token(std::wstring_view token) {
    if (token.empty() || token.size() > 32) return false;
    if (!is_alpha(token[0])) return false;
    for (const wchar_t c : token) {
        if (!(is_alpha(c) || is_digit(c) || c == L'+' || c == L'-' || c == L'.')) return false;
    }
    return true;
}

wchar_t hex_digit(unsigned value) {
    return value < 10 ? static_cast<wchar_t>(L'0' + value)
                      : static_cast<wchar_t>(L'A' + (value - 10));
}

bool is_unreserved(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

bool is_url_tail_char(unsigned char c) {
    if (is_unreserved(c)) return true;
    switch (c) {
        case ':': case '/': case '?': case '#': case '[': case ']': case '@':
        case '!': case '$': case '&': case '\'': case '(': case ')': case '*':
        case '+': case ',': case ';': case '=': case '%':
            return true;
        default:
            return false;
    }
}

// Percent-encodes everything that is not allowed in a URL; keeps reserved
// characters (and existing escapes) when keep_reserved is set.
std::wstring escape_bytes(std::wstring_view text, bool keep_reserved) {
    const std::string bytes = utf8(text);
    std::wstring out;
    out.reserve(bytes.size());
    for (const char raw : bytes) {
        const auto c = static_cast<unsigned char>(raw);
        const bool keep = c < 0x80 && (keep_reserved ? is_url_tail_char(c) : is_unreserved(c));
        if (keep) {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(hex_digit(static_cast<unsigned>(c) >> 4));
            out.push_back(hex_digit(static_cast<unsigned>(c) & 0x0Fu));
        }
    }
    return out;
}

bool valid_port(std::wstring_view port) {
    if (port.empty() || port.size() > 5) return false;
    unsigned value = 0;
    for (const wchar_t c : port) {
        if (!is_digit(c)) return false;
        value = value * 10 + static_cast<unsigned>(c - L'0');
    }
    return value <= 65535;
}

bool is_ipv4(std::wstring_view host) {
    std::size_t start = 0;
    int parts = 0;
    while (true) {
        const auto dot = host.find(L'.', start);
        const auto part = host.substr(start, dot == std::wstring_view::npos ? std::wstring_view::npos : dot - start);
        if (part.empty() || part.size() > 3) return false;
        unsigned value = 0;
        for (const wchar_t c : part) {
            if (!is_digit(c)) return false;
            value = value * 10 + static_cast<unsigned>(c - L'0');
        }
        if (value > 255) return false;
        ++parts;
        if (dot == std::wstring_view::npos) break;
        start = dot + 1;
    }
    return parts == 4;
}

bool valid_host(std::wstring_view host) {
    if (host.empty() || host.size() > 254 || host.front() == L'.' || host.find(L"..") != host.npos) return false;
    if (host.find_first_not_of(L"0123456789.") == host.npos) return is_ipv4(host);
    const int n = IdnToAscii(IDN_USE_STD3_ASCII_RULES, host.data(), static_cast<int>(host.size()), nullptr, 0);
    return n > 0 && n <= 254;
}

struct Authority {
    std::wstring host;
    std::wstring port;
    bool bracketed = false;
};

bool split_authority(std::wstring_view token, Authority& authority) {
    if (token.empty()) return false;
    std::wstring_view rest = token;
    if (token.find_first_of(L"@\\") != std::wstring_view::npos) return false;
    if (rest.empty()) return false;

    if (rest.front() == L'[') {
        const auto close = rest.find(L']');
        if (close == std::wstring_view::npos) return false;
        const auto inside = rest.substr(1, close - 1);
        IN6_ADDR ip{};
        if (InetPtonW(AF_INET6, std::wstring(inside).c_str(), &ip) != 1) return false;
        authority.bracketed = true;
        authority.host = std::wstring(inside);
        const auto after = rest.substr(close + 1);
        if (after.empty()) return true;
        if (after.front() != L':') return false;
        const auto port = after.substr(1);
        if (!valid_port(port)) return false;
        authority.port = std::wstring(port);
        return true;
    }

    const auto colon = rest.find(L':');
    if (!valid_host(rest.substr(0, colon))) return false;
    if (colon == std::wstring_view::npos) {
        authority.host = std::wstring(rest);
        return true;
    }
    if (rest.find(L':', colon + 1) != std::wstring_view::npos) return false;
    const auto host = rest.substr(0, colon);
    const auto port = rest.substr(colon + 1);
    if (host.empty() || !valid_port(port)) return false;
    authority.host = std::wstring(host);
    authority.port = std::wstring(port);
    return true;
}

bool is_local_host(const Authority& authority) {
    if (authority.bracketed) return authority.host == L"::1";
    if (equals_ci(authority.host, L"localhost")) return true;
    if (is_ipv4(authority.host)) {
        const auto dot = authority.host.find(L'.');
        return authority.host.substr(0, dot) == L"127";
    }
    return false;
}

bool is_host_like(const Authority& authority) {
    if (authority.bracketed) return true;
    if (equals_ci(authority.host, L"localhost")) return true;
    return authority.host.find(L'.') != std::wstring::npos && valid_host(authority.host);
}

std::wstring build_url(std::wstring_view scheme, const Authority& authority, std::wstring_view tail) {
    std::wstring out = lower_ascii(scheme);
    out += L"://";
    if (authority.bracketed) {
        out += L'[';
        out += authority.host;
        out += L']';
    } else {
        out += authority.host;
    }
    if (!authority.port.empty()) {
        out += L':';
        out += authority.port;
    }
    out += escape_bytes(tail, true);
    return out;
}

struct Absolute {
    std::wstring scheme;
    Authority authority;
    std::wstring tail;
};

bool split_absolute(std::wstring_view url, Absolute& out) {
    const auto scheme_end = url.find(L"://");
    if (scheme_end == std::wstring_view::npos) return false;
    const auto scheme = url.substr(0, scheme_end);
    if (!is_http_scheme(scheme)) return false;
    const auto rest = url.substr(scheme_end + 3);
    const auto cut = rest.find_first_of(L"/?#");
    const auto token = rest.substr(0, cut);
    if (token.empty() || has_space_or_control(token)) return false;
    Authority authority;
    if (!split_authority(token, authority)) return false;
    out.scheme = lower_ascii(scheme);
    out.authority = std::move(authority);
    out.tail = cut == std::wstring_view::npos ? std::wstring{} : std::wstring(rest.substr(cut));
    return true;
}

void pop_last_segment(std::wstring& out) {
    const auto slash = out.rfind(L'/');
    if (slash == std::wstring::npos) {
        out.clear();
    } else {
        out.erase(slash);
    }
}

// Recognize percent-encoded dots only in complete URL dot segments. Decoding
// them in a filename, search string or fragment would change resource identity.
int dot_segment(std::wstring_view segment) {
    segment.remove_prefix(1); // initial slash
    int dots = 0;
    while (!segment.empty() && dots < 2) {
        if (segment.front() == L'.') segment.remove_prefix(1);
        else if (segment.starts_with(L"%2e") || segment.starts_with(L"%2E")) segment.remove_prefix(3);
        else return 0;
        ++dots;
    }
    return segment.empty() ? dots : 0;
}

// Resolve a rooted path without treating dots in the query or fragment as path segments.
std::wstring resolved_tail(std::wstring_view tail) {
    auto path = tail.substr(0, tail.find_first_of(L"?#"));
    if (path.find(L"/.") == path.npos && path.find(L"/%2") == path.npos) return escape_bytes(tail, true);
    const auto suffix = tail.substr(path.size());
    std::wstring out;
    while (!path.empty()) {
        const auto segment = path.substr(0, path.find(L'/', 1));
        path.remove_prefix(segment.size());
        if (const int dots = dot_segment(segment)) {
            if (dots == 2) pop_last_segment(out);
            if (path.empty()) out += L'/';
        } else {
            out += segment;
        }
    }
    out += suffix;
    return escape_bytes(out, true);
}

std::wstring normalize_title(std::wstring_view title) {
    std::wstring out;
    bool pending_space = false;
    for (wchar_t c : title) {
        if (c < 0x20 || c == 0x7F) c = L' ';
        if (c == L' ') {
            if (!out.empty()) pending_space = true;
            continue;
        }
        if (pending_space && out.size() + 1 < max_title_chars) out.push_back(L' ');
        pending_space = false;
        if (out.size() >= max_title_chars) break;
        out.push_back(c);
    }
    return out;
}

std::wstring normalize_url(std::wstring_view url) {
    auto text = trim(url);
    if (text.empty() || text.size() > max_url_chars || has_control(text)) return {};
    return text;
}

bool is_web_url(std::wstring_view url) {
    if (has_control(url)) return false;
    Absolute absolute;
    return split_absolute(trim(url), absolute);
}

std::filesystem::path bookmarks_file(const std::filesystem::path& directory) {
    return directory / L"bookmarks.txt";
}

std::filesystem::path history_file(const std::filesystem::path& directory) {
    return directory / L"history.txt";
}

std::vector<Entry> load_entries(const std::filesystem::path& file) {
    std::vector<Entry> items;
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > max_file_bytes) return items;
    std::ifstream in(file, std::ios::binary);
    if (!in) return items;

    std::string line;
    while (items.size() < max_entries && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.size() > max_line_bytes) continue;
        const auto tab = line.find('\t');
        const auto url_bytes = tab == std::string::npos ? line : line.substr(0, tab);
        const auto title_bytes = tab == std::string::npos ? std::string{} : line.substr(tab + 1);
        auto url = normalize_url(wide(url_bytes));
        if (url.empty()) continue;
        if (!is_web_url(url)) continue;
        auto title = normalize_title(wide(title_bytes));
        if (title.empty()) title = normalize_title(url);
        bool duplicate = false;
        for (const auto& existing : items) {
            if (existing.url == url) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        items.push_back(Entry{std::move(url), std::move(title)});
    }
    return items;
}

void save_entries(const std::filesystem::path& file, const std::vector<Entry>& items) {
    std::error_code ec;
    const auto parent = file.parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);

    auto temp = file;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        for (const auto& entry : items) {
            out << utf8(entry.url) << '\t' << utf8(entry.title) << '\n';
            if (!out) break;
        }
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(temp, ec);
            return;
        }
    }
    if (!::MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp, ec);
    }
}

}  // namespace

std::wstring wide(std::string_view input) {
    if (input.empty()) return {};
    if (input.size() > static_cast<std::size_t>(INT_MAX)) return {};
    const int length = ::MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), length) != length) return {};
    return out;
}

std::string utf8(std::wstring_view input) {
    if (input.empty()) return {};
    if (input.size() > static_cast<std::size_t>(INT_MAX)) return {};
    const int length = ::WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0,
                                             nullptr, nullptr);
    if (length <= 0) return {};
    std::string out(static_cast<std::size_t>(length), '\0');
    if (::WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), length, nullptr,
                              nullptr) != length) {
        return {};
    }
    return out;
}

std::wstring destination(std::wstring_view text) {
    const std::wstring trimmed = trim(text);
    if (trimmed.empty() || has_control(trimmed)) return {};
    const std::wstring_view t(trimmed);

    if (const auto sep = t.find(L"://"); sep != std::wstring_view::npos && is_scheme_token(t.substr(0, sep))) {
        Absolute absolute;
        if (split_absolute(t, absolute)) return build_url(absolute.scheme, absolute.authority, absolute.tail);
        return {};
    }

    const auto cut = t.find_first_of(L"/?#");
    const auto colon = t.find(L':');
    if (colon != std::wstring_view::npos && (cut == std::wstring_view::npos || colon < cut)) {
        const auto token = t.substr(0, colon);
        if (is_scheme_token(token)) {
            const auto rest = t.substr(colon + 1);
            std::size_t digits = 0;
            while (digits < rest.size() && is_digit(rest[digits])) ++digits;
            if (digits > 0) {
                const auto port = rest.substr(0, digits);
                const auto after = rest.substr(digits);
                const bool clean_tail = after.empty() || after.front() == L'/' || after.front() == L'?' ||
                                        after.front() == L'#';
                if (clean_tail && valid_port(port)) {
                    Authority authority;
                    authority.host = std::wstring(token);
                    authority.port = std::wstring(port);
                    if (is_host_like(authority)) {
                        return build_url(is_local_host(authority) ? L"http" : L"https", authority, after);
                    }
                }
            }
            return {};
        }
    }

    const auto token = t.substr(0, cut);
    const auto tail = cut == std::wstring_view::npos ? std::wstring_view{} : t.substr(cut);
    Authority authority;
    if (!has_space_or_control(token) && split_authority(token, authority) && is_host_like(authority)) {
        return build_url(is_local_host(authority) ? L"http" : L"https", authority, tail);
    }

    return L"https://html.duckduckgo.com/html/?q=" + escape_bytes(t, false);
}

std::wstring resolve_link(std::wstring_view base, std::wstring_view link) {
    const std::wstring base_text = trim(base);
    if (base_text.empty() || has_control(base_text)) return {};
    Absolute target_base;
    if (!split_absolute(base_text, target_base)) return {};
    const std::wstring prefix = build_url(target_base.scheme, target_base.authority, std::wstring_view{});

    std::wstring path = L"/";
    if (const std::wstring_view tail = target_base.tail; !tail.empty() && tail.front() == L'/') {
        const auto query = tail.find_first_of(L"?#");
        path.assign(tail.substr(0, query));
        if (path.empty()) path = L"/";
    }

    const std::wstring link_text = trim(link);
    if (has_control(link_text)) return {};
    const std::wstring_view r(link_text);
    if (r.empty()) return prefix + resolved_tail(target_base.tail);

    if (const auto sep = r.find(L"://"); sep != std::wstring_view::npos && is_scheme_token(r.substr(0, sep))) {
        Absolute absolute;
        if (!split_absolute(r, absolute)) return {};
        return build_url(absolute.scheme, absolute.authority, {}) + resolved_tail(absolute.tail);
    }

    const auto cut = r.find_first_of(L"/?#");
    const auto colon = r.find(L':');
    if (colon != std::wstring_view::npos && (cut == std::wstring_view::npos || colon < cut)) {
        if (is_scheme_token(r.substr(0, colon))) return {};
    }

    if (r.size() >= 2 && r[0] == L'/' && r[1] == L'/') {
        Absolute absolute;
        if (!split_absolute(target_base.scheme + L":" + std::wstring(r), absolute)) return {};
        return build_url(absolute.scheme, absolute.authority, {}) + resolved_tail(absolute.tail);
    }
    if (r.front() == L'#') return prefix + resolved_tail(target_base.tail.substr(0, target_base.tail.find(L'#'))) + escape_bytes(r, true);
    if (r.front() == L'?') return prefix + resolved_tail(path) + escape_bytes(r, true);
    if (r.front() == L'/') return prefix + resolved_tail(r);

    const auto dir_end = path.rfind(L'/');
    std::wstring merged = dir_end == std::wstring::npos ? std::wstring(L"/") : path.substr(0, dir_end + 1);
    merged.append(r);
    return prefix + resolved_tail(merged);
}

std::wstring form_query(std::wstring_view url, std::string_view encoded) {
    if (encoded.size() > max_url_chars) return {};
    auto result = std::wstring(url.substr(0,url.find_first_of(L"?#")));
    result += L'?';
    result += wide(encoded);
    if (const auto hash = url.find(L'#'); hash != url.npos) result += url.substr(hash);
    return result;
}

Library::Library(std::filesystem::path directory) : dir_(std::move(directory)) {
    bookmarks_ = load_entries(bookmarks_file(dir_));
    history_ = load_entries(history_file(dir_));
}

bool Library::bookmarked(std::wstring_view url) const {
    const auto key = normalize_url(url);
    if (key.empty()) return false;
    return std::any_of(bookmarks_.begin(), bookmarks_.end(),
                       [&key](const Entry& entry) { return entry.url == key; });
}

void Library::toggle(const Entry& page) {
    const auto url = normalize_url(page.url);
    if (url.empty() || !is_web_url(url)) return;
    const auto existing = std::find_if(bookmarks_.begin(), bookmarks_.end(),
                                       [&url](const Entry& entry) { return entry.url == url; });
    if (existing != bookmarks_.end()) {
        bookmarks_.erase(existing);
    } else {
        auto title = normalize_title(page.title);
        if (title.empty()) title = normalize_title(url);
        bookmarks_.insert(bookmarks_.begin(), Entry{url, std::move(title)});
        if (bookmarks_.size() > max_entries) bookmarks_.resize(max_entries);
    }
    save_entries(bookmarks_file(dir_), bookmarks_);
}

void Library::visit(const Entry& page) {
    const auto url = normalize_url(page.url);
    if (url.empty() || !is_web_url(url)) return;
    const auto existing = std::find_if(history_.begin(), history_.end(),
                                       [&url](const Entry& entry) { return entry.url == url; });
    if (existing != history_.end()) history_.erase(existing);
    auto title = normalize_title(page.title);
    if (title.empty()) title = normalize_title(url);
    history_.insert(history_.begin(), Entry{url, std::move(title)});
    if (history_.size() > max_entries) history_.resize(max_entries);
    save_entries(history_file(dir_), history_);
}

void Library::clear_history() {
    history_.clear();
    save_entries(history_file(dir_), history_);
}

}  // namespace sbl
