#pragma once
#include "document.h"
#include <utility>

namespace sbl {
// Bounded string writer. Initial layout and script snapshots must agree on
// entity escaping, control characters and the maximum output size.
class MarkupWriter {
public:
    bool failed() const noexcept { return failed_; }
    std::size_t size() const noexcept { return size_; }
    std::string_view view() const noexcept { return out_; }
    void truncate(std::size_t length) {
        if (length >= size_) return;
        out_.resize(length);
        size_ = length;
    }
    void reserve(std::size_t bytes) {
        if (!failed_ && bytes <= markup_limit) out_.reserve(bytes);
    }
    std::string take() { return std::move(out_); }

    void raw(std::string_view text) {
        if (failed_ || text.empty()) return;
        if (text.size() > markup_limit || size_ + text.size() > markup_limit) {
            fail();
            return;
        }
        out_.append(text);
        size_ += text.size();
    }
    void raw(char c) {
        if (failed_) return;
        if (size_ + 1 > markup_limit) {
            fail();
            return;
        }
        out_.push_back(c);
        ++size_;
    }
    void number(unsigned value) {
        char digits[12];
        unsigned count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        for (unsigned i = count; i > 0; --i) raw(digits[i - 1]);
    }

    // Text content: markup-significant characters become entities, control bytes
    // are dropped, and line breaks survive so <pre> keeps its shape.
    void escaped(std::string_view text) {
        for (char ch : text) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
                case '&': raw("&amp;"); break;
                case '<': raw("&lt;"); break;
                case '>': raw("&gt;"); break;
                case '\r': break;
                case 0: break;
                case '\n':
                case '\t': raw(static_cast<char>(c)); break;
                default:
                    if (c < 0x20 || c == 0x7F) break;
                    raw(static_cast<char>(c));
                    break;
            }
            if (failed_) return;
        }
    }

    // Attribute values, always emitted inside double quotes.
    void attribute(std::string_view text) {
        for (char ch : text) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
                case '&': raw("&amp;"); break;
                case '"': raw("&quot;"); break;
                case '<': raw("&lt;"); break;
                case '>': raw("&gt;"); break;
                // Whitespace separates class names and CSS tokens in quoted attributes.
                case '\n': case '\t': case '\f': raw(ch); break;
                case '\r': raw("&#13;"); break;
                default:
                    if (c < 0x20 || c == 0x7F) break;
                    raw(static_cast<char>(c));
                    break;
            }
            if (failed_) return;
        }
    }

private:
    void fail() {
        failed_ = true;
        std::string().swap(out_);
        size_ = 0;
    }

    std::string out_;
    std::size_t size_ = 0;
    bool failed_ = false;
};
}
