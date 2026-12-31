#include "fixture.h"

CSS_TEST(gaps) {
    auto accepts = [](std::string name, std::string value) { return sbl::supports_property(name, &value); };
    for (const std::string p : {"column-rule", "row-rule", "rule"}) {
        CHECK(accepts(p, "thick solid red"));
        CHECK(accepts(p, "repeat(2, 2px solid red, blue dotted thin), green dashed"));
        CHECK(accepts(p, "2px solid red repeat(auto, 1px double yellow)"));
        CHECK(accepts(p+"-style", "repeat(2, solid none dotted) repeat(auto, dashed hidden) double"));
        CHECK(accepts(p+"-color", "rgb(0 0 0 / .5) repeat(auto, blue lime) repeat(2, yellow pink)"));
        CHECK(accepts(p+"-width", "thin, repeat(auto, 1px, medium), repeat(3, 0.4em)"));
        CHECK(accepts(p+"-outset", "-2px"));
        CHECK(accepts(p+"-outset", "25%"));
        CHECK(accepts(p+"-inset", "calc(5px + 10%) 3px"));
        for (const char* value : {"normal", "none", "intersection", "spanning-item"}) CHECK(accepts(p+"-break", value));
        CHECK(!accepts(p+"-break", "none intersection"));
        CHECK(!accepts(p+"-outset", "1px 2px"));
        CHECK(!accepts(p+"-color", "repeat(auto, lime) repeat(auto, blue)"));
        CHECK(!accepts(p+"-color", "red, repeat(0, lime)"));
        CHECK(!accepts(p+"-width", "-1px"));
        CHECK(!accepts(p+"-width", "20%"));
        CHECK(!accepts(p+"-style", "repeat(2, solid,)"));
        CHECK(!accepts(p+"-style", "repeat(1.5, solid)"));
        CHECK(!accepts(p+"-style", "repeat(2, repeat(3, solid))"));
        CHECK(!accepts(p, "solid dashed red"));
        CHECK(!accepts(p, "solid red, , blue"));
        CHECK(!accepts(p, "repeat(auto, 1px solid red,)"));
        CHECK(!accepts(p, "solid repeat(2,)"));
    }
    CHECK(accepts("rule-paint-order", "row-over-column"));
    CHECK(accepts("rule-paint-order", "column-over-row"));
    CHECK(!accepts("rule-paint-order", "row"));
    CHECK(!accepts("column-rule-paint-order", "column-over-row"));

    CssPage page;
    auto paint = [&](std::string style, std::string content = "<i></i><i></i><i></i><i></i>", std::string extra = {}) {
        page.load("<style>body{margin:0}div{width:50px;height:50px;gap:10px;display:grid;grid-template:20px 20px / 20px 20px;" +
                  style + "}" + extra + "</style><div>" + content + "</div>");
        page.paint();
    };
    const auto white = RGB(255,255,255), red = RGB(255,0,0), blue = RGB(0,0,255), lime = RGB(0,255,0);
    auto at = [&](int x, int y, COLORREF expected) {
        if (page.pixel(x,y) != expected) std::fprintf(stderr,"pixel %d,%d was %06lx, expected %06lx\n", x,y,page.pixel(x,y),expected);
        CHECK(page.pixel(x,y) == expected);
    };
    paint("rule:4px solid red;row-rule-color:blue");
    at(25,10,red); at(25,25,red); at(10,25,blue); at(22,10,white); at(27,10,white);
    paint("rule:4px solid red;row-rule-color:blue;rule-paint-order:row-over-column");
    at(25,25,blue);
    paint("rule:4px solid red;rule-break:intersection");
    at(25,10,red); at(10,25,red); at(25,25,white); at(25,20,white);
    paint("rule:4px solid red;rule-break:intersection;rule-outset:25%");
    at(25,21,red); at(25,25,white); at(21,25,red);
    paint("rule:4px solid red;column-rule-inset:5px 10px");
    at(25,4,white); at(25,5,red); at(25,39,red); at(25,40,white);
    paint("rule:4px solid red;column-rule-outset:5px;margin:10px");
    at(35,4,white); at(35,5,red); at(35,64,red); at(35,65,white);
    const std::string span = "<i style='grid-column:span 2'></i><i></i><i></i>";
    paint("column-rule:solid 4px red;column-rule-break:spanning-item", span);
    at(25,10,white); at(25,40,red);
    paint("column-rule:solid 4px red;column-rule-break:none", span);
    at(25,10,red); at(25,40,red);
    paint("--style:4px solid;rule:var(--style) currentColor;color:lime;row-rule-style:hidden");
    at(25,10,lime); at(10,25,white);
    paint("rule:solid red 2px;rule:solid blue dashed;column-rule-color:repeat(0,lime)");
    at(25,10,red); at(10,25,red);
    paint("rule:solid blue 2px;rule:initial");
    at(25,10,white); at(10,25,white);
    paint("rule:inherit", "<i></i><i></i>", "body{rule:solid blue 2px}");
    at(25,10,blue);
    paint("column-rule:6px double red;row-rule:2px dashed blue");
    at(22,10,red); at(25,10,white); at(27,10,red); at(2,25,blue); at(8,25,white);
    const std::string tracks = "width:170px;grid-template-columns:repeat(6,20px);column-rule:2px solid red;";
    paint(tracks + "column-rule-color:red repeat(auto, blue lime) red");
    at(25,10,red); at(55,10,blue); at(85,10,lime); at(115,10,blue); at(145,10,red);
    paint(tracks + "direction:rtl;column-rule:repeat(2,4px solid red, 2px solid blue), 2px solid lime");
    at(25,10,lime); at(55,10,blue); at(85,10,red); at(115,10,blue); at(145,10,red);
    paint(tracks + "column-rule-width:repeat(2147483647, 2px, 6px);column-rule-style:solid none solid");
    at(25,10,red); at(55,10,white); at(85,10,red); at(113,10,red); at(145,10,white);
    paint("display:flex;flex-wrap:wrap;column-rule:4px solid red;row-rule:4px solid blue", "<i></i><i></i><i></i><i></i>",
          "i{width:20px;height:20px}");
    at(25,10,red); at(25,40,red); at(10,25,blue);
    paint("display:flex;flex-flow:column wrap;rule:4px solid red;rule-break:intersection", "<i></i><i></i><i></i><i></i>",
          "i{width:20px;height:20px}");
    at(25,10,red); at(10,25,red); at(25,25,white);
    paint("display:flex;justify-content:space-between;width:100px;column-rule:solid 4px blue", "<i></i><i></i>",
          "i{width:20px;height:40px}");
    at(50,10,blue); at(25,10,white);
    paint("display:block;column-count:2;column-rule:4px solid red;column-fill:auto;height:30px", "<p></p><p></p>",
          "p{margin:0;height:30px;break-inside:avoid}");
    at(25,10,red); at(25,29,red); at(25,32,white);
}

