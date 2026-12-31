#include "fixture.h"
#include "paint_damage.h"
#include "wheel_input.h"

CSS_TEST(scrolling) {
    // The old and new fixed bars are disjoint from most newly exposed rows.
    // Save only a bounded set of rectangles. No invalid pixel may be missed.
    sbl::PaintDamage damage;
    const RECT full{0,0,480,280};
    HRGN dirty_bands = CreateRectRgn(0,268,480,280);
    CHECK(dirty_bands);
    for(RECT r : {RECT{0,22,23,128},RECT{372,0,480,268},RECT{0,10,23,116}}) {
        HRGN band = CreateRectRgnIndirect(&r);
        CHECK(band && CombineRgn(dirty_bands,dirty_bands,band,RGN_OR)!=ERROR);
        DeleteObject(band);
    }
    damage.read(dirty_bands);
    const auto bands = damage.regions(full);
    CHECK(bands.size() >= 2 && bands.size() <= 4);
    for(int y=0; y<full.bottom; ++y) for(int x=0; x<full.right; ++x) {
        if(!PtInRegion(dirty_bands,x,y)) continue;
        CHECK(std::any_of(bands.begin(),bands.end(),[&](const RECT& r){ return PtInRect(&r,{x,y}); }));
    }
    const RECT changed{0,0,485,280};
    CHECK(damage.regions(changed).size()==1 && EqualRect(&damage.regions(changed).front(),&changed));
    DeleteObject(dirty_bands);

    sbl::WheelInput wheel;
    int travel = 0;
    for(int i = 0; i != 8; ++i) {
        const int pixels = wheel.pixels(15, false, 660, 120);
        CHECK(pixels == 14 || pixels == 15);
        travel += pixels;
    }
    CHECK(travel == 113);
    CHECK(wheel.pixels(-120, false, 660, 120) == -travel);
    wheel.configure(1, 2);
    CHECK(wheel.pixels(1, false, 400, 96) == 0);
    CHECK(wheel.zoom(90) == 0);
    CHECK(wheel.pixels(2, true, 600, 96) == 0);
    CHECK(wheel.pixels(1, false, 400, 96) == 1);
    CHECK(wheel.pixels(1, true, 600, 96) == 1);
    CHECK(wheel.zoom(30) == 1);
    CHECK(wheel.pixels(-2, false, 400, 96) == -1);
    CHECK(wheel.zoom(-100) == 0);
    wheel.reset();
    CHECK(wheel.zoom(-20) == 0);
    wheel.configure(0, WHEEL_PAGESCROLL);
    CHECK(wheel.pixels(240, false, 400, 120) == 0);
    CHECK(wheel.pixels(-60, true, 600, 120) == -300);
    wheel.configure(WHEEL_PAGESCROLL, 0);
    CHECK(wheel.pixels(120, false, 481, 144) == 481);
    CHECK(wheel.pixels(120, true, 400, 96) == 0);
    wheel.configure(3, 3);
    for(int i = 0; i < 120; ++i) travel -= wheel.pixels(1, false, 500, 120);
    CHECK(travel == 0);

    CssPage page;
    constexpr int w = 240, h = 145;
    page.resize(w,h);
    const auto compare_full = [&] {
        std::vector<COLORREF> partial;
        for(int y=0; y<h; ++y) for(int x=0; x<w; ++x) partial.push_back(page.pixel(x,y));
        page.paint();
        for(int y=0; y<h; ++y) for(int x=0; x<w; ++x)
            CHECK(page.pixel(x,y) == partial[y*w+x]);
    };
    const auto check_scroll = [&](int target) {
        const auto update = page.scroll_and_paint(target);
        compare_full();
        return update;
    };
    const std::string style = "<!doctype html><style>*{margin:0;padding:0}body{background:white}"
                              "section{height:310px;background:#cba}footer{height:1200px;background:#fac}";
    page.load(style + "</style><section></section><footer></footer>");
    page.paint();
    auto update = check_scroll(7);
    CHECK(update.dy == -7 && !update.repaint_all && update.overlays.empty());
    CHECK(check_scroll(403).repaint_all);
    CHECK(!check_scroll(403).dy);
    unsigned moved = 1;
    CHECK(!page.reader.wheel(10,20,15,false,moved) && !moved);

    // A sticky header travels with the document until it reaches its inset.
    const std::string sticky = style + "nav{position:sticky;top:5px;height:26px;background:lime}"
                                       "nav b{position:fixed;top:61px;right:9px;width:17px;height:19px;background:red}"
                                       "</style><section><div style='height:54px'></div><nav>";
    page.load(sticky + "</nav></section><footer></footer>");
    page.paint();
    for(int top : {12,30,44}) {
        update = check_scroll(top);
        CHECK(update.dy && !update.repaint_all && update.overlays.empty());
    }
    update = check_scroll(56);
    CHECK(!update.repaint_all && !update.overlays.empty() && page.pixel(20,7) == RGB(0,255,0));

    // A viewport-fixed child moves independently, even before the header
    // sticks and after its containing section has left the viewport.
    page.load(sticky + "<b></b></nav></section><footer></footer>");
    page.paint();
    for(int top : {12,44,55,135,222,279,305,367,310,238,120,53,32,0}) {
        update = check_scroll(top);
        CHECK(update.dy && !update.repaint_all && !update.overlays.empty());
        CHECK(page.pixel(220,70) == RGB(255,0,0));
    }

    page.load(style + "header{position:fixed;bottom:6px;right:4px;width:50px;height:27px;"
                      "background:red;box-shadow:0 -4px 0 blue}nav{position:sticky;top:7px;"
                      "width:130px;height:28px;background:lime}nav div{height:31px;width:50px;"
                      "outline:3px solid #404;position:relative;left:10px;background:blue}"
                      "</style><header></header><section><p style='height:42px'></p>"
                      "<nav><div></div></nav></section><footer></footer>");
    page.paint();
    for(int top : {8,33,52,91,210,274,284,289,298,336,301,260,136,32,0}) {
        update = check_scroll(top);
        CHECK(update.dy && !update.repaint_all && !update.overlays.empty());
        CHECK(page.pixel(201,125) == RGB(255,0,0));
    }
    page.load(style + "section{background:linear-gradient(red,blue) fixed}</style><section></section><footer></footer>");
    page.paint();
    CHECK(check_scroll(12).repaint_all);

    page.load(style + "header{position:fixed;left:9px;top:44px;width:52px;height:13px;background:#333;"
                      "transform:rotate(-30deg)}header b{display:block;width:22px;height:12px;"
                      "transform:translate(15px,-6px);box-shadow:6px 6px 0 blue;background:lime}"
                      "nav{position:sticky;top:0;width:78px;height:55px;overflow:auto;background:red}"
                      "nav article{height:204px;width:56px;background:purple}"
                      "</style><header><b></b></header><section><nav><article></article></nav></section><footer></footer>");
    page.paint();
    for(int top : {7,84,141,255,280,320,284,210,135,37,0}) CHECK(!check_scroll(top).repaint_all);

    // Paint-only animation samples still advance when offscreen. Empty boxes
    // have no coverage, while overflowing descendants and fixed children do.
    page.load(style + "</style><div data-sbl=1 style='opacity:.5'></div><section></section>"
                      "<div data-sbl=2 style='opacity:.4;width:50px;height:25px;background:red'></div>"
                      "<div data-sbl=3 style='opacity:.5;height:0'><div style='width:20px;height:20px;"
                      "background:blue;position:relative;top:-263px'></div></div>"
                      "<footer><div data-sbl=4 style='position:fixed;left:30px;top:12px;opacity:.4;"
                      "width:20px;height:20px;background:lime'></div></footer>");
    RECT dirty{};
    CHECK(page.reader.sample_opacity({{1,.25f},{2,.75f}}, &dirty) == false && IsRectEmpty(&dirty));
    CHECK(page.reader.sample_opacity({{3,.3f}}, &dirty) == true && dirty.top <= 72 && dirty.bottom >= 92);
    CHECK(page.reader.sample_opacity({{4,.6f}}, &dirty) == true && dirty.left <= 30 && dirty.right >= 50 &&
          dirty.top <= 12 && dirty.bottom >= 32 && dirty.bottom < h);
    page.reader.scroll_to(310);
    page.paint();
    CHECK(GetGValue(page.pixel(6,6)) >= 62 && GetGValue(page.pixel(6,6)) <= 65);
    CHECK(page.reader.sample_opacity({{2,.75f}}) == false);
    CHECK(page.reader.sample_opacity({{2,.5f}}, &dirty) == true && dirty.top == 0 && dirty.bottom < 30);
    CHECK(!page.reader.sample_opacity({{2,1.f}}).has_value());

    // Resize creates and removes a nested scroller. Wheel input must fall
    // through at its edges unless the element explicitly contains the chain.
    page.load(style + "main{width:95px;height:60px}section{width:300px;background:linear-gradient(35deg,blue,red)}"
                      "@media(max-width:260px){main{overflow:auto}}"
                      "</style><main data-sbl=2><section></section></main><footer></footer>");
    page.paint();
    CHECK(page.reader.wheel(20,20,4,false,moved,&dirty) && moved==2);
    CHECK(dirty.left == 0 && dirty.top == 0 && dirty.right == 96 && dirty.bottom == 61);
    page.paint(dirty);
    compare_full();
    CHECK(page.reader.wheel(20,20,8,true,moved,&dirty) && moved==2);
    page.paint(dirty);
    compare_full();
    CHECK(page.reader.layout_box(2).scroll_top == 4 && page.reader.layout_box(2).scroll_left == 8);
    CHECK(page.reader.wheel(20,20,280,false,moved) && moved==2);
    CHECK(!page.reader.wheel(20,20,4,false,moved,&dirty) && IsRectEmpty(&dirty));
    page.resize(390,h);
    CHECK(!page.reader.wheel(20,20,-4,false,moved));
    page.resize(w,h);
    CHECK(page.reader.wheel(20,20,4,false,moved) && moved==2);

    // The frontmost sibling wins a hit test even when it isn't scrollable.
    // A translated scrollport and an overflowing positioned descendant can
    // both sit well outside their parent's normal-flow bounds.
    page.load(style + "main{width:85px;height:66px;overflow:auto;transform:translate(105px,21px)}"
                      "header{position:fixed;left:130px;top:20px;width:60px;height:24px;z-index:4;background:blue}"
                      "section{background:linear-gradient(red,lime)}"
                      "</style><main data-sbl=3><section></section></main><header></header><footer></footer>");
    page.paint();
    CHECK(!page.reader.wheel(30,32,4,false,moved));
    CHECK(!page.reader.wheel(146,32,4,false,moved));
    CHECK(page.reader.wheel(112,32,4,false,moved,&dirty) && moved==3);
    CHECK(dirty.left == 104 && dirty.top == 20 && dirty.right == 191 && dirty.bottom == 88);
    page.paint(dirty);
    compare_full();
    page.load(style + "main{height:24px;position:relative;top:530px}aside{position:absolute;top:-492px;"
                      "width:110px;height:60px;overflow:auto}</style><main><aside data-sbl=4>"
                      "<section></section></aside></main><footer></footer>");
    CHECK(page.reader.wheel(22,58,12,false,moved) && moved==4);
}
