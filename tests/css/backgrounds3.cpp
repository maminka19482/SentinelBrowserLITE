#include "fixture.h"
#include <string>

namespace {

constexpr COLORREF kWhite = RGB(255, 255, 255);
constexpr COLORREF kTL    = RGB(255, 0, 0);
constexpr COLORREF kTR    = RGB(0, 200, 0);
constexpr COLORREF kBL    = RGB(0, 0, 255);
constexpr COLORREF kBR    = RGB(255, 220, 0);
constexpr COLORREF kGreen = RGB(0, 200, 0);

// A 20x10 asymmetric tile: each quadrant has a distinct color so horizontal
// and vertical repetition can be told apart from a single pixel probe.
sbl::Raster quad_raster()
{
    sbl::Raster out;
    out.width = out.original_width = 20;
    out.height = out.original_height = 10;
    out.pixels.assign(20 * 10 * 4, 0);
    for(unsigned y = 0; y < 10; ++y)
    {
        for(unsigned x = 0; x < 20; ++x)
        {
            const COLORREF c = x < 10 ? (y < 5 ? kTL : kBL) : (y < 5 ? kTR : kBR);
            const std::size_t i = (static_cast<std::size_t>(y) * 20 + x) * 4;
            out.pixels[i + 0] = GetBValue(c);
            out.pixels[i + 1] = GetGValue(c);
            out.pixels[i + 2] = GetRValue(c);
            out.pixels[i + 3] = 255;
        }
    }
    return out;
}

sbl::Raster solid_raster(unsigned w, unsigned h, COLORREF c)
{
    sbl::Raster out;
    out.width = out.original_width = w;
    out.height = out.original_height = h;
    out.pixels.assign(static_cast<std::size_t>(w) * h * 4, 0);
    for(unsigned i = 0; i < w * h; ++i)
    {
        out.pixels[i * 4 + 0] = GetBValue(c);
        out.pixels[i * 4 + 1] = GetGValue(c);
        out.pixels[i * 4 + 2] = GetRValue(c);
        out.pixels[i * 4 + 3] = 255;
    }
    return out;
}

void add_images(CssPage& page)
{
    page.data.images["quad.png"]  = quad_raster();
    page.data.images["mark.png"]  = solid_raster(20, 20, kTL);
    page.data.images["mark2.png"] = solid_raster(20, 20, kGreen);
}

// Verifies tiling on both axes for a single-layer declaration using the
// asymmetric quad tile. Expects true/false for horizontal and vertical repeat.
void expect_axes(const std::string& decl, bool repeat_x, bool repeat_y)
{
    CssPage page;
    add_images(page);
    page.load("<style>body{margin:0;background:white}</style>"
              "<div style='width:60px;height:40px;background-image:url(quad.png);" + decl + "'></div>");
    page.paint();

    // First tile quadrant colors.
    CHECK(page.pixel(5, 2) == kTL);
    CHECK(page.pixel(15, 2) == kTR);
    CHECK(page.pixel(5, 7) == kBL);
    CHECK(page.pixel(15, 7) == kBR);

    // Horizontal repeat is visible in the second horizontal tile (x=20..39).
    CHECK(page.pixel(25, 2) == (repeat_x ? kTL : kWhite));
    CHECK(page.pixel(35, 7) == (repeat_x ? kBR : kWhite));
    CHECK(page.pixel(45, 2) == (repeat_x ? kTL : kWhite));

    // Vertical repeat is visible in the second vertical tile (y=10..19).
    CHECK(page.pixel(5, 12) == (repeat_y ? kTL : kWhite));
    CHECK(page.pixel(15, 17) == (repeat_y ? kBR : kWhite));
    CHECK(page.pixel(5, 32) == (repeat_y ? kTL : kWhite));

    // The diagonally repeated tile probes both axes at once.
    CHECK(page.pixel(25, 12) == (repeat_x && repeat_y ? kTL : kWhite));
}

void tile_spacing()
{
    CssPage page;
    add_images(page);
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white}
        div{width:53px;height:35px;background:url(quad.png) 13px 6px space}
        #b{width:33px;background:linear-gradient(red,red) right bottom / 20px 10px space no-repeat}
        #c{background:linear-gradient(red,red) 10px 10px / 20px 10px space;transform:translateX(25px)}
        #d{background:red;mask:url(mark.png) center / 20px 10px space}
        #e{background:red;mask:linear-gradient(black,black) center / 20px 10px space no-repeat}
        #f{background-size:0 10px;background-repeat:round}
        </style><div></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div><div id=f></div>)HTML");
    page.paint();
    // Two columns at 0 and 33, three rows at 0, 12.5 and 25. No gap at either edge.
    CHECK(page.pixel(0,0)==kTL && page.pixel(52,34)==kBR && page.pixel(34,14)==kTL);
    CHECK(page.pixel(20,2)==kWhite && page.pixel(32,26)==kWhite && page.pixel(50,11)==kWhite);
    // One tile fits, so space honors the requested position.
    CHECK(page.pixel(0,65)==kWhite && page.pixel(12,67)==kWhite && page.pixel(13,60)==kTL);
    CHECK(page.pixel(32,69)==kTL && page.pixel(32,59)==kWhite);
    for(const int x : {0, 12, 19, 20, 29, 32, 33, 52}) {
        const bool col = x < 20 || x >= 33;
        for(int y : {1,9,11,14,21,23,27,34}) {
            const bool row = y < 10 || (y >= 12 && y < 22) || y >= 25;
            const auto color = col && row ? kTL : kWhite;
            CHECK(page.pixel(x+25,y+70) == color);
            CHECK(page.pixel(x,y+105) == color);
            CHECK(page.pixel(x,y+140) == (col && y >= 12 && y < 22 ? kTL : kWhite));
            CHECK(page.pixel(x,y+175) == kWhite);
        }
    }
}

