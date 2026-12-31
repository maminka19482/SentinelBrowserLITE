#include "css_rules.h"
#include "css_registration.h"
#include "page_names.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace sbl {
namespace {
using namespace litehtml;
using Tokens = css_token_vector;
using Token = css_token;

bool custom(const Token& t) {
    return t.type == IDENT && !is_one_of(t.ident(), "inherit", "initial", "unset", "revert", "revert-layer", "default");
}

bool dashed(const Token& t) {
    return t.type == IDENT && t.name().starts_with("--") && t.name().size() > 2;
}

bool number(const Token& t, float min = -INFINITY, float max = INFINITY) {
    return t.type == NUMBER && std::isfinite(t.n.number) && t.n.number >= min && t.n.number <= max;
}

bool integer(const Token& t, float min = -INFINITY) {
    return number(t, min) && t.n.number_type == css_number_integer;
}

bool percent(const Token& t) {
    return t.type == PERCENTAGE && std::isfinite(t.n.number) && t.n.number >= 0;
}

template<class Check>
bool comma_list(const Tokens& tokens, Check check) {
    for (const auto& part : parse_comma_separated_list(tokens))
        if (part.empty() || !check(part)) return false;
    return true;
}

bool family(const Tokens& t) {
    if (t.size() == 1 && t[0].type == STRING) return !t[0].str().empty();
    return !t.empty() && std::all_of(t.begin(), t.end(), custom) &&
        !is_one_of(t[0].ident(), "serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui");
}

bool font_source(const Tokens& t) {
    if (t[0].type == CV_FUNCTION && equal_i(t[0].name(), "local"))
        return t.size() == 1 && family(t[0].value);
    std::string url;
    if (!parse_url(t[0], url)) return false;
    size_t i = 1;
    if (i < t.size() && t[i].type == CV_FUNCTION && equal_i(t[i].name(), "format")) {
        const auto& format = t[i++].value;
        if (format.size() != 1 || !(format[0].type == STRING || is_one_of(format[0].ident(),
            "collection", "embedded-opentype", "opentype", "svg", "truetype", "woff", "woff2"))) return false;
    }
    if (i < t.size() && t[i].type == CV_FUNCTION && equal_i(t[i].name(), "tech")) {
        if (!comma_list(t[i++].value, [](const Tokens& names) {
            return names.size() == 1 && is_one_of(names[0].ident(), "features-opentype", "features-aat",
                "features-graphite", "color-colrv0", "color-colrv1", "color-svg", "color-sbix", "color-cbdt",
                "variations", "palettes", "incremental", "incremental-patch", "incremental-range");
        })) return false;
    }
    return i == t.size();
}

}

// Unicode ranges have their own lexical grammar. Reassemble the number and
// dimension tokens only after verifying that no whitespace separated them.
bool font_unicode_range(const Tokens& tokens, UnicodeRange& result) {
    for (size_t i = 1; i < tokens.size(); ++i)
        if (tokens[i].whitespace_before) return false;
    const auto text = get_repr(tokens);
    if (text.size() < 3 || (text[0] != 'U' && text[0] != 'u') || text[1] != '+') return false;
    std::string_view range(text.data() + 2, text.size() - 2);
    auto hex = [](std::string_view s, unsigned& out) {
        if (s.empty() || s.size() > 6) return false;
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out, 16);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size() && out <= 0x10ffff;
    };
    auto& [a, b] = result;
    auto split = range.find('-');
    if (split != range.npos) return hex(range.substr(0, split), a) && hex(range.substr(split + 1), b) && a <= b;
    split = range.find('?');
    if (split == range.npos) {
        if (!hex(range, a)) return false;
        b = a;
        return true;
    }
    if (range.size() > 6 || range.find_first_not_of('?', split) != range.npos) return false;
    const std::string prefix(range.substr(0, split));
    const auto digits = range.size() - split;
    return hex(prefix + std::string(digits, '0'), a) && hex(prefix + std::string(digits, 'F'), b);
}

