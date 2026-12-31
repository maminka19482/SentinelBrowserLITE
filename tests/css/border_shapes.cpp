#include "fixture.h"

namespace {
constexpr COLORREF red = RGB(255,0,0), green = RGB(0,255,0), blue = RGB(0,0,255), white = RGB(255,255,255);
bool accepts(const std::string& name,const std::string& value) { return sbl::supports_property(name,&value); }
}
CSS_TEST(border_shapes) {
    CssPage page;
    page.resize(180,120);
    const auto paint = [&](const std::string& css) {
        page.load("<style>body{margin:0}div{width:100px;height:80px;box-sizing:border-box;background:red;"+css+"}</style><div></div>");
        page.paint();
    };
    CHECK(accepts("box-shadow-offset","none, 2px -4px"));
    CHECK(!accepts("box-shadow-offset","2px"));
    CHECK(!accepts("box-shadow-offset","4px 0, 2px"));
    CHECK(!accepts("box-shadow-blur","-1px"));
    CHECK(!accepts("box-shadow-position","inset outset"));
    paint("box-shadow-color:lime,blue;box-shadow-offset:none,20px 0;box-shadow-offset:1px;box-shadow-blur:0;box-shadow-spread:5px;box-shadow-position:outset");
    CHECK(page.pixel(123,30)==blue && page.pixel(126,30)==white && page.pixel(5,83)==white);
    paint("box-shadow-offset:10px 0;box-shadow-color:blue;box-shadow-position:inset");
    CHECK(page.pixel(5,40)==blue && page.pixel(13,40)==red && page.pixel(105,40)==white);
    CHECK(!accepts("border-start-start-radius","1px / 2px"));
    CHECK(!accepts("border-block-end-radius","10px / -1px"));
    paint("direction:rtl;border-block-start-radius:30px 0 / 20px 0;border-end-end-radius:25px");
    CHECK(page.pixel(2,2)==red && page.pixel(97,2)==white && page.pixel(2,77)==white && page.pixel(97,77)==red);
    paint("--r:25px 0;direction:rtl;border-inline-end-radius:var(--r);border-top-left-radius:0!important");
    CHECK(page.pixel(1,1)==red && page.pixel(1,78)==red);
    paint("border-inline-start-radius:30px 0;border-start-end-radius:30px 10px");
    CHECK(page.pixel(3,3)==white && page.pixel(96,3)==white && page.pixel(96,12)==red && page.pixel(3,76)==red);
    CHECK(accepts("corner-shape","superellipse(infinity) round bevel scoop"));
    CHECK(!accepts("corner-shape","square round notch scoop bevel"));
    CHECK(!accepts("corner-top-shape","square bogus"));
    CHECK(!accepts("corner-end-start-shape","superellipse(1px)"));
    CHECK(!accepts("corner-start-end-shape","round scoop"));
    paint("border-radius:30px;corner-shape:square round bevel notch;corner-shape:bevel bogus");
    CHECK(page.pixel(1,1)==red && page.pixel(98,1)==white && page.pixel(89,10)==red);
    CHECK(page.pixel(89,69)==white && page.pixel(80,60)==red && page.pixel(24,55)==white);
    paint("direction:rtl;border-radius:30px;corner-inline-start-shape:notch;corner-block-end-shape:round scoop;corner-start-end-shape:squircle");
    CHECK(page.pixel(6,6)==red && page.pixel(79,20)==white && page.pixel(89,69)==red && page.pixel(14,65)==white);
    paint("border-radius:30px;corner-shape:superellipse(0);border:6px solid blue;background-clip:padding-box");
    CHECK(page.pixel(4,4)==white && page.pixel(16,15)==blue && page.pixel(26,26)==red);
    CHECK(accepts("border-clip-top","15px 1fr 10%"));
    CHECK(!accepts("border-clip-left","-1fr"));
    CHECK(!accepts("border-limit","top"));
    paint("border:5px solid blue;border-clip:10px 1fr 15px;border-left-clip:0 1fr;border-clip-right:normal");
    CHECK(page.pixel(5,2)==blue && page.pixel(49,2)!=blue && page.pixel(95,2)==blue);
    CHECK(page.pixel(2,6)!=blue && page.pixel(97,42)==blue);
    paint("border:5px solid blue;border-limit:sides 40%");
    CHECK(page.pixel(5,2)!=blue && page.pixel(49,2)==blue && page.pixel(97,42)==blue);
    CHECK(!accepts("border-color","stripes(red -1px, blue)"));
    CHECK(!accepts("border-top-color","stripes(red 2fr, blue,)"));
    paint("border:12px solid black;border-color:stripes(blue 2px,lime 1fr,red 2fr) blue; border-bottom-color:lime");
    CHECK(page.pixel(40,1)==blue && page.pixel(40,4)==green && page.pixel(40,8)==red);
    CHECK(page.pixel(40,73)==green && page.pixel(6,42)==blue);
}
