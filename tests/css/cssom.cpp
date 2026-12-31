#include "fixture.h"
#include "document.h"

namespace {
void large_inline_sheet() {
    const std::string css = "/* <&> \xE2\x98\x83 " + std::string(3u << 20, 'x') +
                            "*/body{margin:0}div{height:20px;background:lime}";
    auto doc = sbl::parse_document("<!doctype html><style>" + css + "</style><div></div><script>0</script>");
    CHECK(doc.dom_sources.size() == 1 && doc.dom_sources.front().view(doc.markup) == css && doc.nodes.size() < 1024);
    CHECK(doc.dom_sources.front().owned.empty());
    sbl::Script script;
    auto update = script.start("https://example.org/", "missing", std::move(doc.nodes), {R"JS(
        const sheet = document.querySelector('style');
        if (sheet.matches(':empty') || sheet.sheet.cssRules.length) throw Error('oversized style');
        document.querySelector('div').id = 'ready';
        document.title = 'loaded';
        setTimeout(() => {
            const copy = sheet.cloneNode(true);
            if (!copy.textContent.startsWith('/* <&> \u2603 ') || !sheet.innerHTML.endsWith('background:lime}')) return;
            sheet.textContent = 'div{height:5px}';
            document.title = String(sheet.sheet.cssRules.length);
        }, 0);
    )JS"}, {}, {}, {}, {}, {}, true, &doc);
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted && update.title == "loaded" && update.html.find(css) != std::string::npos);
    CssPage page;
    CHECK(doc.replace_markup(std::move(update.html), update.source_offsets));
    CHECK(doc.dom_sources.front().owned.empty() && doc.dom_sources.front().view(doc.markup) == css);
    page.load_snapshot(doc.markup);
    page.paint();
    CHECK(page.pixel(8,10) == RGB(0,255,0));
    update = script.tick();
    CHECK(!update.interrupted && update.title == "1" && update.html.size() < 1024);
}

void relocated_style_sources() {
    const std::string a = "/*a" + std::string(70000,'a') + "*/div{color:red}";
    const std::string b = "/*b" + std::string(80000,'b') + "*/p{color:blue}";
    auto doc = sbl::parse_document("<style>" + a + "</style><template>data</template><style>" + b +
                                   "</style><body><script>0</script></body>");
    CHECK(doc.dom_sources.size() == 3);
    sbl::Script script;
    auto update = script.start("https://example.org/", "", std::move(doc.nodes), {R"JS(
        const [a,b] = document.querySelectorAll('style'), copy = a.cloneNode(true);
        document.body.append(b);
        a.remove();
        setTimeout(() => {
            if (!a.textContent.endsWith('div{color:red}') || !b.textContent.startsWith('/*b')) return;
            document.head.prepend(copy);
            document.body.append(a);
            b.textContent = 'p{}';
            document.title = 'restored';
            setTimeout(() => {
                a.remove();
                if (copy.textContent === a.textContent && document.querySelector('template').content.textContent === 'data')
                    document.title = 'read';
            },0);
        },0);
    )JS"}, {}, {}, {}, {}, {}, true, &doc);
    while (script.starting()) update = script.tick();
    const auto accept = [&] {
        CHECK(!update.interrupted && doc.replace_markup(std::move(update.html),update.source_offsets));
        CHECK(doc.dom_sources[0].view(doc.markup) == a && doc.dom_sources[1].view(doc.markup) == "data" &&
              doc.dom_sources[2].view(doc.markup) == b);
    };
    accept();
    CHECK(doc.dom_sources[0].owned == a && doc.dom_sources[2].owned.empty());
    update = script.tick();
    CHECK(update.title == "restored");
    accept();
    CHECK(doc.dom_sources[0].owned.empty() && doc.dom_sources[2].owned == b);
    CHECK(doc.markup.find(a) != doc.markup.rfind(a));
    update = script.tick();
    CHECK(update.title == "read");
    accept();
    CHECK(doc.dom_sources[0].owned.empty() && doc.markup.find(a) == doc.markup.rfind(a));
    CHECK(doc.replace_markup("<p>fresh</p>") && doc.dom_sources[0].owned == a);
}

// Exercise the HTML conversion used by the network loader, including the
// second pass through JS serialization after a script updates the document.
void linked_page() {
    auto doc = sbl::parse_document(
        "<!doctype html><link rel='preload\nStyleSheet' href='app.css'>"
        "<link rel='not-stylesheet' href='wrong.css'>"
        "<link rel='alternate stylesheet' title='Other' href='alternate.css'>"
        "<link rel=stylesheet disabled href='disabled.css'>"
        "<link rel=stylesheet type='text/plain' href='example.txt'>"
        "<div class='Nav\nrow\tactive' aria-selected=true></div><script>0</script>");
    CHECK(doc.resources.size() == 2 && doc.resources.front().kind == sbl::Resource::Style);
    CHECK(doc.resources.front().value == "app.css");
    CssPage page;
    page.data.base = L"https://example.org/path/";
    page.data.resource_slots = 8;
    page.data.styles["https://example.org/path/app.css"].text =
        "body{margin:0}div{height:24px;background:red}"
        ".Nav.row.active[aria-selected=true]{background:lime}"
        ".nav.row.active[aria-selected=true]{background:blue}";
    const auto check = [&](const std::string& markup) {
        CHECK(markup.starts_with("<!doctype html>"));
        page.load_snapshot(markup);
        page.paint();
        CHECK(page.reader.take_style_requests().empty());
        CHECK(page.pixel(8,10) == RGB(0,255,0));
    };
    check(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto update = script.start("https://example.org/path/", "missing", doc.nodes, {R"JS(
        const link = document.querySelector('link');
        if (document.compatMode !== 'CSS1Compat' || !(link instanceof HTMLLinkElement) ||
            document.styleSheets.length !== 1 || link.sheet.cssRules.length !== 4 ||
            link.href !== 'https://example.org/path/app.css' || !link.relList.contains('preload')) throw Error('link');
        link.relList.remove('preload');
        link.disabled = true;
        if (link.sheet !== null || document.styleSheets.length) throw Error('disabled');
        link.disabled = false;
        if (link.rel !== 'StyleSheet' || !link.sheet) throw Error('reenable');
        const base = link.sheet, media = base.media;
        link.media = 'print';
        if (link.sheet !== base || media.mediaText !== 'print') throw Error('lost sheet');
        media.mediaText = 'screen';
        if (link.media !== 'screen' || link.sheet.media !== media) throw Error('media list');
        const extra = document.createElement('link');
        extra.rel = 'STYLESHEET'; extra.href = 'extra.css'; extra.media = 'screen';
        document.head.appendChild(extra);
        if (document.styleSheets.length !== 2 || extra.getAttribute('media') !== 'screen') throw Error('append');
        document.title = 'ready';
    )JS"});
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted && update.title == "ready");
    page.data.styles["https://example.org/path/extra.css"].text = "div{border-bottom:6px solid blue}";
    check(update.html);
    CHECK(page.pixel(8,26) == RGB(0,0,255));
}

void computed_page() {
    const auto doc = sbl::parse_document(
        "<!doctype html><link rel=stylesheet href='app.css'>"
        "<style>.tile{width:40px}#lead{display:flex}@media print{#lead{color:red}}</style>"
        "<main><div id=lead class='tile tile'></div><div class=tile></div></main><script>0</script>");
    CssPage page;
    page.data.base = L"https://example.org/";
    page.data.styles["https://example.org/app.css"].text =
        "body{color:navy;--gap:7px}main{width:222px}.tile{display:block;gap:var(--gap);width:32px}"
        "#lead.tile{height:12px!important}div{height:10px}.tile.big{width:80px;transition:width 1s linear}"
        "@keyframes unused{from{opacity:0}to{opacity:1}}";
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto u = script.start("https://example.org/", "missing", doc.nodes, {R"JS(
        const el = document.getElementById('lead'), cs = getComputedStyle(el);
        if (cs.color !== 'navy' || cs.width !== '40px' || cs.gap !== '7px' || cs.display !== 'flex' ||
            cs.getPropertyValue('--gap') !== '7px' || el.style.display || document.getAnimations().length) throw Error('cascade');
        setTimeout(() => {
            el.style.height = '50px';
            if (cs.height !== '12px') throw Error('important');
            el.classList.add('big');
            const t = el.getAnimations()[0]; t.pause(); t.currentTime = 500;
            if (cs.width !== '60px') throw Error('transition');
            document.body.style.setProperty('--gap','9px');
            if (cs.gap !== '9px') throw Error('variable');
            document.querySelector('link').disabled = true;
            if (cs.height !== '50px' || cs.color) throw Error('disabled');
            document.title = 'updated';
        },0);
        document.title = 'ready';
    )JS"}, {400,340,96}, {}, {}, {}, {}, true);
    while (script.starting()) u = script.tick();
    CHECK(!u.interrupted && u.title == "ready" && u.html.empty());
    CHECK(script.tick().title == "updated");
}

void inline_page() {
    const auto doc = sbl::parse_document(
        "<!doctype html><style>body{margin:0}div{height:28px;background:red}</style>"
        "<style type='TEXT/CSS' media='(min-width: 450px)'>div{background:lime}</style>"
        "<style id=print media=print>div{background:blue}</style>"
        "<style id=sample type='text/plain'>div{background:black}</style>"
        "<div></div><script>0</script>");
    CssPage page;
    page.load_snapshot(doc.markup);
    page.paint();
    CHECK(page.pixel(8,10) == RGB(0,255,0));
    page.resize(400, 340);
    page.paint();
    CHECK(page.pixel(8,10) == RGB(255,0,0));
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto update = script.start("https://example.org/", "missing", doc.nodes, {R"JS(
        const printStyle = document.getElementById('print'), sample = document.getElementById('sample');
        if (!(printStyle instanceof HTMLStyleElement) || document.styleSheets.length !== 3 || sample.sheet)
            throw Error('style type');
        const sheet = printStyle.sheet, media = sheet.media;
        printStyle.media = 'screen';
        if (sheet !== printStyle.sheet || media.mediaText !== 'screen') throw Error('media');
        printStyle.removeAttribute('media');
        if (media.length || sheet !== printStyle.sheet) throw Error('media removal');
        sample.type = 'text/css';
        if (!sample.sheet || sample.sheet.cssRules.length !== 1) throw Error('enable');
        sample.disabled = true;
        if (!sample.sheet.disabled || !sample.disabled) throw Error('disable');
        document.title = 'ready';
    )JS"}, {400,340,96});
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted && update.title == "ready");
    page.load_snapshot(update.html);
    page.paint();
    CHECK(page.pixel(8,10) == RGB(0,0,255));
}
}

CSS_TEST(cssom) {
    large_inline_sheet();
    relocated_style_sources();
    linked_page();
    computed_page();
    inline_page();
    {
        CssPage page;
        page.data.base = L"https://static.example.org/";
        const std::string origin = "https://example.org/";
        const std::string base = "https://static.example.org/";
        page.data.document_url = L"https://example.org/";
        page.data.styles[origin+"main.css"] = {"/*"+std::string(4096,'x')+"*/"
            "body{margin:0} .test{height:20px;background:red;opacity:0;animation:show 1s linear both paused}"
            "@keyframes show{from{opacity:0}to{opacity:1}}", origin+"final.css"};
        page.data.styles[base+"foreign.css"] = {"a{color:green}",origin+"redirect.css"};
        page.data.styles[origin+"exit.css"] = {"b{color:red}",base+"exit.css"};
        page.data.styles[origin+"chain.css"] = {"p{color:navy}",origin+"back.css",true};
        page.load("<link rel=stylesheet href='https://example.org/main.css'><div class=test data-sbl=8></div>");
        sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
        auto update = script.start(origin, "missing", R"([[1,0,"html",{}],[2,1,"head",{}],
          [3,2,"link",{"rel":"stylesheet","href":"https://example.org/main.css"}],
          [4,2,"link",{"rel":"stylesheet","href":"foreign.css"}],
          [5,2,"link",{"rel":"stylesheet","href":"https://example.org/exit.css"}],
          [6,2,"link",{"rel":"stylesheet","href":"https://example.org/chain.css"}],
          [7,1,"body",{}],[8,7,"div",{"class":"test"}]])", {R"JS(
            const sheets = document.styleSheets, sheet = sheets[0], rules = sheet.cssRules;
            if (sheets.length !== 4 || rules.length !== 3 || rules !== sheet.cssRules ||
                rules[1].style.height !== '20px' || rules[2].name !== 'show') throw Error('rules');
            for (let i = 1; i < 4; ++i) {
                let blocked = false;
                try { sheets[i].cssRules; } catch (e) { blocked = e.name === 'SecurityError'; }
                if (!blocked) throw Error('read across origin');
            }
            let denied = false;
            try { sheet.deleteRule(1); } catch (e) { denied = true; }
            if (!denied || rules.length !== 3) throw Error('changed external sheet');
            const a = document.querySelector('.test').getAnimations()[0];
            if (!a || a.animationName !== 'show') throw Error('no animation');
            a.currentTime = 1000;
            document.title = 'revealed';
        )JS"});
        while (script.starting()) update = script.tick();
        CHECK(!update.interrupted && update.title == "revealed");
        CHECK(page.reader.take_style_requests().empty());
        page.load_snapshot(update.html);
        page.paint();
        CHECK(page.pixel(5,5) == RGB(255,0,0));
        CHECK(page.pixel(5,23) == RGB(255,255,255));
    }
    auto run = [](const std::string& nodes, const std::string& code) {
        sbl::Script script;
        auto result = script.start("https://example.org/", "missing", nodes, {code});
        while (script.starting()) result = script.tick();
        CHECK(!result.interrupted);
        return result;
    };

    {
        const auto u = css_script(R"JS(
            let bad = 0;
            const eq = (a, b) => { if (a !== b) ++bad; };
            eq(CSS.escape(''), '');
            eq(CSS.escape('1foo'), '\\31 foo');
            eq(CSS.escape('-1foo'), '-\\31 foo');
            eq(CSS.escape('--1'), '--1');
            eq(CSS.escape('-'), '\\-');
            eq(CSS.escape('\0'), '\uFFFD');
            eq(CSS.escape('\x01\x1f\x7f'), '\\1 \\1f \\7f ');
            eq(CSS.escape('a.b#c:d(e)[f] "q"/\\,'), 'a\\.b\\#c\\:d\\(e\\)\\[f\\]\\ \\"q\\"\\/\\\\\\,');
            eq(CSS.escape('a1_é中'), 'a1_é中');
            eq(CSS.escape('p, :bogus'), 'p\\,\\ \\:bogus');
            document.title = String(bad);
        )JS");
        CHECK(u.title == "0");
    }

    for (bool disabled : {false, true}) {
        const auto u = css_script(std::string("const disable = ") + (disabled ? "true;" : "false;") + R"JS(
            const el = document.createElement('style');
            document.head.appendChild(el);
            el.textContent = 'body { margin:0 } div { width:50px; height:50px; background:red }';
            const box = document.createElement('div');
            document.body.appendChild(box);
            const extra = document.createElement('style');
            document.head.appendChild(extra);
            extra.textContent = '@media screen { div { background:blue } }';
            const sheet = extra.sheet, list = sheet.cssRules, group = list[0];
            sheet.insertRule('p { color:red }', 0);
            if (group !== list[1]) throw Error('group identity');
            const rule = group.cssRules[0];
            group.insertRule('span { color:black }', 0);
            if (group.cssRules[1] !== rule) throw Error('rule identity');
            rule.style.cssText = 'background: #00ff00';
            sheet.disabled = disable;
            if (!extra.textContent.includes('#00ff00') || extra.sheet !== sheet) throw Error('lost edit');
            document.title = 'paint';
        )JS");
        CHECK(u.title == "paint");
        CssPage page;
        page.load_snapshot(u.html);
        page.paint();
        CHECK(page.pixel(10, 10) == (disabled ? RGB(255, 0, 0) : RGB(0, 255, 0)));
    }

    const std::string nodes = R"([[1,0,"html",{},""],[2,1,"head",{},""],
        [3,2,"style",{"id":"s","media":"screen, print","title":"main"},""],
        [4,3,"#text",{},"p { color: red } @media screen { b { width: 4px } }"],
        [5,2,"p",{"id":"x"},""]])";

