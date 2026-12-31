#include "text_encoding.h"

#include <litehtml/encodings.h>
#include <utility>

namespace sbl {
namespace {

bool space(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == L'\f';
}

std::wstring_view trim(std::wstring_view value) {
    while (!value.empty() && space(value.front())) value.remove_prefix(1);
    while (!value.empty() && space(value.back())) value.remove_suffix(1);
    return value;
}

bool equals_ascii(std::wstring_view value, std::wstring_view expected) {
    if (value.size() != expected.size()) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const wchar_t c = value[i];
        const wchar_t lower = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + L'a' - L'A') : c;
        if (lower != expected[i]) return false;
    }
    return true;
}

std::wstring_view charset(std::wstring_view content_type) {
    std::size_t pos = content_type.find(L';');
    while (pos != std::wstring_view::npos && pos < content_type.size()) {
        ++pos;
        while (pos < content_type.size() && space(content_type[pos])) ++pos;
        const std::size_t name_start = pos;
        while (pos < content_type.size() && content_type[pos] != L'=' && content_type[pos] != L';') ++pos;
        if (pos == content_type.size()) break;
        if (content_type[pos] == L';') continue;
        const auto name = trim(content_type.substr(name_start, pos - name_start));
        ++pos;
        while (pos < content_type.size() && space(content_type[pos])) ++pos;
        const bool quoted = pos < content_type.size() && (content_type[pos] == L'"' || content_type[pos] == L'\'');
        const wchar_t quote = quoted ? content_type[pos++] : L'\0';
        const std::size_t value_start = pos;
        if (quoted) {
            while (pos < content_type.size() && content_type[pos] != quote) {
                // Ignore separators inside other quoted parameter values. Escaped
                // charset labels remain unknown instead of guessing a code page.
                if (content_type[pos] == L'\\' && pos + 1 < content_type.size()) ++pos;
                ++pos;
            }
            if (pos == content_type.size()) return {};
        } else {
            while (pos < content_type.size() && content_type[pos] != L';') ++pos;
        }
        const auto value = trim(content_type.substr(value_start, pos - value_start));
        if (equals_ascii(name, L"charset")) return value;
        pos = content_type.find(L';', pos);
    }
    return {};
}

litehtml::encoding label_encoding(std::wstring_view label) {
    std::string text;
    for (const auto ch : label) {
        if (ch > 127) return litehtml::encoding::null;
        text.push_back(static_cast<char>(ch));
    }
    return litehtml::get_encoding(std::move(text));
}

} // namespace

bool decode_response_text(std::string& body, std::wstring_view content_type, std::size_t max_bytes, bool sniff_meta) {
    auto encoding = label_encoding(charset(content_type));
    auto certainty = litehtml::confidence::certain;
    if (sniff_meta) litehtml::encoding_sniffing_algorithm(body,encoding,certainty);
    else {
        const auto bom = litehtml::bom_sniff(body);
        if (bom != litehtml::encoding::null) encoding = bom;
        if (encoding == litehtml::encoding::null) encoding = litehtml::encoding::utf_8;
    }
    // Most responses are already UTF-8. Keep that path in its original buffer.
    if (encoding == litehtml::encoding::utf_8 && litehtml::is_valid_utf8(body)) {
        const std::size_t bom = body.starts_with("\xef\xbb\xbf") ? 3 : 0;
        if (body.size() - bom > max_bytes) return false;
        if (bom) body.erase(0,bom);
        return true;
    }
    std::string decoded;
    if (!litehtml::decode(body,encoding,decoded,max_bytes)) return false;
    body.swap(decoded);
    return true;
}

} // namespace sbl