namespace {
bool font_descriptor(const std::string& name, const Tokens& t) {
    const auto single = t.size() == 1 ? t[0].ident() : std::string();
    if (name == "font-variant") {
        style parsed;
        parsed.add_property(_font_variant_, t, "", false, nullptr);
        return !parsed.empty() && !is_one_of(single, "inherit", "initial", "unset", "revert", "revert-layer");
    }
    if (name == "font-family") return family(t);
    if (name == "src") return comma_list(t, font_source);
    if (name == "unicode-range") {
        UnicodeRange range;
        return comma_list(t, [&](const Tokens& part) { return font_unicode_range(part, range); });
    }
    if (name == "font-display") return is_one_of(single, "auto", "block", "swap", "fallback", "optional");
    if (name == "font-named-instance") return single == "auto" || (t.size() == 1 && t[0].type == STRING);
    if (name == "size-adjust") return t.size() == 1 && percent(t[0]);
    if (name == "font-weight") return single == "auto" || (t.size() <= 2 &&
        std::all_of(t.begin(), t.end(), [](const Token& x) {
            return number(x, 1, 1000) || is_one_of(x.ident(), "normal", "bold");
        }));
    if (name == "font-size") return single == "auto" || (t.size() <= 2 &&
        std::all_of(t.begin(), t.end(), [](const Token& x) { return number(x, 0); }));
    if (name == "font-stretch" || name == "font-width") return single == "auto" || (t.size() <= 2 &&
        std::all_of(t.begin(), t.end(), [](const Token& x) {
            return percent(x) || is_one_of(x.ident(), "normal", "ultra-condensed", "extra-condensed", "condensed",
                "semi-condensed", "semi-expanded", "expanded", "extra-expanded", "ultra-expanded");
        }));
    if (name == "font-style") {
        if (is_one_of(single, "auto", "normal", "italic", "oblique", "left", "right")) return true;
        const size_t first = t[0].ident() == "oblique" ? 1 : 0;
        if (t.size() - first > 2) return false;
        for (size_t i = first; i < t.size(); ++i) {
            float angle;
            if (!parse_angle(t[i], angle) || !std::isfinite(angle) || std::abs(angle) > 90) return false;
        }
        return true;
    }
    if (name == "font-feature-settings" || name == "font-variation-settings") {
        if (single == "normal") return true;
        return comma_list(t, [&](const Tokens& pair) {
            const auto& tag = pair[0].str();
            if (pair[0].type != STRING || tag.size() != 4 ||
                !std::all_of(tag.begin(), tag.end(), [](unsigned char c) { return c >= 32 && c <= 126; })) return false;
            if (name == "font-variation-settings") return pair.size() == 2 && number(pair[1]);
            return pair.size() == 1 || (pair.size() == 2 &&
                (integer(pair[1], 0) || is_one_of(pair[1].ident(), "on", "off")));
        });
    }
    const bool script = is_one_of(name, "subscript-position-override", "subscript-size-override",
                                   "superscript-position-override", "superscript-size-override");
    if (script || is_one_of(name, "ascent-override", "descent-override", "line-gap-override"))
        return t.size() <= 2 && std::all_of(t.begin(), t.end(), [&](const Token& x) {
            return percent(x) || x.ident() == "normal" || (script && x.ident() == "from-font");
        });
    return false;
}

bool counter_name(const Token& t) { return custom(t) && t.ident() != "none"; }

bool counter_symbol(const Token& t) {
    std::string url;
    return custom(t) || t.type == STRING || parse_url(t, url);
}

bool counter_descriptor(const std::string& name, const Tokens& t) {
    const auto single = t.size() == 1 ? t[0].ident() : std::string();
    if (name == "system") return is_one_of(single, "cyclic", "numeric", "alphabetic", "symbolic", "additive", "fixed") ||
        (t.size() == 2 && ((t[0].ident() == "fixed" && integer(t[1])) ||
                           (t[0].ident() == "extends" && counter_name(t[1]))));
    if (name == "symbols") return std::all_of(t.begin(), t.end(), counter_symbol);
    if (name == "negative") return t.size() <= 2 && std::all_of(t.begin(), t.end(), counter_symbol);
    if (name == "prefix" || name == "suffix") return t.size() == 1 && counter_symbol(t[0]);
    if (name == "fallback" || name == "speak-as") return t.size() == 1 && counter_name(t[0]);
    if (name == "range") return single == "auto" || comma_list(t, [](const Tokens& pair) {
        return pair.size() == 2 && (integer(pair[0]) || pair[0].ident() == "infinite") &&
            (integer(pair[1]) || pair[1].ident() == "infinite") &&
            (!integer(pair[0]) || !integer(pair[1]) || pair[0].n.number <= pair[1].n.number);
    });
    if (name == "pad" || name == "additive-symbols") {
        float before = INFINITY;
        return (name != "pad" || t.size() == 2) && comma_list(t, [&](const Tokens& pair) {
            if (pair.size() != 2) return false;
            const auto n = integer(pair[0], 0) ? 0 : 1;
            if (!integer(pair[n], 0) || !counter_symbol(pair[1 - n]) || pair[n].n.number >= before) return false;
            before = pair[n].n.number;
            return true;
        });
    }
    return false;
}

bool valid_counter(const Tokens& body) {
    raw_declaration::vector decls;
    raw_rule::vector rules;
    css_parser::borrow_tokens(body).consume_style_block_contents(decls, rules);
    std::string system = "symbolic";
    size_t symbols = 0;
    bool additive = false;
    for (auto& d : decls) {
        remove_whitespace(d.value);
        const auto name = lowcase(d.name);
        if (d.important || d.value.empty() || !counter_descriptor(name, d.value)) continue;
        if (name == "system") system = d.value.front().ident();
        if (name == "symbols") symbols = d.value.size();
        if (name == "additive-symbols") additive = true;
    }
    if (system == "extends") return !symbols && !additive;
    if (system == "additive") return additive;
    return symbols >= (system == "numeric" || system == "alphabetic" ? 2u : 1u);
}

bool page_descriptor(const std::string& name, const Tokens& t) {
    const auto single = t.size() == 1 ? t[0].ident() : std::string();
    if (name == "page-orientation") return is_one_of(single, "upright", "rotate-left", "rotate-right");
    if (name == "marks") return is_one_of(single, "none", "crop", "cross") ||
        (t.size() == 2 && t[0].ident() != t[1].ident() && is_one_of(t[0].ident(), "crop", "cross") &&
         is_one_of(t[1].ident(), "crop", "cross"));
    if (name == "bleed") return single == "auto" || (t.size() == 1 && css_length().from_token(t[0], f_length));
    if (name != "size" || t.size() > 2) return false;
    if (single == "auto" || std::all_of(t.begin(), t.end(), [](const Token& x) {
        return css_length().from_token(x, f_length | f_positive);
    })) return true;
    bool paper = false, orientation = false;
    for (const auto& x : t) {
        if (!orientation && is_one_of(x.ident(), "portrait", "landscape")) orientation = true;
        else if (!paper && is_one_of(x.ident(), "a3", "a4", "a5", "b4", "b5", "jis-b4", "jis-b5",
                     "letter", "legal", "ledger", "a6", "a2", "a1", "a0")) paper = true;
        else return false;
    }
    return true;
}

bool page_selector(const Tokens& tokens) {
    if (tokens.empty()) return true;
    return comma_list(tokens, [](const Tokens& selector) {
        size_t i = custom(selector[0]) && selector[0].ident() != "auto" ? 1 : 0;
        for (; i < selector.size(); i += 2) {
            if (selector[i].type != COLON || (i && selector[i].whitespace_before) || i + 1 == selector.size() ||
                selector[i + 1].whitespace_before || !is_one_of(selector[i + 1].ident(), "left", "right", "first", "blank")) return false;
        }
        return true;
    });
}

bool query_condition(const Tokens& tokens, size_t index, bool container) {
    const bool negate = index < tokens.size() && tokens[index].ident() == "not";
    if (negate) ++index;
    std::string op;
    for (;;) {
        if (index >= tokens.size()) return false;
        const auto& t = tokens[index++];
        if (t.type != ROUND_BLOCK && !(t.type == CV_FUNCTION && (container ?
            is_one_of(lowcase(t.name()), "style", "scroll-state", "anchored") :
            is_one_of(lowcase(t.name()), "media", "supports")))) return false;
        if (!is_declaration_value(t.value) || is_one_of(t.value.back().ch, ':', '=', '>', '<', ',')) return false;
        if (index == tokens.size()) return true;
        if (negate) return false;
        const auto next = tokens[index++].ident();
        if (!is_one_of(next, "and", "or") || (!op.empty() && op != next)) return false;
        op = next;
    }
}

bool scope_bounds(const Tokens& t, StyleRule& bounds) {
    auto selector = [](const Token& token, std::string& out) {
        if (token.type != ROUND_BLOCK || parse_selector_list(token.value, strict_mode, no_quirks_mode).empty()) return false;
        out = trim(get_repr(token.value));
        return true;
    };
    size_t i = 0;
    if (!t.empty() && t[0].type == ROUND_BLOCK && !selector(t[i++], bounds.prelude)) return false;
    return i == t.size() || (i + 2 == t.size() && t[i].ident() == "to" && selector(t[i + 1], bounds.body));
}

bool keyframe_selector(const Tokens& t) {
    return comma_list(t, [](const Tokens& group) {
        if (group.size() == 1 && is_one_of(group[0].ident(), "from", "to")) return true;
        if (group.size() == 2 && !is_one_of(group[0].ident(), "entry", "exit", "cover", "contain",
                                              "entry-crossing", "exit-crossing")) return false;
        return group.size() <= 2 && percent(group.back()) && group.back().n.number <= 100;
    });
}

bool palette_descriptor(const std::string& name, const Tokens& t) {
    if (name == "font-family") return comma_list(t, family);
    if (name == "base-palette") return t.size() == 1 &&
        (integer(t[0], 0) || is_one_of(t[0].ident(), "light", "dark"));
    if (name == "override-colors") return comma_list(t, [](const Tokens& entry) {
        web_color color;
        return entry.size() == 2 && integer(entry[0], 0) && parse_color(entry[1], color, nullptr) && !color.is_current_color;
    });
    return false;
}

bool feature_name(const std::string& kind) {
    return is_one_of(kind, "annotation", "ornaments", "stylistic", "styleset", "swash", "character-variant");
}
}