    {
        const auto u = run(nodes, R"JS(
            const el = document.getElementById('s'), sheet = el.sheet;
            if (!sheet || !(sheet instanceof CSSStyleSheet)) throw Error('sheet');
            if (document.styleSheets.length !== 1 || document.styleSheets.item(0) !== sheet ||
                document.styleSheets[0] !== sheet) throw Error('styleSheets');
            if (sheet.type !== 'text/css' || sheet.href !== null || sheet.ownerNode !== el ||
                sheet.parentStyleSheet !== null || sheet.ownerRule !== null || sheet.title !== 'main') throw Error('metadata');
            const ml = sheet.media;
            if (!(ml instanceof MediaList) || ml.length !== 2 || ml.item(0) !== 'screen' ||
                ml.item(1) !== 'print' || ml.mediaText !== 'screen, print') throw Error('media');
            const rules = sheet.cssRules;
            if (rules.length !== 2 || rules.item(0) !== rules[0] || !(rules[0] instanceof CSSStyleRule) ||
                !(rules[1] instanceof CSSMediaRule) || rules[0].type !== CSSRule.STYLE_RULE ||
                rules[1].type !== CSSRule.MEDIA_RULE || CSSRule.STYLE_RULE !== 1 ||
                CSSRule.MEDIA_RULE !== 4 || rules[0].parentStyleSheet !== sheet ||
                rules[0].parentRule !== null) throw Error('rules');
            const r0 = rules[0], st = r0.style;
            if (r0.selectorText !== 'p' || st.color !== 'red' || st.getPropertyValue('color') !== 'red' ||
                st.cssText !== 'color: red' || st.length !== 1 || st.item(0) !== 'color' ||
                st.parentRule !== r0 || st.cssFloat !== '') throw Error('declaration');
            let rejected = 0;
            try { r0.selectorText = ''; } catch (e) { ++rejected; }
            try { r0.selectorText = 'p, :bogus'; } catch (e) { ++rejected; }
            if (rejected !== 2 || r0.selectorText !== 'p' || el.textContent.includes(':bogus'))
                throw Error('invalid selector list');
            st.setProperty('float', 'left');
            if (st.cssFloat !== 'left' || st.getPropertyValue('float') !== 'left') throw Error('setProperty');
            r0.selectorText = 'p, div';
            if (sheet.insertRule('em { color: blue }', 1) !== 1) throw Error('insertRule return');
            if (sheet.cssRules.length !== 3 || sheet.cssRules[1].selectorText !== 'em' ||
                !el.textContent.includes('em { color: blue }')) throw Error('insertRule text');
            sheet.deleteRule(1);
            if (sheet.cssRules.length !== 2 || el.textContent.includes('em { color: blue }')) throw Error('deleteRule');
            if (rules[1].cssRules.length !== 1 || rules[1].cssRules[0].style.width !== '4px') throw Error('nested');
            ml.appendMedium('all');
            ml.deleteMedium('print');
            if (ml.length !== 2 || ml.mediaText !== 'screen, all') throw Error('media mutation');
            document.title = 'ok';
        )JS");
        CHECK(u.title == "ok");
        CHECK(u.html.find("p, div") != u.html.npos);
        CHECK(u.html.find("float: left") != u.html.npos);
        CHECK(u.html.find("media=\"screen, all\"") != u.html.npos);
    }

