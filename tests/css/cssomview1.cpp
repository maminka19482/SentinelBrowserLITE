#include "fixture.h"
#include "document.h"
#include "site_data.h"

#include <memory>
#include <string>
#include <vector>

static void pending_geometry();

CSS_TEST(cssomview1) {
    pending_geometry();
    // DOMRectReadOnly / DOMRect edge calculation, mutation and serialization.
    {
        const auto u = css_script(R"JS(
            const eq = (a, b, tag) => { if (a !== b) throw Error(tag + ': ' + a + ' != ' + b); };
            const r = new DOMRectReadOnly(10, 20, 30, 40);
            if (!(r instanceof DOMRectReadOnly) || r instanceof DOMRect) throw Error('DOMRectReadOnly class');
            eq(r.x, 10, 'x'); eq(r.y, 20, 'y');
            eq(r.width, 30, 'width'); eq(r.height, 40, 'height');
            eq(r.left, 10, 'left'); eq(r.top, 20, 'top');
            eq(r.right, 40, 'right'); eq(r.bottom, 60, 'bottom');
            const j = r.toJSON();
            eq(j.x, 10, 'json x'); eq(j.left, 10, 'json left');
            eq(j.right, 40, 'json right'); eq(j.top, 20, 'json top');
            eq(j.bottom, 60, 'json bottom'); eq(j.height, 40, 'json height');
            const neg = new DOMRectReadOnly(100, 80, -30, -40);
            eq(neg.width, -30, 'neg width'); eq(neg.height, -40, 'neg height');
            eq(neg.left, 70, 'neg left'); eq(neg.right, 100, 'neg right');
            eq(neg.top, 40, 'neg top'); eq(neg.bottom, 80, 'neg bottom');
            const m = new DOMRect(5, 6, 10, 20);
            if (!(m instanceof DOMRect) || !(m instanceof DOMRectReadOnly)) throw Error('prototype');
            eq(m.right, 15, 'mut right'); eq(m.bottom, 26, 'mut bottom');
            m.width = -10;
            eq(m.left, -5, 'neg mut left'); eq(m.right, 5, 'neg mut right');
            m.x = 20;
            eq(m.left, 10, 'mut x left'); eq(m.right, 20, 'mut x right');
            const f = DOMRect.fromRect({x: 5, y: 6, width: 20, height: 30});
            eq(DOMRect.fromRect({left: 5, right: 25}).width, 0, 'ignore non-dictionary fields');
            eq(Reflect.set(r, 'x', 99), false, 'readonly x');
            eq(r.x, 10, 'unchanged x');
            m.width = undefined;
            eq(Number.isNaN(m.width), true, 'undefined setter');
            if (!(f instanceof DOMRect)) throw Error('fromRect class');
            eq(f.x, 5, 'fromRect x'); eq(f.y, 6, 'fromRect y');
            eq(f.width, 20, 'fromRect width'); eq(f.height, 30, 'fromRect height');
            const fro = DOMRectReadOnly.fromRect({x: 3, y: 4, width: 7, height: -9});
            if (!(fro instanceof DOMRectReadOnly) || fro instanceof DOMRect) throw Error('fromRectReadOnly class');
            eq(fro.right, 10, 'fromRectReadOnly right');
            eq(fro.top, -5, 'fromRectReadOnly negative top');
            eq(fro.bottom, 4, 'fromRectReadOnly negative bottom');
            document.title = 'rects';
        )JS");
        CHECK(u.title == "rects");
    }

    // The geometry bridge is only installed when a Reader view is attached, so parse
    // the markup into node IDs and load the same markup into the Reader for layout.
    const std::string html =
        "<style>body{margin:0}#a{position:absolute;left:20px;top:30px;width:80px;height:40px}"
        "#b{display:none}#c{width:50%;height:20px;padding:2px;border:1px solid}"
        "#v{visibility:hidden;position:absolute;left:200px;top:10px;width:12px;height:14px}</style>"
        "<div id='a'></div><div id='b'></div><div id='c'></div><div id='v'></div><script>0</script>";
    const auto doc = sbl::parse_document(html);
    CHECK(!doc.nodes.empty());
    CssPage page;
    page.load_snapshot(doc.markup);
    auto data = std::make_shared<sbl::SiteData>();
    sbl::Script script(data, data->new_session(), &page.reader);

    const std::string measure = R"JS(
        const a = document.getElementById('a'), b = document.getElementById('b'),
              c = document.getElementById('c'), v = document.getElementById('v'),
              detached = document.createElement('div');
        const eq = (v, expected, tag) => { if (v !== expected) throw Error(tag + ': ' + v + ' != ' + expected); };
        const ra = a.getBoundingClientRect();
        if (!(ra instanceof DOMRect)) throw Error('DOMRect result');
        eq(ra.left, 20, 'a.left'); eq(ra.top, 30, 'a.top');
        eq(ra.right, 100, 'a.right'); eq(ra.bottom, 70, 'a.bottom');
        eq(ra.width, 80, 'a.width'); eq(ra.height, 40, 'a.height');
        eq(a.offsetWidth, 80, 'a.offsetWidth'); eq(a.offsetHeight, 40, 'a.offsetHeight');
        // Snapshot semantics: mutating one rect cannot affect later measurements.
        ra.x = 999; ra.width = -5;
        eq(a.getBoundingClientRect().left, 20, 'snapshot left');
        eq(a.getBoundingClientRect().width, 80, 'snapshot width');
        eq(c.getBoundingClientRect().width, 266, 'c percentage width');
        eq(c.offsetWidth, 266, 'border box width');
        eq(c.offsetHeight, 26, 'border box height');
        // Hidden and detached boxes have no layout box.
        const rb = b.getBoundingClientRect(), rd = detached.getBoundingClientRect();
        eq(rb.width, 0, 'hidden width'); eq(rb.height, 0, 'hidden height');
        eq(rb.left, 0, 'hidden left'); eq(rd.right, 0, 'detached right');
        eq(b.offsetWidth, 0, 'hidden offsetWidth');
        eq(b.offsetHeight, 0, 'hidden offsetHeight');
        eq(detached.offsetWidth, 0, 'detached offsetWidth');
        eq(detached.offsetHeight, 0, 'detached offsetHeight');
        // visibility:hidden still generates a box, so its geometry is reported.
        const rv = v.getBoundingClientRect();
        eq(rv.left, 200, 'visibility left'); eq(rv.width, 12, 'visibility width');
        eq(rv.height, 14, 'visibility height');
        eq(v.offsetWidth, 12, 'visibility offsetWidth');
        // Preserve this snapshot across the viewport resize below.
        const preserved = c.getBoundingClientRect();
        window.addEventListener('resize', function () {
            const fresh = c.getBoundingClientRect();
            document.title = [window.innerWidth, window.innerHeight,
                preserved.width, preserved.right, fresh.width, fresh.right,
                a.getBoundingClientRect().left, a.getBoundingClientRect().width].join(',');
        });
        document.title = 'geometry';
    )JS";
    auto u = script.start("https://example.org/", "", doc.nodes, std::vector<std::string>{measure}, {520, 340, 96});
    while (script.starting()) u = script.tick();
    CHECK(!u.interrupted);
    CHECK(u.title == "geometry");

    // Resize the Reader layout, then notify the script runtime of the new viewport.
    page.resize(300, 200);
    u = script.resize({300, 200, 96});
    CHECK(!u.interrupted);
    CHECK(u.title == "300,200,266,266,156,156,20,80");
}