bool valid_font_descriptor(const std::string& name, const litehtml::css_token_vector& tokens) {
    return !tokens.empty() && font_descriptor(name, tokens);
}

bool valid_palette_descriptor(const std::string& name, const litehtml::css_token_vector& tokens) {
    return !tokens.empty() && palette_descriptor(name, tokens);
}

bool valid_feature_value(const std::string& kind, const std::string& name, const litehtml::css_token_vector& tokens) {
    if (!feature_name(kind) || name.empty() || name.size() > 128 || tokens.empty()) return false;
    const auto ident = litehtml::tokenize(name);
    if (ident.size() != 1 || !custom(ident[0])) return false;
    if (kind != "styleset" && tokens.size() > (kind == "character-variant" ? 2u : 1u)) return false;
    return std::all_of(tokens.begin(), tokens.end(), [](const Token& x) { return integer(x, 0); });
}

bool supports_descriptor(const std::string& kind, const std::string& name, const std::string& value) {
    using namespace litehtml;
    if (name.empty() || !complete_css_query(value)) return false;
    if (kind == "keyframe" || kind == "margin" || (kind == "page" &&
        !is_one_of(name, "marks", "size", "bleed", "page-orientation"))) return supports_property(name, &value);
    PageNames names;
    PageNames::Scope scope(names);
    const auto t = normalize(value, f_componentize | f_remove_whitespace);
    if (t.empty()) return false;
    if (kind == "registered") {
        registered_property property;
        return property.parse_syntax(name) && property.matches(t);
    }
    if (kind == "counter-style") return counter_descriptor(name, t);
    if (kind == "font-face") return font_descriptor(name, t);
    if (kind == "page") return page_descriptor(name, t);
    if (kind == "font-palette-values") return palette_descriptor(name, t);
    if (kind == "font-feature-values") return name == "font-display" && font_descriptor(name, t);
    if (feature_name(kind)) return valid_feature_value(kind, name, t);
    if (kind == "view-transition") {
        if (name == "navigation") return t.size() == 1 && is_one_of(t[0].ident(), "auto", "none");
        if (name == "types") return (t.size() == 1 && t[0].ident() == "none") ||
            std::all_of(t.begin(), t.end(), [](const Token& x) {
                return custom(x) && x.ident() != "none" && !x.ident().starts_with("-ua-");
            });
    }
    if (kind == "position-try" && (is_one_of(name, "left", "right", "top", "bottom", "position-area",
        "position-anchor", "align-self", "justify-self", "place-self", "width", "height", "block-size", "inline-size") ||
        name.starts_with("inset") || name.starts_with("margin") || name.starts_with("min-") || name.starts_with("max-")))
        return supports_property(name, &value);
    return false;
}