    {
        const auto u = run(nodes, R"JS(
            const el = document.getElementById('s'), sheet = el.sheet;
            if (sheet.rules.length !== 2 || sheet.addRule('b', 'color: green') !== 2 ||
                sheet.rules[2].style.color !== 'green') throw Error('legacy add');
            sheet.removeRule(0);
            sheet.removeRule(0);
            if (sheet.cssRules.length !== 1 || sheet.cssRules[0].cssText !== 'b { color: green }') throw Error('legacy remove');
            let rejected = false;
            try { sheet.replaceSync('i {}'); } catch (e) { rejected = true; }
            if (!rejected || !el.textContent.includes('color: green')) throw Error('connected replace');
            const constructed = new CSSStyleSheet();
            constructed.replaceSync('i { color: teal }');
            if (constructed.cssRules.length !== 1 || constructed.cssRules[0].style.color !== 'teal') throw Error('replaceSync');
            const p = constructed.replace('u { color: navy }');
            if (typeof p.then !== 'function' || constructed.cssRules.length !== 1 ||
                constructed.cssRules[0].style.color !== 'navy')
                throw Error('replace');
            document.title = 'legacy';
        )JS");
        CHECK(u.title == "legacy");
        CHECK(u.html.find("b { color: green }") != u.html.npos);
    }

