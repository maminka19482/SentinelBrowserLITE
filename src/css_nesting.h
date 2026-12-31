#pragma once

#include <litehtml/stylesheet.h>

namespace litehtml {
// All children of a style rule share the parent selector list. A grouping
// rule changes the conditions, but retains that same selector context.
struct nesting_context {
    const css_selector::vector& parents;
    css_selector::ptr anchor;
    unsigned depth;
};

css_selector::vector parse_nested_selector_list(const css_token_vector& tokens,
                                                const css_selector::ptr& anchor, document_mode mode);
css_selector::ptr nesting_anchor(const css_selector::vector& selectors);
size_t first_nested_rule(const css_token_vector& body);
raw_rule::vector parse_style_contents(css_token_vector&& body);
} // namespace litehtml
