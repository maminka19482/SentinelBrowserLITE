#include "fixture.h"

namespace {
constexpr auto white=RGB(255,255,255), red=RGB(255,0,0), blue=RGB(0,0,255);

void composite(const char* op, bool left, bool middle, bool right) {
    CssPage page;
    page.load(std::string(R"HTML(<style>body{margin:0;background:white}div{width:120px;height:300px;background:red;
        mask-image:linear-gradient(black,black), linear-gradient(black,black);
        mask-position:left top,right top; mask-repeat:no-repeat; mask-size:80px 100%; mask-composite:)HTML")+op+
        ";}</style><div></div>");
    page.paint();
    for(int y:{10,90,175,280}) {
        CHECK(page.pixel(10,y)==(left ? red : white));
        CHECK(page.pixel(60,y)==(middle ? red : white));
        CHECK(page.pixel(110,y)==(right ? red : white));
    }
    CHECK(page.reader.peak_pixels_bytes()<=(1u<<20));
}
}

CSS_TEST(masking) {
    composite("add",true,true,true);
    composite("subtract",true,false,false);
    composite("intersect",false,true,false);
    composite("exclude",true,false,true);

    CssPage page;
    page.data.images["alpha.png"]={2,1,2,1,{0,0,0,255,0,0,0,0}};
    page.data.images["light.png"]={2,1,2,1,{0,0,0,255,128,128,128,128}};
    page.load(R"HTML(<style>body{margin:0;background:white}
        div{width:100px;height:40px;background:red}
        #a{mask-image:url(alpha.png);mask-size:100% 100%}
        #b{mask-image:url(light.png);mask-size:100% 100%;mask-mode:luminance;mask-mode:bad}
        #c{mask-image:url(missing.png)}
        #d{mask-image:linear-gradient(to right,black,transparent);transform:translateX(20px)}
        #e{mask-image:radial-gradient(circle,black 30%,transparent 40%)}
        #f{mask-image:linear-gradient(black,black);mask-size:20px 20px;mask-repeat:no-repeat;mask-position:center}
        #g{mask-image:linear-gradient(black,white);mask-mode:luminance;opacity:.5}
        section{width:100%;height:100%;background:blue}
        </style><div id=a data-sbl=1></div><div id=b></div><div id=c></div><div id=d><section></section></div>
        <div id=e></div><div id=f></div><div id=g><section></section></div>)HTML");
    page.paint();
    CHECK(page.pixel(5,10)==red && page.pixel(95,10)==white);
    CHECK(page.reader.elements_at(95,10,true).front()==1);
    CHECK(page.pixel(5,50)==white && page.pixel(95,50)==RGB(255,127,127));
    CHECK(page.pixel(5,90)==white);
    CHECK(GetRValue(page.pixel(22,130))<15 && GetRValue(page.pixel(117,130))>240);
    CHECK(GetBValue(page.pixel(22,130))==255 && GetBValue(page.pixel(117,130))==255);
    CHECK(page.pixel(50,180)==red && page.pixel(3,180)==white);
    CHECK(page.pixel(50,220)==red && page.pixel(50,205)==white && page.pixel(15,220)==white);
    CHECK(GetRValue(page.pixel(50,242))>235 && GetRValue(page.pixel(50,278))<145);
    CHECK(GetBValue(page.pixel(50,278))==255 && page.reader.peak_pixels_bytes()<=(1u<<20));
}
