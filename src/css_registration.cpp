#include "css_registration.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>
#include <litehtml/html_tag.h>

#include <cmath>
#include <string_view>

namespace litehtml {
namespace {
bool reserved(const css_token& token) {
    return is_one_of(token.ident(), "inherit", "initial", "unset", "revert", "revert-layer", "default");
}

bool independent(const css_token_vector& tokens, unsigned depth = 0) {
    if (depth > 16) return false;
    for (const auto& t : tokens) {
        if (t.type == DIMENSION && !is_one_of(lowcase(t.unit()), "px", "in", "cm", "mm", "q", "pt", "pc",
                "deg", "grad", "rad", "turn", "ms", "s", "dpi", "dpcm", "dppx", "x")) return false;
        if (t.type == CV_FUNCTION && is_one_of(lowcase(t.name()), "var", "env", "attr")) return false;
        if (t.ident() == "currentcolor" || (!t.value.empty() && !independent(t.value, depth + 1))) return false;
    }
    return true;
}

bool matches_one(std::string_view syntax, const css_token& t) {
    if (is_one_of(t.type, NUMBER, DIMENSION, PERCENTAGE) && !std::isfinite(t.n.number)) return false;
    if (syntax == "<length>") return css_length().from_token(t, f_length);
    if (syntax == "<length-percentage>") return css_length().from_token(t, f_length_percentage);
    if (syntax == "<percentage>") return css_length().from_token(t, f_percentage);
    if (syntax == "<number>") return css_length().from_token(t, f_number);
    if (syntax == "<integer>") return css_length().from_token(t, f_integer);
    if (syntax == "<angle>") {
        float angle;
        return t.type == DIMENSION && parse_angle(t, angle);
    }
    if (syntax == "<time>") return t.type == DIMENSION && is_one_of(lowcase(t.unit()), "s", "ms");
    if (syntax == "<resolution>") return t.type == DIMENSION && t.n.number >= 0 &&
        is_one_of(lowcase(t.unit()), "dpi", "dpcm", "dppx", "x");
    if (syntax == "<color>") {
        web_color c;
        return parse_color(t, c, nullptr);
    }
    if (syntax == "<url>") {
        std::string url;
        return parse_url(t, url);
    }
    if (syntax == "<image>") {
        if (t.ident() == "none") return false;
        style image;
        image.add_property(_background_image_, css_token_vector{t});
        return !image.empty();
    }
    if (syntax == "<custom-ident>") return t.type == IDENT && !reserved(t);
    if (syntax == "<transform-function>" || syntax == "<transform-list>") {
        if (t.type != CV_FUNCTION) return false;
        style transform;
        transform.add_property(_transform_, css_token_vector{t});
        return !transform.empty();
    }
    if (syntax == "<string>") return t.type == STRING;
    return t.type == IDENT && t.name() == syntax;
}
}

bool registered_property::parse_syntax(const std::string& syntax) {
    alternatives.clear();
    if (syntax.empty() || syntax.size() > 1024 || syntax.find('\0') != syntax.npos) return false;
    // Tokenize without componentizing. Registered syntax contains no functions or blocks.
    const auto tokens = normalize(syntax);
    int i = 0;
    skip_whitespace(tokens, i);
    if (at(tokens, i).ch == '*') {
        ++i;
        skip_whitespace(tokens, i);
        return i == int(tokens.size());
    }
    for (;;) {
        std::string part;
        const auto& t = at(tokens, i++);
        if (t.ch == '<') {
            const auto& name = at(tokens, i++);
            if (name.type != IDENT || at(tokens, i++).ch != '>' || !is_one_of(name.name(),
                    "length", "length-percentage", "percentage", "number", "integer", "angle", "time",
                    "resolution", "color", "url", "image", "string", "custom-ident", "transform-list",
                    "transform-function")) return false;
            part = '<' + name.name() + '>';
        } else if (t.type == IDENT && !reserved(t)) {
            part = t.name();
        } else return false;
        if (at(tokens, i).ch == '+' || at(tokens, i).ch == '#') {
            if (part == "<transform-list>") return false;
            part += char(tokens[i++].ch);
        }
        alternatives.push_back(std::move(part));
        skip_whitespace(tokens, i);
        if (i == int(tokens.size())) return true;
        if (tokens[i++].ch != '|') return false;
        skip_whitespace(tokens, i);
    }
}

bool registered_property::matches(const css_token_vector& value) const {
    if (!is_declaration_value(value) || (value.size() == 1 && reserved(value[0]))) return false;
    if (alternatives.empty()) return true;
    for (std::string_view type : alternatives) {
        const char suffix = type.back();
        if (suffix == '#' || suffix == '+') type.remove_suffix(1);
        else if (type != "<transform-list>" && value.size() != 1) continue;
        const size_t stride = suffix == '#' ? 2 : 1;
        if (stride == 2 && value.size() % 2 == 0) continue;
        size_t i = 0;
        for (; i < value.size(); i += stride) {
            if (i && stride == 2 && value[i - 1].type != COMMA) break;
            if (i && stride == 1 && !value[i].whitespace_before && !value[i - 1].whitespace_after) break;
            if (!matches_one(type, value[i])) break;
        }
        if (i >= value.size()) return true;
    }
    return false;
}

bool parse_registration(const raw_rule& rule, std::string& name, registered_property& property) {
    return parse_registration(rule, name, property, nullptr);
}

bool parse_registration(const raw_rule& rule, std::string& name, registered_property& property,
                        registration_text* source) {
    if (rule.block.type != CURLY_BLOCK) return false;
    int i = 0;
    skip_whitespace(rule.prelude, i);
    const auto& ident = at(rule.prelude, i++);
    skip_whitespace(rule.prelude, i);
    if (i != int(rule.prelude.size()) || ident.type != IDENT || ident.name().size() < 3 ||
        ident.name().size() > 128 || ident.name().compare(0, 2, "--") != 0) return false;
    name = ident.name();
    raw_declaration::vector declarations;
    raw_rule::vector nested;
    css_parser::borrow_tokens(rule.block.value).consume_style_block_contents(declarations, nested);
    bool has_inherits = false, has_syntax = false;
    for (auto& d : declarations) {
        if (d.important || d.value.empty()) continue;
        const auto key = lowcase(d.name);
        if (key == "syntax" && d.value.size() == 1 && d.value[0].type == STRING) {
            has_syntax = property.parse_syntax(d.value[0].str());
            if (source) source->syntax = d.value[0].str();
        } else if (key == "inherits" && d.value.size() == 1 && is_one_of(d.value[0].ident(), "true", "false")) {
            has_inherits = true;
            property.inherits = d.value[0].ident() == "true";
        } else if (key == "initial-value" && is_declaration_value(d.value)) {
            if (source) source->initial = get_repr(d.value);
            remove_whitespace(d.value);
            property.initial = std::move(d.value);
        }
    }
    if (!has_syntax || !has_inherits) return false;
    if (property.initial.empty()) return property.alternatives.empty();
    return independent(property.initial) && property.matches(property.initial);
}

const registered_property* css::registration(string_id name) const {
    if (m_registrations.empty()) return nullptr;
    const auto found = m_registrations.find(name);
    if (found == m_registrations.end()) return nullptr;
    for (auto i = found->second.rbegin(); i != found->second.rend(); ++i)
        if (!i->media || i->media->is_used()) return &*i;
    return nullptr;
}

bool registered_property::fallback(const html_tag& element, string_id name, css_token_vector& result) const {
    if (inherits) {
        if (auto parent = element.parent()) return parent->get_custom_property(name, result);
    }
    result = initial;
    return !result.empty();
}
}
