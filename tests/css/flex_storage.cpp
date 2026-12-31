#include "fixture.h"

CSS_TEST(flex_storage) {
    CssPage page;
    constexpr COLORREF white = RGB(255,255,255), red = RGB(255,0,0), blue = RGB(0,0,255);
    // Enable gap painting only after layout, and rewrap the same children
    // repeatedly so a previous pass cannot supply the current gap positions.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white}
        div{display:flex;flex-wrap:wrap;width:50px;height:50px;gap:10px}
        @media (max-width:400px){div{width:80px}}
        i{width:20px;height:20px}
        div:hover{column-rule:4px solid red;row-rule:4px solid blue;rule-break:intersection}
    </style><div><i data-sbl=1 style="order:1"></i><i></i><i></i><i></i></div>)HTML");
    for (int width : {420, 380, 420}) {
        page.resize(width, 160);
        page.paint();
        const auto last = page.reader.layout_box(1);
        CHECK(last.present && last.bounds[0] == (width > 400 ? 30 : 0) && last.bounds[1] == 30);
        CHECK(page.pixel(25,10) == white && page.pixel(10,25) == white);
        page.reader.mouse(WM_MOUSEMOVE, 10, 10);
        page.paint();
        CHECK(page.reader.layout_box(1).bounds == last.bounds);
        CHECK(page.pixel(25,10) == red && page.pixel(10,25) == blue);
        CHECK(page.pixel(25,25) == white);
        CHECK(page.pixel(25,40) == (width > 400 ? red : white));
        CHECK(page.pixel(55,10) == (width > 400 ? white : red));
        page.reader.mouse(WM_MOUSELEAVE, 0, 0);
        page.paint();
        CHECK(page.pixel(25,10) == white && page.pixel(10,25) == white);
    }

    // In reverse flow the first rule color belongs to the rightmost gap.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}div{display:flex;flex-direction:row-reverse;width:80px;gap:10px;
            column-rule:4px solid red, 4px solid blue}i{width:20px;height:20px}
    </style><div><i></i><i></i><i></i></div>)HTML");
    page.paint();
    CHECK(page.pixel(25,10) == blue && page.pixel(55,10) == red);
}
