#include "fixture.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr auto red = RGB(255,0,0), blue = RGB(0,0,255), black = RGB(0,0,0), white = RGB(255,255,255);
bool supports(const std::string& name, const std::string& value) {
    return sbl::supports_property(name,&value);
}
void check(const CssPage& page, int x, int y, COLORREF expected, int tolerance = 1) {
    const auto pixel = page.pixel(x,y);
    const int delta = std::max({std::abs(GetRValue(pixel)-GetRValue(expected)),std::abs(GetGValue(pixel)-GetGValue(expected)),
                                std::abs(GetBValue(pixel)-GetBValue(expected))});
    if(delta > tolerance) std::fprintf(stderr,"pixel %d,%d = %06lx, expected %06lx\n",x,y,pixel,expected);
    CHECK(delta <= tolerance);
}
void syntax() {
    CHECK(supports("isolation","auto") && supports("isolation","isolate"));
    for(auto* value : {"none","auto isolate","isolated","isolate, auto"}) CHECK(!supports("isolation",value));
    for(auto* value : {"normal, multiply","HUE, luminosity, color", "screen,darken"})
        CHECK(supports("background-blend-mode",value) && !supports("mix-blend-mode",value));
    for(auto* value : {"plus-lighter","plus-darker"})
        CHECK(supports("mix-blend-mode",value) && !supports("background-blend-mode",value));
    for(auto* value : {"none",",screen","multiply,","multiply,,screen","multiply screen","screen, nope","auto", "lighten()"})
        CHECK(!supports("background-blend-mode",value) && !supports("mix-blend-mode",value));
}
void modes() {
    // Chromium reference pixels for a #df8023 source over a #3569c3 backdrop.
    // plus-darker uses complementary addition, which Chromium does not expose.
    constexpr struct { const char* name; COLORREF value; } cases[] = {
        {"normal",RGB(223,128,35)}, {"multiply",RGB(46,53,27)}, {"screen",RGB(230,180,203)},
        {"overlay",RGB(93,105,151)}, {"darken",RGB(53,105,35)}, {"lighten",RGB(223,128,195)},
        {"color-dodge",RGB(255,211,226)}, {"color-burn",RGB(24,0,0)}, {"hard-light",RGB(204,106,54)},
        {"soft-light",RGB(100,105,162)}, {"difference",RGB(170,23,160)}, {"exclusion",RGB(183,128,176)},
        {"hue",RGB(157,85,15)}, {"saturation",RGB(38,107,226)}, {"color",RGB(168,83,0)},
        {"luminosity",RGB(100,152,242)}, {"plus-lighter",RGB(255,233,230)}, {"plus-darker",RGB(21,0,0)}
    };
    std::string html = "<style>body{margin:0;background:#3569c3}div,aside{width:20px;height:20px;position:absolute}"
                       "div{background:#df8023}aside{background:linear-gradient(#df8023,#df8023) #3569c3;top:40px}</style>";
    int x = 0;
    for(const auto& sample : cases) {
        CHECK(supports("mix-blend-mode",sample.name));
        html += "<div style='left:"+std::to_string(x)+"px;mix-blend-mode:"+sample.name+"'></div>";
        if(x < 320) {
            CHECK(supports("background-blend-mode",sample.name));
            html += "<aside style='left:"+std::to_string(x)+"px;background-blend-mode:"+sample.name+"'></aside>";
        }
        x += 20;
    }
    CssPage page;
    page.load(html); page.paint();
    x = 10;
    for(const auto& sample : cases) {
        check(page,x,10,sample.value);
        if(x < 320) check(page,x,50,sample.value);
        x += 20;
    }
    CHECK(page.reader.peak_pixels_bytes() <= (1 << 20));
}
void groups() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:blue}section{width:120px;height:40px}
      section div{width:40px;height:40px;background:red;mix-blend-mode:multiply;mix-blend-mode:invalid}
      .isolated{isolation:isolate;isolation:unknown}.half{opacity:.5}.auto{isolation:isolate;isolation:auto}
      article{width:120px;height:40px;mix-blend-mode:difference;background:red}article div{width:40px;height:20px;background:white}
      aside{width:80px;height:40px;isolation:isolate}aside div,aside b{display:block;width:40px;height:40px;opacity:.5}
      aside div{background:red}aside b{margin-top:-40px;background:blue;mix-blend-mode:plus-lighter}
      </style><section><div></div></section><section class=isolated><div></div></section>
      <section class=auto><div></div></section><section><div class=half></div></section>
      <article><div></div></article><aside><div></div><b></b></aside>)HTML");
    page.paint();
    check(page,10,12,black);
    check(page,10,52,red);
    check(page,10,92,black);
    check(page,10,132,RGB(0,0,127));
    check(page,10,172,RGB(255,255,0));
    check(page,45,172,RGB(255,0,255));
    check(page,10,220,RGB(128,0,128));
    check(page,90,220,blue);
}
void backgrounds() {
    CssPage page;
    page.data.images["red.png"] = {1,1,1,1,{0,0,255,255}};
    page.load(R"HTML(<style>body{margin:0;background:blue}div{width:72px;height:40px;
      background-image:linear-gradient(red,red),linear-gradient(blue,blue);background-color:lime}
      #one{background-blend-mode:screen,multiply;background-blend-mode:screen,invalid}
      #two{background-blend-mode:multiply,screen}#three{background-blend-mode:screen}
      #four{background:url(red.png);background-blend-mode:multiply}
      #five{background:url(red.png) blue;background-blend-mode:multiply;filter:invert()}
      #six{background-image:linear-gradient(transparent,transparent),linear-gradient(red,red),linear-gradient(blue,blue);
           background-blend-mode:screen,multiply}
      </style><div id=one></div><div id=two></div><div id=three></div><div id=four></div>
      <div id=five></div><div id=six></div>)HTML");
    page.paint();
    check(page,20,20,red);
    check(page,20,60,black);
    check(page,20,100,white);
    check(page,20,140,red);
    check(page,20,180,white);
    check(page,20,220,black);
    check(page,80,220,blue);
}
}
CSS_TEST(blending) {
    syntax();
    modes();
    groups();
    backgrounds();
}

