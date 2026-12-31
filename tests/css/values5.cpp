#include "fixture.h"

CSS_TEST(values5) {
    CssPage page;
    auto box = [&](int row, int expected, COLORREF color) {
        const int y = row * 10 + 5;
        CHECK(expected > 1);
        CHECK(page.pixel(expected - 1, y) == color);
        CHECK(page.pixel(expected, y) != color);
    };

    page.resize(400, 200);
    const std::string html =
        "<style>body{margin:0}div{height:10px}"
        "#mid{width:calc(100px + 100px * progress(150px, 100px, 200px));background:rgb(255,0,0)}"
        "#below{width:calc(100px + 100px * progress(50px, 100px, 200px));background:rgb(0,255,0)}"
        "#above{width:calc(100px + 100px * progress(250px, 100px, 200px));background:rgb(0,0,255)}"
        "#desc{width:calc(100px + 100px * progress(150px, 200px, 100px));background:rgb(255,0,255)}"
        "#desc_below{width:calc(100px + 100px * progress(250px, 200px, 100px));background:rgb(0,255,255)}"
        "#pct{width:calc(100px + 100px * progress(12%, 10%, 20%));background:rgb(255,255,0)}"
        "#pct_px{width:calc(100px + 100px * progress(60px, 10%, 20%));background:rgb(128,0,0)}"
        "#em_px{width:calc(100px + 100px * progress(32px, 1em, 3em));background:rgb(0,128,0)}"
        "#em_nest{width:calc(100px + 100px * progress(3em, 3 * (1em + 2em), (7em + 1em) / 2));background:rgb(0,0,128)}"
        "#zero_range{width:calc(100px + 100px * progress(150px, 100px, 100px));background:rgb(128,128,0)}"
        "#nest{width:calc(100px + 100px * progress(150px, 100px + 200px, 200px + 600px));background:rgb(128,0,128)}"
        "#number{width:calc(100px + 100px * progress(4, 0, 10));background:rgb(255,128,0)}"
        "#low1{width:40px;width:calc(100px + 100px * progress(10px, 20px));background:rgb(10,10,10)}"
        "#low2{width:40px;width:calc(100px + 100px * progress(10px, 20px, 30px, 40px));background:rgb(20,20,20)}"
        "#bad_dim1{width:40px;width:calc(100px + 100px * progress(10px, 20, 30px));background:rgb(30,30,30)}"
        "#bad_dim2{width:40px;width:calc(100px + 100px * progress(10, 10%, 20%));background:rgb(40,40,40)}"
        "#bad_dim3{width:40px;width:calc(100px + 100px * progress(10px * 10px, 20px, 30px));background:rgb(50,50,50)}"
        "#bare{width:40px;width:calc(progress(150px, 100px, 200px));background:rgb(60,60,60)}"
        "#nested_progress{width:calc(100px + 100px * progress(progress(150px, 100px, 200px), 0, 1));background:rgb(90,90,90)}"
        "</style>"
        "<div id=mid></div><div id=below></div><div id=above></div><div id=desc></div>"
        "<div id=desc_below></div><div id=pct></div><div id=pct_px></div><div id=em_px></div>"
        "<div id=em_nest></div><div id=zero_range></div><div id=nest></div><div id=number></div>"
        "<div id=low1></div><div id=low2></div><div id=bad_dim1></div><div id=bad_dim2></div>"
        "<div id=bad_dim3></div><div id=bare></div><div id=nested_progress></div>";
    CHECK(page.load(html));
    page.paint();
    box(0, 150, RGB(255, 0, 0));     // progress(150, 100, 200) == 0.5
    box(1, 100, RGB(0, 255, 0));     // clamped below range -> 0
    box(2, 200, RGB(0, 0, 255));     // clamped above range -> 1
    box(3, 150, RGB(255, 0, 255));   // descending range -> 0.5
    box(4, 100, RGB(0, 255, 255));   // descending range below -> 0
    box(5, 120, RGB(255, 255, 0));   // 12% between 10% and 20% -> 0.2
    box(6, 150, RGB(128, 0, 0));     // 60px between 40px and 80px -> 0.5
    box(7, 150, RGB(0, 128, 0));     // 32px between 16px and 48px -> 0.5
    box(8, 200, RGB(0, 0, 128));     // nested em arithmetic -> 1.2 clamped to 1
    box(9, 100, RGB(128, 128, 0));   // zero range -> 0
    box(10, 100, RGB(128, 0, 128));  // nested px sums -> -0.3 clamped to 0
    box(11, 140, RGB(255, 128, 0));  // number arguments -> 0.4
    box(12, 40, RGB(10, 10, 10));    // two arguments rejected
    box(13, 40, RGB(20, 20, 20));    // four arguments rejected
    box(14, 40, RGB(30, 30, 30));    // px vs number rejected
    box(15, 40, RGB(40, 40, 40));    // number vs percentage rejected
    box(16, 40, RGB(50, 50, 50));    // squared length rejected
    box(17, 40, RGB(60, 60, 60));    // bare number rejected for width
    box(18, 150, RGB(90, 90, 90));   // progress nested inside progress

    page.resize(240, 200);
    page.paint();
    box(0, 150, RGB(255, 0, 0));
    box(1, 100, RGB(0, 255, 0));
    box(2, 200, RGB(0, 0, 255));
    box(3, 150, RGB(255, 0, 255));
    box(4, 100, RGB(0, 255, 255));
    box(5, 120, RGB(255, 255, 0));   // all percentages scale together
    box(6, 200, RGB(128, 0, 0));     // 60px between 24px and 48px -> 1
    box(7, 150, RGB(0, 128, 0));
    box(8, 200, RGB(0, 0, 128));
    box(9, 100, RGB(128, 128, 0));
    box(10, 100, RGB(128, 0, 128));
    box(11, 140, RGB(255, 128, 0));
    box(12, 40, RGB(10, 10, 10));
    box(13, 40, RGB(20, 20, 20));
    box(14, 40, RGB(30, 30, 30));
    box(15, 40, RGB(40, 40, 40));
    box(16, 40, RGB(50, 50, 50));
    box(17, 40, RGB(60, 60, 60));
    box(18, 150, RGB(90, 90, 90));
}
