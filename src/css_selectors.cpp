#include "css_selectors.h"
#include <litehtml/css_selector.h>
#include <litehtml/document.h>
#include <litehtml/document_container.h>
#include <litehtml/element.h>
#include <litehtml/utf8_strings.h>
#include <algorithm>
#include <string_view>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace litehtml {
namespace {
using View = std::string_view;

char lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c;
}

bool equal_folded(View text, View lower) {
    return text.size() == lower.size() && std::equal(text.begin(), text.end(), lower.begin(),
        [](char a, char b) { return lower_ascii(a) == b; });
}

View subtag(View& sequence) {
    const auto end = sequence.find('-');
    const auto part = sequence.substr(0, end);
    sequence.remove_prefix(end == View::npos ? sequence.size() : end + 1);
    return part;
}

bool valid_range(View range) {
    if(range.empty()) return true; // :lang("") matches an unknown language.
    if(range.back() == '-') return false;
    bool first = true;
    while(!range.empty()) {
        const auto part = subtag(range);
        if(part.empty() || part.size() > 8) return false;
        if(part != "*") for(const auto c : part) {
            if(lower_ascii(c) >= 'a' && lower_ascii(c) <= 'z') continue;
            if(first || c < '0' || c > '9') return false;
        }
        first = false;
    }
    return true;
}

// RFC 4647 extended filtering. An intervening script subtag can be
// skipped, while a singleton starts an extension or private-use sequence.
bool matches_range(View lang, View range) {
    if(lang.empty() || range.empty()) return lang.empty() && range.empty();
    const auto primary = subtag(range);
    const auto actual = subtag(lang);
    if(primary != "*" && !equal_folded(actual, primary)) return false;
    while(!range.empty()) {
        const auto wanted = subtag(range);
        if(wanted == "*") continue;
        for(;;) {
            if(lang.empty()) return false;
            const auto next = subtag(lang);
            if(equal_folded(next, wanted)) break;
            if(next.size() == 1) return false;
        }
    }
    return true;
}

} // namespace

TextDirection first_strong(const std::string& text) {
    for(int i = 0; i < static_cast<int>(text.size());) {
        const auto ch = read_utf8_char(text, i);
        if(!ch) break;
        if(ch < 128) {
            const auto letter = lower_ascii(static_cast<char>(ch));
            if(letter >= 'a' && letter <= 'z') return TextDirection::ltr;
            continue;
        }
        wchar_t units[2] = {static_cast<wchar_t>(ch), 0};
        if(ch > 0xffff) {
            units[0] = static_cast<wchar_t>(0xd800 + ((ch - 0x10000) >> 10));
            units[1] = static_cast<wchar_t>(0xdc00 + (ch & 1023));
        }
        WORD type[2]{};
        if(!GetStringTypeW(CT_CTYPE2, units, ch > 0xffff ? 2 : 1, type)) continue;
        if(type[0] == C2_LEFTTORIGHT) return TextDirection::ltr;
        if(type[0] == C2_RIGHTTOLEFT) return TextDirection::rtl;
    }
    return TextDirection::neutral;
}

namespace {
TextDirection auto_direction(const element& node) {
    if(is_one_of(node.tag(), _input_, _textarea_)) {
        const auto state = node.get_control_data();
        if(const auto* value = std::get_if<text_control_data>(&state)) return first_strong(value->text);
        return first_strong(node.get_attr("value", ""));
    }
    for(const auto& child : node.children()) {
        if(child->is_comment() || is_one_of(child->tag(), __tag_before_, __tag_after_, _bdi_, _script_, _style_,
                                           _textarea_, _input_)) continue;
        const View dir(child->get_attr("dir", ""));
        if(equal_folded(dir, "ltr") || equal_folded(dir, "rtl") || equal_folded(dir, "auto")) continue;
        if(child->is_text()) {
            std::string text;
            child->get_text(text);
            if(auto result = first_strong(text); result != TextDirection::neutral) return result;
        } else if(auto result = auto_direction(*child); result != TextDirection::neutral) return result;
    }
    return TextDirection::neutral;
}
} // namespace

bool right_to_left(const element& node) {
    // HTML directionality is independent of the CSS direction property.
    for(auto* current = &node; current; current = current->parent().get()) {
        const View dir(current->get_attr("dir", ""));
        if(equal_folded(dir, "rtl")) return true;
        if(equal_folded(dir, "ltr")) return false;
        if(equal_folded(dir, "auto") || current->tag() == _bdi_) {
            if(auto result = auto_direction(*current); result != TextDirection::neutral) return result == TextDirection::rtl;
            if(is_one_of(current->tag(), _input_, _textarea_)) return false;
        }
        if(current->tag() == _input_ && equal_folded(current->get_attr("type", ""), "tel")) return false;
    }
    return false;
}

bool parse_language_ranges(const css_token_vector& tokens, std::string& ranges) {
    bool expect_range = true;
    for(const auto& token : tokens) {
        if(token.type == WHITESPACE) continue;
        if(expect_range) {
            if((token.type != IDENT && token.type != STRING) || !valid_range(token.str())) return false;
            for(const auto c : token.str()) ranges += lower_ascii(c);
        } else {
            if(token.type != COMMA) return false;
            ranges += ',';
        }
        expect_range = !expect_range;
    }
    return !expect_range;
}

bool matches_language(const element& node, View ranges) {
    View lang;
    for(auto* current = &node; current; current = current->parent().get()) {
        const auto* value = current->get_attr("lang");
        if(!value) value = current->get_attr("xml:lang");
        if(value) { lang = value; break; }
    }
    return matches_language(lang, ranges);
}

bool matches_language(View lang, View ranges) {
    for(;;) {
        const auto end = ranges.find(',');
        if(matches_range(lang, ranges.substr(0, end))) return true;
        if(end == View::npos) return false;
        ranges.remove_prefix(end + 1);
    }
}

bool matches_location(const element& node, View name) {
    const auto* state = dynamic_cast<const location_state*>(node.get_document()->container());
    if(!state) return false;
    if(name == "local-link") {
        const auto* href = node.get_attr("href");
        return href && is_one_of(node.tag(), _a_, _area_) && state->is_local_link(href);
    }
    auto target = state->fragment_target.lock();
    if(name == "target") return target.get() == &node;
    for(; target; target = target->parent()) if(target.get() == &node) return true;
    return false;
}
} // namespace litehtml