void tile_rounding()
{
    CssPage page;
    add_images(page);
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white}
        div{width:94px;height:32px;background:url(quad.png) 0 0 / 28px auto round no-repeat}
        #b{background-size:28px 10px}
        #c{background:linear-gradient(to right,red 50%,blue 50%) 0 0 / 28px 14px round round}
        #d{background:red;mask-image:linear-gradient(to right,black 50%,transparent 50%);mask-size:28px 14px;mask-repeat:round round}
        #e{background-size:28px 14px;background-repeat:round round;transform:translateX(8px)}
        </style><div></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div>)HTML");
    page.paint();
    for(int x = 0; x < 94; ++x) {
        // 94 / 3 pixels per tile, preserving the phase all the way to the last column.
        const bool left = ((2*x+1)*3 % 188) < 94;
        CHECK(page.pixel(x,2)==(left ? kTL : kTR));
        CHECK(page.pixel(x,14)==(left ? kBL : kBR));
        CHECK(page.pixel(x,16)==kWhite && page.pixel(x,42)==kWhite);
        CHECK(page.pixel(x,69)==(left ? kTL : kBL));
        CHECK(page.pixel(x,106)==(left ? kTL : kWhite));
        CHECK(page.pixel(x+8,143)==(left ? kBL : kBR));
        CHECK(page.pixel(x+8,144)==(left ? kTL : kTR));
    }
}

void attachment()
{
    CssPage page;
    add_images(page);
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white;height:750px}
        div{width:85px;height:60px;overflow:auto;background:url(mark.png) no-repeat local}
        section{height:120px}
        aside{height:100px;width:100px;background:url(mark.png) 20px 80px fixed no-repeat}
        </style><div data-sbl=1><section></section></div><aside></aside>)HTML");
    page.paint();
    CHECK(page.pixel(10,10)==kTL && page.pixel(25,85)==kTL && page.pixel(25,145)==kWhite);
    CHECK(page.reader.scroll_element(1,0,24));
    page.paint();
    CHECK(page.pixel(10,10)==kWhite);
    CHECK(page.reader.scroll_element(0,0,30));
    page.paint();
    CHECK(page.pixel(25,85)==kTL && page.pixel(25,55)==kWhite);
}

} // namespace

