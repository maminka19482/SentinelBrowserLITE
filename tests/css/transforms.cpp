#include "fixture.h"
#include "document.h"
#include <cmath>

namespace {
constexpr auto red = RGB(255,0,0), blue = RGB(0,0,255), white = RGB(255,255,255);

void check_coordinate(double actual,double expected) {
    if(std::abs(actual-expected) > 0.001) std::fprintf(stderr,"%g != %g\n",actual,expected);
    CHECK(std::abs(actual-expected) <= 0.001);
}
void bounds(const CssPage& page,unsigned node,double x,double y,double w,double h) {
    const auto b = page.reader.client_rect(node);
    check_coordinate(b[0],x); check_coordinate(b[1],y); check_coordinate(b[2]-b[0],w); check_coordinate(b[3]-b[1],h);
}
bool hits(const CssPage& page,unsigned node,double x,double y) {
    const auto hit = page.reader.elements_at(x,y,true);
    return !hit.empty() && hit.front() == node;
}
void syntax() {
    const auto supported = [](const std::string& name,const std::string& text) {
        return sbl::supports_property(name,&text);
    };
    for(auto* value : {"none", "rotate(-45deg) scale(2, -1) skew(0, 22.5deg)", "translate3d(0,0,5px) rotate3d(1,2,3,180deg)",
                       "matrix(1,-.2,0,1,10,20)", "matrix3d(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0)", "perspective(none)",
                       "scaleX(50%) scaleY(-1) translateY(5%)", "translate(calc(50% - 3px),10px) rotateY(.5turn)"})
        CHECK(supported("transform",value));
    for(auto* value : {"rotate(45)", "rotate(1px)", "rotate3d(1,2,3)", "scale(2 2)", "translate(5%,)", "translateZ(2%)",
                       "skew(0,0,0)", "perspective(-1px)", "matrix(1,0,0,1,10px,5px)", "none scale(2)", "scale(1) bogus()"})
        CHECK(!supported("transform",value));
    CHECK(supported("transform-origin","top left 7px") && !supported("transform-origin","left top 50%"));
    CHECK(supported("transform-box","fill-box") && !supported("transform-box","padding-box"));
    CHECK(supported("rotate","45deg -1 0 2") && supported("rotate","z 45deg") && !supported("rotate","z 0 45deg"));
    CHECK(supported("translate","50% 10% 2em") && !supported("translate","0 0 3%"));
    CHECK(supported("scale","50% 2 1") && !supported("scale","1px"));
    CHECK(supported("perspective-origin","top right") && !supported("perspective-origin","left 0 1px"));
    CHECK(!supported("perspective","10%") && !supported("backface-visibility","auto"));
    CHECK(!supported("transform-style","preserve"));
    for(auto* value : {"auto", "transform", "scroll-position", "contentS", "top, left", "opacity, transform"})
        CHECK(supported("will-change",value));
    for(auto* value : {"auto, left", "none", "all", "will-change", "contents,", "opacity transform", "opacity, inherit", "1px"})
        CHECK(!supported("will-change",value));
    for(auto* value : {"none", "ray(45deg closest-side contain)", "ray(sides 1turn at right 5px top 20%)",
                       "path('M 100 100 L 300 100 L 200 300 z')", "ellipse(at top left) content-box", "circle(200px)",
                       "polygon(0 0, 100% 100%, 0 100%)", "inset(2% 10px)", "border-box"})
        CHECK(supported("offset-path",value));
    for(auto* value : {"ray()", "ray(0)", "ray(15deg none)", "ray(1turn sides closest-side)", "ray(10deg contain contain)",
                       "circle(-1px)", "ellipse(40%)", "polygon(10px 10px,)", "path('M 10 3 L 7')", "none content-box",
                       "content-box inset()", "circle(at top bottom)", "inset(5deg)", "margin-box circle()"})
        CHECK(!supported("offset-path",value));
    CHECK(supported("offset-rotate", "reverse 90deg") && !supported("offset-rotate", "reverse auto"));
    CHECK(supported("offset-anchor", "top left") && !supported("offset-anchor", "auto center"));
    CHECK(supported("offset-position", "normal") && !supported("offset-position", "top 2px"));
    CHECK(supported("offset-distance", "calc(30% + 5px)") && !supported("offset-distance", "30deg"));
    CHECK(supported("offset", "top left circle(20%) auto 10deg 30% / 4px 1em"));
    for(auto* value : {"/ top left", "circle() 1px 2px", "circle() 10deg 20deg", "ray(90deg) /", "circle() center"})
        CHECK(!supported("offset",value));
}
void motion_paths() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;height:700px}
        section{position:relative;width:200px;height:100px}
        div{position:absolute;left:0;top:0;width:20px;height:10px;background:red}
        .a{offset:ray(90deg sides) 50% 0deg;offset-path:ray(90deg bogus)}
        .b{--distance:50%;offset:path('M20 30 L120 30') var(--distance) / top left}
        .c{offset-path:circle(30px at center);offset-distance:25%}
        .d{offset-position:50px 50px;offset-path:ellipse(25px 30px);offset-distance:-25%;offset-rotate:0deg}
        .e{offset:polygon(20px 20px,60px 20px,60px 60px,20px 60px) 75%;offset-anchor:center}
        .f{offset:inset(10px 15px) 0deg 50%}
        .g{offset:path('M0 0 C 0 100,100 100,100 0') 50% 0deg}
        .h{offset:path('M120 5 v40') 175%}
        .i{offset:ray(90deg sides contain) 100% 0deg}
        .j{offset:path('M0 50 A 50 50 0 0 1 100 50') 50% 0deg / top left}
        </style><section><div class=a data-sbl=1></div><div class=b data-sbl=2></div><div class=c data-sbl=3></div>
        <div class=d data-sbl=4></div><div class=e data-sbl=5></div><div class=f data-sbl=6></div>
        <div class=g data-sbl=7></div><div class=h data-sbl=8></div><div class=i data-sbl=9></div>
        <div class=j data-sbl=10></div></section>)HTML");
    page.paint();
    bounds(page,1,140,45,20,10); bounds(page,2,70,30,20,10);
    bounds(page,3,90,75,20,10); bounds(page,4,40,15,20,10);
    bounds(page,5,15,50,10,20); bounds(page,6,175,85,20,10);
    bounds(page,7,40,70,20,10); bounds(page,8,115,35,10,20);
    bounds(page,9,180,45,20,10); bounds(page,10,50,0,20,10);
    CHECK(page.pixel(142,47)==red && page.pixel(2,2)==white && hits(page,1,142,47) && !hits(page,1,2,2));
    CHECK(page.reader.scroll_element(0,0,20));
    page.paint();
    bounds(page,1,140,25,20,10);
    CHECK(page.pixel(142,27)==red && hits(page,1,142,27));
    page.load(R"HTML(<style>body{margin:0}section{position:relative;width:200px;height:100px;padding:10px;border:5px solid}
        div{position:absolute;left:10px;top:15px;width:20px;height:10px;offset:content-box 0deg / left top}
        .b{offset:border-box 0deg / left top}.c{offset:padding-box 0deg / left top}
        .d{offset:ray(90deg at top left) calc(20% + 2px) 0deg / top left}
        </style><section><div data-sbl=1></div><div class=b data-sbl=2></div><div class=c data-sbl=3></div>
        <div class=d data-sbl=4></div></section>)HTML");
    bounds(page,1,15,15,20,10); bounds(page,2,0,0,20,10); bounds(page,3,5,5,20,10); bounds(page,4,2,0,20,10);
}
void change_hints() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;padding:40px 50px;height:900px}
        section{will-change:transform;will-change:auto, opacity;width:100px;height:100px}
        div{position:fixed;left:10px;top:20px;width:30px;height:30px;background:red}
        aside{will-change:opacity} main{position:absolute;left:0;top:10px;width:40px;height:20px;background:red;z-index:5}
        article{position:absolute;left:20px;top:10px;width:40px;height:20px;background:blue;z-index:1}
        </style><section data-sbl=1><div data-sbl=2></div></section><aside><main data-sbl=3></main></aside><article data-sbl=4></article>)HTML");
    page.paint();
    bounds(page,2,60,60,30,30);
    CHECK(page.reader.layout_box(2).offset_parent == 1 && !page.reader.layout_box(2).fixed);
    CHECK(page.pixel(64,65) == red && hits(page,2,65,65));
    bounds(page,3,0,10,40,20);
    CHECK(page.pixel(6,15) == red && page.pixel(27,15) == blue && hits(page,4,27,15));
    CHECK(page.reader.scroll_element(0,0,30));
    bounds(page,2,60,30,30,30);
}
void painted_boxes() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;height:900px}
        h1{margin:0;position:fixed;left:0;top:0;width:170px;height:30px;padding:5px 10px;
           transform-origin:top left;transform:rotate(-90deg) translateX(-100%);background:red}
        div{position:absolute;top:20px;left:160px;width:40px;height:20px;transform-origin:0 0;
            translate:10px 5px;rotate:z 90deg;scale:2 1;transform:translateX(5px);transform:scale(3,);background:blue}
        </style><h1 data-sbl=1></h1><div data-sbl=2></div>)HTML");
    page.paint();
    bounds(page,1,0,0,40,190);
    bounds(page,2,150,35,20,80);
    CHECK(page.pixel(10,160) == red && page.pixel(50,20) == white);
    CHECK(page.pixel(155,110) == blue && page.pixel(155,32) == white);
    CHECK(hits(page,1,10,180) && !hits(page,1,70,5));
    CHECK(hits(page,2,155,103) && !hits(page,2,182,24));
    page.reader.scroll_element(0,0,250);
    page.paint();
    bounds(page,1,0,0,40,190);
    CHECK(page.pixel(10,160) == red && hits(page,1,10,180));
    CHECK(page.reader.peak_pixels_bytes() <= (1u << 20));

    page.load(R"HTML(<style>body{margin:0;background:white}
        section{position:absolute;left:60px;top:20px;width:50px;height:50px;transform:scale(2);transform-origin:0 0;overflow:hidden}
        div{width:20px;height:20px;background:linear-gradient(to right,red,blue);transform:translate(40px,10px)}
        aside{position:absolute;top:200px;left:40px;width:60px;height:20px;padding:10px;background:red;
          transform-box:content-box;--tx:50%;transform:translateX(var(--tx))}
        </style><section data-sbl=3><div data-sbl=4></div></section><aside data-sbl=5></aside>)HTML");
    page.paint();
    bounds(page,4,140,40,40,40);
    CHECK(GetRValue(page.pixel(143,46)) > 200 && GetBValue(page.pixel(155,46)) > 70);
    CHECK(page.pixel(162,45) == white);
    CHECK(hits(page,4,153,45) && !hits(page,4,165,45));
    bounds(page,5,70,200,80,40);
    CHECK(page.pixel(71,202) == red && page.pixel(69,202) == white);
}
void depth() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white}
        section{position:absolute;left:40px;top:20px;perspective:100px;perspective-origin:0 0}
        div{width:40px;height:30px;background:red;transform:translateZ(50px)}
        aside{position:absolute;top:100px;left:40px;width:40px;height:30px;background:red;transform:scale(0)}
        main{position:absolute;top:160px;left:40px;width:40px;height:30px;background:red;transform:rotateY(180deg);backface-visibility:hidden}
        article{position:absolute;top:220px;left:40px;width:40px;height:30px;background:blue;transform:rotateY(60deg)}
        </style><section><div data-sbl=1></div></section><aside data-sbl=2></aside><main data-sbl=3></main><article data-sbl=4></article>)HTML");
    page.paint();
    bounds(page,1,40,20,80,60);
    CHECK(page.pixel(115,74) == red && hits(page,1,115,74));
    CHECK(page.pixel(51,110) == white && !hits(page,2,51,110));
    CHECK(page.pixel(51,170) == white && !hits(page,3,51,170));
    bounds(page,4,50,220,20,30);
    CHECK(page.pixel(51,230) == blue && page.pixel(46,230) == white);
}
void card_faces() {
    for(bool flipped : {false,true}) {
        CssPage page;
        page.load(std::string(R"HTML(<!doctype html><style>
            body{margin:0;background:white;height:800px}
            .frame{position:absolute;left:60px;top:75px;width:180px;height:100px;perspective:450px}
            .card{width:100%;height:100%;transform-style:preserve-3d}
            .face{position:absolute;top:0;left:0;width:100%;height:100%;backface-visibility:hidden;background:red}
            .back{transform:rotateY(180deg);background:blue}
            a{display:block;position:absolute;left:15px;bottom:10px;width:80px;height:25px;background:white}
            </style><div class=frame><div class=card style="transform:rotateY()HTML") + (flipped ? "180deg" : "0deg") +
            R"HTML()"><div class=face data-sbl=1>Overview<a data-sbl=2>Details</a></div>
            <div class="face back" data-sbl=3>Features<a data-sbl=4>Back</a></div></div></div>)HTML");
        for(int scroll : {0,40}) {
            if(scroll) CHECK(page.reader.scroll_element(0,0,scroll));
            page.paint();
            const auto side = flipped ? 3u : 1u;
            CHECK(page.pixel(200,100-scroll) == (flipped ? blue : red));
            CHECK(hits(page,side,200,100-scroll));
            CHECK(page.pixel(144,158-scroll) == white && hits(page,side+1,144,158-scroll));
            CHECK(page.reader.peak_pixels_bytes() <= (1u << 20));
        }
    }
}
void grouped_depth() {
    for(const std::string grouping : {"", "overflow:hidden", "opacity:.5", "clip-path:inset(0)", "contain:paint",
                                      "mask-image:linear-gradient(black,black)", "mix-blend-mode:multiply"}) {
        CssPage page;
        page.load(std::string(R"HTML(<!doctype html><style>body{margin:0;background:white}
            section{position:absolute;left:30px;top:30px;width:200px;height:100px;perspective:200px;perspective-origin:0 0}
            article{transform-style:preserve-3d;width:100%;height:100%}
            div{width:40px;height:20px;transform:translateZ(100px);background:red}
            </style><section><article style=")HTML") + grouping + R"HTML("><div data-sbl=1></div></article></section>)HTML");
        page.paint();
        const int scale = grouping.empty() ? 2 : 1;
        bounds(page,1,30,30,40*scale,20*scale);
        CHECK(hits(page,1,45,40) && hits(page,1,95,40) == grouping.empty());
        CHECK(page.pixel(95,40) == (grouping.empty() ? red : white));
    }
    CssPage page;
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white;padding:40px;height:750px}
        section{width:150px;height:100px;backface-visibility:hidden}
        aside{position:fixed;left:10px;top:15px;width:50px;height:20px;background:red}
        div{background:blue;width:100px;height:100px;transform:scaleZ(0)}</style>
        <section><aside data-sbl=1></aside><div data-sbl=2></div></section>)HTML");
    page.paint();
    bounds(page,1,10,15,50,20);
    CHECK(page.reader.layout_box(1).fixed && page.pixel(15,20) == red && hits(page,1,15,20));
    CHECK(page.pixel(75,75) == white && !hits(page,2,75,75));
}
void restored_visibility() {
    CssPage page;
    page.load(R"HTML(<!doctype html><style>body{margin:0;background:white}
        section{visibility:hidden;background:red;width:200px;height:70px;transform:translate(20px,20px);overflow:hidden}
        a{display:block;width:80px;height:30px;background:blue;visibility:visible}
        div{height:30px;background:red}
        aside{opacity:0;background:blue;width:100px;height:20px}
        table{visibility:hidden;border-spacing:0;margin-top:40px}td{width:90px;height:40px;padding:0;background:blue}
        td+td{visibility:visible}</style>
        <section data-sbl=1><a data-sbl=2>Menu</a><div data-sbl=3>Hidden</div></section>
        <aside data-sbl=4></aside><table><tr><td data-sbl=5></td><td data-sbl=6></td></tr></table>)HTML");
    page.paint();
    CHECK(page.pixel(150,30)==white && !hits(page,1,150,30));
    CHECK(page.pixel(90,40)==blue && hits(page,2,90,40));
    CHECK(page.pixel(50,62)==white && !hits(page,3,50,62));
    CHECK(page.pixel(10,80)==white && hits(page,4,10,80));
    CHECK(page.pixel(40,145)==white && !hits(page,5,40,145));
    CHECK(page.pixel(120,145)==blue && hits(page,6,120,145));
}
void animated_geometry() {
    const auto doc = sbl::parse_document(R"HTML(<style>body{margin:0;background:white}
        #box{position:absolute;left:80px;top:30px;width:50px;height:20px;background:red;
             transform-origin:0 0;transform:rotate(90deg)}</style><div id=box></div><script>0</script>)HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
        try {
          const box=document.getElementById('box'), r=box.getBoundingClientRect();
          if (r.width !== 20 || r.height !== 50 || r.x !== 60 || box.getClientRects()[0].height !== 50 ||
              box.offsetWidth !== 50 || box.offsetHeight !== 20 || box.offsetLeft !== 80 || box.clientHeight !== 20 ||
              document.elementFromPoint(65,71) !== box) throw Error('geometry ' + JSON.stringify(r));
          const q=box.getBoxQuads()[0], local=box.getBoxQuads({relativeTo:box})[0];
          const point=document.convertPointFromNode({x:10,y:5},box), back=box.convertPointFromNode(point,document);
          const near=(x,y)=>Math.abs(x-y)<.0001;
          if(!near(q.p1.x,80) || !near(q.p2.x,80) || !near(q.p2.y,80) || !near(q.p3.x,60) || !near(q.p4.y,30) ||
             !near(local.p3.x,50) || !near(local.p3.y,20) || !near(point.x,75) || !near(point.y,40) ||
             !near(back.x,10) || !near(back.y,5) || !near(box.convertQuadFromNode(q,document).p2.x,50) ||
             !near(document.convertRectFromNode({width:9,height:8},box).p3.y,39)) throw Error('quad ' + JSON.stringify(q));
          const a=box.animate({transform:['rotate(0deg)','rotate(360deg)']},{duration:1000,fill:'both'});
          a.pause(); a.currentTime=500;
          document.title='sampled';
        } catch (e) { document.title = String(e) + e.stack; }
    )JS"}, {520,340,96});
    while(script.starting()) result=script.tick();
    if(result.title != "sampled") std::fprintf(stderr,"%s\n",result.title.c_str());
    CHECK(!result.interrupted && result.title == "sampled");
    page.load_snapshot(result.html); page.paint();
    CHECK(page.pixel(65,71) == white && page.pixel(35,18) == red && page.pixel(95,38) == white);
}
}
CSS_TEST(transforms) {
    syntax();
    change_hints();
    painted_boxes();
    depth();
    card_faces();
    grouped_depth();
    restored_visibility();
    motion_paths();
    animated_geometry();
}

