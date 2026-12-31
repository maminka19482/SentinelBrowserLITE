#pragma once

#include <string_view>

namespace sbl {
inline bool stylesheet_keyword(std::string_view token, std::string_view keyword) noexcept {
    if (token.size() != keyword.size()) return false;
    for (std::size_t i = 0; i < token.size(); ++i) {
        char ch = token[i];
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        if (ch != keyword[i]) return false;
    }
    return true;
}

inline bool stylesheet_type(std::string_view type) noexcept {
    return type.empty() || stylesheet_keyword(type, "text/css");
}

// Resource discovery and the renderer must agree even on a document rebuilt
// from a script snapshot. The original rel attribute stays intact for CSS.
inline bool stylesheet_link(std::string_view rel) noexcept {
    constexpr std::string_view spaces = " \t\r\n\f";
    bool sheet = false;
    for (auto i = rel.find_first_not_of(spaces); i != rel.npos; i = rel.find_first_not_of(spaces, i)) {
        const auto end = rel.find_first_of(spaces, i);
        const auto token = rel.substr(i, end - i);
        // No alternate style set is selected by default.
        if (stylesheet_keyword(token, "alternate")) return false;
        if (stylesheet_keyword(token, "stylesheet")) sheet = true;
        if (end == rel.npos) break;
        i = end;
    }
    return sheet;
}
}
