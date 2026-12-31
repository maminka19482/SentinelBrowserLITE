#include "fixture.h"

namespace {
constexpr auto red = RGB(255,0,0), blue = RGB(0,0,255), white = RGB(255,255,255), black = RGB(0,0,0);

bool supports(const std::string& name, const std::string& value) {
    return sbl::supports_property(name,&value);
}
void syntax() {
    for(auto* property : {"background-clip","-webkit-background-clip"}) {
        for(auto* value : {"text", "border-area", "TEXT border-area", "border-area text", "padding-box,text,border-box"})
            CHECK(supports(property,value));
        for(auto* value : {"auto", "text text", "border-area border-area", "text content-box", "text,", ",text",
                           "text, bogus", "border-box,,text", "border-area text text"})
            CHECK(!supports(property,value));
    }
    for(auto* value : {"text", "border-area", "border-area text", "padding-box,text"})
        CHECK(!supports("background-origin",value));
    CHECK(supports("background","red text"));
    CHECK(supports("background","padding-box border-area text red"));
    CHECK(!supports("background","red text text"));
    CHECK(!supports("background","padding-box border-box text red"));
}

// Count solid interiors, leaving the exact glyph outlines to the installed font.
int count(const CssPage& page, COLORREF color, int x0, int y0, int x1, int y1) {
    int total = 0;
    for(int y=y0; y<y1; ++y) for(int x=x0; x<x1; ++x) total += page.pixel(x,y) == color;
    return total;
}
void text_fill() {
    for(auto* value : {"red", "transparent", "currentColor", "rgb(255 0 0 / 50%)", "initial", "inherit", "unset", "var(--ink)"})
        CHECK(supports("-webkit-text-fill-color",value));
    for(auto* value : {"auto", "none", "red blue", "#ggg", "rgb(0,0)"})
        CHECK(!supports("-webkit-text-fill-color",value));
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;color:black;-webkit-text-fill-color:red}
      div{font:bold 48px/60px Arial;width:260px;height:60px;color:blue}
      #a{-webkit-text-fill-color:unset}#b{-webkit-text-fill-color:initial}
      #c{-webkit-text-fill-color:currentColor}#c span{color:blue}#c{color:red}
      #d{--ink:blue;-webkit-text-fill-color:var(--ink)!important;-webkit-text-fill-color:red}
      #e{-webkit-text-fill-color:inherit;-webkit-text-fill-color:none}</style>
      <div id=a>MM</div><div id=b>MM</div><div id=c><span>MM</span></div><div id=d>MM</div><div id=e>MM</div>)HTML");
    page.paint();
    CHECK(count(page,red,0,0,100,60) > 200);
    CHECK(count(page,blue,0,60,100,120) > 200);
    CHECK(count(page,blue,0,120,100,180) > 200);
    CHECK(count(page,blue,0,180,100,240) > 200);
    CHECK(count(page,red,0,240,100,300) > 200);
    page.load(R"HTML(<style>body{margin:0;background:white}div{font:bold 48px/60px Arial;
      width:260px;height:60px;color:blue;-webkit-text-fill-color:transparent}
      #a{background:red text;border-left:4px solid currentColor}
      #b{-webkit-text-fill-color:rgb(255 0 0 / 50%)}
      #c{text-decoration:underline 4px;text-decoration-skip-ink:none}
      #d::first-letter{-webkit-text-fill-color:red}</style>
      <div id=a>MM</div><div id=b>MM</div><div id=c>MM</div><div id=d>MM</div><div>MM</div>)HTML");
    page.paint();
    CHECK(page.pixel(1,20) == blue);
    CHECK(count(page,red,4,0,100,60) > 200);
    CHECK(count(page,blue,4,0,100,60) == 0);
    CHECK(count(page,RGB(255,127,127),0,60,100,120) + count(page,RGB(255,128,128),0,60,100,120) > 200);
    CHECK(count(page,blue,0,120,100,180) > 100);
    CHECK(count(page,red,0,180,40,240) > 100);
    CHECK(count(page,white,48,180,100,240) == 52*60);
    CHECK(count(page,white,0,240,100,300) == 100*60);
}
void cssom() {
    const auto update = css_script(R"JS(
      try {
        const rule = document.createElement('style');
        rule.textContent = 'div { -webkit-background-clip:text; -webkit-text-fill-color:red; --ink:purple }' +
          '.override { -webkit-text-fill-color:var(--ink) !important }';
        document.head.appendChild(rule);
        const host = document.createElement('div'), child = document.createElement('span');
        document.body.appendChild(host);
        host.appendChild(child);
        const style = host.style, computed = getComputedStyle(child);
        if (!CSS.supports('-webkit-text-fill-color','transparent') || CSS.supports('-webkit-text-fill-color','auto') ||
            !CSS.supports('(-webkit-background-clip:text)')) throw Error('supports');
        if (!('webkitTextFillColor' in style) || !('WebkitBackgroundClip' in style)) throw Error('availability');
        if (getComputedStyle(host).backgroundClip !== 'text' || computed.backgroundClip !== 'border-box' ||
            computed.webkitTextFillColor !== 'red') throw Error('stylesheet');
        style.webkitBackgroundClip = 'border-area';
        if (style.backgroundClip !== 'border-area' || style.WebkitBackgroundClip !== 'border-area' ||
            style.removeProperty('-webkit-background-clip') !== 'border-area' || style.backgroundClip) throw Error('clip alias');
        child.style.color = 'blue';
        style.WebkitTextFillColor = 'currentColor';
        if (computed.WebkitTextFillColor !== 'blue') throw Error('inherited currentColor');
        style.webkitTextFillColor = 'green';
        style.webkitTextFillColor = 'not-a-color';
        if (style.getPropertyValue('-webkit-text-fill-color') !== 'green' || computed.webkitTextFillColor !== 'green')
          throw Error('invalid replacement');
        child.style.webkitTextFillColor = 'var(--missing)';
        if (computed.webkitTextFillColor !== 'green') throw Error('invalid variable');
        child.style.setProperty('--missing','purple');
        if (computed.webkitTextFillColor !== 'purple') throw Error('variable');
        child.style.webkitTextFillColor = 'initial';
        if (computed.webkitTextFillColor !== 'blue') throw Error('initial');
        child.className = 'override';
        if (computed.webkitTextFillColor !== 'purple' ||
            getComputedStyle(child,'::first-letter').webkitTextFillColor !== 'purple') throw Error('cascade');
        child.style.backgroundClip = 'var(--missing-clip)';
        if (computed.backgroundClip !== 'border-box') throw Error('invalid clip variable');
        document.title = 'ok';
      } catch(e) { document.title = String(e) + e.stack; }
    )JS");
    if(update.title != "ok") std::fprintf(stderr,"%s\n",update.title.c_str());
    CHECK(update.title == "ok");
}
void sources() {
    CssPage page;
    page.data.images["blue.png"] = {1,1,1,1,{255,0,0,255}};
    page.load(R"HTML(<style>body{margin:0;background:white}div{color:transparent;font:bold 48px/60px Arial;
      width:240px;height:60px;background:red text}#a{background-clip:text,invalid;background:red text text}
      #b{background:linear-gradient(to right,red 50%,blue 50%);-webkit-background-clip:text}
      #c{background:url(blue.png) text}#d{color:black}
      #e{background-image:linear-gradient(red,red),linear-gradient(blue,blue);background-clip:text,border-box;
         background-blend-mode:screen,normal}</style>
      <div id=a>MM</div><div id=b>MMMMM</div><div id=c><span>MM</span></div>
      <div id=d>MM</div><div id=e>MM</div>)HTML");
    page.paint();
    CHECK(count(page,red,0,0,100,60) > 200);
    CHECK(count(page,red,0,60,115,120) > 200);
    CHECK(count(page,blue,125,60,220,120) > 200);
    CHECK(count(page,blue,0,120,100,180) > 200);
    CHECK(count(page,black,0,180,100,240) > 200);
    CHECK(count(page,red,0,180,100,240) < 20);
    CHECK(count(page,white,220,0,240,240) == 20*240);
    CHECK(count(page,RGB(255,0,255),0,240,100,300) > 200);
    CHECK(count(page,blue,120,240,240,300) == 120*60);
    CHECK(page.reader.peak_pixels_bytes() <= (1 << 20));
}
void descendants() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white}div{color:transparent;font:bold 48px/60px Arial;
      position:relative;width:360px;height:60px;background:red text}
      #multiple{height:120px}#multiple span{display:inline-block;transform:translateX(150px)}
      #hidden{visibility:hidden}#absolute{position:absolute;left:140px;top:0}
      #floating{float:left}#decorated{text-decoration:underline transparent 4px;text-decoration-skip-ink:none}
      </style><div id=multiple>MM<br><span>MM</span></div>
      <div><span id=hidden>MM</span><span id=absolute>MM</span></div>
      <div><span id=floating>MM</span></div><div id=decorated>MM</div>)HTML");
    page.paint();
    CHECK(count(page,red,0,0,100,60) > 200);
    CHECK(count(page,red,150,60,250,120) > 200);
    CHECK(count(page,white,0,60,100,120) == 100*60);
    CHECK(count(page,white,0,120,350,180) == 350*60);
    const int normal = count(page,red,0,180,100,240);
    CHECK(normal > 200);
    CHECK(count(page,red,0,240,100,300) > normal+100);
    page.load(R"HTML(<style>body{margin:0;background:white;font:bold 48px/60px Arial}
      span{color:transparent;background:blue text;text-shadow:150px 0 transparent}</style>
      <span>MM<br>MM</span>)HTML");
    page.paint();
    CHECK(count(page,blue,0,0,100,60) > 200);
    CHECK(count(page,blue,0,60,100,120) > 200);
    CHECK(count(page,white,150,0,250,120) == 100*120);
}
void borders() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white}div{color:transparent;font:bold 36px/36px Arial;
      width:180px;height:36px;border:9px solid transparent;background:red border-area}
      #double{border-style:double}#dashed{border-style:dashed}#round{border-radius:24px}
      #both{background-clip:border-area text;border-right-color:blue}#none{border:none}
      </style><div></div><div id=double></div><div id=dashed></div><div id=round></div>
      <div id=both>MM</div><div id=none>MM</div>)HTML");
    page.paint();
    CHECK(page.pixel(2,20) == red && page.pixel(20,20) == white);
    CHECK(page.pixel(40,55) == red && page.pixel(40,58) == white && page.pixel(40,61) == red);
    CHECK(page.pixel(14,112) == red && page.pixel(40,112) == white);
    CHECK(page.pixel(1,163) == white && page.pixel(40,166) == red);
    CHECK(page.pixel(2,230) == red && page.pixel(193,230) == blue && page.pixel(130,230) == white);
    CHECK(count(page,red,10,225,100,261) > 100);
    CHECK(count(page,white,0,270,180,306) == 180*36);
}
void canvas() {
    CssPage page;
    page.load("<style>html{background:red text}</style><body></body>");
    page.paint();
    CHECK(page.pixel(450,325) == red);
    page.load("<style>body{background:blue border-area}</style><body></body>");
    page.paint();
    CHECK(page.pixel(450,325) == blue);
}
void scroll() {
    CssPage page;
    page.load(R"HTML(<style>body{margin:0;background:white;height:800px}
      div{width:200px;height:60px;overflow:auto;background:red text;color:transparent;font:bold 48px/60px Arial}
      section{height:60px}</style><div data-sbl=1><section></section>MM</div>)HTML");
    page.paint();
    CHECK(count(page,white,0,0,100,120) == 100*120);
    CHECK(page.reader.scroll_element(1,0,60));
    page.paint();
    CHECK(count(page,red,0,0,100,60) > 200);
    CHECK(count(page,white,0,60,100,120) == 100*60);
    CHECK(page.reader.scroll_element(0,0,60));
    page.paint();
    CHECK(count(page,white,0,0,100,120) == 100*120);
}
}
CSS_TEST(background_clip) {
    syntax();
    text_fill();
    cssom();
    sources();
    descendants();
    borders();
    canvas();
    scroll();
}