    {
        std::string big;
        for (int i = 0; i < 100; ++i) big += "p { color: red } ";
        const auto u = css_script(R"JS(
            const el = document.createElement('style'), big = 'p { color: red } '.repeat(100);
            document.head.appendChild(el);
            el.textContent = big;
            const sheet = el.sheet;
            let threw = false;
            try { sheet.insertRule('b { color: blue }', 0); } catch (e) { threw = true; }
            if (el.textContent !== big || el.sheet.cssRules.length !== 100 || el.sheet.cssRules[99].style.color !== 'red')
                throw Error('large sheet clobbered');
            const overflow = document.createElement('style');
            overflow.textContent = 'p { color: red } '.repeat(513);
            document.head.appendChild(overflow);
            if (overflow.sheet.cssRules.length !== 0) throw Error('unbounded inspection');
            document.title = String(threw);
        )JS");
        CHECK(u.title == "true");
        CHECK(u.html.find(big) != u.html.npos);
    }

    {
        const auto u = css_script(R"JS(
            const el = document.createElement('style');
            document.head.appendChild(el);
            el.textContent = '@unknown { margin: 1cm } p { color: red }';
            let threw = false;
            try { el.sheet.deleteRule(0); } catch (e) { threw = true; }
            if (el.textContent !== '@unknown { margin: 1cm } p { color: red }') throw Error('unknown rule clobbered');
            document.title = String(threw);
        )JS");
        CHECK(u.title == "true");
        CHECK(u.html.find("@unknown { margin: 1cm }") != u.html.npos);
    }

