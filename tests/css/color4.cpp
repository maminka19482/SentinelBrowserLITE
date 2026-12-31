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
    CHECK(render_color(value) == RGB(0x33, 0x66, 0x99));
    CHECK(!supported(value));
}

} // namespace

CSS_TEST(color4)
{
    expect_color("rebeccapurple", RGB(102, 51, 153));
    expect_color("#000F", RGB(0, 0, 0));
    expect_color("#FF000080", RGB(255, 127, 127));
    expect_color("rgb(0 64 185)", RGB(0, 64, 185));
    expect_color("rgb(0% 20% 70% / 50%)", RGB(127, 153, 217));

    // Alpha composites over the white page, not the superseded declaration.
    expect_color("rgb(255 0 0 / none)", RGB(255, 255, 255));
    expect_color("hsl(120 100% 50% / none)", RGB(255, 255, 255));
    expect_color("hsl(120,100%,50%)", RGB(0, 255, 0));
    expect_color("rgba(255,0,0,.5)", RGB(255, 127, 127));
    expect_color("color(srgb 1 0 0 / none)", RGB(255, 255, 255));
    expect_color("hwb(-.5turn 0% 0% / none)", RGB(255, 255, 255));
    expect_color("hwb(-.5turn 0% 0%)", RGB(0, 255, 255));
    expect_color("hwb(10 80% 80%)", RGB(128, 128, 128));
    expect_color("hwb(0 0% 0%)", RGB(255, 0, 0));
    expect_color("hwb(120 0% 0%)", RGB(0, 255, 0));
    expect_color("hwb(240 0% 0%)", RGB(0, 0, 255));
    expect_color("hwb(0 50% 0%)", RGB(255, 128, 128));
    expect_color("hwb(0 0% 50%)", RGB(128, 0, 0));
    expect_color("hwb(0 20% 20% / 50%)", RGB(229, 153, 153));

    // Lab / LCH / OKLab / OKLCH conversions to sRGB.
    expect_color("lab(0% 0 0)", RGB(0, 0, 0));
    expect_color("lab(50% 40 60)", RGB(191, 87, 0));
    expect_color("lch(0% 0 0)", RGB(0, 0, 0));
    expect_color("lch(50% 40 60)", RGB(162, 105, 60));
    expect_color("lab(100% 0 0)", RGB(255, 255, 255));
    expect_color("oklab(0% 0 0)", RGB(0, 0, 0));
    expect_color("oklab(40.101% 0.1147 0.0453)", RGB(125, 35, 41));
    expect_color("oklch(0% 0 0)", RGB(0, 0, 0));
    expect_color("oklch(40.101% 0.12332 21.555)", RGB(125, 35, 41));
    expect_color("oklab(40.101% 0.1147 0.0453 / 50%)", RGB(190, 145, 148));

    // Color spaces and missing components.
    expect_color("color(srgb 1 0.5 0)", RGB(255, 128, 0));
    expect_color("color(srgb-linear 1 0.5 0)", RGB(255, 188, 0));
    expect_color("color(srgb 1 0 0 / 50%)", RGB(255, 127, 127));
    expect_color("color(xyz-d65 0 0 0)", RGB(0, 0, 0));
    expect_color("color(xyz-d65 none .2 .4 / .5)", RGB(127, 211, 210));
    expect_color("color(display-p3 .4 .4 .4)", RGB(102, 102, 102));
    expect_color("color(a98-rgb .5 .5 .5)", RGB(129, 129, 129));
    expect_color("color(prophoto-rgb .5 .5 .5)", RGB(146, 146, 146));
    expect_color("color(rec2020 .5 .5 .5)", RGB(139, 139, 139));
    expect_color("color(xyz .95046 1 1.08906)", RGB(255, 255, 255));
    expect_color("color(xyz-d50 .9643 1 .8251)", RGB(255, 255, 255));

    // System colors.
    expect_color("Canvas", RGB(255, 255, 255));
    expect_color("CanvasText", RGB(0, 0, 0));
    expect_color("LinkText", RGB(0, 0, 238));
    expect_color("VisitedText", RGB(85, 26, 139));
    expect_color("ActiveText", RGB(255, 0, 0));
    expect_color("ButtonFace", RGB(239, 239, 239));
    expect_color("Field", RGB(255, 255, 255));
    expect_color("FieldText", RGB(0, 0, 0));
    expect_color("Highlight", RGB(178, 215, 255));
    expect_color("HighlightText", RGB(0, 0, 0));
    expect_color("GrayText", RGB(119, 119, 119));

    // Syntax inventory from build-next/verification/tests/css-color-4.js.
    static const char* const props[] = {"color", "background-color", "border-color", "text-decoration-color",
                                        "column-rule-color"};
    static const char* const syntax[] = {
        "rgb(0% 20% 70%)", "rgb(0 64 185)", "hsl(0 0% 0%)",
        "rgba(0% 20% 70% / 50%)", "rgba(0% 20% 70% / .5)", "rgba(0 64 185 / 50%)", "rgba(0 64 185 / .5)",
        "hsla(0 0% 0% /.5)", "rgb(0% 20% 70% / .5)", "rgb(0 64 185 / .5)", "hsl(0 0% 0% / .5)",
        "#000F", "#000000FF", "rebeccapurple",
        "Canvas", "CanvasText", "LinkText", "VisitedText", "ActiveText", "ButtonFace", "Field", "FieldText",
        "Highlight", "HighlightText", "GrayText",
        "hwb(0 0% 0%)", "hwb(0 0% 0% / .5)",
        "lab(0% 0 0)", "lab(0% 0 0 /.5)",
        "oklab(0% 0 0)", "oklab(40.101% 0.1147 0.0453 / .5)",
        "lch(0% 0 0)", "lch(none 0% none)", "lch(0% 0 0 / .5)",
        "oklch(0% 0 0)", "oklch(40.101% 0.12332 21.555 / .5)",
        "color(display-p3 1 0.5 0)", "color(display-p3 .2 .4 .6  / .5)", "color(display-p3 20% 40% 60%)",
        "color(srgb 1 0.5 0)", "color(srgb .2 .4 .6  / .5)", "color(srgb 20% 40% 60%)",
        "color(srgb-linear 1 0.5 0)", "color(srgb-linear .2 .4 .6  / .5)", "color(srgb-linear 20% 40% 60%)",
        "color(a98-rgb 1 0.5 0)", "color(a98-rgb .2 .4 .6  / .5)", "color(a98-rgb 20% 40% 60%)",
        "color(prophoto-rgb 1 0.5 0)", "color(prophoto-rgb .2 .4 .6  / .5)", "color(prophoto-rgb 20% 40% 60%)",
        "color(rec2020 1 0.5 0)", "color(rec2020 .2 .4 .6  / .5)", "color(rec2020 20% 40% 60%)",
        "color(xyz 1 0.5 0)", "color(xyz .2 .4 .6  / .5)", "color(xyz 20% 40% 60%)",
        "color(xyz-d50 1 0.5 0)", "color(xyz-d50 .2 .4 .6  / .5)", "color(xyz-d50 20% 40% 60%)",
        "color(xyz-d65 1 0.5 0)", "color(xyz-d65 .2 .4 .6  / .5)", "color(xyz-d65 20% 40% 60%)",
        "color(xyz-d65 .2 .4 .6 / none)", "color(xyz-d65 .2 .4 none / .5)",
        "color(xyz-d65 .2 none .4 / .5)", "color(xyz-d65 none .2 .4 / .5)",
        "color(xyz-d65 none none .4 / .5)", "color(xyz-d65 none none none)",
        "color(xyz-d65 none none none / none)",
    };
    for(const auto* prop : props)
    {
        for(const auto* value : syntax)
        {
            std::string v(value);
            const bool accepted = sbl::supports_property(prop, &v);
            if(!accepted)
                std::printf("  unsupported: %s: %s\n", prop, value);
            CHECK(accepted);
        }
    }
    {
        std::string opacity = "45%";
        CHECK(sbl::supports_property("opacity", &opacity));
    }

    // Malformed colors must leave the fallback declaration intact.
    expect_invalid("notacolor");
    expect_invalid("rebeccapurple2");
    expect_invalid("hwb(0 0%)");
    expect_invalid("hwb(0 0% 0% / 1px)");
    expect_invalid("lab(50% 40)");
    expect_invalid("lch(none 0%, 0)");
    expect_invalid("oklab(40% 0 0 0)");
    expect_invalid("oklch(40% 0 0 / 1px)");
    expect_invalid("color(unknown-space 1 0 0)");
    expect_invalid("color(srgb 1 0)");
    expect_invalid("color(srgb 1e100 0 0)");
    expect_invalid("hwb(1e100turn 0% 0%)");
    expect_invalid("lab(50% 0 0 / 1e100)");
    expect_invalid("hsl(1e100 50% 50%)");
    expect_invalid("rgb(0,1e100,0)");
}
