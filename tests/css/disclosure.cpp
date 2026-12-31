#include "fixture.h"
#include "document.h"

CSS_TEST(disclosure) {
    auto data = sbl::parse_document(R"(<style>body{margin:0}summary{height:24px;background:blue}
        p{height:48px;margin:0;background:red}</style>
        <details><summary>Show</summary><p>Secret</p></details>)");
    CHECK(!data.nodes.empty());
    sbl::Script script;
    auto u = script.start("https://example.org/", "", data.nodes, {});
    while (script.starting()) u = script.tick();
    CHECK(!u.interrupted && !u.html.empty());
    CssPage page;
    page.load_snapshot(u.html);
    page.paint();
    CHECK(page.pixel(220, 12) == RGB(0, 0, 255));
    CHECK(page.pixel(220, 39) != RGB(255, 0, 0));
    CHECK(page.reader.focus_next(false));
    CHECK(page.reader.key(VK_SPACE, false, false));
    auto events = page.reader.take_events();
    CHECK(!events.empty() && events.back().second == "click");
    u = script.event(events.back().first, "click");
    CHECK(!u.interrupted && u.html.find(" open=") != u.html.npos);
    page.load_snapshot(u.html);
    page.paint();
    CHECK(page.pixel(220, 39) == RGB(255, 0, 0));
    page.reader.mouse(WM_LBUTTONDOWN, 220, 10);
    page.reader.mouse(WM_LBUTTONUP, 220, 10);
    events = page.reader.take_events();
    CHECK(!events.empty() && events.back().second == "click");
    u = script.event(events.back().first, "click");
    CHECK(!u.interrupted && u.html.find(" open=") == u.html.npos);
    CHECK(u.html.find("Secret") != u.html.npos);
    page.load_snapshot(u.html);
    page.paint();
    CHECK(page.pixel(220, 39) != RGB(255, 0, 0));

    auto res = css_script(R"JS(
        document.body.innerHTML = '<details name="a"><summary><b>One</b></summary><p>Text</p></details>' +
            '<details name="a"><summary>Two</summary><summary>Other</summary></details>';
        const [one, two] = document.querySelectorAll('details');
        const first = one.querySelector('b');
        first.addEventListener('click', e => e.preventDefault(), {once:true});
        first.click();
        if (one.open || one.querySelector('p').textContent !== 'Text') throw Error('cancel');
        first.click();
        if (!one.open || !(one instanceof HTMLDetailsElement)) throw Error('activate');
        two.querySelectorAll('summary')[1].click();
        if (two.open) throw Error('secondary summary');
        two.ontoggle = e => document.title = e.oldState + '-' + e.newState;
        two.open = true;
        if (one.open || !two.hasAttribute('open')) throw Error('exclusive');
    )JS");
    CHECK(res.title == "closed-open");
}