    {
        const auto u = css_script(R"JS(
            const el = document.createElement('style');
            document.head.appendChild(el);
            el.textContent = '.panel { color: red; & > b { background: blue } }';
            const rule = el.sheet.cssRules[0], list = rule.cssRules, bold = list[0];
            if (list.length !== 1 || bold.parentRule !== rule || bold.selectorText !== '& > b' ||
                bold.style.background !== 'blue' || rule.style.color !== 'red') throw Error('read');
            if (rule.insertRule('.note { color: white }', 0) !== 0 || list[1] !== bold) throw Error('insert');
            bold.style.background = 'lime';
            rule.style.color = 'navy';
            const before = el.textContent;
            let rejected = 0;
            for (const text of ['& > :bogus {}', 'a {} b {}', '@import "x.css";', 'color: blue; b {}']) {
                try { rule.insertRule(text, 0); } catch (_) { ++rejected; }
            }
            if (rejected !== 4 || before !== el.textContent || list[1] !== bold) throw Error('rollback');
            rule.deleteRule(0);
            if (list.length !== 1 || list[0] !== bold || rule.cssText.includes('.note')) throw Error('delete');
            const saved = el.textContent;
            el.textContent = '';
            el.textContent = saved;
            const fresh = el.sheet.cssRules[0];
            document.title = fresh.style.color + '/' + fresh.cssRules[0].style.background;
        )JS");
        CHECK(u.title == "navy/lime");
        CHECK(u.html.find("& > b { background: lime }") != u.html.npos);
        CHECK(u.fetches.empty());
    }
}
