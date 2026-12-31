#include "css_support.h"
#include "css_rules.h"
#include "css_easing.h"
#include "css_motion.h"
#include "css_nesting.h"
#include "css_selectors.h"
#include "page_names.h"
#include <litehtml/css_parser.h>
#include <litehtml/css_selector.h>
#include <litehtml/html.h>
#include <litehtml/style.h>
#include <litehtml/web_color.h>
#include <array>
#include <string_view>

namespace sbl {
namespace {
// CSS error recovery can close an unterminated block at EOF. A query must
// contain one complete input, with bounded nesting before native parsing.
bool complete(std::string_view text, bool sheet = false) {
    if (text.empty() || text.size() > (sheet ? inspected_sheet_limit : 1024) || text.find('\0') != text.npos) return false;
    std::array<char, 16> close{};
    size_t depth = 0;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            if (++i == text.size()) return false;
            const char escaped = text[i];
            if (escaped == '\r' || escaped == '\n' || escaped == '\f') {
                if (!quote) return false;
                if (escaped == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            }
            continue;
        }
        if (quote) {
            if (c == quote) quote = 0;
            else if (c == '\r' || c == '\n' || c == '\f') return false;
        } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            const size_t end = text.find("*/", i + 2);
            if (end == text.npos) return false;
            i = end + 1;
        } else if (c == '\'' || c == '"') quote = c;
        else if (c == '(' || c == '[' || ((sheet || depth) && c == '{')) {
            if (depth == close.size()) return false;
            close[depth++] = c == '(' ? ')' : c == '[' ? ']' : '}';
        } else if (c == ')' || c == ']' || c == '}') {
            if (!depth || close[--depth] != c) return false;
        } else if (!sheet && (c == '{' || c == '}' || (!depth && (c == ';' || c == '!')))) return false;
    }
    return !depth && !quote;
}

bool valid_selector(const litehtml::css_token_vector& tokens, bool nested) {
    using namespace litehtml;
    return nested ? !parse_nested_selector_list(tokens, {}, no_quirks_mode).empty()
                  : !parse_selector_list(tokens, strict_mode, no_quirks_mode).empty();
}

// Transfer a parsed selector list to the script DOM without retaining the
// renderer tree or its page-local intern table. The counts delimit nested
// lists, chains (right to left), and the tests in each compound selector.
void selector_fields(const litehtml::css_selector::vector& list, std::vector<std::string>& fields) {
    using namespace litehtml;
    fields.push_back(std::to_string(list.size()));
    for (const auto& selector : list) {
        selector->calc_specificity();
        const auto& weight = selector->m_specificity;
        // Each digit exceeds the maximum number of components in a 1 KiB query.
        fields.push_back(std::to_string((weight.b * 2048LL + weight.c) * 2048 + weight.d));
        const auto count = fields.size();
        fields.emplace_back();
        int length = 0;
        for (auto part = selector.get(); part; part = part->m_left.get()) {
            ++length;
            const auto& compound = part->m_right;
            fields.emplace_back(1, static_cast<char>(part->m_combinator));
            fields.push_back(_s(compound.m_tag));
            fields.push_back(std::to_string(compound.m_attrs.size()));
            for (const auto& attr : compound.m_attrs) {
                const auto& name = _s(attr.name);
                switch (attr.type) {
                case select_id: fields.push_back("#" + name); break;
                case select_class: fields.push_back("." + name); break;
                case select_attr:
                    fields.push_back("[" + name);
                    fields.emplace_back(attr.matcher ? 1 : 0, static_cast<char>(attr.matcher));
                    if (attr.caseless_match) fields.back() += 'i';
                    fields.push_back(attr.value);
                    break;
                case select_pseudo_element:
                    fields.push_back("::" + name);
                    if (!attr.value.empty()) fields.back() += '(' + attr.value + ')';
                    break;
                case select_pseudo_class:
                    fields.push_back(":" + name);
                    fields.push_back(attr.value);
                    fields.push_back(std::to_string(attr.a));
                    fields.push_back(std::to_string(attr.b));
                    selector_fields(attr.selector_list, fields);
                    break;
                case select_nesting: break; // These parses have no nesting anchor.
                }
            }
        }
        fields[count] = std::to_string(length);
    }
}

bool layers(const litehtml::css_token_vector& tokens, bool block) {
    using namespace litehtml;
    int i = 0;
    skip_whitespace(tokens, i);
    if (i == int(tokens.size())) return block;
    for (;;) {
        if (at(tokens, i).type != IDENT || is_one_of(at(tokens, i).ident(), "initial", "inherit", "unset", "revert", "revert-layer", "default")) return false;
        ++i;
        if (at(tokens, i).type == '.') { ++i; continue; }
        skip_whitespace(tokens, i);
        if (i == int(tokens.size())) return true;
        if (block || at(tokens, i++).type != ',') return false;
        skip_whitespace(tokens, i);
    }
}

}

bool complete_css_query(const std::string& text) { return complete(text); }

std::vector<std::string> css_selector_fields(const std::string& context, const std::string& text) {
    if (!complete(text)) return {};
    PageNames names;
    PageNames::Scope scope(names);
    const auto tokens = litehtml::normalize(text, litehtml::f_componentize);
    const auto list = context == "dom" ? litehtml::parse_dom_selector_list(tokens) :
        litehtml::parse_selector_list(tokens, litehtml::strict_mode, litehtml::no_quirks_mode);
    std::vector<std::string> fields;
    if (!list.empty()) selector_fields(list, fields);
    return fields;
}

