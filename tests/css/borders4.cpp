#include "fixture.h"
#include <cstdio>
#include <string>

namespace {

constexpr COLORREF kRed   = RGB(255, 0, 0);
constexpr COLORREF kWhite = RGB(255, 255, 255);

void expect_pixel(const CssPage& page, int x, int y, COLORREF color)
{
    const COLORREF got = page.pixel(x, y);
    if(got != color)
    {
        std::printf("  pixel(%d,%d): got %06lx expected %06lx\n", x, y, got, color);
    }
    CHECK(got == color);
}

// Each box is 80x60 at (0, row * 60). Background is red on white.
std::string boxes(const std::string& rules)
{
    return "<style>body{margin:0}div{width:80px;height:60px;background:red}" + rules + "</style>" +
           "<div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div>";
}

// Corner offsets: 0 = top-left, 1 = top-right, 2 = bottom-left, 3 = bottom-right.
// dx/dy are pixel distances from the box edges.
void corner(const CssPage& page, int row, int which, int dx, int dy, COLORREF color)
{
    const int x = (which == 1 || which == 3) ? 79 - dx : dx;
    const int y = row * 60 + ((which == 2 || which == 3) ? 59 - dy : dy);
    expect_pixel(page, x, y, color);
}

} // namespace

CSS_TEST(borders4) {
    const auto query = css_script(R"JS(
        const s = document.body.style;
        s.borderTopRadius = '18px 20px / 12px';
        s.borderTopRadius = '3px /';
        document.title = [s.borderTopRadius, 'borderLeftRadius' in s,
                          CSS.supports('(border-right-radius: 10%)'),
                          CSS.supports('border-bottom-radius', '-1px')].join('/');
    )JS");
    CHECK(query.title == "18px 20px / 12px/true/true/false");
    // Single value: both corners of the top side, both axes.
    {
        CssPage page;
        CHECK(page.load(boxes("#a{border-top-radius:20px}")));
        page.paint();
        corner(page, 0, 0, 3, 3, kWhite);
        corner(page, 0, 1, 3, 3, kWhite);
        corner(page, 0, 2, 3, 3, kRed);
        corner(page, 0, 3, 3, 3, kRed);
        expect_pixel(page, 40, 30, kRed);
    }

    // Two values: spec order is TL TR (top), TR BR (right), BL BR (bottom), TL BL (left).
    {
        CssPage page;
        CHECK(page.load(boxes(
            "#a{border-top-radius:30px 10px}"
            "#b{border-right-radius:30px 10px}"
            "#c{border-bottom-radius:30px 10px}"
            "#d{border-left-radius:30px 10px}")));
        page.paint();

        // top: TL=30 (12px in is still clipped), TR=10 (12px in is square).
        corner(page, 0, 0, 12, 2, kWhite);
        corner(page, 0, 0, 16, 16, kRed);
        corner(page, 0, 1, 12, 2, kRed);
        corner(page, 0, 2, 3, 3, kRed);
        corner(page, 0, 3, 3, 3, kRed);

        // right: TR=30, BR=10.
        corner(page, 1, 1, 12, 2, kWhite);
        corner(page, 1, 1, 16, 16, kRed);
        corner(page, 1, 3, 12, 2, kRed);
        corner(page, 1, 0, 3, 3, kRed);
        corner(page, 1, 2, 3, 3, kRed);

        // bottom: BL=30, BR=10 (bottom-left first per spec).
        corner(page, 2, 2, 12, 2, kWhite);
        corner(page, 2, 2, 16, 16, kRed);
        corner(page, 2, 3, 12, 2, kRed);
        corner(page, 2, 0, 3, 3, kRed);
        corner(page, 2, 1, 3, 3, kRed);

        // left: TL=30, BL=10 (top-left first per spec).
        corner(page, 3, 0, 12, 2, kWhite);
        corner(page, 3, 0, 16, 16, kRed);
        corner(page, 3, 2, 12, 2, kRed);
        corner(page, 3, 1, 3, 3, kRed);
        corner(page, 3, 3, 3, 3, kRed);
    }

    // Elliptical slash: horizontal and vertical radii differ.
    {
        CssPage page;
        CHECK(page.load(boxes(
            "#a{border-top-radius:30px / 10px}"
            "#b{border-top-radius:30px 10px / 10px 30px}"
            "#c{border-top-radius:50% / 25%}")));
        page.paint();

        // a: TL/TR = (30,10): wide horizontally, shallow vertically.
        corner(page, 0, 0, 8, 2, kWhite);
        corner(page, 0, 0, 16, 2, kRed);
        corner(page, 0, 0, 2, 4, kWhite);
        corner(page, 0, 0, 2, 8, kRed);
        corner(page, 0, 1, 8, 2, kWhite);
        corner(page, 0, 1, 16, 2, kRed);
        corner(page, 0, 1, 2, 8, kRed);
        corner(page, 0, 2, 3, 3, kRed);

        // b: TL=(30,10), TR=(10,30).
        corner(page, 1, 0, 8, 2, kWhite);
        corner(page, 1, 0, 16, 2, kRed);
        corner(page, 1, 0, 2, 8, kRed);
        corner(page, 1, 1, 8, 2, kRed);
        corner(page, 1, 1, 4, 4, kWhite);
        corner(page, 1, 1, 4, 8, kRed);

        // c: percentages resolve against the 80x60 border box => (40,15).
        corner(page, 2, 0, 2, 8, kWhite);
        corner(page, 2, 0, 2, 12, kRed);
        corner(page, 2, 1, 2, 8, kWhite);
        corner(page, 2, 1, 2, 12, kRed);
        corner(page, 2, 2, 3, 3, kRed);
    }

    // Longhand precedence: order and !important.
    {
        CssPage page;
        CHECK(page.load(boxes(
            "#a{border-top-radius:30px;border-top-left-radius:5px}"
            "#b{border-top-left-radius:5px;border-top-radius:30px}"
            "#c{border-top-left-radius:5px !important;border-top-radius:30px}"
            "#d{border-radius:30px;border-bottom-radius:5px}")));
        page.paint();

        // a: later longhand wins for TL.
        corner(page, 0, 0, 8, 2, kRed);
        corner(page, 0, 1, 12, 2, kWhite);
        // b: later shorthand wins for TL.
        corner(page, 1, 0, 12, 2, kWhite);
        corner(page, 1, 1, 12, 2, kWhite);
        // c: !important longhand beats shorthand.
        corner(page, 2, 0, 8, 2, kRed);
        corner(page, 2, 1, 12, 2, kWhite);
        // d: bottom side shorthand narrows radius from border-radius.
        corner(page, 3, 0, 12, 2, kWhite);
        corner(page, 3, 2, 8, 2, kRed);
        corner(page, 3, 3, 8, 2, kRed);
    }

    // CSS-wide inherit expands to both corner longhands.
    {
        CssPage page;
        CHECK(page.load("<style>body{margin:0}div{width:80px;height:60px;background:red}"
                        "#parent{border-top-radius:30px}#child{border-top-radius:inherit}</style>"
                        "<div id=parent><div id=child></div></div>"));
        page.paint();
        corner(page, 0, 0, 12, 2, kWhite);
        corner(page, 0, 1, 12, 2, kWhite);
        corner(page, 0, 2, 3, 3, kRed);
    }

    // Negative values and malformed lists are ignored as invalid declarations.
    {
        CssPage page;
        CHECK(page.load(boxes(
            "#a{border-top-radius:-10px}"
            "#b{border-top-radius:10px -5px}"
            "#c{border-top-radius:10px 20px 30px}"
            "#d{border-top-radius:10px / 20px / 30px}"
            "#e{border-right-radius:-20%}")));
        page.paint();
        for(int row = 0; row < 5; ++row)
        {
            corner(page, row, 0, 3, 3, kRed);
            corner(page, row, 1, 3, 3, kRed);
        }
    }
    {
        CssPage page;
        CHECK(page.load(boxes(
            "#a{border-top-radius:/ 10px}"
            "#b{border-top-radius:10px /}"
            "#c{border-top-radius:10px, 20px}"
            "#d{border-top-radius:auto}"
            "#e{border-top-radius:20px;border-top-radius:10px / -5px}")));
        page.paint();
        for(int row = 0; row < 4; ++row)
        {
            corner(page, row, 0, 3, 3, kRed);
            corner(page, row, 1, 3, 3, kRed);
        }
        // An invalid later declaration must not clear the earlier valid 20px one.
        corner(page, 4, 0, 8, 2, kWhite);
        corner(page, 4, 1, 8, 2, kWhite);
        corner(page, 4, 2, 3, 3, kRed);
    }
}
