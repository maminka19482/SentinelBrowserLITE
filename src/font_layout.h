#pragma once
#include "local_fonts.h"
#include <windows.h>
#include <usp10.h>
#include <optional>

namespace sbl {
bool draw_color_glyphs(HDC dc, const FontPalette* palette, int x, int y, const WORD* glyphs,
                       int count, const int* advances, const GOFFSET* offsets);
float script_metric(HDC dc, float value, bool subscript, bool size, float fallback);
// Allocated only for a font with shaping, adjustments or fallback faces.
class FontLayout {
    struct Cascade;
    std::unique_ptr<Cascade> cascade;
    std::shared_ptr<const FontPalette> palette;
    std::vector<OPENTYPE_FEATURE_RECORD> features;
    OPENTYPE_TAG language = 0;
    HFONT caps = nullptr;
    // Uniscribe caches shaping tables for one selected font. Fallback faces
    // and synthetic small caps can temporarily change that selection.
    HFONT shaping_font = nullptr;
    SCRIPT_CACHE shaping_cache = nullptr;
    int caps_offset = 0, offset = 0;
    float letters = 0, words = 0, shear = 0;
    litehtml::FontOptions::Emoji emoji = litehtml::FontOptions::Emoji::normal;
    bool all_caps = false, invisible = false, color_font = false;
    enum class Mode { measure, mask, paint };
    int layout(HDC dc, std::wstring_view text, Mode mode, int x, int y);
    int single(HDC dc, std::wstring_view text, Mode mode, int x, int y, bool need_width);
    int run(HDC dc, std::wstring_view text, Mode mode, int x, int y, bool need_width);
public:
    FontLayout();
    FontLayout(const FontLayout&) = delete;
    FontLayout& operator=(const FontLayout&) = delete;
    ~FontLayout();
    static bool needs_symbol_check(std::wstring_view text);
    void add_face(const LOGFONTW& font, FontCoverage coverage, std::unique_ptr<FontLayout> layout = {});
    void select(HDC dc, LOGFONTW& font, const litehtml::FontOptions& options, bool oblique, const LocalFont* local,
                std::optional<float>& first_aspect);
    void enable_color(std::shared_ptr<const FontPalette> values = {}) { color_font = true; palette = std::move(values); }
    int measure(HDC dc, std::wstring_view text) { return layout(dc, text, Mode::measure, 0, 0); }
    void draw(HDC dc, std::wstring_view text, int x, int y, bool mask = false) {
        layout(dc, text, mask ? Mode::mask : Mode::paint, x, y);
    }
};
}
