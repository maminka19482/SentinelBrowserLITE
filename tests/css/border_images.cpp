#include "fixture.h"

namespace {
constexpr COLORREF red = RGB(255,0,0), blue = RGB(0,0,255), green = RGB(0,255,0), yellow = RGB(255,255,0),
                   cyan = RGB(0,255,255), pink = RGB(255,0,255), black = RGB(0,0,0), white = RGB(255,255,255);
bool accepts(const std::string& name,const std::string& value) { return sbl::supports_property(name,&value); }

sbl::Raster frame() {
    sbl::Raster raster;
    raster.original_width = raster.original_height = raster.width = raster.height = 12;
    raster.pixels.reserve(12*12*4);
    for(int y=0; y<12; ++y) for(int x=0; x<12; ++x) {
        const auto c = y<2 ? (x<2 ? green : x>=10 ? yellow : x<6 ? red : blue) :
                       y>=10 ? (x<2 ? cyan : x>=10 ? pink : green) :
                       x<2 ? (y<6 ? blue : red) : x>=10 ? yellow : black;
        raster.pixels.insert(raster.pixels.end(), {GetBValue(c),GetGValue(c),GetRValue(c),255});
    }
    return raster;
}
}

CSS_TEST(border_images) {
    CHECK(accepts("border-image-source","image-set(url(frame.png) 1x, url(hi.png) 2x)"));
    CHECK(accepts("border-image-slice","fill 10% 2.5 20% 7"));
    CHECK(accepts("border-image-width","2em auto 10% 3"));
    CHECK(accepts("border-image-outset","1 5px 2.5 1em"));
    CHECK(accepts("border-image-repeat","space round"));
    CHECK(accepts("border-image","repeat round url(frame.png) 10% fill / 2 / 5px"));
    CHECK(accepts("border-image","10 // 3px url(frame.png)"));
    CHECK(accepts("mask-border","50% fill / auto / 4px space luminance url(frame.png)"));
    CHECK(accepts("mask-border-mode","alpha"));
    CHECK(accepts("mask-border-width","calc(5% + 1px) 2"));
    CHECK(!accepts("border-image-source","url(one) url(two)"));
    CHECK(!accepts("border-image-slice","10px"));
    CHECK(!accepts("border-image-slice","fill 2 fill"));
    CHECK(!accepts("border-image-slice","2 fill 3"));
    CHECK(!accepts("border-image-width","1 2 3 4 5"));
    CHECK(!accepts("border-image-width","1 -2% 3 4"));
    CHECK(!accepts("border-image-outset","30%"));
    CHECK(!accepts("border-image-repeat","repeat-x"));
    CHECK(!accepts("border-image","url(frame.png) / 2"));
    CHECK(!accepts("border-image","url(frame.png) 1 /"));
    CHECK(!accepts("border-image","1 / 5 / -2px"));
    CHECK(!accepts("border-image","1 repeat stretch repeat"));
    CHECK(!accepts("mask-border","url(frame.png) 1 fill 10px"));
    CHECK(!accepts("mask-border-slice","fill 1"));
    CHECK(!accepts("mask-border-mode","match-source"));
    CHECK(!accepts("mask-border","alpha 10 luminance"));

    CssPage page;
    page.resize(170,100);
    page.data.images["frame.png"] = frame();
    const auto paint = [&](const std::string& css) {
        page.load("<!doctype html><style>body{margin:0;background:white}div{width:60px;height:42px;box-sizing:border-box;"+css+"}</style><div></div>");
        page.paint();
    };
    paint("border:4px solid red;border-radius:16px;border-image:url(frame.png) 2");
    CHECK(page.pixel(0,0)==green && page.pixel(59,0)==yellow && page.pixel(0,41)==cyan && page.pixel(59,41)==pink);
    CHECK(page.pixel(10,1)==red && page.pixel(44,1)==blue && page.pixel(30,41)==green);
    CHECK(page.pixel(0,7)==blue && page.pixel(0,32)==red && page.pixel(59,25)==yellow);
    CHECK(page.pixel(4,4)==white && page.pixel(55,37)==white);
    paint("border-image:url(frame.png) 2 fill / auto");
    CHECK(page.pixel(0,0)==green && page.pixel(2,2)==black && page.pixel(58,40)==pink);
    paint("border:4px solid red;border-image:url(frame.png) 2 space stretch");
    // 52px available, three 16px tiles and four 1px gaps. Gaps expose the background.
    for(int x : {4,21,38,55}) CHECK(page.pixel(x,1)==white);
    for(int x : {5,22,39}) CHECK(page.pixel(x,1)==red && page.pixel(x+8,1)==blue && page.pixel(x+15,1)==blue);
    CHECK(page.pixel(2,5)==blue && page.pixel(2,37)==red);
    paint("border-image:url(frame.png) 2 / 4px repeat round");
    CHECK(page.pixel(4,0)==blue && page.pixel(6,0)==red && page.pixel(21,0)==blue && page.pixel(22,0)==red);
    CHECK(page.pixel(0,4)==blue && page.pixel(0,17)==red && page.pixel(0,21)==blue && page.pixel(0,37)==red);
    paint("background:lime;border-image:url(frame.png) 6 fill / 5px");
    CHECK(page.pixel(30,2)==green && page.pixel(2,15)==green && page.pixel(30,20)==green);
    paint("border-image:linear-gradient(red,red) 20% / 25% 10%;transform:translate(30px,12px);border-image-outset:4px");
    CHECK(page.pixel(25,9)==white && page.pixel(26,8)==red && page.pixel(93,57)==red && page.pixel(94,58)==white);
    // The top 25% of the 50px image ends exactly at the center of row 20.
    CHECK(page.pixel(32,30)==red && page.pixel(33,30)==white && page.pixel(50,19)==red && page.pixel(50,20)==white);
    paint("border:3px solid blue;border-image:url(missing.png) 2 fill / 8px");
    CHECK(page.pixel(1,10)==blue && page.pixel(3,10)==white);
    paint("border-image:url(frame.png) 2 fill / auto;border:4px solid blue");
    CHECK(page.pixel(1,1)==blue && page.pixel(30,20)==white);
    paint("--frame:url(frame.png) 2 fill / 6px;border-image:var(--frame);border-image-width:3px;border-image-width:-1px");
    CHECK(page.pixel(2,2)==green && page.pixel(3,3)==black);
    paint("border-image:linear-gradient(currentColor,currentColor) 1 / 5px;color:blue;border-image-slice:2 fill");
    CHECK(page.pixel(0,1)==blue && page.pixel(30,20)==blue);
    paint("background:red;mask-border:linear-gradient(transparent,transparent) 2 / 4px");
    CHECK(page.pixel(0,0)==white && page.pixel(3,21)==white && page.pixel(4,21)==red && page.pixel(59,40)==white);
    paint("background:red;mask-border:url(frame.png) 2 fill / 4px luminance");
    CHECK(page.pixel(30,20)==white && page.pixel(1,1)!=white && page.pixel(1,1)!=red);
    paint("background:red;mask-border:url(frame.png) 2 fill / 4px alpha");
    CHECK(page.pixel(30,20)==red && page.pixel(1,1)==red);
    paint("background:red;mask-border:url(missing.png) 2 fill / 4px");
    CHECK(page.pixel(30,20)==red && page.pixel(1,1)==red);
    paint("background:red;mask-border:linear-gradient(transparent,transparent) 2 fill / 4px;mask:none");
    CHECK(page.pixel(30,20)==red && page.pixel(1,1)==red);
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white}div{width:100px;height:80px;
        mask-image:linear-gradient(to right,black 50%,transparent 50%);
        mask-border:linear-gradient(transparent,transparent) 4 / 10px}
        section{background:blue;width:100%;height:100%}</style><div><section></section></div>)HTML");
    page.paint();
    CHECK(page.pixel(5,20)==white && page.pixel(10,20)==blue && page.pixel(55,20)==white);
}
