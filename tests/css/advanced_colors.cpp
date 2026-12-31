#include "fixture.h"

namespace {
void check_paint(const std::string& color, COLORREF expected, int tolerance = 0, bool valid = true) {
    for (const char* property : {"color", "background-color", "border-color", "text-decoration-color", "column-rule-color"}) {
        if (sbl::supports_property(property, &color) != valid) {
            std::fprintf(stderr, "Unexpected support for %s: %s\n", property, color.c_str());
            CHECK(false);
        }
    }
    CssPage page;
    page.load("<style>body{margin:0}div{height:24px;background:#346798;background-color:" + color + "}</style><div></div>");
    page.paint();
    const auto actual = page.pixel(10, 10);
    if (std::abs(GetRValue(actual) - GetRValue(expected)) > tolerance ||
        std::abs(GetGValue(actual) - GetGValue(expected)) > tolerance ||
        std::abs(GetBValue(actual) - GetBValue(expected)) > tolerance) {
        std::fprintf(stderr, "%s produced %06lx, expected %06lx (COLORREF)\n", color.c_str(), actual, expected);
        CHECK(false);
    }
}
}

CSS_TEST(advanced_colors) {
    check_paint("light-dark(green, red)", RGB(0, 128, 0));
    check_paint("light-dark(light-dark(#121212, black), white)", RGB(18, 18, 18));
    check_paint("device-cmyk(0 100% 1 0)", RGB(255, 0, 0));
    check_paint("device-cmyk(.2 .3 .4 .5)", RGB(102, 89, 77), 1);
    check_paint("device-cmyk(0, 0, 1, 0)", RGB(255, 255, 0));
    check_paint("device-cmyk(none -1 0 110% / 50%)", RGB(127, 127, 127));
    check_paint("rgb(from indianred 255 g b)", RGB(255, 92, 92));
    check_paint("rgb(from #203040 calc(r * 2) b g)", RGB(64, 64, 48));
    check_paint("rgb(from #203040 calc(max(g, b) + 10) 100% b)", RGB(74, 255, 64));
    check_paint("rgb(from #0008 r g b)", RGB(119, 119, 119));
    check_paint("rgb(from #0008 r g b / calc(alpha * 0.5))", RGB(187, 187, 187));
    check_paint("hsl(from red calc(h + 120) s l)", RGB(0, 255, 0));
    check_paint("hwb(from lime .5turn w b)", RGB(0, 255, 255));
    check_paint("lab(from orchid l 0 0)", RGB(152, 152, 152));
    check_paint("indigo", RGB(75, 0, 130));
    check_paint("lch(from red 0 0 h)", RGB(0, 0, 0));
    check_paint("oklab(from black calc(1 - l) a b)", RGB(255, 255, 255));
    check_paint("oklch(from red 50% 0 calc(h + 90))", RGB(99, 99, 99));
    check_paint("color(from #0008 srgb alpha 0 0 / 1)", RGB(136, 0, 0));
    check_paint("color(from rgb(from red b g r) srgb r g b)", RGB(0, 0, 255));
    check_paint("color-mix(.25 in srgb, red, blue)", RGB(191, 0, 64));
    check_paint("color-mix(50% in srgb, red, blue)", RGB(128, 0, 128));
    check_paint("color-mix(in hsl longer hue, red, blue)", RGB(0, 255, 0));
    check_paint("color-mix(in hsl decreasing hue, red, blue)", RGB(255, 0, 255));
    check_paint("color-mix(in hsl increasing hue, blue, red)", RGB(255, 0, 255));

    // CSS Color HDR 1 reference colors on the SDR GDI surface.
    check_paint("color(rec2100-linear 1 1 1)", RGB(255, 255, 255));
    check_paint("color(rec2100-linear .18 .18 .18)", RGB(118, 118, 118));
    check_paint("color(rec2100-pq .5806889 .5806889 .5806889)", RGB(255, 255, 255));
    check_paint("color(rec2100-hlg 0.75 0.75 0.75)", RGB(255, 255, 255), 1);
    check_paint("ictcp(42.78803% -0.1157044 0.2787289)", RGB(255, 0, 0), 1);
    check_paint("ictcp(53.97603% -0.2812479 -0.0494845)", RGB(0, 255, 0), 1);
    check_paint("jzazbz(0.22207 -0.00016 -0.00012)", RGB(255, 255, 255), 1);
    check_paint("jzczhz(0.17542 0.1614 132.50deg)", RGB(0, 255, 0), 4);
    check_paint("jzazbz(none none none / none)", RGB(255, 255, 255));
    check_paint("color(ictcp 0 0 0 / 0.5)", RGB(127, 127, 127));
    check_paint("hdr-color(red 0, blue 2)", RGB(255, 0, 0));
    check_paint("color-hdr(red 2, blue 0)", RGB(0, 0, 255));
    for (const std::string syntax : {"rgb(from #305080 r g b)", "hsl(from #305080 h s l)",
            "hwb(from #305080 h w b)", "lab(from #305080 l a b)", "lch(from #305080 l c h)",
            "oklab(from #305080 l a b)", "oklch(from #305080 l c h)", "color(from #305080 xyz x y z)",
            "jzazbz(from #305080 j a b)", "jzczhz(from #305080 j c h)", "ictcp(from #305080 i ct cp)"})
        check_paint(syntax, RGB(48, 80, 128));
    for (const std::string space : {"srgb-linear", "display-p3", "a98-rgb", "prophoto-rgb", "rec2020",
                                    "rec2100-linear", "rec2100-pq", "rec2100-hlg"})
        check_paint("color(from #305080 " + space + " r g b)", RGB(48, 80, 128));
    for (const std::string invalid : {"light-dark(red)", "light-dark(red, what)", "light-dark(red, blue, lime)",
            "device-cmyk(1 0 0)", "device-cmyk(0, 1, 0, 10%)", "device-cmyk(0 0 0 1 / 1px)",
            "rgb(from red r g)", "rgb(from missing r g b)", "rgb(from red r g x)", "rgb(from red r g b /)",
            "rgb(from red r g calc(1px + b))", "hsl(from red 50% s l)", "lab(from blue l h a)",
            "color(from red srgb x y z)", "color(from red unknown r g b)", "color(from red lab l a b)",
            "color-mix(1px in srgb, red, blue)", "color-mix(.5 in srgb, red 50%, blue)",
            "color-mix(in srgb longer hue, red, blue)", "color-mix(in hsl longer, red, blue)",
            "jzazbz(0 0 1px)", "ictcp(0 0)", "jzczhz(0 0 50%)", "ictcp(1e100 0 0)",
            "jzazbz(from red i ct cp)", "color(rec2100-pq 0 0 0 / 1px)", "hdr-color(red 1, blue 1)"})
        check_paint(invalid, RGB(52, 103, 152), 0, false);
}