std::vector<std::string> css_motion_values(const std::string& name, const std::string& value) {
    const auto id = PageNames::builtin(name);
    if (!id || litehtml::motion_property_index(*id) < 0 || !complete(value)) return {};
    PageNames names;
    PageNames::Scope scope(names);
    auto tokens = litehtml::normalize(value, litehtml::f_componentize | litehtml::f_remove_whitespace);
    std::vector<std::string> result;
    if (!litehtml::parse_motion_property(*id, tokens, &result)) result.clear();
    return result;
}

std::optional<double> css_easing(const std::string& text, double progress) {
    if (!complete(text)) return std::nullopt;
    const auto tokens = litehtml::normalize(text, litehtml::f_componentize | litehtml::f_remove_whitespace);
    return tokens.size() == 1 ? litehtml::sample_easing(tokens.front(), progress) : std::nullopt;
}

// Typed OM shares the renderer's named colors and hex/mix conversions. A
// context-dependent keyword remains a keyword instead of becoming black.
std::optional<std::uint32_t> parse_css_color(const std::string& text) {
    if (!complete(text)) return std::nullopt;
    PageNames names;
    PageNames::Scope scope(names);
    const auto tokens = litehtml::normalize(text, litehtml::f_componentize | litehtml::f_remove_whitespace);
    litehtml::web_color c;
    if (tokens.size() != 1 || !litehtml::parse_color(tokens.front(), c, nullptr) || c.is_current_color)
        return std::nullopt;
    return (std::uint32_t(c.red) << 24) | (c.green << 16) | (c.blue << 8) | c.alpha;
}

std::vector<StyleRule> style_rules(const std::string& text, bool top_level, RuleContext context) {
    using namespace litehtml;
    if (!complete(text, true)) return {};
    PageNames names;
    PageNames::Scope scope(names);
    std::vector<StyleRule> result;
    bool imports = top_level, imported = false, namespaces = top_level;
    // Inspect raw rules without asking the renderer to resolve or fetch imports.
    auto rules = context == RuleContext::nested ? parse_style_contents(normalize(text, f_componentize))
                                                : css_parser::parse_stylesheet(text, top_level);
    if (rules.size() > 512) return {};
    for (const auto& r : rules) {
        const bool block = r->block.type == CURLY_BLOCK;
        const auto& tokens = r->prelude;
        std::string kind = lowcase(r->name);
        if (context == RuleContext::page || context == RuleContext::keyframes || context == RuleContext::features) {
            append_css_rule(result, *r, kind, context, false);
            continue;
        }
        auto prelude = get_repr(tokens);
        if (r->type == raw_rule::declarations) {
            result.push_back({"nested-declarations", {}, get_repr(r->block.value)});
            continue;
        } else if (r->type == raw_rule::qualified) {
            if (!valid_selector(tokens, context == RuleContext::nested)) continue;
            kind = "style";
            const auto& body = r->block.value;
            const auto start = int(first_nested_rule(body));
            if (start < int(body.size())) {
                result.push_back({"style", std::move(prelude), get_repr(body, 0, start)});
                result.push_back({"children", {}, get_repr(body, start)});
                imports = namespaces = false;
                continue;
            }
        } else if (kind == "import" && imports && !block) {
            int i = 0;
            skip_whitespace(tokens, i);
            const auto& url = at(tokens, i++);
            if (url.type == STRING) prelude = url.str();
            else if (!parse_url(url, prelude)) continue;
            skip_whitespace(tokens, i);
            const auto& layer = at(tokens, i);
            if (layer.type == CV_FUNCTION && lowcase(layer.name()) == "layer" && !layers(layer.value, true)) continue;
            imported = true;
        } else if (kind == "layer") {
            if ((!block && context == RuleContext::nested) || !layers(tokens, block)) continue;
            if (!block) kind = "layer-statement";
        } else if (!block || (kind != "media" && !(kind == "supports" &&
                   evaluate_supports_condition(tokens, nullptr).has_value()))) {
            if (append_css_rule(result, *r, kind, context, namespaces)) {
                imports = false;
                if (kind != "namespace") namespaces = false;
            }
            continue;
        }
        if (kind != "import") namespaces = false;
        if (block || (kind == "layer-statement" && imported)) imports = false;
        result.push_back({std::move(kind), std::move(prelude), get_repr(r->block.value)});
    }
    return result;
}

bool supports_property(const std::string& name, const std::string* value) {
    if (name.empty() || name.size() > 128) return false;
    std::optional<litehtml::string_id> id;
    if (name.starts_with("--")) {
        if (!value || name.size() == 2 || name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != name.npos) return false;
    } else {
        id = PageNames::builtin(name);
        if (!id || !litehtml::is_css_property(*id)) return false;
    }
    if (!value) return true;
    if (!complete(*value)) return false;
    PageNames names;
    PageNames::Scope scope(names);
    litehtml::style style;
    style.add_property(id ? *id : PageNames::intern(name), *value);
    return !style.empty();
}

bool supports_condition(const std::string& text) {
    if (!complete(text)) return false;
    PageNames names;
    PageNames::Scope scope(names);
    auto tokens = litehtml::normalize(text, litehtml::f_componentize);
    return litehtml::evaluate_supports_condition(tokens, nullptr, true).value_or(false);
}
}
