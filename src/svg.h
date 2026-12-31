#pragma once
#include "page_data.h"
#include "selector_snapshot.h"
#include <array>
#include <map>
#include <span>
#include <string_view>

namespace sbl {
// Straight BGRA. Filter output is premultiplied before composition.
using SvgColor = std::array<unsigned char,4>;
struct SvgSurface {
    enum class Kind { none, flood, diffuse, specular } kind = Kind::none;
    enum class Light { distant, point, spot } light = Light::distant;
    SvgColor ink{0,0,0,255};
    bool current = false, mask = false, object_box = true;
    double opacity = 1;
    // Filter bounds use fractions of the object or viewport. Primitive
    // bounds default to the filter region, independently for each axis.
    std::array<double,4> region{-.1,-.1,1.2,1.2}, primitive{};
    unsigned specified = 0;
    double left = 0, top = 0, width = 0, height = 0;
    std::array<double,3> source{}, target{};
    double scale = 1, constant = 1, exponent = 1, focus = 1, cone = 0;
};
bool svg_filter_color(std::string_view token, SvgColor& result);
struct SvgEffect {
    size_t end = 0;
    double x = 0, y = 0, sigma_x = 0, sigma_y = 0;
    std::array<double,20> matrix{};
    SvgSurface surface;
    bool alpha_only = false, color = false, linear = true;
    void apply(unsigned char* data, int width, int height, int stride, SvgColor current) const;
};
struct SvgSource {
    std::string xml;
    // When empty, xml contains a single unfiltered document. Otherwise each
    // end offset delimits a separate, sanitized pass in paint order.
    std::vector<SvgEffect> layers;
    // Retained inline sources keep the validated fragment instead of duplicate
    // drawing passes. The fragment must go through parse_svg again before use.
    std::vector<unsigned char> fragment;
    size_t storage() const { return xml.capacity() + layers.capacity() * sizeof(SvgEffect) + fragment.capacity(); }
    // False positives only. Skip unrelated page rules without parsing the
    // fragment or interning SVG-specific names in the page's identifier pool.
    static uint64_t bit(std::string_view word) {
        return SelectorSnapshot::bit(word);
    }
    uint64_t tags = 0, classes = 0, ids = 0;
    unsigned width = 0, height = 0;
    Raster::ViewBox view;
    bool aliased = false, uses_current_color = false;
};
// Views point into the page stylesheet or the active XML reader's scene.
// These are borrowed for one style resolution and never stored in a raster.
struct SvgElementView { std::string_view tag, id, classes; };
struct SvgSelectorPart {
    std::string_view type, id;
    std::vector<std::string_view> classes;
    bool child = false;
};
struct SvgPageRule {
    std::vector<SvgSelectorPart> parts; // rightmost compound first
    std::string body;
    std::array<unsigned,3> specificity{};
    unsigned layer = ~0u;
};
struct SvgPageRules {
    std::vector<SvgPageRule> rules;
    std::vector<SvgElementView> ancestors; // outermost through the live SVG root
    bool quirks = false, matched = false;
};
struct SvgPaint {
    enum class Part { both, fill, stroke, fill_mask, stroke_mask, interior } part = Part::both;
    std::map<std::string, std::string> attributes;
    SvgColor current{0,0,0,255};
    bool aliased = false;
};
bool append_svg_attribute(std::string& xml, std::string_view key, std::string_view value);
bool parse_svg(std::span<const unsigned char> bytes, SvgSource& svg, SvgPageRules* page = nullptr);
Raster render_svg(const SvgSource& svg, unsigned width, unsigned height, const SvgPaint* style = nullptr);
}
