#include "fixture.h"

CSS_TEST(advanced_containment) {
    const auto accepts = [](const std::string& name, const std::string& value) {
        return sbl::supports_property(name, &value);
    };
    for (const auto* name : {"contain-intrinsic-width", "contain-intrinsic-height", "contain-intrinsic-inline-size",
                             "contain-intrinsic-block-size", "contain-intrinsic-size"}) {
        for (const auto* value : {"none", "0", "1em", "auto none", "auto calc(1em + 3px)", "inherit"})
            CHECK(accepts(name, value));
        for (const auto* value : {"-1px", "15%", "auto", "auto auto 3px", "none auto", "20px 30px 2px"})
            CHECK(!accepts(name, value));
    }
    CHECK(!accepts("contain-intrinsic-inline-size", "10px 20px"));
    for (const auto* value : {"none", "strict", "content", "size layout", "style paint inline-size layout"})
        CHECK(accepts("contain", value));
    for (const auto* value : {"none size", "strict layout", "paint paint", "inline-size size", "size layout bogus", "auto"})
        CHECK(!accepts("contain", value));
    CHECK(!accepts("content-visibility", "auto hidden"));
    CHECK(!accepts("min-intrinsic-sizing", "zero-if-scroll zero-if-scroll"));
    CHECK(!accepts("min-intrinsic-sizing", "legacy zero-if-extrinsic"));
    CHECK(accepts("min-intrinsic-sizing", "zero-if-scroll zero-if-extrinsic"));
    CHECK(accepts("min-intrinsic-sizing", "legacy"));
    constexpr COLORREF red = RGB(255, 0, 0), blue = RGB(0, 0, 255);
    const auto box = [&](const std::string& rules, int w, int h, const std::string& parent = "") {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0;background:white}section{width:300px;" + parent +
                  "}div{font-size:20px;width:max-content;background:red;" + rules +
                  "}p{margin:0;width:100px;height:60px}</style><section><div><p></p></div></section>");
        page.paint();
        int actual_w = 0, actual_h = 0;
        while (actual_w < 500 && page.pixel(actual_w, 0) == red) ++actual_w;
        while (actual_h < 300 && page.pixel(0, actual_h) == red) ++actual_h;
        if (w != actual_w || h != actual_h)
            std::fprintf(stderr, "%s expected %dx%d, got %dx%d\n", rules.c_str(), w, h, actual_w, actual_h);
        CHECK(actual_w == w && actual_h == h);
    };
    box("contain:size;contain-intrinsic-size:40px 18px", 40, 18);
    box("contain:strict;contain-intrinsic-size:auto 2em auto calc(1em + 3px)", 40, 23);
    box("contain:paint size;contain-intrinsic-size:35px", 35, 35);
    box("contain:size;contain-intrinsic-inline-size:3em;contain-intrinsic-block-size:25px", 60, 25);
    box("contain:size;contain-intrinsic-size:20px;contain-intrinsic-height:40px;contain-intrinsic-size:5px bogus", 20, 40);
    box("contain:size;--dims:auto 3em 20px;contain-intrinsic-size:var(--dims)", 60, 20);
    box("contain:size;contain-intrinsic-size:inherit", 42, 21, "contain-intrinsic-size:42px 21px");
    box("contain:inline-size;contain-intrinsic-size:20px 30px", 20, 60);
    box("contain:content;contain-intrinsic-size:20px", 100, 60);
    box("contain:size;min-size:30px 10px", 30, 10);
    box("contain:size;contain-intrinsic-size:20px 30px;width:auto", 300, 30);
    box("contain:size;contain-intrinsic-size:20px 30px;box-sizing:border-box;padding:5px", 30, 40);
    box("contain:size;contain-intrinsic-size:20px;size:70px 21px", 70, 21);
    box("content-visibility:hidden;contain-intrinsic-size:55px 19px", 55, 19);
    box("content-visibility:auto;contain-intrinsic-size:55px 19px", 100, 60);
    box("container-type:size;contain-intrinsic-size:50px 22px", 50, 22);
    box("container-type:inline-size;contain-intrinsic-size:50px 22px", 50, 60);
    for (const std::string position : {"absolute", "fixed"}) {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0;background:white}div{margin-left:30px;size:50px 40px;"
                  "contain:paint;background:red}i{position:" + position + ";left:20px;top:10px;size:60px;background:blue}"
                  "</style><div><i></i></div>");
        page.paint();
        CHECK(page.pixel(40, 15) == red && page.pixel(50, 15) == blue);
        CHECK(page.pixel(79, 15) == blue && page.pixel(80, 15) != blue);
        CHECK(page.pixel(50, 39) == blue && page.pixel(50, 40) != blue);
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}div{background:red;size:80px 20px;content-visibility:hidden}"
                  "i{position:fixed;inset:0;display:block;size:100px;background:blue}</style><div><i></i></div>");
        page.paint();
        CHECK(page.pixel(1, 1) == red && page.pixel(79, 19) == red && page.pixel(80, 20) != blue);
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{background:red;width:min-content;height:20px}"
                  "div{width:100%;min-width:25px;min-intrinsic-sizing:zero-if-extrinsic}p{margin:0;size:90px 10px}"
                  "</style><section><div><p></p></div></section>");
        page.paint();
        CHECK(page.pixel(24, 1) == red && page.pixel(25, 1) != red);
    }
}