static void pending_geometry() {
    auto doc = sbl::parse_document(
        "<style>body{margin:0}.popup{width:180px;height:450px;background:red}</style>"
        "<main><div id='original' style='width:58px;height:10px'></div></main><script>0</script>");
    CssPage page;
    page.load_snapshot(doc.markup);
    auto data = std::make_shared<sbl::SiteData>();
    sbl::Script script(data, data->new_session(), &page.reader);
    auto update = script.start("https://example.org/", "", doc.nodes, {R"JS(
        const popup = document.createElement('div');
        popup.className = 'popup';
        popup.style.cssText = 'position:fixed;top:0;left:0;box-sizing:border-box';
        document.querySelector('main').appendChild(popup);
        const first = popup.getBoundingClientRect();
        popup.style.maxHeight = '300px';
        const second = popup.getBoundingClientRect();
        const widths = [popup.offsetWidth, popup.clientWidth, popup.getClientRects()[0].width];
        popup.style.left = (innerWidth - second.width)/2 + 'px';
        popup.style.top = (innerHeight - second.height)/2 + 'px';
        const last = popup.getBoundingClientRect();
        document.title = [first.width,first.height,second.height,...widths,last.left,last.top].join(',');
        popup.textContent = 'after measurement';
    )JS"}, {520,340,96}, {}, {}, {}, {}, true, &doc);
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted);
    if (update.title != "180,450,300,180,180,180,170,20") std::fprintf(stderr,"geometry = %s\n",update.title.c_str());
    CHECK(update.title == "180,450,300,180,180,180,170,20");
    CHECK(update.html.find("after measurement") != std::string::npos);
    CHECK(doc.replace_markup(std::move(update.html), update.source_offsets));
    page.load_snapshot(doc.markup);
    CHECK(page.reader.elements_at(190, 45, true).size() == 1);
}
