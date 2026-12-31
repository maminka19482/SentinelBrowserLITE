#include "fixture.h"
#include "document.h"

namespace {
std::string article(int before, int after, const std::string& options = {}, bool insert = false) {
    return "<style>body{margin:0}#lead{height:" + std::to_string(before) + "px}"
        "#read{height:90px;background:lime}footer{display:block;height:" + std::to_string(after) + "px}" +
        options + "</style><div id=lead data-sbl=10></div>" +
        (insert ? "<div style='height:18px' data-sbl=13></div>" : "") +
        "<div id=read data-sbl=11></div><footer data-sbl=12></footer>";
}

void anchoring() {
    CssPage page;
    page.resize(200,100);
    const auto update = [&](const std::string& html) { CHECK(page.reader.load_page(html,page.data,16,true)); };
    page.load(article(200,400));
    page.reader.scroll_to(210);
    update(article(200,800)); // Content below the viewport cannot move it.
    CHECK(page.reader.scroll() == 210);
    update(article(245,800));
    CHECK(page.reader.scroll() == 255 && page.reader.client_rect(11)[1] == -10);
    update(article(245,800,{},true)); // The anchor's sibling index changed.
    CHECK(page.reader.scroll() == 273 && page.reader.client_rect(11)[1] == -10);
    page.paint();
    CHECK(page.pixel(40,79) == RGB(0,255,0) && page.pixel(40,80) == RGB(255,255,255));
    update(article(100,800));
    CHECK(page.reader.scroll() == 110);
    page.reader.scroll_to(0);
    update(article(240,800));
    CHECK(page.reader.scroll() == 0);

    for(const auto* rules : {"html{overflow-anchor:none}","body{overflow-anchor:none}#read{overflow-anchor:auto}"}) {
        page.load(article(200,400,rules));
        page.reader.scroll_to(210);
        update(article(250,400,rules));
        CHECK(page.reader.scroll() == 210);
    }
    // Static pages don't need a serialized script DOM. Preserve scroll even
    // when an ancestor has no marker, and ignore a sticky header as an anchor.
    const auto feed = [](int h) {
        return "<style>body{margin:0}nav{display:block;position:sticky;top:0;height:15px}"
            "section{display:block;height:80px;overflow:auto}p{margin:0;height:65px}</style>"
            "<section data-sbl=1><nav></nav><div style='height:" + std::to_string(h) +
            "px'></div><p>Visible</p><div style='height:200px'></div></section>";
    };
    page.load(feed(120));
    CHECK(page.reader.scroll_element(1,0,140));
    update(feed(165));
    CHECK(page.reader.layout_box(1).scroll_top == 185);
    CHECK(page.reader.scroll() == 0);
}

void initial_targets() {
    CssPage page;
    page.resize(220,110);
    const std::string markup = "<style>html{scroll-padding-top:8px}body{margin:0}"
        ".start{scroll-initial-target:nearest;scroll-margin:4px}"
        "#port{width:150px;height:80px;overflow:auto;scroll-padding-top:3px}"
        ".old{scroll-start-target:auto}.ignore{scroll-initial-target:none}</style>"
        "<div class=ignore style='height:160px'></div><div class=start id=port data-sbl=1>"
        "<div style='height:100px'></div><div class=old style='height:50px;background:blue' data-sbl=2></div>"
        "<div class=start style='height:130px'></div></div><div class=start style='height:300px'></div>";
    page.load(markup);
    CHECK(page.reader.scroll() == 148);
    CHECK(page.reader.layout_box(1).scroll_top == 97);
    page.paint();
    CHECK(page.pixel(25,17) == RGB(0,0,255));
    page.reader.scroll_to(0);
    CHECK(page.reader.scroll_element(1,0,0));
    CHECK(page.reader.load_page(markup, page.data, 16, true));
    CHECK(!page.reader.scroll() && !page.reader.layout_box(1).scroll_top);

    // The rule is already parsed, but a panel only appears in a later
    // snapshot. Respect a prior root scroll without suppressing the panel.
    page.load("<style>.start{scroll-initial-target:nearest}body{margin:0}</style>"
              "<div style='height:800px'></div>");
    page.reader.scroll_to(45);
    CHECK(page.reader.load_page(markup, page.data, 16, true));
    CHECK(page.reader.scroll() == 45 && page.reader.layout_box(1).scroll_top == 97);
    CHECK(page.reader.scroll_element(1,0,0));
    CHECK(page.reader.load_page(markup, page.data, 16, true));
    CHECK(page.reader.scroll() == 45 && page.reader.layout_box(1).scroll_top == 0);
}

void snap_targets() {
    const auto document = sbl::parse_document(R"HTML(<style>
        body{margin:0}#port{height:80px;width:150px;overflow:auto;scroll-snap-type:block mandatory}
        #port>div{scroll-snap-align:start;height:80px;background:silver}
        #port>div:snapped{background:lime}#port>div:snapped-inline{background:red}
        #port>div:snapped-block>div{background:blue;height:15px}
      </style><div id=port><div id=a><div></div></div><div id=b><div></div></div>
        <div id=c><div></div></div></div><script>0</script>)HTML");
    CssPage page;
    page.load_snapshot(document.markup);
    page.paint();
    CHECK(page.pixel(20,10) == RGB(0,0,255) && page.pixel(20,30) == RGB(0,255,0));
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", document.nodes, {R"JS(
      try {
        function verify(id) {
          let target = document.getElementById(id);
          if (!target.matches(':snapped:snapped-y:snapped-block') || target.matches(':snapped-x,:snapped-inline') ||
              document.querySelectorAll(':snapped').length !== 1) throw Error('wrong snap target ' + id);
        }
        verify('a');
        const port = document.getElementById('port');
        port.scrollTop = 75;
        if (port.scrollTop !== 80) throw Error('scroll failed');
        verify('b');
        document.title='ok';
      } catch(e) { document.title=String(e); }
    )JS"}, {520,340,96});
    while(script.starting()) result = script.tick();
    if(result.title != "ok") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(!result.interrupted && result.title == "ok");
    page.paint();
    CHECK(page.pixel(20,10) == RGB(0,0,255) && page.pixel(20,30) == RGB(0,255,0));
    unsigned moved = 0;
    CHECK(page.reader.wheel(20,35,50,false,moved) && moved);
    CHECK(page.reader.layout_box(moved).scroll_top == 160);
    page.paint();
    CHECK(page.pixel(20,30) == RGB(0,255,0));

    page.resize(200,100);
    page.load("<style>html{scroll-snap-type:y mandatory}body{margin:0}div{height:100px;scroll-snap-align:start}"
              "div:snapped-y{background:red}</style><div></div><div></div><div></div>");
    page.paint();
    CHECK(page.pixel(20,10) == RGB(255,0,0));
    auto update = page.scroll_and_paint(100);
    CHECK(update.repaint_all && page.pixel(20,10) == RGB(255,0,0));
    update = page.scroll_and_paint(140);
    CHECK(update.repaint_all && page.pixel(20,10) != RGB(255,0,0));
}

void oversized_snap_areas() {
    CssPage page;
    page.resize(200,100);
    page.load(R"HTML(<!doctype html><style>
        html{scroll-snap-type:y mandatory;scroll-padding:10% 0 15px}body{margin:0}
        div{height:100px;scroll-snap-align:start}
        #story{height:250px;scroll-snap-align:center;scroll-margin:5px 0 8px;scroll-snap-stop:always}
        #story:snapped-block{background:lime}
    </style><div data-sbl=1></div><div data-sbl=2 id=story></div><div data-sbl=3></div>)HTML");
    const auto check = [&](unsigned port, double request, bool relative, double expected, unsigned node) {
        const auto pos = page.reader.scroll_destination(port, 0, request, relative);
        if(pos.y != expected || pos.block_target != node)
            std::fprintf(stderr, "scroll port %u to %g landed at %g on %u, expected %g on %u\n",
                         port, request, pos.y, pos.block_target, expected, node);
        CHECK(pos.y == expected && pos.block_target == node);
    };
    // [95,358] covers [10,85] for scroll positions 85 through 273.
    check(0, 80, false, 85, 2);
    check(0, 115, false, 115, 2);
    check(0, 300, false, 273, 2);
    check(0, 330, false, 340, 3);
    check(0, 345, true, 85, 2);
    page.reader.scroll_to(115);
    page.paint();
    CHECK(page.pixel(10,30) == RGB(0,255,0));
    check(0, 250, true, 250, 2);
    check(0, 340, true, 340, 3);
    check(0, 100, true, 100, 2);
    CHECK(page.reader.scroll_destination(0, 0, 0, false, 2, 0, 1).y == 179);
    page.reader.scroll_to(340);
    check(0, 15, true, 273, 2);
    check(0, 15, false, 15, 1); // Padding also makes the first box oversized.

    // Nested sections contribute aligned positions in their enclosing area.
    // A separate scrolling box owns its descendants' positions exclusively.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}.port{overflow:auto;height:100px;scroll-snap-type:y mandatory}
        .section{height:600px;scroll-snap-align:start}.snap{scroll-snap-align:start;height:50px}
    </style><div class=port data-sbl=1><div class=section data-sbl=2>
        <div style="height:160px"></div><div class=snap data-sbl=3></div><div class=snap data-sbl=4></div>
        <div style="height:50px"></div><div class=snap data-sbl=5></div>
        <div class=port data-sbl=6><div class=section data-sbl=7>
            <div style="height:40px"></div><div class=snap data-sbl=8></div><div class=snap data-sbl=9></div>
        </div></div>
    </div></div>)HTML");
    check(1, 75, false, 75, 2);
    check(1, 178, false, 160, 3);
    check(1, 278, false, 310, 5); // Separation exactly equals the snapport.
    check(1, 420, false, 420, 2);
    CHECK(page.reader.scroll_element(1,0,160));
    check(1, 175, true, 210, 4);
    check(6, 62, false, 40, 8);
    check(6, 155, false, 155, 7);
    CHECK(page.reader.scroll_element(6,0,155));
    check(6, 80, true, 90, 9);
    check(1, 420, false, 420, 2);

