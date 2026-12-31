#include "fixture.h"
#include <string>
#include <tuple>

namespace {

constexpr COLORREF kRed   = RGB(255, 0, 0);
constexpr COLORREF kGreen = RGB(0, 200, 0);

sbl::Raster solid_raster(unsigned w, unsigned h, unsigned char r, unsigned char g, unsigned char b)
{
    sbl::Raster out;
    out.width = out.original_width = w;
    out.height = out.original_height = h;
    out.pixels.assign(static_cast<std::size_t>(w) * h * 4, 0);
    for(unsigned i = 0; i < w * h; ++i)
    {
        out.pixels[i * 4 + 0] = b;
        out.pixels[i * 4 + 1] = g;
        out.pixels[i * 4 + 2] = r;
        out.pixels[i * 4 + 3] = 255;
    }
    return out;
}

int first_color_in_row(const CssPage& page, int y, COLORREF color)
{
    for(int x = 0; x < 100; ++x)
        if(page.pixel(x, y) == color)
            return x;
    return -1;
}

int first_color_in_col(const CssPage& page, int x, COLORREF color)
{
    for(int y = 0; y < 100; ++y)
        if(page.pixel(x, y) == color)
            return y;
    return -1;
}

void add_images(CssPage& page)
{
    page.data.images["mark.png"]  = solid_raster(20, 20, 255, 0, 0);
    page.data.images["mark2.png"] = solid_raster(20, 20, 0, 200, 0);
}

struct Axes {
    std::string x, y;
};

void expect_position(const std::string& label, Axes axes, int ex, int ey)
{
    CssPage page;
    add_images(page);
    page.load("<style>body{margin:0}</style>"
              "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
              "background-position-x:" + axes.x + ";background-position-y:" + axes.y + "'></div>");
    page.paint();
    if(ex >= 0 && ex + 20 <= 100 && ey >= 0 && ey + 20 <= 100)
    {
        const int left = first_color_in_row(page, ey + 10, kRed);
        const int top  = first_color_in_col(page, ex + 10, kRed);
        if(left != ex || top != ey)
            std::printf("  %s (%s / %s): expected (%d,%d), got (%d,%d)\n", label.c_str(), axes.x.c_str(),
                        axes.y.c_str(), ex, ey, left, top);
        CHECK(left == ex);
        CHECK(top == ey);
        CHECK(page.pixel(ex + 1, ey + 1) == kRed);
        CHECK(page.pixel(ex + 18, ey + 18) == kRed);
        if(ex > 0)
            CHECK(page.pixel(ex - 1, ey + 10) != kRed);
        if(ey > 0)
            CHECK(page.pixel(ex + 10, ey - 1) != kRed);
        if(ex + 20 < 100)
            CHECK(page.pixel(ex + 20, ey + 10) != kRed);
        if(ey + 20 < 100)
            CHECK(page.pixel(ex + 10, ey + 20) != kRed);
    } else
    {
        for(int y = 0; y < 100; ++y)
            CHECK(first_color_in_row(page, y, kRed) == -1);
    }
}

} // namespace

