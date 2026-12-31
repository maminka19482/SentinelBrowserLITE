#include "fixture.h"

CSS_TEST(viewport) {
    CssPage page;
    page.resize(400, 240);
    page.load("<style>body{margin:0}div{width:calc(25vw + 10px);height:50vh;background:blue}</style>"
              "<div></div>");
    const auto check = [&](int right, int bottom) {
        page.paint();
        CHECK(page.pixel(right - 1, bottom - 1) == RGB(0, 0, 255));
        CHECK(page.pixel(right, 0) == RGB(255, 255, 255));
        CHECK(page.pixel(0, bottom) == RGB(255, 255, 255));
    };
    check(110, 120);
    page.resize(240, 240);
    check(70, 120);
    page.resize(240, 160);
    check(70, 80);
    page.resize(400, 240);
    check(110, 120);
}
