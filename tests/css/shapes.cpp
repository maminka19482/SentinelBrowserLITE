#include "fixture.h"
#include <cmath>

namespace {
constexpr auto red = RGB(255,0,0), blue = RGB(0,0,255), white = RGB(255,255,255);
bool hits(const CssPage& page, unsigned id, int x, int y) {
    const auto result = page.reader.elements_at(x,y,true);
    return !result.empty() && result.front() == id;
}
void coordinate(double actual, double expected) {
    if(std::abs(actual-expected) > .1) std::fprintf(stderr,"coordinate %.3f expected %.3f\n",actual,expected);
    CHECK(std::abs(actual-expected) <= .1);
}
void syntax() {
    const auto supported = [](const std::string& key, const std::string& value) {
        return sbl::supports_property(key,&value);
    };
    for(const auto* key : {"clip-path","shape-outside"}) {
        for(auto* v : {"none","circle()","ellipse(at top 50% left 20%)","polygon(evenodd,0 0,50% 0,0 100%)",
                       "content-box circle(50%)","inset(1em round 20% 15px / 2em) margin-box",
                       "rect(auto 50% 80px 10px)","xywh(10px 0 80% 10px round 5px)","path('M20 10 h20 v30 z')"})
            CHECK(supported(key,v));
        for(auto* v : {"circle(-1px)","ellipse(20%)","ray(90deg)","inset(1px round)","inset(1px round -5%)",
                       "inset(1px round 2px /)","inset(1px round 2px / / 1px)","rect(1px,2px,3px,4px)",
                       "xywh(0 0 -10% 10%)","content-box border-box","none content-box","polygon(1px 2px,)",
                       "path('M 10 30 C 10')","path('M 1 2') circle()"}) CHECK(!supported(key,v));
    }
    CHECK(supported("clip-path","view-box") && !supported("shape-outside","view-box"));
    CHECK(supported("shape-outside","url(shape.png)") && !supported("shape-outside","url(shape.png) border-box"));
    CHECK(supported("shape-margin","calc(10% + 1em)") && !supported("shape-margin","-2px"));
    CHECK(supported("shape-image-threshold",".25") && !supported("shape-image-threshold","2px"));
}
void clipping() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;height:700px}
        div{width:100px;height:50px;background:red}
        #a{--r:20px;clip-path:circle(var(--r) at center);clip-path:circle(-1px);position:relative}
        #a span{position:absolute;left:0;top:0;width:140px;height:50px;background:blue;z-index:2}
        #b{clip-path:inset(0 10% round 20px / 10px);transform:translate(20px,0)}
        #c{clip-path:path(evenodd,'M0 0H100V50H0Z M25 10H75V40H25Z')}
        #d{clip-path:path(nonzero,'M0 0H100V50H0Z M25 10H75V40H25Z')}
        #e{clip-path:polygon(0 0,100% 0,0 100%);background:linear-gradient(red,red)}
        #f{clip-path:ellipse(45% 40% at 50% 50%);opacity:.5;transform:scale(1.5,1)}
        #g{clip-path:inset(50%)}
        </style><div id=a data-sbl=1><span data-sbl=2></span></div><div id=b data-sbl=3></div>
        <div id=c data-sbl=4></div><div id=d data-sbl=5></div><div id=e data-sbl=6></div>
        <div id=f data-sbl=7></div><div id=g data-sbl=8></div>)HTML");
    page.paint();
    CHECK(page.pixel(50,25)==blue && hits(page,2,50,25));
    CHECK(page.pixel(5,5)==white && !hits(page,1,5,5) && !hits(page,2,5,5));
    CHECK(page.pixel(120,25)==white && !hits(page,2,120,25));
    CHECK(page.pixel(31,51)==white && page.pixel(35,75)==red && hits(page,3,35,75));
    CHECK(page.pixel(50,125)==white && !hits(page,4,50,125) && page.pixel(15,120)==red && hits(page,4,15,120));
    CHECK(page.pixel(50,175)==red && hits(page,5,50,175));
    CHECK(page.pixel(10,210)==red && page.pixel(85,235)==white && !hits(page,6,85,235));
    CHECK(page.pixel(105,275)==RGB(255,127,127) && hits(page,7,105,275));
    CHECK(page.pixel(105,255)==white && !hits(page,7,105,255));
    CHECK(page.pixel(50,325)==white && !hits(page,8,50,325));
    CHECK(page.reader.peak_pixels_bytes() <= (1u<<20));
    CHECK(page.reader.scroll_element(0,0,40));
    page.paint();
    CHECK(page.pixel(50,85)==white && !hits(page,4,50,85) && page.pixel(15,80)==red && hits(page,4,15,80));
    CHECK(page.pixel(105,235)==RGB(255,127,127) && hits(page,7,105,235));
}
void boxes() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white}
        div{background:red;width:60px;height:20px;padding:10px;border:10px solid blue}
        #a{clip-path:padding-box}#b{clip-path:content-box}#c{clip-path:rect(10px 50px auto auto)}
        #d{clip-path:xywh(10px 10px 60px 40px round 15px)}
        #e{clip-path:inset(0 50% 0 0)}#e b{display:block;background:blue;width:100%;height:100%;clip-path:inherit}
        </style><div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e><b></b></div>)HTML");
    page.paint();
    CHECK(page.pixel(5,30)==white && page.pixel(15,30)==red);
    CHECK(page.pixel(15,90)==white && page.pixel(25,90)==red);
    CHECK(page.pixel(5,150)==blue && page.pixel(40,150)==red && page.pixel(55,150)==white);
    CHECK(page.pixel(11,191)==white && page.pixel(35,200)==red && page.pixel(71,200)==white);
    CHECK(page.pixel(22,270)==blue && page.pixel(51,270)==white);
}
void floats() {
    CssPage page;
    page.load(R"HTML(<!doctype html><style>body{margin:0;width:200px;font:10px/20px Arial}
        div{float:left;width:100px;height:100px;shape-outside:polygon(0 0,100% 100%,0 100%)}
        b{display:inline-block;width:10px;height:10px}section{clear:both}</style>
        <div></div><b data-sbl=1></b><br><b data-sbl=2></b><br><b data-sbl=3></b><br><b data-sbl=4></b>
        <section data-sbl=5>clear</section>)HTML");
    for(unsigned i=1; i<=4; ++i) coordinate(page.reader.client_rect(i)[0],20*i);
    coordinate(page.reader.client_rect(5)[1],100);
    page.load(R"HTML(<!doctype html><style>body{margin:0;width:200px;font:10px/20px Arial;text-align:right}
        div{float:right;width:100px;height:100px;shape-outside:inset(0 0 0 50%);shape-margin:5%}
        b{display:inline-block;width:10px;height:10px}</style><div></div><b data-sbl=1></b>)HTML");
    coordinate(page.reader.client_rect(1)[2],140);
    page.load(R"HTML(<!doctype html><style>body{margin:0;width:200px;font:10px/20px Arial}
        div{float:left;width:100px;height:100px;shape-outside:circle(20px at 40px 50px)}
        b{display:inline-block;width:10px;height:10px}</style><div></div><b data-sbl=1></b><br><b></b><br><b data-sbl=2></b>)HTML");
    coordinate(page.reader.client_rect(1)[0],0);
    coordinate(page.reader.client_rect(2)[0],60);
}
void image_shape() {
    CssPage page;
    page.data.images["shape.png"]={2,2,2,2,{0,0,0,255,0,0,0,64,0,0,0,0,0,0,0,0}};
    const auto html=R"HTML(<!doctype html><style>body{margin:0;width:200px;font:10px/20px Arial}
        div{float:left;width:100px;height:40px;shape-outside:url(shape.png);shape-image-threshold:.5}
        b{display:inline-block;width:10px;height:10px}</style><div></div><b data-sbl=1></b><br><b data-sbl=2></b>)HTML";
    page.load(html);
    coordinate(page.reader.client_rect(1)[0],50);
    coordinate(page.reader.client_rect(2)[0],0);
    page.data.images["shape.png"].cross_origin = true;
    page.load(html);
    coordinate(page.reader.client_rect(1)[0],100);
    coordinate(page.reader.client_rect(2)[0],100);
}
}

CSS_TEST(shapes) {
    syntax();
    clipping();
    boxes();
    floats();
    image_shape();
}
