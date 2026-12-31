#include "fixture.h"
#include <cmath>

namespace {
void near_px(double actual, double expected) {
    if(std::abs(actual - expected) > .1) std::fprintf(stderr, "got %.3f, expected %.3f\n", actual, expected);
    CHECK(std::abs(actual - expected) <= .1);
}
}

CSS_TEST(layout_sizing) {
    const auto accepts = [](const std::string& name, const std::string& value) {
        return sbl::supports_property(name, &value);
    };
    for(const auto* axis : {"grid-template-columns", "grid-template-rows"}) {
        CHECK(accepts(axis, "minmax(10px,1fr) repeat(auto-fill,90px)"));
        CHECK(accepts(axis, "repeat(auto-fit,minmax(min-content,100px))"));
        CHECK(!accepts(axis, "auto repeat(auto-fill,90px)"));
        CHECK(!accepts(axis, "repeat(auto-fit,90px) 1fr"));
        CHECK(!accepts(axis, "repeat(2,1fr) repeat(auto-fill,90px)"));
        CHECK(!accepts(axis, "repeat(auto-fit,fit-content(80px))"));
    }
    CHECK(accepts("grid-column-start", "span 2 item"));
    CHECK(accepts("grid-column-start", "2 item span"));
    CHECK(!accepts("grid-column-start", "2 span item"));
    CHECK(!accepts("grid-row", "item span 2 / 3"));

    CssPage page;
    const auto box = [&](unsigned id) { return page.reader.client_rect(id); };
    const auto width = [&](unsigned id) { auto b = box(id); return b[2] - b[0]; };
    const auto height = [&](unsigned id) { auto b = box(id); return b[3] - b[1]; };
    const auto render = [&](const std::string& rules, const std::string& content) {
        page.load("<!doctype html><style>*{margin:0;padding:0;border:0;font:16px/20px Arial}"
                  "main{display:grid;gap:10px}i{display:inline-block;vertical-align:top;width:50px;height:15px}" +
                  rules + "</style><main data-sbl=1>" + content + "</main>");
    };
    // A search field with a long inner control may shrink in a flexible column.
    const std::string nav = "<aside data-sbl=2></aside><section data-sbl=3><div style='width:320px;height:35px'></div></section>";
    const std::string columns = "main{width:240px;grid-template-columns:80px 1fr}";
    render(columns + "section{min-width:0}", nav);
    near_px(width(3), 150);
    render(columns + "section{min-width:45px;padding:10px}", nav);
    near_px(width(3), 150);
    render(columns + "section{overflow:auto}", nav);
    near_px(width(3), 150);
    render(columns + "section{overflow:clip}", nav);
    near_px(width(3), 320);
    render(columns + "section{min-width:0;width:75%}", nav);
    near_px(width(3), 112.5);
    render(columns + "section{min-width:0;width:210px}", nav);
    near_px(width(3), 210);
    render(columns + "section{min-width:0;min-width:-10px}", nav);
    near_px(width(3), 150);
    render("main{width:240px;grid-template-columns:80px min-content}section{overflow:auto}", nav);
    near_px(width(3), 320);
    render("main{width:240px;grid-template-columns:80px fit-content(120px)}section{min-width:0}", nav);
    near_px(width(3), 120);

    // Three cards (120px minimum) plus two gutters fit at 380px exactly.
    const std::string cards = "<article data-sbl=2></article><article data-sbl=3></article>";
    const std::string row = "article{height:25px;background:blue}main{gap:8px 10px;"
                            "grid-template-columns:repeat(auto-fit,minmax(120px,1fr))}";
    render(row + "main{width:379px}", cards + "<article data-sbl=4></article>");
    near_px(width(2), 184.5);
    near_px(box(4)[1], 33);
    render(row + "main{width:380px}", cards + "<article data-sbl=4></article>");
    near_px(width(2), 120);
    near_px(box(4)[0], 260);
    near_px(box(4)[1], 0);
    render(row + "main{width:510px}", cards);
    near_px(width(2), 250);
    near_px(box(3)[0], 260);
    page.paint();
    CHECK(page.pixel(505, 10) == RGB(0,0,255));
    CHECK(page.pixel(255, 10) != RGB(0,0,255));
    render(row + "main{width:510px;grid-template-columns:repeat(auto-fill,minmax(120px,1fr))}", cards);
    near_px(width(2), 120);
    near_px(box(3)[0], 130);
    render(row + "main{width:329px;grid-template-columns:70px repeat(auto-fit,minmax(120px,1fr))}",
           cards + "<article data-sbl=4></article>");
    near_px(box(4)[1], 33);

    render(row + "main{width:380px;grid-template-columns:repeat(auto-fit,90px) 1fr}", cards);
    near_px(width(2), 185);

    // The middle pane retains its natural height until its grid gets a binding height limit.
    const std::string panes = "<header></header><section data-sbl=2><div style='height:300px'></div></section>"
                              "<footer data-sbl=3></footer>";
    const std::string rows = "main{grid-template-rows:auto 1fr auto}header,footer{height:25px}section{min-height:0}";
    render(rows, panes);
    near_px(height(1), 370);
    near_px(height(2), 300);
    render(rows + "main{min-height:220px}", panes);
    near_px(height(1), 370);
    render(rows + "main{max-height:220px}section{overflow:auto}", panes);
    near_px(height(1), 220);
    near_px(height(2), 150);
    near_px(box(3)[1], 195);
    render(rows + "main{height:220px}section{height:100%;min-height:auto}", panes);
    near_px(height(2), 300);
    render(rows + "main{height:220px}section{height:100%;min-height:0}", panes);
    near_px(height(2), 150);
    render("main{grid-template-rows:1fr 2fr}header{height:25px}section{min-height:0}",
           "<section data-sbl=2><div style='height:300px'></div></section><footer data-sbl=3></footer>");
    near_px(height(2), 300);
    near_px(height(3), 600);

    // A spanning heading leaves the fixed sidebar intact. An intrinsic grid
    // divides the remaining space in proportion to its flexible tracks.
    const std::string spread = "<header style='grid-column:span 2'><div style='width:320px;height:35px'></div></header>"
                               "<aside data-sbl=2><div style='width:65px'></div></aside>"
                               "<section data-sbl=3 style='min-width:0'><div style='width:135px'></div></section>";
    render("main{width:240px;grid-template-columns:auto 1fr}", spread);
    near_px(width(2), 65);
    near_px(width(3), 165);
    render("main{width:max-content;grid-template-columns:1fr 2fr}", spread);
    near_px(width(1), 320);
    near_px(width(2), 310.0 / 3);
    near_px(width(3), 620.0 / 3);
    render("main{width:max-content;grid-template-columns:auto auto}", spread);
    near_px(width(2), 120);
    near_px(width(3), 190);

    // Percentages and fractional tracks resolve against the grid's final height.
    const std::string stack = "<section data-sbl=2 style='min-height:0'><div style='height:300px'></div></section>"
                              "<aside data-sbl=3><div style='height:25px'></div></aside>";
    render("main{grid-template-rows:50% 50%;max-height:200px;align-content:center}", stack);
    near_px(height(1), 200);
    near_px(height(2), 100);
    near_px(box(3)[1], 105);
    render("main{grid-template-rows:minmax(0,.5fr) 100px}", stack);
    near_px(height(1), 260);
    near_px(height(2), 75);
    render("main{grid-template-rows:auto auto;min-height:400px;align-content:space-between}", stack);
    near_px(box(3)[1], 375);
    render(columns + "section{height:60px;aspect-ratio:2}", nav);
    near_px(width(3), 320);
    render(columns + "section{height:60px;aspect-ratio:2;min-width:0}", nav);
    near_px(width(3), 120);
    render(columns + "section{height:60px;aspect-ratio:2;min-width:0;justify-self:stretch}", nav);
    near_px(width(3), 150);

    // The initial shrink weights use the two inner max-content widths, 250 and 135.
    const std::string toolbar = "<section data-sbl=2><i></i><i></i><i></i><i></i><i></i></section>"
                                "<aside data-sbl=3><div style='width:135px;height:28px'></div></aside>";
    const std::string flex = "main{display:flex;width:220px}section,aside{flex:auto;min-width:0}";
    render(flex, toolbar);
    near_px(width(2), 210.0 * 250 / 385);
    near_px(width(3), 210.0 * 135 / 385);
    render(flex + "section{max-width:150px}", toolbar);
    near_px(width(2), 210.0 * 250 / 385);
    render(flex + "section{box-sizing:border-box;padding:10px}", toolbar);
    near_px(width(2), 20 + 190.0 * 250 / 385);
    render(flex + "section{flex-shrink:0}", toolbar);
    near_px(width(2), 250);
    near_px(width(3), 0);
    render(flex + "section{flex-basis:fit-content}", toolbar);
    near_px(width(2), 210.0 * 220 / 355);
    const auto strip = "<aside style='width:65px;flex:none'></aside>"
                       "<section data-sbl=2><i></i><i></i><i></i><i></i><i></i></section>";
    render("main{display:inline-flex;width:min-content}section{flex:1 0 100px}", strip);
    near_px(width(1), 175);
    render("main{display:inline-flex;width:min-content;flex-wrap:wrap;gap:0}section{flex:1 0 100px}", strip);
    near_px(width(1), 65);
    near_px(width(2), 100);

    // Responsive storefront with a full-width toolbar and a nested grid of flex cards.
    const std::string shop = R"CSS(
        *{box-sizing:border-box}
        main{padding:12px;grid-template-columns:72px minmax(0,1fr);gap:8px}
        header{display:flex;gap:8px;grid-column:1/-1;align-items:center;height:44px}
        header span{width:55px;flex:none}
        label{flex:1 1 auto;min-width:0;overflow:hidden;white-space:nowrap;border:1px solid red;padding:6px}
        section{display:grid;gap:9px 12px;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));align-content:start}
        article{min-width:0;border:1px solid blue;padding:6px;display:flex;flex-direction:column;gap:6px}
        figure{width:100%;aspect-ratio:2;background:green}
        h2{height:24px;white-space:nowrap;overflow:hidden}
        footer{display:flex;justify-content:space-between;gap:4px}footer b{width:38px;height:28px}
    )CSS";
    const auto product = [](int id) {
        return "<article data-sbl=" + std::to_string(id) + "><figure></figure><h2>Winter blend</h2>"
               "<footer><b>$24</b><b>Buy</b></footer></article>";
    };
    const auto catalog = "<header><span>Home</span><label data-sbl=2>Search for coffee, tea, spices and kitchen supplies"
                         "</label><span>Basket</span></header><nav>Offers</nav><section>" +
                         product(3) + product(4) + product(5) + product(6) + "</section>";
    page.resize(371, 340);
    render(shop, catalog);
    near_px(width(2), 221);
    near_px(width(3), 267);
    near_px(box(4)[1], 277.5);
    page.resize(510, 340);
    page.paint();
    near_px(width(2), 360);
    near_px(width(3), 197);
    near_px(box(4)[0], 301);
    near_px(box(5)[1], 242.5);
    CHECK(page.pixel(110, 80) == RGB(0,128,0));
    CHECK(page.pixel(295, 80) != RGB(0,128,0));
    render(shop + "main{direction:rtl}", catalog);
    near_px(box(3)[0], 221);
    near_px(box(4)[0], 12);
}

