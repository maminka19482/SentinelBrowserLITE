#include "fixture.h"
#include <cmath>

namespace {
constexpr auto white = RGB(255,255,255), black = RGB(0,0,0), red = RGB(255,0,0);
constexpr auto cyan = RGB(0,255,255), blue = RGB(0,0,255), yellow = RGB(255,255,0);

bool accepts(const std::string& name, const std::string& value) {
    return sbl::supports_property(name,&value);
}
void color(const CssPage& page, int x, int y, COLORREF expected, int tolerance = 1) {
    const auto actual = page.pixel(x,y);
    const int delta = std::max({std::abs(GetRValue(actual)-GetRValue(expected)),
                                std::abs(GetGValue(actual)-GetGValue(expected)),
                                std::abs(GetBValue(actual)-GetBValue(expected))});
    if(delta > tolerance) std::fprintf(stderr,"pixel %d,%d = %06lx, expected %06lx\n",x,y,actual,expected);
    CHECK(delta <= tolerance);
}

void syntax() {
    for(auto* name : {"filter","backdrop-filter"}) {
        for(auto* value : {"none","brightness()","contrast(150%)","hue-rotate(-.5turn)","grayscale(calc(50% + 10%))",
                           "hue-rotate(0)","invert(2)","opacity(50%) saturate(1.2)","sepia()","INVERT(10%) brightness(.2)"})
            CHECK(accepts(name,value));
        for(auto* value : {"invert(-.1)","hue-rotate(45)","hue-rotate(1%)","grayscale(3px)","none sepia(1)",
                           "opacity(1,0)","brightness(2) bogus()","invert(0) none","sepia(.4 .2)","contrast(-1%)",
                           "url(#unknown)","brightness(2),sepia()","saturate(bad)"}) CHECK(!accepts(name,value));
    }
}
void primitives() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0}div{width:80px;height:25px;background:red}
      .a{filter:brightness(50%)}.b{filter:contrast(0)}.c{filter:grayscale()}.d{filter:sepia()}
      .e{filter:hue-rotate(.5turn)}.f{filter:invert();filter:invert(0) bogus()}.g{filter:opacity(.5)}
      .h{filter:saturate(0)}.i{filter:brightness(2) brightness(.5)}.j{filter:invert();filter:none}
      .k{--value:1;filter:invert(var(--value))}</style><div class=a></div><div class=b></div><div class=c></div>
      <div class=d></div><div class=e></div><div class=f></div><div class=g></div><div class=h></div>
      <div class=i></div><div class=j></div><div class=k></div>)HTML");
    page.paint();
    color(page,35,10,RGB(128,0,0));
    color(page,35,35,RGB(128,128,128));
    color(page,35,60,RGB(54,54,54));
    color(page,35,85,RGB(100,89,69));
    color(page,35,110,RGB(0,109,109));
    color(page,35,135,cyan);
    color(page,35,160,RGB(255,128,128));
    color(page,35,185,RGB(54,54,54));
    color(page,35,210,RGB(128,0,0));
    color(page,35,235,red);
    color(page,35,260,cyan);
    color(page,81,10,white);
    CHECK(page.reader.peak_pixels_bytes() <= (1 << 20));
}
void layers() {
    CssPage page;
    page.data.images["red.png"] = {1,1,1,1,{0,0,128,128}};
    page.load(R"HTML(<style>body{margin:0;background:red}section{width:160px;height:90px;filter:invert()}
      div{width:20px;height:40px;background:red}.half{background:rgb(255 0 0 / 50%)}
      article{background:red;filter:invert();width:120px;height:50px;opacity:.5}
      article div{filter:inherit}img{display:block;width:40px;height:40px;filter:invert()}
      aside{width:80px;height:40px;background:blue;filter:invert();mask:linear-gradient(black,black) left/50% 100% no-repeat}
      </style><section><div></div><div class=half></div></section><article><div></div></article>
      <img src='red.png'><aside></aside>)HTML");
    page.paint();
    color(page,10,10,cyan);
    color(page,30,10,red);
    color(page,10,60,RGB(127,128,128));
    color(page,10,100,red);
    color(page,30,100,RGB(127,128,128));
    color(page,10,160,RGB(127,128,128));
    color(page,10,200,yellow);
    color(page,60,200,red);
    CHECK(page.reader.peak_pixels_bytes() <= (1 << 20));
}
void backdrop() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:blue;height:1200px}
      main{width:110px;height:135px;overflow:hidden}section{width:150px;height:150px;background:transparent;
        backdrop-filter:invert();backdrop-filter:invert(-1);transform:translate(20px,10px);border-radius:35px}
      div{width:35px;height:35px;background:red}aside{height:100px;width:70px;backdrop-filter:invert() opacity(.5)}
      footer{position:fixed;bottom:0;left:10px;width:60px;height:50px;backdrop-filter:brightness(0)}
      </style><main><section><div></div></section></main><aside></aside><footer></footer>)HTML");
    page.paint();
    color(page,25,20,red);
    color(page,21,50,yellow);
    color(page,16,60,blue);
    color(page,109,64,yellow);
    color(page,111,64,blue);
    color(page,34,143,RGB(128,128,128));
    color(page,55,329,black);
    CHECK(page.reader.scroll_element(0,0,56));
    page.paint();
    color(page,32,35,yellow);
    color(page,34,88,RGB(128,128,128));
    color(page,55,329,black);
}
void combined() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:red}section{width:60px;height:80px;border-radius:20px;
       backdrop-filter:invert();filter:grayscale()}article{background:blue;width:20px;height:20px}
       div{width:20px;height:20px;background:red;filter:invert();position:relative;left:90px}
       aside{height:50px;width:60px;filter:opacity(.5)}aside i{display:block;width:40px;height:40px;background:blue}
       aside b{display:block;margin-top:-25px;width:40px;height:40px;background:white}</style>
       <section><article></article><div></div></section><aside><i></i><b></b></aside>)HTML");
    page.paint();
    color(page,3,3,RGB(18,18,18));
    color(page,25,25,RGB(201,201,201));
    color(page,59,79,red);
    color(page,95,30,RGB(201,201,201));
    color(page,5,88,RGB(128,0,128));
    color(page,5,102,RGB(255,128,128));
    CHECK(page.reader.peak_pixels_bytes() <= (1 << 20));
}
void text_and_root() {
    CssPage page;
    page.load(R"HTML(<style>html{filter:invert();background:white}body{margin:0}span{font:48px Arial;color:red}</style>
      <span>Signal</span>)HTML");
    page.paint();
    color(page,400,140,black);
    int changed = 0;
    for(int y=0;y<80;++y) for(int x=0;x<160;++x) if(page.pixel(x,y)==cyan) ++changed;
    CHECK(changed > 100);
}
}
CSS_TEST(filters) {
    syntax();
    primitives();
    layers();
    backdrop();
    combined();
    text_and_root();
}

