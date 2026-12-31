#pragma once
#include "css_fonts.h"
#include "css_rules.h"
#include <litehtml/media_query.h>
#include <litehtml/css_parser.h>
#include <optional>

namespace sbl {
using FontCoverage = std::shared_ptr<const std::vector<UnicodeRange>>;
std::vector<std::string> font_metadata(const std::wstring& face, std::string_view kind);

struct FontPalette {
    static constexpr int light = -1, dark = -2;
    int base = 0;
    std::map<unsigned, litehtml::web_color> colors;
};
struct PaletteValues {
    litehtml::string_id name = litehtml::empty_id;
    std::vector<std::string> families;
    std::shared_ptr<const FontPalette> palette;
    litehtml::media_query_list_list::ptr media;

    bool parse(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body);
    static std::shared_ptr<const FontPalette> resolve(const std::vector<PaletteValues>& rules,
        const std::string& family, litehtml::string_id name);
};

struct FontFeatureValues {
    std::vector<std::string> families;
    std::map<std::pair<std::string, std::string>, litehtml::FontOptions::Features> entries;
    litehtml::media_query_list_list::ptr media;

    bool parse(const litehtml::css_token_vector& prelude, const litehtml::css_token_vector& body);
    static void resolve(const std::vector<FontFeatureValues>&, const std::string& family, litehtml::FontOptions& options);
};

// Descriptors are owned by one layout document and resolved on first use.
// Only explicitly named, installed fonts are eligible. Network and raw font
// data never enter the native font mapper.
struct LocalFont {
    // Horizontal text uses the first metric when a descriptor supplies a
    // separate value for vertical writing modes.
    struct ScriptMetric {
        static constexpr float normal = -1, from_font = -2;
        float size = normal, position = normal;
    } subscript, superscript;
    std::string family;
    std::vector<std::string> sources;
    std::optional<std::wstring> resolved;
    litehtml::media_query_list_list::ptr media;
    std::unique_ptr<litehtml::FontOptions> options;
    FontCoverage coverage;
    float ascent = -1, descent = -1, gap = -1, size = 1;
    float narrow = 1, wide = 1;
    int light = 400, heavy = 400;
    bool italic = false;

    bool parse(const litehtml::css_token_vector& body);
};

struct SelectedFace {
    std::string family;
    std::wstring face;
    const LocalFont* local = nullptr;
};

// Cache successful and failed font enumeration for this page only. The
// selected aliases point into entries for the duration of create_font().
struct LocalFonts {
    std::vector<LocalFont> entries;
    std::map<std::string, std::wstring> installed;
    std::vector<SelectedFace> select(const std::string& families, int weight, bool italic, float stretch);
};
}
