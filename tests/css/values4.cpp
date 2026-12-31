#include "fixture.h"

CSS_TEST(values4) {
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
        "#dyn{width:50dvw;background:rgb(255,0,0)}"
        "#vw{width:50vw;background:rgb(0,255,0)}"
        "#svw{width:25svw;background:rgb(0,0,255)}"
        "#lvw{width:25lvw;background:rgb(255,0,255)}"
        "#dvi{width:25DvI;background:rgb(0,255,255)}"
        "#svb{width:20svb;background:rgb(255,255,0)}"
        "#lvb{width:20lvb;background:rgb(0,0,128)}"
        "#dvb{width:20dvb;background:rgb(0,128,0)}"
        "#dvmin{width:25dvmin;background:rgb(128,0,0)}"
        "#dvmax{width:25dvmax;background:rgb(0,128,128)}"
        "#svh{width:50svh;background:rgb(128,128,0)}"
        "#lvh{width:50lvh;background:rgb(128,0,128)}"
        "#dvh{width:50dvh;background:rgb(255,128,0)}"
        "#mix{width:calc(25% + 10dvw);background:rgb(64,64,64)}"
        "#clamp{width:clamp(60px, 25dvw, 90px);background:rgb(192,64,64)}"
        "#max{width:calc(max(abs(-25dvw), 50px));background:rgb(64,192,64)}"
        "#bad1{width:40px;width:50dfoo;background:rgb(10,10,10)}"
        "#bad2{width:40px;width:calc(50dvw + 10dfoo);background:rgb(20,20,20)}"
        "#bad3{width:40px;width:calc(10px * 10px);background:rgb(30,30,30)}"
        "#bad4{width:40px;width:calc(min(50dvw, 10dfoo));width:abs(2px, 3px);background:rgb(40,40,40)}"
        "</style>"
        "<div id=dyn></div><div id=vw></div><div id=svw></div><div id=lvw></div>"
        "<div id=dvi></div><div id=svb></div><div id=lvb></div><div id=dvb></div>"
        "<div id=dvmin></div><div id=dvmax></div><div id=svh></div><div id=lvh></div>"
        "<div id=dvh></div><div id=mix></div><div id=clamp></div><div id=max></div>"
        "<div id=bad1></div><div id=bad2></div><div id=bad3></div><div id=bad4></div>";
    CHECK(page.load(html));
    page.paint();
    box(0, 200, RGB(255, 0, 0));     // 50dvw at 400px
    box(1, 200, RGB(0, 255, 0));     // 50vw
    box(2, 100, RGB(0, 0, 255));     // 25svw
    box(3, 100, RGB(255, 0, 255));   // 25lvw
    box(4, 100, RGB(0, 255, 255));   // 25dvi == 25vw
    box(5, 40, RGB(255, 255, 0));    // 20svb == 20vh (200px tall)
    box(6, 40, RGB(0, 0, 128));      // 20lvb
    box(7, 40, RGB(0, 128, 0));      // 20dvb
    box(8, 50, RGB(128, 0, 0));      // 25dvmin
    box(9, 100, RGB(0, 128, 128));   // 25dvmax
    box(10, 100, RGB(128, 128, 0));  // 50svh
    box(11, 100, RGB(128, 0, 128));  // 50lvh
    box(12, 100, RGB(255, 128, 0));  // 50dvh
    box(13, 140, RGB(64, 64, 64));   // 25% + 10dvw
    box(14, 90, RGB(192, 64, 64));   // clamp(60px, 25dvw, 90px)
    box(15, 100, RGB(64, 192, 64));  // max(25dvw, 50px)
    box(16, 40, RGB(10, 10, 10));    // invalid 50dfoo rejected
    box(17, 40, RGB(20, 20, 20));    // invalid calc unit rejected
    box(18, 40, RGB(30, 30, 30));    // squared length rejected
    box(19, 40, RGB(40, 40, 40));    // invalid min unit and abs arity rejected

    page.resize(240, 200);
    page.paint();
    box(0, 120, RGB(255, 0, 0));     // 50dvw at 240px
    box(1, 120, RGB(0, 255, 0));     // 50vw
    box(2, 60, RGB(0, 0, 255));      // 25svw
    box(3, 60, RGB(255, 0, 255));    // 25lvw
    box(4, 60, RGB(0, 255, 255));    // 25dvi
    box(5, 40, RGB(255, 255, 0));    // 20svb
    box(6, 40, RGB(0, 0, 128));      // 20lvb
    box(7, 40, RGB(0, 128, 0));      // 20dvb
    box(8, 50, RGB(128, 0, 0));      // 25dvmin
    box(9, 60, RGB(0, 128, 128));    // 25dvmax
    box(10, 100, RGB(128, 128, 0));  // 50svh
    box(11, 100, RGB(128, 0, 128));  // 50lvh
    box(12, 100, RGB(255, 128, 0));  // 50dvh
    box(13, 84, RGB(64, 64, 64));    // 25% + 10dvw
    box(14, 60, RGB(192, 64, 64));   // clamp(60px, 25dvw, 90px)
    box(15, 60, RGB(64, 192, 64));   // max(25dvw, 50px)
    box(16, 40, RGB(10, 10, 10));
    box(17, 40, RGB(20, 20, 20));
    box(18, 40, RGB(30, 30, 30));
    box(19, 40, RGB(40, 40, 40));
}

