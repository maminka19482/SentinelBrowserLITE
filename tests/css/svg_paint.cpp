#include "fixture.h"
#include "document.h"

CSS_TEST(svg_paint) {
    const auto result = css_script(R"JS(
      try {
        for (const [k,ok,bad] of [
          ['fill','url(#local)','linear-gradient(red,)'], ['stroke','red','url(remote.svg)'],
          ['fill-image','image(green)','image()'], ['stroke-image','url(a.png), linear-gradient(red,blue)','red'],
          ['fill-origin','padding-box','margin-box'], ['stroke-origin','fill-box','bottom'],
          ['fill-size','20px auto','-2px'], ['stroke-size','cover','auto cover'],
          ['fill-repeat','space round','space space round'], ['stroke-repeat','repeat-x','repeat-x repeat'],
          ['fill-position','bottom 4px right','left 2px left 5px'], ['stroke-position','top right 10px','top left 5px 2px'],
          ['fill','url(a.png), url(b.svg)','url(a.png),'], ['stroke','url(foo.png) bottom right / cover padding-box content-box','right /'],
          ['paint-order','markers stroke fill','stroke stroke'], ['shape-rendering','crispEdges','speed'],
          ['stroke-align','inset','inside']
        ]) if(!CSS.supports(k,ok) || CSS.supports(k,bad)) throw Error(k+' '+ok+' '+CSS.supports(k,ok)+' '+bad+' '+CSS.supports(k,bad));
        document.title = 'ok';
      } catch(e) { document.title = String(e); }
    )JS");
    if(result.title != "ok") std::fprintf(stderr,"%s\n",result.title.c_str());
    CHECK(result.title == "ok");
    CssPage page;
    const std::string rect = "<rect x='8' y='8' width='32' height='24'/>";
    const auto render = [&](const std::string& rule, const std::string& shape = "", const std::string& attr = "") {
        auto doc = sbl::parse_document("<style>body{margin:0;background:white;color:blue}svg{display:block;" + rule +
            "}</style><svg viewBox='0 0 48 40' " + attr + ">" + (shape.empty() ? rect : shape) + "</svg>");
        CHECK(doc.inline_images.size() == 1);
        page.data = {};
        page.data.images["a.png"] = {2,1,2,1,{0,0,255,255,0,255,0,255}};
        page.data.pixel_bytes = 8;
        doc.install_inline_images(page.data);
        page.load_snapshot(doc.markup);
        page.paint();
    };
    const auto red = RGB(255,0,0), blue = RGB(0,0,255), green = RGB(0,255,0), white = RGB(255,255,255);
    render("fill:lime;stroke:currentColor;stroke-width:6px;stroke-width:-3px");
    CHECK(page.pixel(20,20) == green && page.pixel(6,20) == blue && page.pixel(4,20) == white);
    render("fill:red;stroke:blue;stroke-width:8px;paint-order:stroke");
    CHECK(page.pixel(9,20) == red && page.pixel(6,20) == blue);
    render("fill:red;stroke:blue;stroke-width:8px;stroke-align:inset");
    CHECK(page.pixel(6,20) == white && page.pixel(14,20) == blue && page.pixel(18,20) == red);
    render("fill:red;stroke:blue;stroke-width:5px;stroke-align:outset");
    CHECK(page.pixel(4,20) == blue && page.pixel(9,20) == red);
    render("--ink:linear-gradient(to right,red,blue);fill-image:var(--ink);fill-origin:fill-box");
    CHECK(GetRValue(page.pixel(9,20)) > 230 && GetBValue(page.pixel(38,20)) > 230 && page.pixel(7,20) == white);
    render("fill:blue;fill-image:url(a.png);fill-size:8px 100%;fill-repeat:repeat-x;fill-origin:fill-box");
    CHECK(page.pixel(9,20) == red && page.pixel(15,20) == green && page.pixel(17,20) == red);
    render("fill:blue;fill-image:image(lime);fill-size:8px 8px;fill-repeat:no-repeat;fill-origin:fill-box;fill-position:bottom 4px right 2px");
    CHECK(page.pixel(34,23) == green && page.pixel(34,29) == blue && page.pixel(39,23) == blue);
    render("fill:blue;fill-image:image(lime);fill-size:9px 100%;fill-repeat:space no-repeat;fill-origin:fill-box");
    CHECK(page.pixel(10,20) == green && page.pixel(18,20) == blue && page.pixel(39,20) == green);
    render("fill:blue;fill-image:url(a.png);fill-size:11px 100%;fill-repeat:round no-repeat;fill-origin:fill-box");
    CHECK(page.pixel(18,20) == green && page.pixel(19,20) == red && page.pixel(39,20) == green);
    render("fill:red;stroke-image:linear-gradient(to right,blue,lime);stroke-width:6px;stroke-origin:stroke-box");
    CHECK(GetBValue(page.pixel(6,20)) > 225 && GetGValue(page.pixel(41,20)) > 225 && page.pixel(20,20) == red);
    render("fill-image:image(lime)",rect + "<rect x='12' y='12' width='12' height='12' fill='red'/>");
    CHECK(page.pixel(19,19) == red && page.pixel(27,19) == green);
    render("fill-image:image(lime)",rect + "<rect x='12' y='12' width='12' height='12' fill='none'/>");
    CHECK(page.pixel(19,19) == green && page.pixel(27,19) == green);
    render("fill:lime;fill:bogus;stroke-width:4px",rect,"fill='red' stroke='blue'");
    CHECK(page.pixel(19,19) == green && page.pixel(7,19) == blue);
    render("fill:lime",rect,"fill='red' style='fill:blue'");
    CHECK(page.pixel(19,19) == blue);
    render("fill:initial",rect,"fill='red'");
    CHECK(page.pixel(19,19) == RGB(0,0,0));
    render("color:lime","<rect x='8' y='8' width='32' height='24' fill='currentColor'/>");
    CHECK(page.pixel(19,19) == green);
    render("--img:image(lime) no-repeat center/8px 8px, image(blue);fill:var(--img)");
    CHECK(page.pixel(21,18) == green && page.pixel(30,23) == blue);
    render("fill:url(#grad)","<defs><linearGradient id='grad'><stop offset='0' stop-color='red'/>"
        "<stop offset='1' stop-color='blue'/></linearGradient></defs>" + rect);
    CHECK(GetRValue(page.pixel(9,20)) > 225 && GetBValue(page.pixel(38,20)) > 225);
    CHECK(page.reader.take_image_requests().empty());

    const auto descendants = [&](const std::string& rules, const std::string& content) {
        page.data = {};
        page.load("<!doctype html><style>body{margin:0;background:white;color:blue}svg{display:block}" + rules +
            "</style><section class='gallery'><svg class='icon' viewBox='0 0 48 40'>" + content + "</svg></section>");
        page.paint();
        CHECK(page.reader.take_image_requests().empty());
    };
    descendants(".gallery .icon path{fill:lime}svg>path{fill:red!important}#missing{fill:red!important}"
                "svg path:hover{fill:red!important}",
                "<g><path d='M8 8H40V32H8Z' fill='blue'/></g>");
    CHECK(page.pixel(20,20) == green);
    descendants("svg>circle{cx:50%;cy:20px;r:12px;r:-5px;fill:currentColor}svg>.other{fill:red!important}",
                "<circle cx='3' cy='3' r='2' class='dot'/>");
    CHECK(page.pixel(24,20) == blue && page.pixel(3,3) == white);
    descendants(".icon rect{fill:blue}#box{fill:lime;fill:bogus;x:6px;width:12px}",
                "<style>rect{fill:red}</style><rect id='box' width='32' height='32'/>");
    CHECK(page.pixel(10,12) == green && page.pixel(24,12) == white && page.pixel(3,12) == white);
    descendants(".icon>.tile{fill:lime!important}#box{fill:blue}",
                "<rect id='box' class='tile' width='32' height='30' style='fill:red'/>");
    CHECK(page.pixel(10,12) == green);
    descendants("@layer early{.icon rect{fill:blue!important}}rect{fill:lime!important}",
                "<rect width='32' height='30'/><rect width='12' height='12' style='fill:red!important'/>");
    CHECK(page.pixel(20,20) == blue && page.pixel(8,8) == red);
    descendants(".icon path{d:path('M8 8H40V32H8Z');fill:lime}","<path d='M1 1H5V5H1Z'/>");
    CHECK(page.pixel(20,20) == green && page.pixel(3,3) == white);
    descendants(".icon{--ink:lime}svg rect{fill:var(--ink)}",rect);
    CHECK(page.pixel(20,20) == green);
    descendants(".icon rect{fill:rgba(0,0,255,.5);fill-opacity:.5}",rect);
    const auto translucent = page.pixel(20,20);
    CHECK(GetBValue(translucent)==255 && GetRValue(translucent)>=190 && GetRValue(translucent)<=193);
    descendants(".icon rect{fill:url(remote.svg)}", "<rect width='32' height='32' fill='red'/>");
    CHECK(page.pixel(20,20) == red);
}