    // The physical scroll range follows the port, but an oversized target's
    // start edge follows its own reading direction.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}div{width:100px;height:40px;overflow:auto;scroll-snap-type:inline mandatory}
        div>div{width:320px;height:20px;overflow:visible;scroll-snap-type:none;scroll-snap-align:none start}
        .rtl{direction:rtl}.ltr{direction:ltr}
    </style><div data-sbl=1><div class=rtl data-sbl=2></div></div>
        <div class=rtl data-sbl=3><div class=ltr data-sbl=4></div></div>)HTML");
    auto pos = page.reader.scroll_destination(1, 72, 0, true);
    CHECK(pos.x == 72 && pos.inline_target == 2 && !pos.block_target);
    CHECK(page.reader.scroll_destination(1, 0, 0, false, 2, 1).x == 220);
    pos = page.reader.scroll_destination(3, -80, 0, true);
    CHECK(pos.x == -80 && pos.inline_target == 4 && !pos.block_target);
    CHECK(page.reader.scroll_destination(3, 0, 0, false, 4, 1).x == -220);
}
}

CSS_TEST(scroll_layout) {
    const auto result = css_script(R"JS(
        const cases = [['overflow-anchor','auto','no'], ['scroll-initial-target','nearest','auto'],
                       ['scroll-start-target','auto','nearest']];
        document.title = cases.every(([p,v,bad]) => CSS.supports(p,v) && CSS.supports(p,'none') &&
          !CSS.supports(p,bad) && !CSS.supports(p,v+' none')) && !CSS.supports('selector(:snapped())') ? 'ok' : 'bad';
    )JS");
    CHECK(result.title == "ok");
    anchoring();
    initial_targets();
    snap_targets();
    oversized_snap_areas();
}
