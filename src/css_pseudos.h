#pragma once

#include <memory>
#include <litehtml/render_text.h>

namespace litehtml {
class element;
class html_tag;
class render_item;
class render_item_inline_context;
class formatting_context;
struct containing_block_context;

// A marker is outside the principal box or reserves space on its first
// line. It never becomes a DOM child or a Range endpoint.
struct marker_context {
    struct data;
    static void compute(html_tag& host);
    static pixel_t advance(const element& host);
    static bool at_right(const element& host);
    static position bounds(const element& host, const position& origin, render_item& box);
    static bool paint(const element& host, uint_ptr hdc, const position& origin, const clipping* clip, render_item& box);

private:
    static const data* get(const element& host);
};

// Origins are used for identity checks only. The tree owns the containing
// blocks and discards their fragments on each relayout.
struct pseudo_text_part final : render_text_part {
    using render_text_part::render_text_part;
    const element* line_origin = nullptr;
    const element* letter_origin = nullptr;
};

// Exists for a single pass through an inline formatting context. Normal
// documents never need to allocate styles or additional text fragments.
struct text_pseudo_context {
    explicit text_pseudo_context(render_item_inline_context& box);
    bool active() const { return line || letter; }
    bool place(const std::shared_ptr<render_item>& item, const containing_block_context& size,
               formatting_context* flow);

private:
    render_item_inline_context& box;
    const html_tag* line = nullptr;
    const html_tag* letter = nullptr;
    const element* previous = nullptr;
    std::shared_ptr<html_tag> line_style;
    bool seen_letter = false;
};
}
