#pragma once

#include <gumbo.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string_view>

namespace sbl {

// A borrowed raw-text node has no terminating NUL at the end of its span.
inline std::string_view gumbo_text(const GumboText& text) noexcept {
    if (text.text) return text.text;
    return {text.original_text.data, text.original_text.length};
}

// Large HTML trees consist of many short-lived nodes and attributes. Keep their
// allocations together so destroying the tree also releases the committed pages.
class GumboTree {
    HANDLE heap_ = nullptr;
    GumboOptions options_ = kGumboDefaultOptions;
    GumboOutput* output_ = nullptr;
    bool use_heap_;

public:
    enum TextStorage { CopyText, BorrowRawText };
    explicit GumboTree(std::size_t bytes, GumboTag context = GUMBO_TAG_LAST,
                       GumboNamespaceEnum ns = GUMBO_NAMESPACE_HTML) noexcept
        : use_heap_(bytes >= 64 * 1024) {
        options_.fragment_context = context;
        options_.fragment_namespace = ns;
        options_.max_errors = 0;
    }
    GumboTree(const GumboTree&) = delete;
    GumboTree& operator=(const GumboTree&) = delete;
    ~GumboTree() { clear(); }
    void clear() noexcept {
        // Gumbo uses the supplied allocator for every node, attribute, error
        // and vector. No individual teardown is needed for this private heap.
        if (heap_) {
            HeapDestroy(heap_);
            heap_ = nullptr;
            output_ = nullptr;
            return;
        }
        if (!output_) return;
        // Gumbo normally recurses through the entire tree during teardown. Walk
        // up the parent links instead, including on an early conversion failure.
        auto* node = output_->document;
        while (node) {
            GumboVector* children = nullptr;
            if (node->type == GUMBO_NODE_DOCUMENT) children = &node->v.document.children;
            if (node->type == GUMBO_NODE_ELEMENT || node->type == GUMBO_NODE_TEMPLATE)
                children = &node->v.element.children;
            if (children && children->length) {
                auto* child = static_cast<GumboNode*>(children->data[--children->length]);
                if (child) node = child;
                continue;
            }
            // gumbo_destroy_output owns the emptied document, error list and output.
            if (node == output_->document) break;
            auto* parent = node->parent;
            gumbo_destroy_node(&options_, node);
            node = parent;
        }
        gumbo_destroy_output(&options_, output_);
        output_ = nullptr;
    }
    // Gumbo keeps pointers into source until the output is cleared.
    GumboOutput* parse(std::string_view source, TextStorage storage = CopyText) {
        clear();
        // A charset retry must get a fresh heap. Leave options_ unchanged so
        // the default allocator still works if a later HeapCreate fails.
        auto options = options_;
        options.borrow_raw_text = storage == BorrowRawText;
        if (use_heap_) heap_ = HeapCreate(0, 0, 0);
        if (heap_) {
            options.userdata = heap_;
            options.allocator = [](void* heap, std::size_t size) { return HeapAlloc(heap, 0, size); };
            options.deallocator = [](void* heap, void* p) { if (p) HeapFree(heap, 0, p); };
        }
        output_ = gumbo_parse_with_options(&options, source.data(), source.size());
        return output_;
    }
};

}  // namespace sbl
