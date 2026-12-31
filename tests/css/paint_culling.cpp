#include "fixture.h"

CSS_TEST(paint_culling) {
    CssPage page;
    page.resize(300, 140);
    const std::string style = "<!doctype html><style>*{margin:0;padding:0;border:0}"
        "body{background:white}article{height:800px;position:relative}"
        "section{width:90px;height:40px}aside{width:50px;height:24px;background:red}";
    const auto render = [&](const std::string& extra) {
        page.load(style + extra + "</style><article data-sbl=1><section data-sbl=2>"
            "<aside data-sbl=3></aside></section></article>");
        page.paint();
    };
    constexpr auto red = RGB(255,0,0), white = RGB(255,255,255);
    // A descendant may paint inside the viewport when the layer's border box is offscreen.
    render("section{position:relative;top:420px;opacity:.5}aside{position:absolute;top:-400px}");
    const auto blended = page.pixel(14, 28);
    CHECK(GetRValue(blended) == 255 && GetGValue(blended) >= 126 && GetGValue(blended) <= 129);
    render("section{position:relative;top:420px}aside{position:fixed;top:20px;left:10px}");
    CHECK(page.pixel(14, 28) == red);
    page.reader.scroll_to(390);
    page.paint();
    CHECK(page.pixel(14, 28) == red);
    render("section{position:relative;top:420px}aside{transform:translateY(-400px)}");
    CHECK(page.pixel(14, 28) == red);
    render("section{overflow:hidden}aside{position:absolute;top:95px}");
    CHECK(page.pixel(14, 100) == red);

    // Shadows and outlines add ink outside normal layout and scrollable overflow.
    render("section{position:relative;top:180px}aside{box-shadow:0 -155px red}");
    CHECK(page.pixel(14, 28) == red);
    CHECK(page.reader.height() == 800);
    render("section{position:relative;top:440px}aside{box-shadow:0 -415px red}");
    CHECK(page.pixel(14, 28) == red);
    render("section{position:relative;top:152px}aside{outline:20px solid blue}");
    CHECK(page.pixel(14, 135) == RGB(0,0,255));
    CHECK(page.pixel(14, 125) == white);

    // A paint-only style change also needs to refresh ancestor ink extents.
    render("section{position:relative;top:180px}article:hover aside{box-shadow:0 -155px red}");
    CHECK(page.pixel(14, 28) == white);
    CHECK(page.reader.mouse(WM_MOUSEMOVE, 25, 35));
    page.paint();
    CHECK(page.pixel(14, 28) == red);

    // A fractional nonrepeating tile crosses the last pixel center. Repeated
    // axes still span the entire background and transformed tiles keep phase.
    render("aside{width:100px;height:48px;background:linear-gradient(red,red) 4.25px 6.25px / 18.5px 7.5px no-repeat}");
    CHECK(page.pixel(4, 6) == red && page.pixel(22, 13) == red);
    CHECK(page.pixel(3, 7) == white && page.pixel(22, 14) == white);
    render("aside{width:100px;height:48px;background:linear-gradient(red,red) 0 6px / 9px 5px repeat-x;"
           "transform:translate(10px,20px)}");
    CHECK(page.pixel(108, 30) == red && page.pixel(108, 31) == white);

    // Translucent borders use the software sampler. Its narrowed region
    // must retain the last row and column on both near and far sides.
    for(const std::string edge : {"top", "bottom", "left", "right"}) {
        render("aside{background:white;border-" + edge + ":3px solid rgb(255 0 0 / 50%)}");
        const auto sample = page.pixel(edge == "left" ? 0 : edge == "right" ? 52 : 20,
                                       edge == "top" ? 0 : edge == "bottom" ? 26 : 12);
        CHECK(GetRValue(sample) == 255 && GetGValue(sample) >= 126 && GetGValue(sample) <= 129);
        CHECK(page.pixel(20, 12) == white);
    }
}
