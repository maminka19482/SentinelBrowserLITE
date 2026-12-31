#include "fixture.h"

CSS_TEST(values3) {
    CssPage page;
    auto box = [&](int row, int expected, COLORREF color) {
        const int y = row * 10 + 5;
        CHECK(expected > 1);
        CHECK(page.pixel(expected - 1, y) == color);
        CHECK(page.pixel(expected, y) != color);
    };

    // 1Q = 1/4mm, so 101.6Q = 25.4mm = 1in (96 CSS px at 96 CSS px/in).
    HDC screen = GetDC(nullptr);
    CHECK(screen);
    const int dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(nullptr, screen);
    CHECK(dpi > 0);
    const int inch = dpi;
    const int half = inch / 2;

    page.resize(400, 200);
    const std::string html =
        "<style>body{margin:0}div{height:10px}"
        "#upper{width:101.6Q;background:rgb(255,0,0)}"
        "#lower{width:101.6q;background:rgb(0,255,0)}"
        "#half{width:50.8Q;background:rgb(0,0,255)}"
        "#calc_upper{width:calc(101.6Q);background:rgb(255,0,255)}"
        "#calc_lower{width:calc(101.6q + 0px);background:rgb(0,255,255)}"
        "#calc_sum{width:calc(50.8Q + 50.8q);background:rgb(255,255,0)}"
        "#pad{width:0;padding-left:101.6Q;background:rgb(0,0,128)}"
        "#bad1{width:40px;width:101.6qq;background:rgb(10,10,10)}"
        "#bad2{width:40px;width:calc(101.6Q + 1qq);background:rgb(20,20,20)}"
        "#bad3{width:40px;width:calc(101.6Q * 101.6q);background:rgb(30,30,30)}"
        "#tiny{width:calc(0.00004Q * 1500000);background:rgb(45,45,45)}"
        "</style>"
        "<div id=upper></div><div id=lower></div><div id=half></div>"
        "<div id=calc_upper></div><div id=calc_lower></div><div id=calc_sum></div>"
        "<div id=pad></div><div id=bad1></div><div id=bad2></div><div id=bad3></div>"
        "<div id=tiny></div>";
    CHECK(page.load(html));
    page.paint();
    box(0, inch, RGB(255, 0, 0));    // 101.6Q == 1in == 96px at 96dpi
    box(1, inch, RGB(0, 255, 0));    // 101.6q is case-insensitive
    box(2, half, RGB(0, 0, 255));    // 50.8Q == 0.5in
    box(3, inch, RGB(255, 0, 255));  // calc(101.6Q)
    box(4, inch, RGB(0, 255, 255));  // calc(101.6q + 0px)
    box(5, inch, RGB(255, 255, 0));  // calc(50.8Q + 50.8q)
    box(6, inch, RGB(0, 0, 128));    // padding-left:101.6Q
    box(7, 40, RGB(10, 10, 10));     // invalid 101.6qq rejected
    box(8, 40, RGB(20, 20, 20));     // invalid calc unit rejected
    box(9, 40, RGB(30, 30, 30));     // squared length rejected
    CHECK(page.pixel(40, 105) == RGB(45, 45, 45)); // Preserve subpixel operands before multiplication.
}