bool append_css_rule(std::vector<StyleRule>& out, const litehtml::raw_rule& rule,
                     const std::string& kind, RuleContext context, bool namespaces) {
    using namespace litehtml;
    const auto& body = rule.block.value;
    const bool block = rule.block.type == CURLY_BLOCK;
    auto t = rule.prelude;
    // Preserve whitespace within selectors in @scope. Other rule preludes only
    // use whitespace as a separator, which the tokenizer records on each token.
    if (kind == "scope") std::erase_if(t, [](const Token& x) { return x.type == WHITESPACE; });
    else remove_whitespace(t);
    const auto head = trim(get_repr(rule.prelude));
    StyleRule metadata{"metadata", {}, {}};
    if (context == RuleContext::nested && !is_one_of(kind, "scope", "container", "starting-style", "when", "else")) return false;
    if (context == RuleContext::keyframes) {
        if (rule.type != raw_rule::qualified || !keyframe_selector(t)) return false;
        out.push_back({"keyframe", head, get_repr(body)});
        return true;
    }
    if (context == RuleContext::page || context == RuleContext::features) {
        if (!block || !t.empty() || rule.type != raw_rule::at) return false;
        if (context == RuleContext::page) {
            if (!is_one_of(kind, "top-left-corner", "top-left", "top-center", "top-right", "top-right-corner",
                           "right-top", "right-middle", "right-bottom", "bottom-right-corner", "bottom-right",
                           "bottom-center", "bottom-left", "bottom-left-corner", "left-bottom", "left-middle", "left-top")) return false;
        } else if (!feature_name(kind)) return false;
        out.push_back({context == RuleContext::page ? "margin" : "feature", kind, get_repr(body)});
        return true;
    }
    if (kind == "namespace") {
        if (!namespaces || block || t.empty() || t.size() > 2 || (t.size() == 2 && t[0].type != IDENT)) return false;
        if (t.size() == 2) metadata.prelude = t[0].name();
        if (t.back().type == STRING) metadata.body = t.back().str();
        else if (!parse_url(t.back(), metadata.body)) return false;
    } else if (!block) return false;
    else if (is_one_of(kind, "starting-style", "font-face", "view-transition")) {
        if (!t.empty()) return false;
    } else if (kind == "scope") {
        if (!scope_bounds(t, metadata)) return false;
    } else if (kind == "container") {
        const bool named = !t.empty() && custom(t[0]) && !is_one_of(t[0].ident(), "not", "and", "or", "none");
        if (!query_condition(t, named ? 1 : 0, true)) return false;
        if (named) metadata.prelude = t[0].name();
        metadata.body = named ? trim(head.substr(t[0].get_repr().size())) : head;
    } else if (kind == "when" || kind == "else") {
        if (kind == "else" && (out.empty() || !(out.back().kind == "when" ||
            (out.back().kind == "else" && !out.back().prelude.empty())))) return false;
        if (!(kind == "else" && t.empty()) && !query_condition(t, 0, false)) return false;
    } else if (kind == "page" || kind == "font-feature-values") {
        if (kind == "page" ? !page_selector(t) : !comma_list(t, family)) return false;
        const auto first = std::find_if(body.begin(), body.end(), [](const Token& x) { return x.type == AT_KEYWORD; });
        const auto split = int(first - body.begin());
        out.push_back({kind, head, get_repr(body, 0, split)});
        out.push_back({"children", {}, get_repr(body, split)});
        return true;
    } else if (kind == "keyframes") {
        if (t.size() != 1 || !(t[0].type == STRING || counter_name(t[0]))) return false;
        metadata.prelude = t[0].name();
    } else if (kind == "font-palette-values" || kind == "position-try") {
        if (t.size() != 1 || !dashed(t[0])) return false;
    } else if (kind == "counter-style") {
        if (t.size() != 1 || !counter_name(t[0]) || is_one_of(t[0].ident(), "decimal", "disc") || !valid_counter(body)) return false;
    } else if (kind == "property") {
        registered_property property;
        registration_text text;
        if (!parse_registration(rule, metadata.prelude, property, &text)) return false;
        out.push_back({kind, head, get_repr(body)});
        out.push_back({"metadata", std::move(metadata.prelude), std::move(text.syntax)});
        out.push_back({"registration", property.inherits ? "true" : "false", std::move(text.initial)});
        return true;
    } else return false;
    out.push_back({kind, head, get_repr(body)});
    if (is_one_of(kind, "namespace", "scope", "container", "keyframes")) out.push_back(std::move(metadata));
    return true;
}
}
