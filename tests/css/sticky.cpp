#include "fixture.h"
#include <cmath>

namespace {
void expect_px(double actual, double expected) {
    if(std::abs(actual - expected) > .1) std::fprintf(stderr, "got %.3f, expected %.3f\n", actual, expected);
    CHECK(std::abs(actual - expected) <= .1);
}
}

CSS_TEST(sticky) {
    const auto accepts = [](const std::string& value) { return sbl::supports_property("position", &value); };
    CHECK(accepts("sticky"));
    CHECK(!accepts("sticky relative"));
    CHECK(!accepts("stuck"));
    CssPage page;
    page.resize(400, 220);
    const auto box = [&](unsigned id) { return page.reader.client_rect(id); };
    const auto hit = [&](int x, int y, unsigned expected) {
        const auto hits = page.reader.elements_at(x, y, true);
        CHECK(!hits.empty() && hits.front() == expected);
    };
    const std::string style = "<!doctype html><style>*{margin:0;padding:0;border:0;font:16px/20px Arial}"
                              "main{margin-left:20px;background:#ccc}header{position:sticky;top:5px;"
                              "height:25px;width:140px;background:red}b{display:block;width:42px;height:12px;"
                              "background:blue}aside{height:350px;background:lime}footer{height:900px}";
    const std::string header = "<header data-sbl=2><b data-sbl=3></b></header>";
    const auto load = [&](const std::string& css, const std::string& content) {
        page.load(style + css + "</style><main data-sbl=1>" + content + "</main><footer></footer>");
    };
    const auto list = "<div style='height:42px'></div>" + header + "<aside data-sbl=4></aside>";
    load("header{position:invalid}", list);
    expect_px(box(2)[1], 42);
    const auto height = page.reader.height();
    page.reader.scroll_to(90);
    expect_px(box(2)[1], 5);
    expect_px(box(3)[1], 5);
    expect_px(box(4)[1], -23);
    page.paint();
    CHECK(page.pixel(90, 18) == RGB(255,0,0));
    CHECK(page.pixel(31, 8) == RGB(0,0,255));
    CHECK(page.pixel(31, 39) == RGB(0,255,0));
    hit(31, 8, 3);
    hit(92, 15, 2);
    page.reader.scroll_to(395);
    expect_px(box(2)[1], -3);
    page.reader.scroll_to(500);
    expect_px(box(2)[1], -108);
    CHECK(page.reader.height() == height);
    page.reader.scroll_to(15);
    expect_px(box(2)[1], 27);
    page.reader.scroll_to(180);
    page.resize(360, 180);
    expect_px(box(2)[1], 5);
    page.resize(400, 220);

    // Even and odd widths must stay within the sticky border box. In
    // particular, the end caps must not bleed into a sibling after scrolling.
    load("header{border:4px solid black;border-top-width:7px}", list);
    page.reader.scroll_to(90);
    page.paint();
    CHECK(page.pixel(19, 8) == RGB(255,255,255));
    CHECK(page.pixel(168, 8) == RGB(0,255,0));
    CHECK(page.pixel(167, 15) == RGB(0,0,0));
    CHECK(page.pixel(163, 15) == RGB(255,0,0));
    CHECK(page.pixel(95, 40) == RGB(0,0,0));
    CHECK(page.pixel(95, 36) == RGB(255,0,0));
    CHECK(page.pixel(95, 41) == RGB(0,255,0));

    // Insets constrain the border box in the nearest scrollport. Even a
    // non-scrolling overflow:hidden container captures the sticky child.
    load("main{overflow:hidden}", list);
    page.reader.scroll_to(90);
    expect_px(box(2)[1], -48);
    load("main{overflow:clip}", list);
    page.reader.scroll_to(90);
    expect_px(box(2)[1], 5);
    load("header{top:auto}", list);
    page.reader.scroll_to(90);
    expect_px(box(2)[1], -48);
    load("header{top:auto;bottom:12px}", "<div style='height:275px'></div>" + header + "<aside></aside>");
    expect_px(box(2)[1], 183);
    page.reader.scroll_to(130);
    expect_px(box(2)[1], 145);
    load("header{top:10%;bottom:8px}", list);
    page.reader.scroll_to(90);
    expect_px(box(2)[1], 22);
    page.resize(360, 180);
    expect_px(box(2)[1], 18);
    page.resize(400, 220);

    load("main{overflow:auto;margin-top:14px;width:260px;height:150px;padding:7px;border:4px solid black}"
         "header{top:10%;left:8px}aside{width:640px;height:540px}", list);
    CHECK(page.reader.scroll_element(1, 90, 125));
    expect_px(box(2)[0], 39);
    expect_px(box(2)[1], 40);
    page.reader.scroll_to(14);
    expect_px(box(2)[1], 26);
    page.paint();
    CHECK(page.pixel(45, 28) == RGB(0,0,255));
    CHECK(page.pixel(110, 44) == RGB(255,0,0));
    hit(45, 28, 3);
    CHECK(page.reader.scroll_element(1, 0, 0));
    expect_px(box(2)[1], 53);

    // Anonymous line containers between blocks do not constrain a sticky inline.
    load("span{position:sticky;top:10px;background:red}b{display:inline-block;vertical-align:top;"
         "width:50px;height:24px}",
         "<div style='height:48px'></div><span data-sbl=2><b data-sbl=3></b></span><aside data-sbl=4></aside>");
    page.reader.scroll_to(90);
    expect_px(box(2)[1], 10);
    expect_px(box(3)[1], 9);
    page.paint();
    CHECK(page.pixel(30, 16) == RGB(0,0,255));

    // An oversized RTL block overflows to the left of its scrollport.
    load("main{direction:rtl;width:260px;height:150px;overflow:auto;margin-top:14px}"
         "section{width:700px;height:650px}header{right:7px;top:auto}", "<section>" + header + "</section>");
    expect_px(box(2)[0], 133);
    expect_px(box(3)[0], 231);
    CHECK(page.reader.scroll_element(1, -90, 0));
    expect_px(box(2)[0], 133);
    expect_px(box(3)[0], 231);
    page.paint();
    CHECK(page.pixel(240, 18) == RGB(0,0,255));

    // The table grid uses a separate paint traversal. Header cells, rows
    // and row groups must all be above ordinary cells during scrolling.
    std::string rows;
    for(int i = 0; i < 12; ++i) rows += "<tr><td></td></tr>";
    for(const std::string target : {"th", "thead tr", "thead"}) {
        load("table{border-collapse:collapse;width:200px}td,th{height:30px;background:lime}th{background:red}"
             + target + "{position:sticky;top:4px}",
             "<div style='height:45px'></div><table><thead data-sbl=4><tr data-sbl=3><th data-sbl=2></th></tr></thead>"
             "<tbody>" + rows + "</tbody></table>");
        page.reader.scroll_to(90);
        expect_px(box(2)[1], 4);
        if(target != "th") expect_px(box(3)[1], 4);
        if(target == "thead") expect_px(box(4)[1], 4);
        page.paint();
        CHECK(page.pixel(75, 10) == RGB(255,0,0));
        hit(75, 10, 2);
        page.reader.scroll_to(410);
        expect_px(box(2)[1], -5);
    }
}
