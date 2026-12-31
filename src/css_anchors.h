#pragma once

#include <litehtml/css_length.h>
#include <litehtml/types.h>
#include <unordered_map>

namespace litehtml {
class render_item;
class element;
class html_tag;
class style;
struct anchor_function;
struct anchor_options;

// A layout pass indexes in-flow anchors once, then adds positioned subtrees
// after their own layout. The index owns neither elements nor their styles.
class anchor_registry {
    std::unordered_map<string_id, std::unordered_map<const element*, const render_item*>> named;
public:
    void include(const render_item& item);
    const render_item* find(const element& subject, string_id name) const;
};

class anchor_layout {
    const anchor_registry& anchors;
    const render_item& block;
    render_item& subject;
    const html_tag* tag;
    position bounds, viewport;
    const render_item* primary = nullptr;
    const render_item* explicit_ref = nullptr;
    bool invalid = false, sized_height = false;
    const render_item* lookup(string_id name) const;
    position box(const render_item& ref) const;
    css_length evaluate(const anchor_function& fn, string_id prop);
    bool resolve_one(string_id prop, css_length& value, const style* rule = nullptr);
public:
    anchor_layout(const anchor_registry& registry, const render_item& parent, render_item& item,
                  const position& cb, const position& view);
    void resolve(css_length& left, css_length& right, css_length& top, css_length& bottom,
                 css_length& width, css_length& height);
    css_length size_limit(string_id prop, css_length value);
    bool definite_height() const { return sized_height; }
    bool place();
};
} // namespace litehtml
