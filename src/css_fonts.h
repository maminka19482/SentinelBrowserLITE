#pragma once
#include <litehtml/string_id.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace litehtml {
inline constexpr const char* font_properties[] = {
    "font-stretch", "font-size-adjust", "font-kerning", "font-variant-position",
    "font-variant-ligatures", "font-variant-caps", "font-variant-numeric", "font-variant-east-asian",
    "font-variant-alternates", "font-language-override", "font-feature-settings", "font-variation-settings",
    "font-synthesis-weight", "font-synthesis-style", "font-synthesis-small-caps", "font-synthesis-position",
    "text-rendering", "font-variant-emoji", "font-palette", "font-synthesis"
};
enum class FontOption {
    stretch, size_adjust, kerning, position, ligatures, caps, numeric, east_asian, alternates,
    language, features, variations, weight_synthesis, style_synthesis, caps_synthesis, position_synthesis,
    rendering, emoji, palette, synthesis
};
static_assert(static_cast<int>(FontOption::synthesis) + 1 == sizeof(font_properties) / sizeof(*font_properties));
int font_property_index(string_id);
string_id font_id(FontOption);
bool script_generic(std::string_view name);

// OpenType uses the byte order of a four-character tag, with spaces for
// unspecified trailing characters of a language system identifier.
constexpr std::uint32_t font_tag(std::string_view name) {
    std::uint32_t tag = 0;
    for(int i = 0; i < 4; ++i) tag |= (i < name.size() ? std::uint32_t(name[i]) : 32u) << (8 * i);
    return tag;
}
struct DecorationOptions {
    enum Edge : unsigned { start = 1, end = 2, leading = 4, trailing = 8, space = 16 };
    enum Position : unsigned { automatic = 0, under = 1, from_font = 2, left = 4, right = 8 };
    enum Skip : unsigned { objects = 1, leading_spaces = 2, trailing_spaces = 4, spaces = 8, edges = 16, box = 32 };
    float trim_start = 0, trim_end = 0, offset = 0;
    unsigned position = automatic, skip = objects | leading_spaces | trailing_spaces, suppressed = 0;
    bool skip_ink = true, offset_auto = true, offset_percent = false;
    bool needs_edges() const { return trim_start || trim_end || (skip & (edges | leading_spaces | trailing_spaces | spaces)); }
};
struct FontOptions {
    enum class Metric { ex, cap, ch, ic, ic_height };
    enum class Synthesis { automatic, none, oblique_only };
    enum class Rendering : unsigned char { automatic, speed, legibility, precision };
    enum class Emoji : unsigned char { normal, text, emoji, unicode };
    using Features = std::vector<std::pair<std::uint32_t, int>>;
    // Keep the groups distinct so that an explicit feature overrides a named
    // variant and removing the override restores that inherited variant.
    std::map<FontOption, Features> groups;
    std::vector<std::pair<std::string, std::string>> alternates;
    std::map<std::uint32_t, float> axes;
    std::uint32_t language = 0;
    float stretch = 1;
    float letters = 0, words = 0;
    DecorationOptions decoration;
    Metric metric = Metric::ex;
    float adjust = -1;
    Synthesis weight = Synthesis::automatic, style = Synthesis::automatic;
    bool synthesize_caps = true, synthesize_position = true;
    Rendering rendering = Rendering::automatic;
    Emoji emoji = Emoji::normal;
    string_id palette = empty_id;
    std::optional<float> slant;
};
class html_tag;
struct font_description;
void compute_font_options(const html_tag&, font_description&);
bool apply_font_descriptor(FontOptions&, FontOption, const std::string& value);
void append_font_hash(std::string&, const FontOptions&);
}
