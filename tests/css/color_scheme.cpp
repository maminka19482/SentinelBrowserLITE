#include "fixture.h"

CSS_TEST(color_scheme) {
    for (const std::string value : {"normal", "LIGHT", "dark", "light dark", "only dark", "dark only",
            "custom dark", "night", "var(--scheme)", "initial", "inherit", "unset", "revert"})
        CHECK(sbl::supports_property("color-scheme", &value));
    for (const std::string value : {"", "only", "only only", "only dark only", "light only dark", "light, dark",
            "normal dark", "dark initial", "default", "only normal", "'dark'", "1", "#abc", "dark()"})
        CHECK(!sbl::supports_property("color-scheme", &value));
    CHECK(!sbl::supports_condition("(background:light-dark(red, bad-color))"));
    CHECK(!sbl::supports_condition("(color:light-dark(inherit, green))"));

    CssPage page;
    constexpr auto white = RGB(255,255,255), canvas = RGB(18,18,18);
    page.load(R"(<!doctype html><style>
        html{color-scheme:only dark;--swatch:light-dark(red, lime)}body{margin:0}
        div{height:20px;background:var(--swatch)}
        .light{color-scheme:light}.normal{color-scheme:normal}.both{color-scheme:dark light}
        .forced{color-scheme:dark;color-scheme:normal dark;background:CanvasText}
        .fixed{background:white}.ink{background:currentColor}
        .nested{background:light-dark(red,light-dark(green,blue));border:4px solid light-dark(yellow,red)}
        .mix{background:color-mix(in srgb,light-dark(red,blue),blue)}
        </style><div></div><div class=light></div><div class=normal></div><div class=both></div>
        <div class=forced></div><div class=fixed></div><div class=ink></div>
        <div class=nested></div><div class=mix></div>)");
    page.paint();
    CHECK(page.pixel(10, 10) == RGB(0,255,0));
    for (int y : {30,50,70}) CHECK(page.pixel(10, y) == RGB(255,0,0));
    CHECK(page.pixel(10, 90) == RGB(238,238,238));
    CHECK(page.pixel(10, 110) == white);
    CHECK(page.pixel(10, 130) == RGB(238,238,238));
    CHECK(page.pixel(1, 150) == RGB(255,0,0));
    CHECK(page.pixel(10, 150) == RGB(0,0,255));
    CHECK(page.pixel(10, 178) == RGB(0,0,255));
    CHECK(page.pixel(10, 310) == canvas);
    CHECK(page.reader.match_media("(prefers-color-scheme:light)").value_or(false));
    CHECK(!page.reader.match_media("(prefers-color-scheme:dark)").value_or(true));

    page.load(R"(<!doctype html><style>
        body{margin:0}section{--scheme:only dark;color-scheme:var(--scheme)}
        input,select,textarea,button{display:block;width:110px;height:24px;box-sizing:border-box;margin:0}
        .light{color-scheme:initial}.fixed{background-color:white;color:black}
        </style><section><input><input class=light><input class=fixed><textarea></textarea>
        <select><option>one</option></select><button></button></section>)");
    page.paint();
    CHECK(page.pixel(80, 12) == RGB(43,43,43));
    CHECK(page.pixel(80, 36) == white);
    CHECK(page.pixel(80, 60) == white);
    CHECK(page.pixel(80, 84) == RGB(43,43,43));
    CHECK(page.pixel(80, 108) == RGB(59,59,59));
    CHECK(page.pixel(80, 132) == RGB(59,59,59));
    CHECK(page.pixel(300, 200) == white);

    page.load("<!doctype html><style>body{margin:0}div{height:20px;background:Canvas}"
              "@media(min-width:400px){html{color-scheme:dark}}</style><div></div>");
    for (int width : {500,300,500}) {
        page.resize(width, 200);
        page.paint();
        CHECK(page.pixel(10, 10) == (width >= 400 ? canvas : white));
        CHECK(page.pixel(10, 160) == (width >= 400 ? canvas : white));
    }
}