CSS_TEST(backgrounds3)
{
    tile_spacing();
    tile_rounding();
    attachment();
    // Two-axis repeat/no-repeat pairs in background-repeat.
    expect_axes("background-repeat:repeat repeat", true, true);
    expect_axes("background-repeat:repeat no-repeat", true, false);
    expect_axes("background-repeat:no-repeat repeat", false, true);
    expect_axes("background-repeat:no-repeat no-repeat", false, false);

    // Single-value shorthand equivalents and the inherited default.
    expect_axes("background-repeat:repeat", true, true);
    expect_axes("background-repeat:repeat-x", true, false);
    expect_axes("background-repeat:repeat-y", false, true);
    expect_axes("", true, true);

    // Two-axis pairs in the background shorthand.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;background:url(quad.png) repeat no-repeat'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kTL);
        CHECK(page.pixel(5, 12) == kWhite);
        CHECK(page.pixel(25, 12) == kWhite);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;background:url(quad.png) no-repeat repeat'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kWhite);
        CHECK(page.pixel(5, 12) == kTL);
        CHECK(page.pixel(25, 12) == kWhite);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;background:url(quad.png) no-repeat no-repeat'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kWhite);
        CHECK(page.pixel(5, 12) == kWhite);
        CHECK(page.pixel(5, 2) == kTL);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;background:url(quad.png) repeat repeat'></div>");
        page.paint();
        CHECK(page.pixel(25, 12) == kTL);
    }
    // The second repeat keyword must not consume following shorthand components.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;background:url(quad.png) repeat no-repeat content-box'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kTL);
        CHECK(page.pixel(5, 12) == kWhite);
    }

    // Multiple layers: per-layer two-axis values in background-repeat.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;"
                  "background-image:url(quad.png),url(mark2.png);"
                  "background-repeat:no-repeat repeat,repeat no-repeat'></div>");
        page.paint();
        // Top layer (mark2) repeats horizontally at row 2; the quad behind it repeats vertically.
        CHECK(page.pixel(25, 2) == kGreen);
        CHECK(page.pixel(25, 12) == kGreen);
        CHECK(page.pixel(5, 12) == kTL);
        CHECK(page.pixel(15, 17) == kBR);
        CHECK(page.pixel(5, 2) == kTL);
    }
    // Multiple layers in the background shorthand with mixed single/double repeat styles.
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;"
                  "background:url(mark2.png) repeat no-repeat,url(quad.png) no-repeat repeat'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kGreen);
        CHECK(page.pixel(25, 12) == kGreen);
        CHECK(page.pixel(5, 2) == kGreen);
        CHECK(page.pixel(5, 22) == kTL);
        CHECK(page.pixel(15, 27) == kBR);
        CHECK(page.pixel(25, 22) == kWhite);
    }

    // Atomic rejection of malformed pairs and lists: the earlier valid declaration survives.
    expect_axes("background-repeat:repeat no-repeat;background-repeat:repeat-x repeat-y", true, false);
    expect_axes("background-repeat:repeat repeat;background-repeat:no-repeat repeat repeat", true, true);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:repeat space", true, true);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:round round", true, true);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:space round repeat", true, false);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:round repeat-x", true, false);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:repeat,bogus", true, false);
    expect_axes("background-repeat:repeat no-repeat;background-repeat:repeat no-repeat,space no-repeat", true, false);
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;"
                  "background-image:url(quad.png);"
                  "background-repeat:repeat no-repeat;"
                  "background-repeat:repeat no-repeat,repeat round'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kTL);
        CHECK(page.pixel(5, 12) == kWhite);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;"
                  "background:url(quad.png) repeat no-repeat;"
                  "background:url(quad.png) repeat space space'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kTL);
        CHECK(page.pixel(5, 12) == kWhite);
    }
    {
        CssPage page;
        add_images(page);
        page.load("<style>body{margin:0;background:white}</style>"
                  "<div style='width:60px;height:40px;"
                  "background:url(mark2.png) repeat no-repeat,url(quad.png) no-repeat repeat;"
                  "background:url(quad.png) no-repeat round,url(mark2.png) repeat no-repeat round'></div>");
        page.paint();
        CHECK(page.pixel(25, 2) == kGreen);
        CHECK(page.pixel(25, 12) == kGreen);
        CHECK(page.pixel(5, 12) == kGreen);
        CHECK(page.pixel(5, 22) == kTL);
        CHECK(page.pixel(15, 27) == kBR);
        CHECK(page.pixel(25, 22) == kWhite);
    }

    // The CSSOM and the shorthand parser share the same repeat grammar.
    {
        auto update = css_script(
            "var s=document.createElement('div').style;"
            "var good=CSS.supports('background-repeat','repeat no-repeat') && "
            "CSS.supports('background-repeat','no-repeat repeat') && "
            "CSS.supports('background','url(foo.png) repeat no-repeat') && "
            "CSS.supports('background-repeat','space') && "
            "CSS.supports('background-repeat','repeat round') && "
            "CSS.supports('background-repeat','round repeat') && "
            "CSS.supports('mask-repeat','space no-repeat, round repeat') && "
            "CSS.supports('mask','url(foo.png) luminance top space') && "
            "CSS.supports('background','url(foo.png) space round');"
            "var bad=CSS.supports('mask-repeat','space repeat-x') || "
            "CSS.supports('background','url(foo.png) space round repeat') || "
            "CSS.supports('background-repeat','repeat-x repeat-y');"
            "document.title=String(good && !bad);");
        CHECK(update.title == "true");
    }
}
