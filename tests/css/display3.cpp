#include "fixture.h"
#include <array>
#include <string>

namespace {
std::array<COLORREF, 8> render_display(const std::string& value)
{
    CssPage page;
    page.load("<style>body{margin:0}#wrap{margin-left:20px;display:none;display:" + value + "}"
              "span{display:inline-block;width:40px;height:20px;background:red}"
              ".b{background:blue}.c{height:5px;background:yellow}"
              ".foot{width:100px;height:10px;background:lime}</style>"
              "<div id=wrap><span></span><span class=b></span><div class=c></div></div>"
              "<span class=foot></span>");
    page.paint();
    return {page.pixel(25, 8), page.pixel(65, 8), page.pixel(105, 8), page.pixel(25, 28),
            page.pixel(5, 24), page.pixel(5, 32), page.pixel(5, 48), page.pixel(110, 20)};
}

void equivalents(const std::string& native, std::initializer_list<std::string> values)
{
    const auto expected = render_display(native);
    CHECK(expected[0] == RGB(255, 0, 0));
    for(const auto& value : values)
    {
        CHECK(sbl::supports_property("display", &value));
        CHECK(render_display(value) == expected);
    }
}

void float_layout(CssPage& page, bool isolated)
{
    page.paint();
    CHECK(page.pixel(15, 30) == RGB(255, 0, 0));
    CHECK(page.pixel(85, 4) == (isolated ? RGB(0, 0, 255) : RGB(0, 255, 0)));
    CHECK(page.pixel(85, 34) == (isolated ? RGB(0, 0, 255) : RGB(255, 255, 255)));
    CHECK(page.pixel(85, 40) == (isolated ? RGB(0, 255, 0) : RGB(255, 255, 255)));
}

void formatting_context()
{
    const std::string head = "<style>body{margin:0;background:white}#wrap{height:90px;display:flow-root}"
        "#box{background:blue;list-style:none;line-height:12px}"
        "#float{float:left;background:red;width:40px;height:36px}#foot{height:10px;background:lime}";
    const std::string body = "</style><div id=wrap><div id=box><div id=float></div></div><div id=foot></div></div>";
    for(const std::string value : {"flow-root", "block flow-root", "flow-root block", "list-item flow-root",
                                   "flow-root list-item", "block flow-root list-item", "flow-root block list-item",
                                   "list-item block flow-root", "inherit"})
    {
        CHECK(sbl::supports_property("display", &value));
        CssPage page;
        page.load(head + "#box{display:" + value + "}" + body);
        float_layout(page, true);
    }
    {
        CssPage page;
        page.load(head + "#box{display:flow}#wrap:hover #box{display:flow-root}"
                         "@media(max-width:350px){#box{display:block flow-root}}" + body);
        float_layout(page, false);
        CHECK(page.reader.mouse(WM_MOUSEMOVE, 100, 70));
        float_layout(page, true);
        CHECK(page.reader.mouse(WM_MOUSELEAVE, 0, 0));
        float_layout(page, false);
        page.resize(320, 180);
        float_layout(page, true);
        page.resize(480, 180);
        float_layout(page, false);
    }
    {
        // A first or last child's margins stay inside the flow-root's background.
        CssPage page;
        page.load("<style>body{margin:0}div{display:flow-root;background:blue}"
                  "p{margin:12px 0 18px;height:10px;background:red}</style><div><p></p></div>");
        page.paint();
        CHECK(page.pixel(10, 5) == RGB(0, 0, 255));
        CHECK(page.pixel(10, 16) == RGB(255, 0, 0));
        CHECK(page.pixel(10, 35) == RGB(0, 0, 255));
        CHECK(page.pixel(10, 40) != RGB(0, 0, 255));
    }
    {
        CssPage page;
        page.load("<style>body{margin:0}div{display:flow-root list-item;font:16px/24px Arial;"
                  "background:lime;list-style:inside none linear-gradient(red)}</style><div>a</div>");
        page.paint();
        CHECK(page.pixel(0, 12) == RGB(255, 0, 0) && page.pixel(15, 12) == RGB(255, 0, 0));
        CHECK(page.pixel(16, 12) == RGB(0, 255, 0));
    }
}
}

CSS_TEST(display3)
{
    equivalents("block", {"flow", "block flow", "flow block"});
    formatting_context();
    equivalents("inline", {"inline flow", "flow inline"});
    equivalents("inline-block", {"inline flow-root", "flow-root inline"});
    equivalents("flex", {"block flex", "flex block"});
    equivalents("inline-flex", {"inline flex", "flex inline", "InLiNe\tFLEX"});
    equivalents("grid", {"block grid", "grid block"});
    equivalents("inline-grid", {"inline grid", "grid inline"});
    equivalents("table", {"block table", "table block"});
    equivalents("inline-table", {"inline table", "table inline"});
    equivalents("list-item", {"list-item block", "block list-item", "list-item flow", "flow list-item",
                              "list-item block flow", "block flow list-item", "flow list-item block"});

    const auto fallback = render_display("inline-flex");
    CHECK(fallback != render_display("block"));
    for(const std::string value : {"block inline", "block block", "flex grid", "grid table", "inline-block flow",
                                   "none block", "contents inline", "block bogus", "list-item list-item", "flex list-item",
                                   "block flow flex", "block flow flow-root", "block flow list-item inline", "block,flex",
                                   "block ruby", "run-in flow", "inline list-item", "list-item inline flow",
                                   "flow-root flex", "flow-root flow-root", "inline flow-root list-item", "list-item grid"})
    {
        CHECK(!sbl::supports_property("display", &value));
        CHECK(render_display("inline-flex;display:" + value) == fallback);
    }
    CHECK(render_display("inline flex!important;display:block") == fallback);
    CHECK(render_display("inline flow;display:block grid") == render_display("grid"));
}
