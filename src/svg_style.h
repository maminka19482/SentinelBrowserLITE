#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

// The passive SVG decoder cannot load a stylesheet or resolve external URLs.
// These numeric declarations can be shared with the page CSS parser without
// giving the decoder a dependency on the layout engine or a browsing context.
namespace sbl::svg_style {
inline std::string_view strip(std::string_view value) {
    const auto start = value.find_first_not_of(" \r\n\t\f");
    return start == value.npos ? std::string_view{} :
        value.substr(start, value.find_last_not_of(" \r\n\t\f") - start + 1);
}

inline bool number(std::string_view& text, double& value) {
    if (text.empty()) return false;
    if (text.front() == '+') {
        text.remove_prefix(1);
        if (text.empty() || text.front() == '-') return false;
    }
    const auto end = std::from_chars(text.data(), text.data() + text.size(), value);
    if (end.ec != std::errc{} || !std::isfinite(value)) return false;
    text.remove_prefix(end.ptr - text.data());
    return true;
}

inline std::string decimal(double value) {
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general, 10);
    return std::string(buf, end.ptr);
}

inline bool length(std::string_view token, double base, bool negative, std::string& result) {
    double value = 0;
    if (!number(token, value) || (!negative && value < 0)) return false;
    if (token == "%") value *= base / 100;
    else if (token == "em" || token == "rem" || token == "pc") value *= 16;
    else if (token == "pt") value *= 96. / 72;
    else if (token == "cm") value *= 96. / 2.54;
    else if (token == "mm") value *= 96. / 25.4;
    else if (token == "q") value *= 96. / 101.6;
    else if (token == "in") value *= 96;
    else if (!token.empty() && token != "px") return false;
    if (!std::isfinite(value) || std::abs(value) > 16777215) return false;
    result = decimal(value);
    return true;
}

inline bool path(std::string_view data) {
    data = strip(data);
    if (data.empty() || (data.front() != 'M' && data.front() != 'm')) return false;
    while (!data.empty()) {
        const char op = static_cast<char>(data.front() | 32);
        data = strip(data.substr(1));
        if (op == 'z') continue;
        const int arity = op == 'a' ? 7 : op == 'c' ? 6 : op == 'q' || op == 's' ? 4 :
            op == 'm' || op == 'l' || op == 't' ? 2 : op == 'h' || op == 'v' ? 1 : 0;
        if (!arity) return false;
        unsigned i = 0;
        for (;;) {
            if (i && !data.empty() && data.front() == ',') data = strip(data.substr(1));
            if (op == 'a' && (i % arity == 3 || i % arity == 4)) {
                if (data.empty() || (data.front() != '0' && data.front() != '1')) return false;
                data.remove_prefix(1);
            } else {
                double value;
                if (!number(data, value) || (op == 'a' && i % arity < 2 && value < 0)) return false;
            }
            data = strip(data);
            ++i;
            if (data.empty() || (data.front() | 32) >= 'a') break;
        }
        if (i % arity) return false;
    }
    return true;
}

// Convert dimensions into user units before passing them to Direct2D. The SVG
// percentage base for stroke and circular radii is the normalized diagonal.
inline bool numeric(std::string_view name, std::string_view text, std::string& result,
                    double width = 100, double height = 100) {
    if (name == "stroke-opacity" || name == "fill-opacity" || name == "stop-opacity" || name == "flood-opacity" || name == "opacity" ||
        name == "stroke-miterlimit") {
        double value;
        if (!number(text, value)) return false;
        if (name == "stroke-miterlimit") {
            if (!text.empty() || value < 1) return false;
        } else {
            if (text == "%") value /= 100;
            else if (!text.empty()) return false;
            value = std::clamp(value, 0., 1.);
        }
        result = decimal(value);
        return true;
    }
    if (name == "x" || name == "cx" || name == "rx" || name == "y" || name == "cy" || name == "ry") {
        const bool radius = name.front() == 'r';
        if (radius && text == "auto") { result.clear(); return true; }
        return length(text, name.back() == 'x' ? width : height, !radius, result);
    }
    const double diagonal = std::hypot(width, height) / std::sqrt(2.);
    if (name == "r" || name == "stroke-width" || name == "stroke-dashoffset")
        return length(text, diagonal, name == "stroke-dashoffset", result);
    if (name != "stroke-dasharray" || text.empty()) return false;
    if (text == "none") { result = "none"; return true; }
    result.clear();
    for (int count = 0; !text.empty(); ++count) {
        const auto end = text.find_first_of(", \t\r\n\f");
        std::string item;
        if (count >= 256 || !length(text.substr(0, end), diagonal, false, item)) return false;
        if (count) result += ' ';
        result += item;
        if (end == text.npos) break;
        text = strip(text.substr(end));
        if (!text.empty() && text.front() == ',') {
            text = strip(text.substr(1));
            if (text.empty()) return false;
        }
    }
    return true;
}
}
