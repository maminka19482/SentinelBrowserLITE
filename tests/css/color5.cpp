#include "fixture.h"

namespace {

COLORREF render_color(const std::string& value)
{
    CssPage page;
    page.load("<style>body{margin:0}</style>"
              "<div style='width:60px;height:60px;background-color:#336699;background-color:" +
              value + "'></div>");
    page.paint();
    return page.pixel(10, 10);
}

bool supported(const std::string& value)
{
    return sbl::supports_property("color", &value);
}

void expect_color(const std::string& value, COLORREF expected)
{
    const auto actual = render_color(value);
    if(actual != expected)
        std::printf("  %s: expected %06lx, got %06lx (COLORREF)\n", value.c_str(), expected, actual);
    CHECK(actual == expected);
    CHECK(supported(value));
}

void expect_invalid(const std::string& value)
{
    const auto actual = render_color(value);
    if(actual != RGB(0x33, 0x66, 0x99))
        std::printf("  invalid %s: expected fallback, got %06lx\n", value.c_str(), actual);
    CHECK(actual == RGB(0x33, 0x66, 0x99));
    CHECK(!supported(value));
}

} // namespace

CSS_TEST(color5)
{
    // CSS Color 5 color-mix(): basic percentage mix in sRGB.
    expect_color("color-mix(in srgb, red 25%, blue)", RGB(64, 0, 191));
    expect_color("color-mix(in srgb, red 75%, blue 25%)", RGB(191, 0, 64));
    expect_color("color-mix(in srgb, red 25%, blue 75%)", RGB(64, 0, 191));

    // Omitted weights default to equal shares; a single weight determines the other.
    expect_color("color-mix(in srgb, red, blue)", RGB(128, 0, 128));
    expect_color("color-mix(in srgb, red, blue 25%)", RGB(191, 0, 64));
    expect_color("color-mix(in srgb, 25% red, 75% blue)", RGB(64, 0, 191));

    // Only sums below 100% attenuate alpha, exposing the white background.
    expect_color("color-mix(in srgb, red 25%, blue 25%)", RGB(191, 127, 191));
    expect_color("color-mix(in srgb, red 10%, red 10%)", RGB(255, 204, 204));
    expect_color("color-mix(in srgb, red 75%, blue 75%)", RGB(128, 0, 128));

    // Alpha premultiplication before mixing, composited over the white page.
    expect_color("color-mix(in srgb, rgb(255 0 0 / 0) 50%, blue)", RGB(127, 127, 255));
    expect_color("color-mix(in srgb, rgb(255 0 0 / 50%) 50%, blue)", RGB(127, 63, 191));
    expect_color("color-mix(in srgb, red 50%, rgb(0 0 255 / 0))", RGB(255, 127, 127));
    expect_color("color-mix(in srgb, rgb(255 0 0 / 0), rgb(0 0 255 / 0))", RGB(255, 255, 255));
    expect_color("color-mix(in srgb, #FF000080 50%, blue)", RGB(127, 63, 191));

    // Polar color spaces interpolate along the shortest hue arc.
    expect_color("color-mix(in hsl, red 50%, blue)", RGB(255, 0, 255));
    expect_color("color-mix(in hwb, red 50%, blue)", RGB(255, 0, 255));
    expect_color("color-mix(in srgb, red 100%, blue 0%)", RGB(255, 0, 0));

    // Bounded recursive nesting of color-mix().
    // Keep the inner 63.75 red channel fractional through the second mix: (63.75 + 255) / 2.
    expect_color("color-mix(in srgb, color-mix(in srgb, red 25%, blue) 50%, white)", RGB(159, 128, 223));
    expect_color("color-mix(in srgb, color-mix(in srgb, color-mix(in srgb, red 25%, blue) 50%, white) 50%, black)",
                 RGB(80, 64, 112));

    expect_color("color-mix(in hsl, black, blue)", RGB(32, 32, 96));
    expect_color("color-mix(in srgb-linear, red, blue)", RGB(188, 0, 188));
    expect_color("color-mix(in srgb, hwb(120 0% 0%), color(srgb 0 0 1))", RGB(0, 128, 128));
    // Mixing identical colors should round-trip through every supported space.
    static const char* const spaces[] = {"srgb", "srgb-linear", "hsl", "hwb", "xyz", "xyz-d65", "xyz-d50",
                                         "lab", "lch", "oklab", "oklch", "display-p3", "a98-rgb",
                                         "prophoto-rgb", "rec2020"};
    for(const auto* space : spaces)
    {
        expect_color(std::string("color-mix(in ") + space + ", #406080 65%, #406080)", RGB(64, 96, 128));
    }

    // Check shorthand and longhand property parsing.
    static const char* const props[] = {"color", "background-color", "border-color", "text-decoration-color",
                                        "column-rule-color"};
    for(const auto* prop : props)
    {
        std::string value = "color-mix(in srgb, orange 40%, purple)";
        CHECK(sbl::supports_property(prop, &value));
    }

    // Invalid weights, spaces, arity and syntax must leave the fallback declaration intact.
    expect_invalid("color-mix(in srgb, red -25%, blue)");
    expect_invalid("color-mix(in srgb, red 125%, blue)");
    expect_invalid("color-mix(in srgb, red 0%, blue 0%)");
    expect_invalid("color-mix(in srgb, red 25px, blue)");
    expect_invalid("color-mix(in srgb, red .5, blue)");
    expect_invalid("color-mix(in srgb, red 1e100%, blue)");
    expect_invalid("color-mix(in srgb, red 25% 30%, blue)");
    expect_invalid("color-mix(in srgb, 25% red 30%, blue)");
    expect_invalid("color-mix(in srgb, red, blue / 50%)");
    expect_invalid("color-mix(in unknown-space, red, blue)");
    expect_invalid("color-mix(in srgb, red)");
    expect_invalid("color-mix(in srgb, red 25%, blue 25%, green)");
    expect_invalid("color-mix(srgb, red, blue)");
    expect_invalid("color-mix(in srgb, red 25% blue)");
    expect_invalid("color-mix(in srgb, currentColor, blue)");
    expect_invalid("color-mix(in srgb, color-mix(in srgb, currentColor, blue), blue)");
    // Incomplete declarations are rejected by CSS.supports(); page rendering uses
    // litehtml's EOF function recovery, as in Color 4.
    CHECK(!supported("color-mix(in srgb, red 25%, blue"));
    CHECK(!supported("color-mix(in srgb, currentColor, rgba(0, 0, 0, .5) 65%"));
    CHECK(!supported("color-mix(in srgb, currentColor 10%, rgba(0, 0, 0, .5) 65%"));

    // Nesting deeper than the bounded recursion is rejected rather than crashing.
    {
        std::string deep = "red";
        for(int i = 0; i < 8; ++i)
            deep = "color-mix(in srgb, " + deep + " 50%, blue)";
        expect_color(deep, RGB(1, 0, 254));
        expect_invalid("color-mix(in srgb, " + deep + ", blue)");
    }
}