CSS_TEST(backgrounds4)
{
    // Logical longhands follow the element direction and participate in the
    // same cascade as physical positions, including later shorthand resets.
    for(const auto& [decl, left, top] : std::initializer_list<std::tuple<std::string,int,int>>{
        {"background-position:bottom 10px right 20px",60,70},
        {"background-position:bottom 10px right",80,70},
        {"background-position:top right 10px",70,0},
        {"background-position:center right 10%",72,40},
        {"background-position:left 5px center",5,40},
        {"background-position-inline:end 10px;background-position-block:end 25%",70,60},
        {"direction:rtl;background-position-inline:10px;background-position-block:start 12px",70,12},
        {"direction:rtl;background-position-inline:end 10px;background-position-block:center",10,40},
        {"background-position-inline:end;background-position:5px 10px",5,10},
        {"background-position:5px 10px;background-position-inline:end",80,10},
        {"background-position-inline:end!important;background-position:5px 10px",80,10},
        {"--edge:end 15px;background-position-inline:var(--edge);background-position-block:end",65,80},
        {"background-position:17px 19px;background-position:top 1px bottom 4px",17,19},
        {"background-position:17px 19px;background-position-inline:left 20px",17,19}
    }) {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style><div style='width:100px;height:100px;"
                  "background:url(mark.png) no-repeat;" + decl + "'></div>");
        page.paint();
        const auto x = first_color_in_row(page, top+8, kRed);
        const auto y = first_color_in_col(page, left+8, kRed);
        if(x != left || y != top) std::fprintf(stderr,"%s expected (%d,%d), got (%d,%d)\n",decl.c_str(),left,top,x,y);
        CHECK(x == left && y == top);
    }
    {
        CssPage page;
        add_images(page);
        page.load(R"HTML(<style>body{margin:0;background:white}div{width:100px;height:100px;background:red;
            mask:url(mark.png) bottom 10px right 20px / 20px 20px no-repeat}</style><div></div>)HTML");
        page.paint();
        CHECK(first_color_in_row(page,75,kRed)==60 && first_color_in_col(page,65,kRed)==70);
    }
    // Keywords and percentages on independent axes.
    expect_position("left/top", {"left", "top"}, 0, 0);
    expect_position("right/bottom", {"right", "bottom"}, 80, 80);
    expect_position("center/center", {"center", "center"}, 40, 40);
    expect_position("50%/50%", {"50%", "50%"}, 40, 40);
    expect_position("10%/20%", {"10%", "20%"}, 8, 16);
    expect_position("40%/0%", {"40%", "0%"}, 32, 0);
    expect_position("0px/30px", {"0px", "30px"}, 0, 30);
    expect_position("30px/0px", {"30px", "0px"}, 30, 0);

    // calc() on either axis, including em conversion and mixed length+percentage.
    expect_position("calc(20px)/calc(10px)", {"calc(20px)", "calc(10px)"}, 20, 10);
    expect_position("calc(20px + 1em)", {"calc(20px + 1em)", "calc(50% - 10px)"}, 36, 30);
    expect_position("calc(20px / 2)", {"calc(20px / 2)", "calc(20px / 2)"}, 10, 10);
    expect_position("calc(20px + 50%)", {"calc(20px + 50%)", "calc(50% + 10px)"}, 60, 50);
    expect_position("negative calc", {"calc(-50%)", "calc(-20px)"}, -40, -20);

    // Edge-relative offsets along a single axis.
    expect_position("left 20px / top 20px", {"left 20px", "top 20px"}, 20, 20);
    expect_position("right 20px / bottom 20px", {"right 20px", "bottom 20px"}, 60, 60);
    expect_position("right -50px / bottom -20px", {"right -50px", "bottom -20px"}, 130, 100);
    expect_position("left -50px / top -20px", {"left -50px", "top -20px"}, -50, -20);
    expect_position("left 0% / top 0%", {"left 0%", "top 0%"}, 0, 0);
    expect_position("right 0% / bottom 0%", {"right 0%", "bottom 0%"}, 80, 80);
    expect_position("unitless zero", {"right 0", "bottom 0"}, 80, 80);
    expect_position("percentage offset", {"right 25%", "bottom 50%"}, 60, 40);
    expect_position("nested calc", {"right calc(10% + 2px)", "bottom calc(1em + 4px)"}, 70, 60);

    // Multiple layers use one position per comma-separated layer on each axis.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;"
                  "background-image:url(mark.png),url(mark2.png);"
                  "background-repeat:no-repeat,no-repeat;"
                  "background-position-x:left,right;"
                  "background-position-y:bottom,top'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 90, kRed) == 0);
        CHECK(first_color_in_col(page, 10, kRed) == 80);
        CHECK(first_color_in_row(page, 10, kGreen) == 80);
        CHECK(first_color_in_col(page, 90, kGreen) == 0);
        CHECK(page.pixel(10, 90) == kRed);
        CHECK(page.pixel(90, 10) == kGreen);
        CHECK(page.pixel(10, 10) != kRed);
    }

    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;"
                  "background-image:url(mark.png),url(mark2.png);"
                  "background-repeat:no-repeat,no-repeat;"
                  "background-position-x:10%,20%,40%;"
                  "background-position-y:0%,10%,20%,30%'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 10, kRed) == 8);
        CHECK(first_color_in_col(page, 18, kRed) == 0);
        CHECK(first_color_in_row(page, 24, kGreen) == 16);
        CHECK(first_color_in_col(page, 32, kGreen) == 8);
    }

    // Independent cascade: later declarations on one axis keep the other axis,
    // and the position shorthand resets both axes when parsed.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background-position:right bottom}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position:inherit;background-position-y:unset'></div>");
        page.paint();
        CHECK(page.pixel(90, 10) == kRed);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position:20px 30px;background-position-x:right'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 40, kRed) == 80);
        CHECK(first_color_in_col(page, 90, kRed) == 30);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position-x:left;background-position-x:right;"
                  "background-position-y:bottom;background-position-y:top'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 10, kRed) == 80);
        CHECK(first_color_in_col(page, 90, kRed) == 0);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position-x:right !important;background-position-x:left;"
                  "background-position-y:bottom;background-position-y:top'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 10, kRed) == 80);
        CHECK(first_color_in_col(page, 90, kRed) == 0);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position-x:right;background-position-y:bottom;"
                  "background-position:10px 20px'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 30, kRed) == 10);
        CHECK(first_color_in_col(page, 20, kRed) == 20);
    }

    // Invalid values are ignored: whole-list atomic parse preserves the fallback.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position-x:30px;background-position-x:top;"
                  "background-position-y:30px;background-position-y:left'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 40, kRed) == 30);
        CHECK(first_color_in_col(page, 40, kRed) == 30);
        CHECK(page.pixel(31, 31) == kRed);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;"
                  "background-image:url(mark.png),url(mark2.png);"
                  "background-repeat:no-repeat,no-repeat;"
                  "background-position-x:10px,60px;"
                  "background-position-y:10px,60px;"
                  "background-position-x:20px,bogus;"
                  "background-position-y:20px,bogus'></div>");
        page.paint();
        CHECK(first_color_in_row(page, 15, kRed) == 10);
        CHECK(first_color_in_col(page, 15, kRed) == 10);
        CHECK(first_color_in_row(page, 65, kGreen) == 60);
        CHECK(first_color_in_col(page, 65, kGreen) == 60);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0}</style>"
                  "<div style='width:100px;height:100px;background-image:url(mark.png);background-repeat:no-repeat;"
                  "background-position-x:right 20px 30px;"
                  "background-position-y:bottom 20px 30px'></div>");
        page.paint();
        CHECK(page.pixel(10, 10) == kRed);
    }
}
