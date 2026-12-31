#include "css_nesting.h"
#include <litehtml/css_parser.h>
#include <algorithm>
#include <iterator>

namespace litehtml {
namespace {
// Consume one item in an already componentized block. Braces inside a
// function, attribute selector or string are never item boundaries.
struct item {
    size_t end;
    raw_rule::rule_type type;
};

item next_item(const css_token_vector& tokens, size_t start) {
    const auto& first = tokens[start];
    bool custom = first.type == IDENT && first.name().compare(0, 2, "--") == 0;
    if (custom) {
        auto i = start + 1;
        while (i < tokens.size() && tokens[i].type == WHITESPACE) ++i;
        custom = i < tokens.size() && tokens[i].type == COLON;
    }
    const auto kind = first.type == AT_KEYWORD ? raw_rule::at : raw_rule::declarations;
    for (auto i = start; i < tokens.size(); ++i) {
        if (tokens[i].type == SEMICOLON) return {i + 1, kind};
        if (!custom && tokens[i].type == CURLY_BLOCK)
            return {i + 1, kind == raw_rule::at ? kind : raw_rule::qualified};
    }
    return {tokens.size(), kind};
}

size_t skip_separators(const css_token_vector& body, size_t i) {
    while (i < body.size() && (body[i].type == WHITESPACE || body[i].type == SEMICOLON)) ++i;
    return i;
}
} // namespace

size_t first_nested_rule(const css_token_vector& body) {
    size_t i = skip_separators(body, 0);
    while (i < body.size()) {
        auto part = next_item(body, i);
        if (part.type != raw_rule::declarations) break;
        i = skip_separators(body, part.end);
    }
    return i;
}

raw_rule::vector parse_style_contents(css_token_vector&& body) {
    raw_rule::vector children;
    const auto moved = std::make_move_iterator(body.begin());
    size_t i = skip_separators(body, 0);
    while (i < body.size()) {
        auto part = next_item(body, i);
        if (part.type == raw_rule::declarations) {
            // One declaration run has one source order, even if it occurs
            // after a nested rule or inside a nested conditional group.
            while (part.end < body.size()) {
                auto next = skip_separators(body, part.end);
                if (next == body.size()) break;
                auto following = next_item(body, next);
                if (following.type != raw_rule::declarations) break;
                part.end = following.end;
            }
            auto run = std::make_shared<raw_rule>(raw_rule::declarations);
            run->block.type = CURLY_BLOCK;
            run->block.value.assign(moved + i, moved + part.end);
            children.emplace_back(std::move(run));
        } else {
            css_parser parser(css_token_vector(moved + i, moved + part.end));
            auto rule = part.type == raw_rule::at ? parser.consume_at_rule() : parser.consume_qualified_rule();
            if (rule) children.emplace_back(std::move(rule));
        }
        i = skip_separators(body, part.end);
    }
    return children;
}

css_selector::ptr nesting_anchor(const css_selector::vector& selectors) {
    // Like :is(), & matches elements only and uses the highest parent
    // specificity, independently of which list member matched the element.
    css_attribute_selector alternatives(select_pseudo_class, "is");
    for (const auto& parent : selectors) {
        const auto& attrs = parent->m_right.m_attrs;
        if (std::none_of(attrs.begin(), attrs.end(), [](const auto& attr) { return attr.type == select_pseudo_element; }))
            alternatives.selector_list.push_back(parent);
    }
    if (alternatives.selector_list.size() == 1) return alternatives.selector_list.front();
    auto anchor = std::make_shared<css_selector>();
    anchor->m_right.m_tag = star_id;
    anchor->m_right.m_prefix = empty_id;
    anchor->m_right.m_attrs.push_back(std::move(alternatives));
    anchor->calc_specificity();
    return anchor;
}
} // namespace litehtml
