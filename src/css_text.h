#pragma once
#include <litehtml/string_id.h>
#include <litehtml/pixel_type.h>
#include <string>
#include <string_view>
#include <vector>

namespace litehtml {
inline constexpr const char* text_properties[] = {
    "white-space-collapse", "white-space-trim", "text-wrap-mode", "text-wrap-style", "text-wrap",
    "text-align-all", "text-align-last", "text-justify", "tab-size", "line-height-step", "line-padding",
    "letter-spacing", "word-spacing", "word-space-transform", "word-break", "overflow-wrap", "word-wrap", "line-break",
    "text-decoration-skip", "text-decoration-skip-box", "text-decoration-skip-ink", "text-decoration-skip-self",
    "text-decoration-skip-spaces", "text-decoration-trim", "text-underline-offset", "text-underline-position", "text-overflow",
    "-webkit-text-fill-color", "hyphens", "hyphenate-character"
};
enum class TextOption {
    collapse, trim, wrap_mode, wrap_style, wrap, align, last, justify, tab, step, padding,
    letter_spacing, word_spacing, word_space_transform, word_break, overflow_wrap, word_wrap, line_break,
    skip, skip_box, skip_ink, skip_self, skip_spaces, decoration_trim, underline_offset, underline_position, overflow,
    fill_color, hyphens, hyphenate_character
};
static_assert(static_cast<int>(TextOption::hyphenate_character) + 1 == sizeof(text_properties) / sizeof(*text_properties));
int text_property_index(string_id);
string_id text_id(TextOption);

class line_box;
class css_properties;
class document_container;
// Keep U+00AD in source spans and selection. Measure and paint the marker
// only when wrapping chose the corresponding break.
std::string visible_word(std::string_view text, const css_properties* ending = nullptr);
struct manual_breaks {
    struct point { int byte; unsigned units; bool marked; };
    const std::string& word;
    std::vector<point> points;
    explicit manual_breaks(const std::string& word);
    point fit(point start, const css_properties& style, document_container& container,
              pixel_t space, bool occupied) const;
};
struct text_overflow_style;
void place_overflow_markers(line_box&, const css_properties&, pixel_t);
void place_decoration_edges(line_box&);
bool decorate_atomic_box(const css_properties&, const css_properties&);
void append_overflow_hash(std::string&, const text_overflow_style&);

struct font_description;
class html_tag;
class element;
bool allow_text_break(const element&, const element&);
int next_text_cluster(const std::string& text, int at, unsigned& units);
pixel_t min_word_width(const element&, pixel_t width);
void compute_text_spacing(const html_tag&, font_description&);
}
