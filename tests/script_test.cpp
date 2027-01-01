#include "script.h"
#include "check.h"
#include <chrono>
#include <stop_token>
#include <string>
#include <thread>

static void static_module_dependencies() {
    const auto imports = [](const std::string& code, std::stop_token cancel = {}) {
        return sbl::module_imports(code, L"https://example.org/page", L"https://example.org/app/main.js", cancel);
    };
    const auto deps = imports(R"JS(
        // import './comment.js';
        const ignored = "import './string.js';";
        const later = () => import('./dynamic.js');
        import {x} from './lib.js';
        export * from '../common.js';
        import './lib.js#again';
        import '/app/lib/../lib.js';
        import 'https://example.org/app/../common.js';
        import '/app/empty.js';
        throw Error('Discovery must never run this code');
    )JS");
    const sbl::ModuleImports expected = {{"https://example.org/app/lib.js"}, {"https://example.org/common.js"},
                                         {"https://example.org/app/empty.js"}};
    CHECK(deps && *deps == expected);
    const auto modern = imports(R"JS(
        import value from './lib.js' with {};
        export { default as other } from '../common.js';
        export * as ns from '/app/empty.js';
        class Item {
            #id = 123456789012345678901234567890n;
            static { this.pattern = /(?<id>\p{Letter}+)/gu; }
            read() { return value?.[this.#id] ?? import.meta.url; }
        }
        await Promise.reject(new Error('never run'));
    )JS");
    CHECK(modern && *modern == expected);
    const auto typed = imports(R"JS(
        import data from './data' with { type: 'json' };
        export { default as alias } from './data#again' with { 'type': 'json' };
        import './data';
        import './data' with {};
        import './data' with { type: 'json' };
    )JS");
    const sbl::ModuleImports distinct = {{"https://example.org/app/data",sbl::ModuleType::Json},
                                         {"https://example.org/app/data"}};
    CHECK(typed && *typed == distinct);
    CHECK(!imports("import './ok.js' with { type: 'json', other: 'extra' };"));
    CHECK(!imports(R"(import './ok.js' with { type: 'json\0invalid' };)"));
    CHECK(!imports(R"(import './ok.js\0invalid' with { type: 'json' };)"));
    CHECK(!imports(R"(export * from './ok.js\0invalid';)"));
    CHECK(!imports("import './ok.js' with { type: 'JSON' };"));
    const auto cross_json = imports("import 'https://other.test/a.json' with { type: 'json' };");
    CHECK(cross_json && cross_json->size() == 1 && cross_json->front().type == sbl::ModuleType::Json);
    CHECK(!imports("import './ok.js'; const broken = /[/;"));
    CHECK(!imports("import './ok.js' with { type: 'text' };"));
    CHECK(!imports("export * from './bad.js' with { unknown: 'x' };"));
    const auto loop = imports("while (true) {}");
    CHECK(imports("") && loop && loop->empty());
    const auto cross_script = imports("import './ok.js'; import 'https://other.test/a.js';");
    CHECK(cross_script && cross_script->size() == 2 && cross_script->back().url == "https://other.test/a.js");
    CHECK(!imports("import 'package';"));
    CHECK(!imports("import './ok.js'; export const ;"));
    CHECK(!imports(std::string(1024 * 1024 + 1, ' ')));
    std::stop_source stopped;
    stopped.request_stop();
    CHECK(!imports("import './a.js';", stopped.get_token()));
    std::string graph;
    for (int i = 0; i < 257; ++i) graph += "import './" + std::to_string(i) + ".js';";
    CHECK(!imports(graph));
}

static void wide_module_graph(const std::string& nodes) {
    std::vector<sbl::ModuleSource> modules;
    std::string index;
    for (int i = 1; i <= 154; ++i) {
        const auto path = std::to_string(i) + ".js";
        index += "import './" + path + "';";
        modules.push_back({"https://example.org/" + path, "window.sum += " + std::to_string(i) + ";"});
    }
    index += "import './154.js#again';";
    const auto imports = sbl::module_imports(index, L"https://example.org/", L"https://example.org/index.js");
    CHECK(imports && imports->size() == 154 && imports->back().url == "https://example.org/154.js");
    modules.push_back({"https://example.org/index.js", index});
    modules.push_back({"https://example.org/main.js", "import './index.js'; import './1.js'; document.title = String(sum);"});
    sbl::Script page;
    auto result = page.start("https://example.org/", "initial", nodes, {"window.sum = 0"}, {}, {}, {},
                             modules, {"https://example.org/main.js"});
    CHECK(!result.interrupted && result.title == "11935");
}

static void large_bindings(const std::string& nodes) {
    std::string declarations;
    for (int i = 0; i < 410; ++i)
        declarations += "const v" + std::to_string(i) + "=" + std::to_string(i) + ";\n";
    const auto discover = [&](const std::string& tail) {
        return sbl::module_imports(declarations + tail, L"https://example.org/", L"https://example.org/app.js");
    };
    CHECK(!discover("let v0;"));
    CHECK(!discover("function v409(){}"));
    CHECK(!discover("export {absent};"));
    CHECK(discover("{let v63 = 1;} export {v0,v64,v409};"));
    const std::string main = "https://example.org/main.js";
    sbl::Script page;
    auto result = page.start("https://example.org/", "", nodes, {
        declarations + R"JS(
            var again = 2; var again;
            { const v0 = 7; document.title = String(v0 + again); }
            document.title += ':' + (v0 + v409);
        )JS"
    }, {}, {}, {}, {
        {"https://example.org/value.js", "export const value = 17;"},
        {"https://example.org/large.js", "import {value} from './value.js';" + declarations + R"JS(
            var same = 1; var same;
            export {v0, v63, v409};
            export function make(v0) { return () => v0 + v192 + v409 + value + same; }
            export function read() { return eval('v64 + value'); }
        )JS"},
        {main, R"JS(
            import {v0, v63, v409, make, read} from './large.js';
            document.title += ':' + [v0, v63, v409, make(2)(), read()].join(',');
        )JS"}
    }, {main});
    CHECK(!result.interrupted && result.title == "9:409:0,63,409,621,81");
}

static void module_await(const std::string& nodes) {
    sbl::Script page;
    const auto start = page.start("https://example.org/", "start", nodes, {R"JS(
        document.addEventListener('DOMContentLoaded', () => document.title += ':dom');
        window.onload = () => document.title += ':load';
        window.onerror = message => document.title += ':' + message;
    )JS"}, {}, {}, {}, {
        {"https://example.org/now.js", "await Promise.resolve(); document.title += ':now';"},
        {"https://example.org/timer.js", R"JS(
            await new Promise(resolve => setTimeout(resolve, 0));
            document.title += ':' + document.readyState;
            throw new Error('late');
        )JS"},
        {"https://example.org/data.js", "await fetch('/data'); document.title += ':data';"},
        {"https://example.org/pending.js", "await new Promise(() => {}); document.title += ':bad';"}
    }, {"https://example.org/now.js", "https://example.org/timer.js", "https://example.org/data.js",
        "https://example.org/pending.js"});
    CHECK(start.title == "start:now:dom:load" && start.next_ms == 0 && start.fetches.size() == 1);
    const auto later = page.tick();
    CHECK(later.next_ms == -1 && later.title.starts_with("start:now:dom:load:complete"));
    CHECK(later.title == "start:now:dom:load:complete:late");
    const auto data = page.response(start.fetches[0].id, 200, "ok");
    CHECK(data.title == "start:now:dom:load:complete:late:data" && page.tick().title == data.title);
    CHECK(page.start("https://example.org/", "fresh", nodes, {}).title == "fresh");
}

static void module_job_budget(const std::string& nodes) {
    sbl::Script page;
    const auto start = page.start("https://example.org/", "start", nodes, {R"JS(
        function batch(label) {
            let left = 2500;
            function step() {
                if (--left) Promise.resolve().then(step);
                else document.title += label;
            }
            Promise.resolve().then(step);
        }
        window.onload = () => document.title += ':load';
        setTimeout(() => document.title += ':tick', 0);
    )JS"}, {}, {}, {}, {
        {"https://example.org/a.js", "batch(':first');"},
        {"https://example.org/b.js", "batch(':second');"}
    }, {"https://example.org/a.js", "https://example.org/b.js"});
    CHECK(!start.interrupted && start.next_ms == 0 && start.title == "start:first:load");
    CHECK(page.tick().title == "start:first:load:tick:second");
}

static void browser_globals(const std::string& nodes) {
    sbl::Script page;
    const auto start = page.start("https://example.org/", "", nodes, {R"JS(
        const display = window.screen;
        function reportSize() {
            document.title = [display === screen, display.width, display.height,
                display.availWidth, display.availHeight, display.colorDepth, display.pixelDepth].join(':');
        }
        reportSize();
        window.onresize = reportSize;
    )JS"}, {800,600,120});
    CHECK(start.title == "true:800:600:800:600:24:24");
    CHECK(page.resize({480,360,144}).title == "true:480:360:480:360:24:24");
}

static void dom_interfaces(const std::string& nodes) {
    sbl::Script page;
    const auto result = page.start("https://example.org/a/", "", nodes, {R"JS(
        const probe = document.createElement('_');
        let rejected = 0;
        for (const tag of ['', 'a b', '_<', '#text', '_/>']) {
            try { document.createElement(tag); } catch { ++rejected; }
        }
        if (probe.tagName !== '_' || document.createElement('_Foo').tagName !== '_FOO' || rejected !== 5)
            throw Error('name checks');
        Node.prototype.testNode = function () { return this.nodeType; };
        const text = document.querySelector('button').firstChild;
        if (!(window instanceof Window) || document instanceof Window || !(document instanceof Node) ||
            document instanceof Element || !(text instanceof Node) || text instanceof HTMLElement ||
            !(probe instanceof HTMLElement) || !(document.body instanceof Element) ||
            document.body.testNode() !== 1 || text.testNode() !== 3) throw Error('prototype chain');
        document.body.innerHTML = '<img src="a.png"><input type="image">';
        const picture = document.querySelector('img');
        if (!(picture instanceof HTMLImageElement) || !(picture.cloneNode() instanceof HTMLImageElement) ||
            document.querySelector('input') instanceof HTMLImageElement ||
            !(document.createElement('img') instanceof HTMLElement)) throw Error('image type');
        const other = new Image(42, 36);
        if (!(other instanceof HTMLImageElement) || !(picture instanceof Image)) throw Error('Image');
        other.src = '../b.png';
        document.body.appendChild(other);
        document.title = [picture.src, other.src, other.getAttribute('width'), other.getAttribute('height')].join(' ');
    )JS"});
    CHECK(result.title == "https://example.org/a/a.png https://example.org/b.png 42 36");
    CHECK(result.html.find("src=\"../b.png\"") != result.html.npos);
}

static void module_query_parameters(const std::string& nodes) {
    sbl::Script page;
    const std::string entry = "https://example.org/options.js";
    const auto result = page.start("https://example.org/?b=one+two&&a&b=%2B%3D&%E2%98%83=a=b#end", "", nodes,
        {}, {}, {}, {}, {{entry, R"JS(
            const p = new URLSearchParams(location.search);
            if (p.size !== 4 || p.get('a') !== '' || p.get('none') !== null || p.get('\u2603') !== 'a=b' ||
                p.getAll('b').join(',') !== 'one two,+=' || !p.has('b', '+=') || p.has('b', 'no')) throw Error('parse');
            p.delete('b', 'one two');
            p.append('a', 'again');
            p.set('b', '* ~!\'()');
            p.sort();
            const copy = new URLSearchParams(p);
            p.set('a', 'only');
            p.delete('\u2603');
            const seen = [];
            p.forEach(function(v, k, list) {
                if (list !== p || this !== copy) throw Error('callback');
                seen.push(k);
                if (k === 'a') list.append('c', 'last');
            }, copy);
            if (seen.join() !== 'a,b,c' || [...p.keys()].join() !== 'a,b,c' || [...p.values()][0] !== 'only' ||
                [...p.entries()][2].join() !== 'c,last' || p.has('\u2603')) throw Error('iteration');
            document.title = String(copy);
        )JS"}}, {entry});
    CHECK(result.title == "a=&a=again&b=*+%7E%21%27%28%29&%E2%98%83=a%3Db");

    const auto malformed = page.start("https://example.org/", "", nodes, {R"JS(
        const p = new URLSearchParams('x=%FF%41%E2%82%zz%&y=%E0%80%AD');
        const entry = [...p][0];
        entry[1] = 'changed';
        let rejected = 0;
        for (const operation of [() => new URLSearchParams([['a']]), () => new URLSearchParams([['a', 'b', 'c']]),
                () => p.append('a'), () => p.get(), () => p.set('b'), () => p.delete(), () => p.has()]) {
            try { operation(); } catch (e) { if (e instanceof TypeError) ++rejected; }
        }
        const record = new URLSearchParams({x: 12, z: '\ud800'});
        document.title = [rejected, p, record, new URLSearchParams([['x', 0], ['x', false]])].join(' ');
    )JS"});
    CHECK(malformed.title == "7 x=%EF%BF%BDA%EF%BF%BD%25zz%25&y=%EF%BF%BD%EF%BF%BD%EF%BF%BD x=12&z=%EF%BF%BD x=0&x=false");
}

static void css_queries(const std::string& nodes) {
    sbl::Script page;
    const auto result = page.start("https://example.org/", "missing", nodes, {R"JS(
        document.title = 'declarations';
        if (!CSS.supports('display', 'flex') || !CSS.supports('(display: grid)') ||
            !CSS.supports('color: red') || !CSS.supports('margin-left', '4px') ||
            CSS.supports('made-up', 'inherit') || CSS.supports('div', 'var(--color)') ||
            CSS.supports('width', 'bogus') || CSS.supports('display', 'bogus; color:red') ||
            CSS.supports('display', 'block !important') || CSS.supports('color', 'red\0x') ||
            CSS.supports('color', 'rgb(1,2,3') || CSS.supports('color: red)')) throw Error('declarations');
        document.title = 'selectors';
        if (!CSS.supports('selector(main > .card:first-child)') || !CSS.supports('selector([data-id])') ||
            CSS.supports('selector(:made-up)') || CSS.supports('selector(div,)') ||
            CSS.supports('selector(div, a)') || CSS.supports('selector(div >)') ||
            CSS.supports('selector(' + 'x'.repeat(2048) + ')') ||
            CSS.supports('selector(' + ':not('.repeat(35) + 'div' + ')'.repeat(35) + ')')) throw Error('selectors');
        document.title = 'style';
        const s = document.createElement('div').style;
        if (!('marginLeft' in s) || !('backgroundColor' in s) || 'fakeSetting' in s ||
            !('boxShadowOffset' in s) || 'boxShadowUnknown' in s || s.length || !('length' in s)) throw Error('properties');
        s.width = '10px'; s.width = 'oops'; s.unknownSetting = 'inherit';
        s.setProperty('color', 'red');
        if (s.width !== '10px' || s.length !== 2 || s.getPropertyValue('color') !== 'red') throw Error('values');
        s.removeProperty('color');
        if (s.length !== 1) throw Error('remove');
        s.cssText = 'width: invalid; padding: 2px; unknown: var(--fake); color: red; color: blue';
        document.title = [s.length, s.width, s.padding, s.color].join('/');
    )JS"});
    CHECK(result.title == "2//2px/blue");
}

static void inline_style_assignment(const std::string& nodes) {
    sbl::Script page;
    const auto result = page.start("https://example.org/", "missing", nodes, {R"JS(
        'use strict';
        const el = document.createElement('summary');
        const before = el.style;
        before.width = '4px';
        Object.assign(el, {className: 'passed', style: '--progress: 75; color: blue; width: oops'});
        document.body.append(el);
        if (before !== el.style || before.width || before.length !== 2) throw Error('style identity');
        document.title = [el.className, before.getPropertyValue('--progress'), before.color].join('/');
    )JS"});
    CHECK(result.title == "passed/75/blue");
    CHECK(result.html.find("style=\"--progress: 75; color: blue\"") != result.html.npos);
}

static void style_sheets(const std::string& nodes) {
    sbl::Script page;
    const auto result = page.start("https://example.org/", "missing", nodes, {R"JS(
        const el = document.createElement('style');
        if (el.sheet !== null) throw Error('detached');
        document.documentElement.appendChild(el);
        if (el.sheet.cssRules.length !== 0) throw Error('empty');
        el.textContent = 'p, a { color: red; width: bogus } @media screen { .x { display: grid } }';
        const rules = el.sheet.cssRules;
        if (rules.length !== 2 || rules[0].selectorText !== 'p, a' || rules[0].style.length !== 1 ||
            rules[0].style.color !== 'red' || rules[1].conditionText !== 'screen' ||
            rules[1].cssRules[0].style.display !== 'grid') throw Error('rule contents');
        el.firstChild.nodeValue = '@import "a.css"; @layer a, b; @supports (display: flex) { p {} }';
        if (el.sheet.cssRules.length !== 3 || el.sheet.cssRules[0].href !== 'a.css') throw Error('replacement');
        el.textContent = '@bogus { } :bogus {} @supports invalid {} @media screen; @layer x y; @import bad;';
        if (el.sheet.cssRules.length) throw Error('invalid rules');
        el.textContent = 'p { color: blue } @import "late.css";';
        if (el.sheet.cssRules.length !== 1) throw Error('late import');
        el.textContent = '@media screen {'.repeat(30) + '}'.repeat(30);
        if (el.sheet.cssRules.length) throw Error('depth');
        el.remove();
        document.title = String(el.sheet === null);
    )JS"});
    CHECK(result.title == "true" && result.fetches.empty());
}

static void component_style_loading(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "loading", nodes, {R"JS(
        const probe = document.createElement('p');
        document.body.append(probe);
        for (let i = 0; i < 48; ++i) {
            const style = document.createElement('style');
            style.textContent = 'p { color: red; transition: opacity 1s; }'.repeat(48);
            document.body.append(style);
        }
        if (getComputedStyle(probe).color !== 'red') throw Error('component styles');
        const tail = document.createElement('style');
        tail.textContent = 'p { color: blue; }';
        document.body.append(tail);
        if (getComputedStyle(probe).color !== 'blue') throw Error('new component stylesheet');
        tail.textContent = 'p { color: green; }';
        if (getComputedStyle(probe).color !== 'green') throw Error('changed component stylesheet');
        tail.remove();
        if (getComputedStyle(probe).color !== 'red') throw Error('removed component stylesheet');
        document.title = 'component styles ready';
    )JS"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "component styles ready");
}

static void css_rule_interfaces(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", nodes, {R"JS(
        const el = document.createElement('style');
        document.body.append(el);
        el.textContent = '@import "print.css"; @layer a,b; @layer a { @supports (display: flex) { @media print { b { color: red } } } }';
        const sheet = el.sheet, rules = sheet.cssRules;
        const block = rules[2], supports = block.cssRules[0], media = supports.cssRules[0], style = media.cssRules[0];
        if (!(sheet instanceof CSSStyleSheet) || !(rules[0] instanceof CSSImportRule) ||
            !(rules[1] instanceof CSSLayerStatementRule) || !(block instanceof CSSLayerBlockRule) ||
            !(supports instanceof CSSSupportsRule) || !(media instanceof CSSMediaRule) ||
            !(media instanceof CSSConditionRule) || !(block instanceof CSSGroupingRule) ||
            !(style instanceof CSSStyleRule) || !(style instanceof CSSRule)) throw Error('prototype');
        if (style.parentStyleSheet !== sheet || style.parentRule !== media || media.parentRule !== supports ||
            rules[0].parentRule !== null || sheet.ownerNode !== el) throw Error('owner');
        document.title = [style.constructor.name, style.selectorText, style.style.color, media.conditionText, block.name].join('/');
    )JS"});
    CHECK(u.title == "CSSStyleRule/b/red/print/a" && u.fetches.empty());
}

static void inline_variables(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", nodes, {R"JS(
        const root = document.body, child = document.querySelector('p');
        root.style = '--x: 8px; --X: 14px; --alias: var(--x)';
        child.style = '--x: 2px; margin-right: var(--alias); margin-left: var(--X)';
        const c = getComputedStyle(child);
        if (c.marginRight !== '8px' || c.marginLeft !== '14px' || c.getPropertyValue('--x') !== '2px' ||
            child.style.marginRight !== 'var(--alias)') throw Error('inheritance');
        let writes = 0;
        try { c.width = '20px'; } catch (_) { writes++; }
        try { c.setProperty('width', '20px'); } catch (_) { writes++; }
        if (writes !== 2 || child.style.width) throw Error('writable computed style');
        root.style.setProperty('--x', '4px');
        if (c.marginRight !== '4px') throw Error('live');
        child.style = '--a: var(--b); --b: var(--a, 42px); margin-right: var(--a, var(--missing, 3px))';
        if (c.marginRight !== '3px' || c.getPropertyValue('--a') !== '') throw Error('cycle');
        child.style = '--loop: var(--x, var(--loop)); --outer: var(--loop, 1px); width: var(--outer)';
        if (c.width !== '1px') throw Error('cycle in unused fallback');
        child.style = '--a: ' + 'a'.repeat(600) + '; --b: var(--a)var(--a); --c: var(--b)var(--b)';
        if (c.getPropertyValue('--c') !== '') throw Error('unbounded expansion');
        child.style = '--n: 12; --unit: px; width: var(--n)px; height: var(--n)var(--unit); padding: var(--n)%';
        if (c.width || c.height || c.padding) throw Error('joined numeric tokens');
        child.style = '--valid: 12px; width: var(--valid); --word: re; color: var(--word)d';
        if (c.width !== '12px' || c.color) throw Error('joined identifiers');
        child.style = '--bad: red; width: var(--bad); --y: 6px; margin-right: var(--y); --label: "var(--x)"';
        if (c.width || c.getPropertyValue('--label') !== '"var(--x)"') throw Error('invalid substitution');
        document.title = [c.marginRight, c.getPropertyValue('--X'), child.style.marginRight].join('/');
    )JS"});
    CHECK(u.title == "6px/14px/var(--y)");
}

static void long_startup(const std::string& nodes) {
    sbl::Script page;
    const std::vector<std::string> scripts = {R"JS(
        addEventListener('load', () => {
            document.title += ':once';
            setTimeout(() => document.title += ':timer', 0);
            fetch('/one');
            const until = Date.now() + 190;
            const span = document.createElement('span');
            document.body.appendChild(span);
            let i = 0;
            do { span.textContent = String(++i); } while (Date.now() < until);
            span.textContent = 'finished';
            document.title += ':done';
            document.getElementById('go').onclick = e => { e.preventDefault(); document.title += ':click'; };
        });
    )JS"};
    auto u = page.start("https://example.org/", "ready", nodes, scripts);
    CHECK(!u.interrupted && u.next_ms == 0 && u.html.empty() && u.fetches.empty());
    CHECK(page.event(3, "click").prevented);
    for (int i = 0; i < 40 && u.html.empty() && !u.interrupted; ++i) u = page.tick();
    CHECK(!u.interrupted && u.title == "ready:once:done" && u.fetches.size() == 1 && u.next_ms == 0);
    CHECK(u.html.find("finished") != u.html.npos);
    CHECK(page.tick().title == "ready:once:done:timer");
    CHECK(page.event(3, "click").title == "ready:once:done:timer:click");

    for (int i = 0; i < 2; ++i) {
        sbl::Script cancel;
        const auto suspended = cancel.start("https://example.org/", "", nodes, {R"JS(
            const el = document.body;
            for (let i = 0; ; ++i) el.className = String(i);
        )JS"});
        CHECK(!suspended.interrupted && suspended.next_ms == 0);
        if (i) CHECK(cancel.start("https://example.org/", "", nodes, {"document.title='fresh'"}).title == "fresh");
    }
}

static void startup_scripts(const std::string& nodes) {
    using Stop = sbl::ScriptUpdate::Stop;
    sbl::Script page;
    // These scripts do real top-level work but don't touch the DOM. In
    // aggregate they span multiple slices. Each must still run exactly once.
    std::vector<std::string> scripts{"window.count = 0"};
    for (int i = 0; i < 6; ++i)
        scripts.emplace_back("{ const until = Date.now()+45; while (Date.now()<until) {} ++count; }");
    scripts.emplace_back("document.title = String(count)");
    auto u = page.start("https://example.org/", "", nodes, std::move(scripts));
    CHECK(page.starting());
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.stop == Stop::None && u.title == "6");

    const std::string rows = R"([[1,0,"html",{},""],[2,1,"head",{},""],[3,2,"script",{"src":"unavailable.js"},""],[4,2,"script",{"type":" Module "},""],[5,2,"script",{"id":"a","src":"../a.js"},""],[6,1,"body",{},""],[7,6,"script",{"id":"b"},""]])";
    u = page.start("https://example.org/sub/", "", rows, {"", R"JS(
        const me = document.currentScript;
        if (!(me instanceof HTMLScriptElement) || me !== document.scripts[2] || me.id !== 'a' ||
            me.src !== 'https://example.org/a.js' || me.text !== '') throw Error('external');
        document.title = 'external';
        me.remove();
    )JS", R"JS(
        if (document.currentScript !== document.scripts[2] || document.currentScript.id !== 'b') throw Error('inline');
        document.title += ':inline';
        document.body.append('visible');
        window.onload = () => { if (document.currentScript === null) document.title += ':load'; };
    )JS"}, {}, {}, {}, {{"https://example.org/app.js", "if (document.currentScript === null) document.title += ':module'"}},
        {"https://example.org/app.js"}, true);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "external:inline:module:load");
    CHECK(u.html.find("<script") == u.html.npos && u.html.find("visible") != u.html.npos);
}

static void detached_trees(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "", nodes, {R"JS(
        const other = document.implementation.createHTMLDocument('probe');
        if (other.title !== 'probe' || other.defaultView !== null || other.body.ownerDocument !== other ||
            other.head.querySelector('title').textContent !== 'probe') throw Error('inert document');
        const frag = other.createDocumentFragment();
        const a = other.createElement('span');
        a.id = 'first'; a.textContent = 'one';
        frag.append(a, 'two');
        const copy = frag.cloneNode(true);
        if (!(copy instanceof DocumentFragment) || frag.nodeType !== Node.DOCUMENT_FRAGMENT_NODE ||
            copy.ownerDocument !== other || copy.firstChild.ownerDocument !== other ||
            copy.getElementById('first') === a || copy.textContent !== 'onetwo') throw Error('fragment clone');
        other.body.appendChild(copy);
        if (copy.hasChildNodes() || other.body.childNodes.length !== 2 || document.getElementById('first')) throw Error('probe');
        const f = new DocumentFragment();
        f.appendChild(frag);
        if (frag.hasChildNodes() || f.getElementById('first') !== a || a.isConnected || a.ownerDocument !== document)
            throw Error('owner');
        document.getElementById('go').onclick = function() {
            if (this.parentNode.insertBefore(f,this) === f && !f.hasChildNodes() && a.isConnected &&
                a.nextSibling.nextSibling === this && document.getElementById('first') === a) document.title = 'inserted';
        };
        document.title = 'ready';
    )JS"}, {}, {}, {}, {}, {}, true);
    CHECK(!u.interrupted && u.title == "ready" && u.html.empty());
    u = page.event(3,"click");
    CHECK(u.title == "inserted" && u.html.find("one</span>two<button") != u.html.npos);
    CHECK(u.html.find("fragment") == u.html.npos && u.html.find("probe") == u.html.npos);
}

static void component_mutations(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", nodes, {R"JS(
        const host = document.body, seen = [];
        const check = (ok, error) => { if (!ok) throw Error(error); };
        class Watch extends HTMLElement {
          connectedCallback() { seen.push('+' + this.id + ':' + host.childElementCount); }
          disconnectedCallback() {
            seen.push('-' + this.id + ':' + host.textContent);
            if (this.id === 'a') host.append('!');
          }
        }
        customElements.define('x-watch', Watch);
        const frag = document.createDocumentFragment();
        frag.innerHTML = '<x-watch id="a"></x-watch><x-watch id="b"></x-watch>';
        const first = frag.firstChild, second = frag.lastChild;
        host.replaceChildren(frag);
        check(seen.join(',') === '+a:2,+b:2' && !frag.firstChild, 'fragment');
        seen.length = 0;
        host.textContent = 'new';
        check(seen.join(',') === '-a:new,-b:new!' && host.textContent === 'new!' &&
              !first.parentNode && !second.parentNode, 'text');
        host.replaceChildren(first);
        seen.length = 0;
        host.innerHTML = '<x-watch id="c">new</x-watch><b>tail</b>';
        check(seen.join(',') === '-a:newtail,+c:2' && host.textContent === 'newtail!', 'markup');
        const c = host.firstChild;
        seen.length = 0;
        host.replaceChild(second, c);
        check(seen.join(',') === '-c:tail!,+b:2' && !c.isConnected, 'replace');
        second.insertAdjacentHTML('afterend','<i>next</i>');
        check(second.nextSibling.localName === 'i' && second.children.length === 0, 'afterend');
        second.replaceWith('before',second,'after');
        check(host.textContent === 'beforeafternexttail!' && host.childNodes[1] === second, 'self');
        try { host.replaceChildren(host); } catch(e) { check(e.name === 'HierarchyRequestError', 'cycle'); }
        check(second.parentNode === host, 'validate before clearing');
        let attempts = 0;
        customElements.define('x-broken',class extends HTMLElement {
          constructor() { super(); ++attempts; throw Error('failed'); }
          connectedCallback() { ++attempts; }
        });
        const bad = document.createElement('x-broken');
        host.appendChild(bad); customElements.upgrade(bad); bad.remove(); host.appendChild(bad);
        check(attempts === 1 && !bad.matches(':defined'), 'failed upgrade');
        document.title = 'committed';
    )JS"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "committed");
}

static void custom_elements(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "", nodes, {R"JS(
        const check = (ok, message) => { if (!ok) throw Error(message); };
        const log = [];
        document.body.innerHTML = '<x-card class="a">before</x-card><div></div>';
        const card = document.body.firstElementChild, next = card.nextElementSibling;
        card.addEventListener('click', () => log.push('clicked'));
        const detached = document.createElement('x-card');
        const inert = document.implementation.createHTMLDocument();
        const pending = customElements.whenDefined('x-card');
        check(!card.matches(':defined') && pending === customElements.whenDefined('x-card'), 'before');
        class Card extends HTMLElement {
          static get observedAttributes() { return ['class','style']; }
          constructor() { super(); log.push(this.localName); }
          connectedCallback() { log.push('in'); }
          disconnectedCallback() { log.push('out'); }
          adoptedCallback(from, to) { log.push(to === inert ? 'other' : 'active'); }
          attributeChangedCallback(k, a, b, ns) { log.push(k + ':' + a + ':' + b + ':' + ns); }
        }
        customElements.define('x-card',Card);
        check(customElements instanceof CustomElementRegistry && customElements.get('x-card') === Card &&
              customElements.getName(Card) === 'x-card' && !customElements.get('x-unknown'), 'registry');
        check(card instanceof Card && card === document.querySelector('x-card:defined') && card.textContent === 'before', 'upgrade');
        card.click(); card.className = 'a'; card.removeAttribute('class');
        check(log.join('|') === 'x-card|class:null:a:null|in|clicked|class:a:a:null|class:a:null:null', log);
        check(!(detached instanceof Card), 'detached');
        customElements.upgrade(detached); customElements.upgrade(detached);
        check(detached instanceof Card && log.filter(e => e === 'x-card').length === 2, 'manual');
        check(new Card() instanceof Card && document.createElement('x-card') instanceof Card &&
              card.cloneNode(true) instanceof Card, 'created');
        const other = inert.createElement('x-card');
        inert.body.append(other);
        check(!(other instanceof Card), 'inert');
        log.length = 0;
        inert.body.append(card); next.append(card); next.textContent = ''; next.append(other);
        check(log.join('|') === 'out|other|active|in|out|x-card|in', log);
        other.style.color = 'red';
        check(log.at(-1).startsWith('style:null:color'), 'style');
        for (const [name, ctor, error] of [['x-card', Card, 'NotSupportedError'], ['x-other', Card, 'NotSupportedError'],
              ['font-face', Card, 'SyntaxError'], ['div', Card, 'SyntaxError'], ['x-bad', () => {}, 'TypeError']]) {
          let actual;
          try { customElements.define(name,ctor); } catch (e) { actual = e.name; }
          check(error === actual, name);
        }
        pending.then(ctor => { if (ctor === Card) document.title = 'defined'; });
        customElements.whenDefined('invalid').catch(e => { document.title += ':' + e.name; });
    )JS"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "defined:SyntaxError");
    CHECK(u.html.find("data-sbl-control=\"defined\"") != u.html.npos);
    u = page.start("https://example.org/next", "", nodes, {R"JS(
        if (!customElements.get('x-card')) document.title = 'fresh';
        const body = document.body;
        body.id = 'same'; body.className = 'same'; body.style.color = 'red';
        document.getElementById('go').onclick = () => {
          body.id = body.id; body.className = body.className; body.style.color = 'red';
          document.title = 'kept';
        };
    )JS"});
    CHECK(!u.interrupted && u.title == "fresh");
    u = page.event(3, "click");
    CHECK(!u.interrupted && u.title == "kept" && u.html.empty());
}

static void mixed_text_nodes() {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", R"([[1,0,"html",{}],[2,1,"body",{}],
        [3,2,"p",{"dir":"auto"}],[4,3,"#text",{}," <& "],[5,3,"b",{}],[6,3,"#text",{},"שלום"],
        [7,3,"i",{}],[8,3,"#text",{}," tail"],[9,2,"p",{}],[10,9,"#text",{},""],[11,9,"#text",{},"x"]])",
        {R"JS(
        const p = document.querySelector('p'), [b,i] = p.children, copy = p.cloneNode(true);
        if (p.firstElementChild !== b || p.lastElementChild !== i || p.childElementCount !== 2 ||
            b.nextElementSibling !== i || i.previousElementSibling !== b || !i.matches('b + i:last-child') ||
            !p.matches(':dir(rtl)') || p.nextSibling.matches(':empty') || !b.matches(':empty')) throw Error('selection');
        if (p.textContent !== ' <& שלום tail' || !p.innerHTML.startsWith(' &lt;&amp; <b') ||
            copy.textContent !== p.textContent) throw Error('content');
        const text = b.nextSibling, last = p.lastChild;
        if (!(text instanceof Text) || text !== i.previousSibling || text !== p.childNodes[2] ||
            text.parentNode !== p || text.nextElementSibling !== i || last !== i.nextSibling) throw Error('identity');
        copy.firstChild.data = 'other';
        text.data = '<new>';
        p.insertBefore(document.createTextNode('!'), i);
        if (p.firstChild.data !== ' <& ' || copy.childNodes[2].data !== 'שלום') throw Error('copy');
        p.removeChild(last);
        p.nextSibling.replaceWith(copy);
        copy.textContent = 'reset';
        if (text.parentNode === p && !last.parentNode && p.lastChild === i) document.title = 'ok';
    )JS"});
    CHECK(!u.interrupted && u.title == "ok" && u.html.find("</b>&lt;new&gt;!<i") != u.html.npos);
}

static void startup_input() {
    const std::string nodes = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{},""],[4,2,"input",{"type":"checkbox"},""],[5,2,"textarea",{},""]])";
    sbl::Script page;
    auto u = page.start("https://example.org/", "start", nodes, {R"JS(
        const field = document.querySelector('input'), box = field.nextSibling;
        document.querySelector('textarea').remove();
        document.addEventListener('input', e => document.title += ':' + e.target.tagName);
        field.onchange = () => document.title += ':' + field.value;
        box.onchange = () => document.title += ':' + box.checked;
        window.onload = () => {
            const until = Date.now() + 220;
            do { document.body.className = String(Date.now()); } while (Date.now() < until);
            document.title = 'loaded';
            setTimeout(() => document.title += ':' + field.value, 0);
        };
    )JS"});
    CHECK(page.starting() && u.title.empty());
    CHECK(page.event(3,"input","a").prevented);
    CHECK(page.event(3,"input","a&c").title.empty());
    page.event(3,"change","");
    page.event(4,"input","1");
    page.event(4,"change","1");
    page.event(5,"input","removed");
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "loaded:INPUT:a&c:INPUT:true");
    CHECK(u.html.find("value=\"a&amp;c\"") != u.html.npos && u.html.find("removed") == u.html.npos);
    CHECK(page.tick().title == "loaded:INPUT:a&c:INPUT:true:a&c");
}

static void interactive_startup(const std::string& nodes) {
    using namespace std::chrono_literals;
    sbl::Script page(std::make_shared<sbl::SiteData>(), {}, nullptr, nullptr, sbl::Script::Scheduling::Interactive);
    CHECK(!page.heap_sample());
    const auto start = std::chrono::steady_clock::now();
    auto u = page.start("https://example.org/", "", nodes, {"document.title='partial';fetch('/no');for(;;){}"});
    CHECK(page.starting() && u.next_ms == 0 && u.title.empty() && u.fetches.empty());
    CHECK(!page.heap_sample());
    // A busy neighbouring tab must neither time out this page nor grant it
    // additional execution time. The loop makes no DOM progress.
    std::this_thread::sleep_for(150ms);
    unsigned turns = 1;
    while (page.starting() && ++turns <= 200) u = page.tick();
    CHECK(!page.starting() && turns > 2 && u.interrupted && u.stop == sbl::ScriptUpdate::Stop::Time);
    CHECK(!page.heap_sample());
    CHECK(u.title.empty() && u.html.empty() && u.fetches.empty());
    CHECK(std::chrono::steady_clock::now() - start < 2s);

    u = page.start("https://example.org/", "", nodes, {R"JS(
        const body = document.body, until = Date.now() + 400;
        do { body.textContent = String(Date.now()); } while (Date.now() < until);
        document.title = 'finished';
    )JS"});
    turns = 1;
    while (page.starting()) {
        CHECK(!u.interrupted && u.next_ms == 0 && u.title.empty() && u.html.empty());
        ++turns;
        u = page.tick();
    }
    CHECK(turns > 2 && !u.interrupted && u.title == "finished" && !u.html.empty());
    const auto usage = page.heap_sample();
    CHECK(usage && usage->allocated && usage->allocated <= 12*1024*1024 && usage->objects && usage->bytecode);
    u = page.start("https://example.org/", "", nodes, {"while(true){}"});
    CHECK(page.starting());
    u = page.start("https://example.org/", "", nodes, {"document.title='replaced'"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "replaced");
}

static void interactive_compilation(const std::string& nodes) {
    std::string bundle = "const f = (n => [";
    for (int i = 0; i < 2600; ++i)
        bundle += "function add(x){const a=x+n;return a>0?a*2:a-1},";
    bundle += "])(3); document.title = f.length + ':' + f[2599](4) + ':' + f[0].toString()";
    sbl::Script page(std::make_shared<sbl::SiteData>(), {}, nullptr, nullptr, sbl::Script::Scheduling::Interactive);
    auto u = page.start("https://example.org/", "", nodes, {bundle});
    while (page.starting()) {
        CHECK(!u.interrupted && u.next_ms == 0 && u.title.empty() && u.html.empty());
        u = page.tick();
    }
    CHECK(!u.interrupted && u.title == "2600:14:function add(x){const a=x+n;return a>0?a*2:a-1}");
    // Abandon the startup fiber during compilation. The next page must
    // have its own runtime, including a fresh global lexical environment.
    u = page.start("https://example.org/", "", nodes, {bundle, "for(;;){}"});
    CHECK(page.starting() && u.title.empty() && !page.heap_sample());
    u = page.start("https://example.org/", "", nodes, {"const f=42; document.title=String(f)"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "42");
}

static void startup_bound(const std::string& nodes) {
    sbl::Script first, second;
    const std::vector<std::string> forever = {R"JS(
        const el = document.body;
        document.title = 'incomplete';
        fetch('/pending');
        for (let i = 0; ; ++i) el.textContent = String(i);
    )JS"};
    first.start("https://example.org/", "", nodes, forever);
    auto update = second.start("https://example.org/", "", nodes, forever);
    CHECK(first.starting() && second.starting());
    CHECK(first.resize({800,600,96}).title.empty());
    CHECK(first.location("https://example.org/#new",{},false).title.empty());
    CHECK(first.start("https://example.org/", "", nodes, {"document.title='other tab'"}).title == "other tab");
    for (int slice = 1; slice < 32; ++slice) {
        CHECK(second.starting() && !update.interrupted && update.html.empty() && update.title.empty());
        CHECK(update.fetches.empty() && update.next_ms == 0);
        update = second.tick();
    }
    CHECK(!second.starting() && update.interrupted && update.html.empty() && update.next_ms == -1);
    CHECK(update.stop == sbl::ScriptUpdate::Stop::Startup);
    CHECK(update.fetches.empty() && update.title.empty());
    CHECK(second.tick().html.empty());
    CHECK(first.tick().title == "other tab");
}

static void snapshot_overflow(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "old", nodes, {R"JS(
        const text = 'x'.repeat(8192);
        for (let i = 0; i < 800; ++i) {
            const span = document.createElement('span');
            span.textContent = text;
            document.body.appendChild(span);
        }
        document.title = 'too large';
        fetch('/partial');
    )JS"});
    while (page.starting()) u = page.tick();
    CHECK(u.interrupted && u.title.empty() && u.html.empty() && u.fetches.empty());
    CHECK(u.stop == sbl::ScriptUpdate::Stop::Snapshot);
    CHECK(page.start("https://example.org/", "fresh", nodes, {}).title == "fresh");
}

static void moved_ids(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", nodes, {R"JS(
        const a = document.getElementById('go'), b = document.querySelector('p');
        const root = document.body;
        if (window.parent !== window || root === window.parent) throw Error('window parent');
        const middle = document.createElement('div');
        root.insertBefore(middle, b);
        b.id = a.id;
        if (document.getElementById('go') !== a) throw Error('duplicate');
        root.insertBefore(a, b);
        if (middle.nextSibling !== a || document.querySelector('#go') !== a) throw Error('move');
        root.replaceChild(a, a);
        if (document.getElementById('go') !== a) throw Error('same replacement');
        root.prepend('one', 'two');
        if (root.firstChild.nodeValue !== 'one' || root.firstChild.nextSibling.nodeValue !== 'two') throw Error('prepend');
        root.innerHTML = '<div id="go">new</div>';
        document.title = document.getElementById('go').textContent;
    )JS"});
    CHECK(u.title == "new");
}

static void indexed_queries() {
    const std::string rows = R"([[1,0,"html",{},"","<!DOCTYPE html>"],[2,1,"body",{},""]])";
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", rows, {R"JS(
        const body = document.body;
        body.innerHTML = '<pre class="a" id="x">1</pre><b>2</b><pre class="a b" id="x">3</pre>';
        const list = s => document.querySelectorAll(s).map(el => el.textContent).join('');
        const first = document.querySelector('#x'), last = body.lastChild;
        const snapshot = document.querySelectorAll('PRE');
        if (snapshot.length !== 2 || snapshot[0] !== first || list('pre.a, pre.b') !== '13' ||
            list('pre.b, b, pre.a') !== '123' || list('#x') !== '13' || list('.A') !== '') throw Error('order');
        last.className = 'c'; first.setAttribute('lang','en');
        if (list('pre.a, pre[lang]') !== '1' || list('pre.c') !== '3') throw Error('attributes');
        body.prepend(last);
        if (list('pre') !== '31' || document.querySelector('#x') !== last || snapshot[0] !== first) throw Error('move');
        const fragment = document.createDocumentFragment();
        fragment.append(last);
        if (list('pre') !== '1' || fragment.querySelector('pre') !== last) throw Error('detached');
        const other = document.implementation.createHTMLDocument();
        other.body.append(fragment);
        if (other.querySelectorAll(':scope > body pre')[0] !== last || list('pre.c')) throw Error('inert');
        document.getElementsByTagName('pre').pop();
        if (list('pre') !== '1' || list({toString(){body.append(last);return 'pre';}}) !== '13') throw Error('coercion');
        body.textContent = 'cleared';
        if (list('pre') || document.querySelector('pre') !== null || snapshot.length !== 2) throw Error('clear');
        for (const bad of ['#7', '.3', 'pre,', '', 'pre[']) {
            try { document.querySelectorAll(bad); throw Error('accepted ' + bad); }
            catch(e) { if (e.name !== 'SyntaxError') throw e; }
        }
        document.title = 'indexed';
    )JS"});
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "indexed");
}

static void imported_dom() {
    std::string rows = R"([[1,0,"html",{},"","<!DOCTYPE html>"],[2,1,"body",{},""],[4,3,"#text",{},"first"],[3,2,"button",{"id":"go"},""],[5,3,"b",{},""],[6,3,"#text",{},"last"])";
    for (int id = 7; id < 20007; id += 2) {
        rows += ",[" + std::to_string(id) + R"(,2,"p",{"class":"item","title":"a\"],[b\\c"},""], [)" +
                std::to_string(id + 1) + "," + std::to_string(id) + R"(,"#text",{},"\u263a"])";
    }
    rows += ']';
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", std::move(rows), {R"JS(
        const go = document.getElementById('go'), last = document.body.lastChild;
        if (go.childNodes.length !== 3 || go.firstChild.nextSibling.tagName !== 'B' ||
            go.textContent !== 'firstlast' || last.title !== 'a"],[b\\c' || last.textContent !== '\u263a' ||
            document.body.children.length !== 10001) throw Error('import');
        go.addEventListener('click', () => { go.textContent = 'Done'; document.title = 'clicked'; });
        document.title = 'ready';
    )JS"}, {}, {}, {}, {}, {}, true);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "ready" && u.html.empty());
    u = page.event(3, "click");
    CHECK(!u.interrupted && u.title == "clicked" && u.html.starts_with("<!DOCTYPE html>"));
    CHECK(u.html.find("Done</button>") != u.html.npos);
    std::string broken = "[";
    for (int i = 1; i <= 128; ++i) broken += "[" + std::to_string(i) + R"(,0,"p",{},""],)";
    broken += "  ]";
    u = page.start("https://example.org/", "", std::move(broken), {});
    while (page.starting()) u = page.tick();
    CHECK(u.interrupted && u.html.empty());
    CHECK(u.stop == sbl::ScriptUpdate::Stop::Document);
}

static void pending_jobs(const std::string& nodes) {
    sbl::Script page;
    const auto u = page.start("https://example.org/", "start", nodes, {R"JS(
        let left = 4200;
        function step() {
            if (--left) Promise.resolve().then(step);
            else document.title = 'done';
        }
        step();
    )JS"});
    CHECK(!u.interrupted && u.title == "start" && u.next_ms == 0);
    const auto done = page.tick();
    CHECK(!done.interrupted && done.title == "done" && done.next_ms == -1);
}

static void large_dom(const std::string& nodes) {
    sbl::Script page;
    auto u = page.start("https://example.org/", "missing", nodes, {R"JS(
        const list = document.createElement('ol');
        list.id = 'list';
        document.body.append(list);
        const after = document.createElement('div');
        after.id = 'target';
        document.body.append(after);
        for (let i = 0; i < 15000; ++i) {
            const li = document.createElement('li');
            li.className = i % 2 ? 'odd' : 'even';
            if (i % 3 === 0) li.innerHTML = 'item &lt;' + i + '&gt;';
            else li.textContent = 'item <' + i + '>';
            list.appendChild(li);
            if (i % 100 === 0 && document.querySelector('#target') !== after) throw Error('lookup');
        }
        const first = list.firstChild, text = first.firstChild;
        if (text !== first.childNodes[0] || text.parentNode !== first || !list.contains(text)) throw Error('identity');
        const copy = list.lastChild.cloneNode(true);
        if (copy.textContent !== 'item <14999>' || copy.firstChild === list.lastChild.firstChild) throw Error('clone');
        const sibling = list.childNodes[2], tokens = first.classList, data = first.dataset;
        first.className = 'changed';
        data.rowName = 'first';
        first.style.color = 'red';
        if (tokens.value !== 'changed' || data.rowName !== 'first' || sibling.className !== 'even' ||
            sibling.dataset.rowName || sibling.style.color || first.style.color !== 'red') throw Error('shared attributes');
        copy.removeAttribute('class');
        if (copy.hasAttribute('class') || list.lastChild.className !== 'odd') throw Error('clone attributes');
        const input = document.createElement('input'), other = document.createElement('input');
        input.checked = true;
        if (!input.checked || other.checked || other.hasAttribute('constructor')) throw Error('blank attributes');
        first.textContent = 'new & value';
        if (text.parentNode || text.nodeValue !== 'item <0>') throw Error('detach');
        const twin = list.lastChild;
        twin.id = 'target';
        if (document.querySelector('#target') !== twin) throw Error('duplicate id');
        twin.removeAttribute('id');
        if (document.getElementById('target') !== after) throw Error('removed id');
        after.appendChild(text);
        document.title = [list.children.length, after.textContent, list.lastChild.className].join(':');
    )JS"});
    for (int i = 0; i < 40 && u.next_ms == 0 && u.html.empty() && !u.interrupted; ++i) u = page.tick();
    CHECK(!u.interrupted && u.title == "15000:item <0>:odd");
    CHECK(u.html.find("new &amp; value</li>") != u.html.npos);
    CHECK(u.html.find("item &lt;14999&gt;</li></ol>") != u.html.npos);
    CHECK(page.tick().html.empty());
}

static void performance_queries(const std::string& nodes) {
    sbl::Script page;
    const auto result = page.start("https://example.org/", "missing", nodes, {R"JS(
        const p = performance;
        if (p.getEntriesByType('navigation').length || p.getEntries().length) throw Error('empty timeline');
        p.mark('start'); p.mark('end');
        const elapsed = p.measure('work', 'start', 'end');
        const marks = p.getEntriesByType('mark');
        if (marks.length !== 2 || marks[1].startTime < marks[0].startTime || marks[0].duration !== 0 ||
            elapsed.duration !== marks[1].startTime - marks[0].startTime || elapsed.entryType !== 'measure' ||
            p.getEntriesByName('work', 'mark').length || p.getEntriesByName('start')[0].name !== 'start') throw Error('entries');
        marks.pop(); p.clearMarks('start');
        if (p.getEntries().length !== 2 || p.getEntriesByName('start').length) throw Error('clearing');
        let missing = false;
        try { p.measure('invalid', 'start'); } catch (e) { missing = e.name === 'SyntaxError'; }
        if (!missing || p.getEntriesByName('invalid').length) throw Error('missing mark');
        const again = p.mark('end');
        if (p.measure('last', 'end').startTime !== again.startTime || p.measure('all').startTime !== 0 ||
            p.getEntries()[0].startTime !== 0) throw Error('chronology');
        p.clearMeasures(); p.clearMarks();
        for (let i = 0; i < 160; ++i) p.mark(String(i));
        if (p.getEntriesByName('31').length || !p.getEntriesByName('32').length) throw Error('eviction');
        document.title = [p.getEntries().length, p.getEntriesByType('navigation').length,
                          p.getEntriesByName('159').length].join('/');
    )JS"});
    CHECK(result.title == "128/0/1");
    CHECK(page.start("https://example.org/", "", nodes, {"document.title = String(performance.getEntries().length)"}).title == "0");
}

static void binary_responses(const std::string& nodes) {
    sbl::Script page;
    const auto start = page.start("https://example.org/path/page", "", nodes, {R"JS(
        const url = new URL('../file?x=1', location.href), params = url.searchParams;
        const ipv6 = new URL('https://[::1]/test');
        if (ipv6.hostname !== '[::1]' || ipv6.port !== '') throw new Error('IPv6 literal');
        ipv6.port = '8080';
        if (ipv6.host !== '[::1]:8080' || ipv6.pathname !== '/test') throw new Error('IPv6 port');
        params.append('y','a b');
        if (url.href !== 'https://example.org/file?x=1&y=a+b') throw new Error(url.href);
        url.search = 'q=foo';
        if (url.searchParams !== params || params.get('q') !== 'foo') throw new Error('detached params');
        fetch(url).then(async r => {
          const ok = (x, m) => { if (!x) throw Error(m); };
          ok(r instanceof Response && r.ok && r.redirected && r.url === 'https://example.org/data','response');
          ok(r.headers.get('Content-Type') === 'application/octet-stream','headers');
          let immutable = false;
          try { r.headers.set('foo','bar'); } catch { immutable = true; }
          ok(immutable,'network headers');
          const copy = r.clone(), clone = r.clone();
          const reader = clone.body.getReader();
          ok(!clone.bodyUsed && clone.body.locked,'lock');
          ok(await clone.text().then(()=>false,()=>true),'locked read');
          const first = await reader.read();
          ok(!first.done && first.value[1] === 255 && (await reader.read()).done,'read');
          first.value[1] = 0;
          reader.releaseLock();
          const bytes = new Uint8Array(await r.arrayBuffer());
          ok(r.bodyUsed && bytes.join(',')==='0,255,128,65,0','binary');
          ok(await r.json().then(()=>false,()=>true),'second read');
          const blob = await copy.blob();
          ok(blob.size === 5 && blob.type === 'application/octet-stream','blob');
          const view = bytes.subarray(1,3), local = new Blob([blob.slice(3,4), view, '\u00e9'],{type:'TEXT/PLAIN'});
          view.fill(9);
          const ref = URL.createObjectURL(local);
          ok(ref.startsWith('blob:https://example.org/'),'url');
          const file = await fetch(ref);
          URL.revokeObjectURL(ref);
          ok(await fetch(ref).then(()=>false,()=>true),'revoke');
          ok(file.headers.get('content-type') === 'text/plain' && (await file.bytes()).join(',') === '65,255,128,195,169','blob data');
          ok((await local.bytes())[2] === 128 && (await local.slice(-2).text()) === '\u00e9','slice');
          document.title = 'binary ok';
        }).catch(e=>document.title=String(e));
    )JS"});
    CHECK(!start.interrupted && start.fetches.size()==1 && start.fetches[0].url=="https://example.org/file?q=foo");
    const auto data = page.response(start.fetches[0].id,200,std::string("\0\xff\x80\x41\0",5),
                                    "application/octet-stream","https://example.org/data",false,true);
    if (data.title != "binary ok") std::printf("Fetch: %s\n", data.title.c_str());
    CHECK(!data.interrupted && data.title=="binary ok" && data.fetches.empty());
    const auto head = page.start("https://example.org/", "", nodes, {R"JS(
        fetch('/status',{method:'HEAD'}).then(async r => {
            document.title = [r.ok, r.status, r.body === null, await r.text(), r.bodyUsed].join('/');
        });
    )JS"});
    CHECK(head.fetches.size()==1 && head.fetches[0].head_only);
    CHECK(page.response(head.fetches[0].id,404,"ignored",{}, {},true).title=="false/404/true//false");
    const auto compressed = page.start("https://example.org/", "", nodes, {R"JS(
        (async () => {
          const check = (x, m) => { if (!x) throw new Error(m); };
          const encoder = new TextEncoder(), decoder = new TextDecoder();
          const txt = 'A\0\u03bb\ud83d\ude42';
          check(decoder.decode(encoder.encode(txt)) === txt,'unicode');
          const buf = new Uint8Array(3);
          const {read,written} = encoder.encodeInto('x\ud83d\ude42',buf);
          check(read === 1 && written === 1 && buf[0] === 120,'scalar boundary');
          check(decoder.decode(new Uint8Array([239,187]),{stream:true}) === '' &&
                decoder.decode(new Uint8Array([191,195]),{stream:true}) === '' &&
                decoder.decode(new Uint8Array([169])) === '\u00e9','chunked utf8');
          let fatal = false;
          try { new TextDecoder('utf8',{fatal:true}).decode(new Uint8Array([0xff])); } catch { fatal = true; }
          check(fatal && (await new Response(new Uint8Array([0xfe,0,65])).text()) === '\ufffd\0A','bad utf8');
          check((await Response.json({ok:true}).json()).ok,'json');
          const payload = [203,72,205,201,201,7,0], z = [120,156,...payload,6,44,2,21];
          const unzip = (a,mode='deflate') => new Response(new Response(new Uint8Array(a)).body
            .pipeThrough(new DecompressionStream(mode))).blob();
          check(await (await unzip(z)).text() === 'hello', 'deflate');
          check(await (await unzip(payload,'deflate-raw')).text() === 'hello', 'raw');
          check(await (await unzip([31,139,8,0,0,0,0,0,0,3,...payload,134,166,16,54,5,0,0,0],'gzip')).text() === 'hello','gzip');
          const split = new DecompressionStream('deflate'), writer = split.writable.getWriter();
          await writer.write(new Uint8Array(z.slice(0,4)));
          await writer.write(new Uint8Array(z.slice(4)));
          await writer.close();
          check(await new Response(split.readable).text() === 'hello','split');
          for (const bad of [[],[1,2,3],z.slice(0,-1),[...z,0],[...z.slice(0,-1),0]])
            check(await unzip(bad).then(()=>false,()=>true),'malformed stream');
          document.title = 'streams ok';
        })().catch(e=>document.title=String(e));
    )JS"});
    if (compressed.title != "streams ok") std::printf("Streams: %s\n",compressed.title.c_str());
    CHECK(!compressed.interrupted && compressed.title=="streams ok");
}

int main() {
    static_module_dependencies();
    const std::string nodes = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"id":"go"},""],[4,3,"#text",{},"Before"],[5,2,"p",{"class":"out"},""]])";
    wide_module_graph(nodes);
    large_bindings(nodes);
    binary_responses(nodes);
    browser_globals(nodes);
    dom_interfaces(nodes);
    module_query_parameters(nodes);
    module_await(nodes);
    module_job_budget(nodes);
    css_queries(nodes);
    inline_style_assignment(nodes);
    style_sheets(nodes);
    component_style_loading(nodes);
    performance_queries(nodes);
    long_startup(nodes);
    startup_scripts(nodes);
    detached_trees(nodes);
    custom_elements(nodes);
    component_mutations(nodes);
    mixed_text_nodes();
    startup_input();
    imported_dom();
    pending_jobs(nodes);
    large_dom(nodes);
    moved_ids(nodes);
    indexed_queries();
    snapshot_overflow(nodes);
    interactive_startup(nodes);
    interactive_compilation(nodes);
    startup_bound(nodes);
    css_rule_interfaces(nodes);
    inline_variables(nodes);
    sbl::Script s;
    auto u = s.start("https://example.org/", "Initial", nodes, {R"JS(
        document.title = 'Ready';
        document.getElementById('go').onclick = e => {
          e.preventDefault(); document.querySelector('.out').textContent='A < B'; document.title='Clicked';
          window.open('/popup', '_blank');
        };
        window.onload = () => {document.querySelector('button').textContent = 'After'};
        fetch('/hello').then(r => r.text()).then(t => document.title=t);
    )JS"});
    CHECK(u.title=="Ready" && u.html.find("After")!=u.html.npos && u.html.find("data-sbl=\"3\"")!=u.html.npos);
    CHECK(u.fetches.size()==1 && u.fetches[0].url=="https://example.org/hello" && !u.fetches[0].head_only);
    // A response that only retitles is a title change: the host keeps the markup it has.
    auto answer = s.response(u.fetches[0].id,200,"Result");
    CHECK(answer.title=="Result" && answer.html.empty());
    auto c = s.event(3,"click");
    CHECK(c.prevented && c.title=="Clicked" && c.popup=="/popup");
    CHECK(c.html.find("A &lt; B")!=c.html.npos && c.html.find("data-sbl=\"5\"")!=c.html.npos);
    auto idle = s.tick();
    CHECK(idle.html.empty() && idle.next_ms==-1);

    // Browser scripts mix global and window-qualified API calls across script tags.
    sbl::Script globals;
    auto boot = globals.start("https://example.org/", "Starting", nodes, {
        "var pageName = 'story'; window.suffix = ' loaded';",
        R"JS(
            onload = function (event) {
                if (this !== window || event.target !== window || window !== globalThis ||
                    window.document.defaultView !== window || window.Array !== Array) return;
                window.queueMicrotask(() => { document.title = window.pageName + suffix; });
                window.setTimeout(function () {
                    if (this === window) window.fetch('/news').then(r=>r.text()).then(t=>document.title=t);
                }, 0);
            };
            window.addEventListener('resize', function (event) {
                if (this === window && event.currentTarget === window) document.title = 'Resized';
            });
        )JS"
    });
    CHECK(boot.title=="story loaded" && boot.next_ms==0);
    auto delayed = globals.tick();
    CHECK(delayed.fetches.size()==1 && delayed.fetches[0].url=="https://example.org/news" && delayed.html.empty());
    CHECK(globals.response(delayed.fetches[0].id,200,"News").title=="News");
    CHECK(globals.resize({900,480,96}).title=="Resized");

    sbl::Script page_globals;
    auto loaded = page_globals.start("https://example.org/", "Start",
        R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"onclick":"document.title = prefix + _handlers + _inline"},""]])", {
        R"JS(
            var prefix = 'page: ';
            function removed() { document.title += 'removed'; }
            addEventListener('load', removed);
            window.removeEventListener('load', removed);
            window.addEventListener('load', () => document.title += ' loaded');
            onload = () => document.title += ' inline';
            window.onerror = message => document.title = prefix + message;
            addEventListener('resize', () => { throw new Error('resize'); });
        )JS",
        "var _handlers = 'one', _inline = 'two';"
    });
    CHECK(loaded.title=="Start loaded inline");
    CHECK(page_globals.event(3,"click").title=="page: onetwo");
    CHECK(page_globals.resize({900,480,96}).title=="page: resize");

    sbl::Script body_events;
    const std::string body_nodes = R"JS([[1,0,"html",{},""],[2,1,"body",{"onload":"initialize(this, event)","onresize":"document.title+=' resized'"},""]])JS";
    auto body = body_events.start("https://example.org/", "", body_nodes, {R"JS(
        if (document.body.onload !== window.onload || typeof onload !== 'function') throw Error('alias');
        document.body.addEventListener('load', () => document.title += 'duplicated');
        async function initialize(receiver, e) {
            if (receiver !== window || e.currentTarget !== window || document.readyState !== 'complete') return;
            document.title += 'loading';
            const response = await fetch('next');
            document.title += ' ' + await response.text();
        }
    )JS"});
    CHECK(body.title=="loading" && body.fetches.size()==1 && body.fetches[0].url=="https://example.org/next");
    CHECK(body_events.response(body.fetches[0].id,200,"ready").title=="loading ready");
    CHECK(body_events.resize({840,560,96}).title=="loading ready resized");
    CHECK(body_events.start("https://example.org/", "", body_nodes, {
        "document.body.onload=()=>document.title='old'; window.onload=()=>document.title='new';"}).title=="new");
    CHECK(body_events.start("https://example.org/", "clear", body_nodes, {
        "document.body.removeAttribute('onload'); if (window.onload!==null) document.title='bad';"}).title=="clear");

    sbl::Script listeners;
    listeners.start("https://example.org/", "", nodes, {R"JS(
        function later() { document.title += 'late'; }
        addEventListener('resize', () => {
            document.title += 'first';
            removeEventListener('resize', later);
        }, {once:true});
        window.addEventListener('resize', later);
        addEventListener('resize', () => document.title += 'repeat', true);
    )JS"});
    CHECK(listeners.resize({900,480,96}).title=="repeatfirst");
    CHECK(listeners.resize({800,480,96}).title=="repeatfirstrepeat");

    sbl::Script replaced;
    replaced.start("https://example.org/", "", nodes, {R"JS(
        function later() { document.title += 'later'; }
        addEventListener('resize', () => {
            document.title += 'replace';
            removeEventListener('resize', later);
            addEventListener('resize', later);
        }, {once:true});
        addEventListener('resize', later);
    )JS"});
    CHECK(replaced.resize({900,480,96}).title=="replace");
    CHECK(replaced.resize({800,480,96}).title=="replacelater");

    sbl::Script nested;
    nested.start("https://example.org/", "", nodes, {R"JS(
        const button = document.getElementById('go');
        button.addEventListener('click', () => {
            document.title += 'once';
            if (document.title === 'once') button.click();
        }, {once:true});
        button.addEventListener('click', () => document.title += 'repeat');
    )JS"});
    CHECK(nested.event(3,"click").title=="oncerepeatrepeat");

    // Title-only fast path: the title reaches the host, the markup it rendered stands.
    sbl::Script titles;
    const std::string two = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"id":"tick"},""],[4,2,"a",{"id":"link","href":"/a"},"Link"],[5,2,"p",{"id":"out"},""]])";
    auto t0 = titles.start("https://title.test/", "Start", two, {R"JS(
        var n = 0;
        document.getElementById('tick').addEventListener('click', function () {
          document.getElementById('out').textContent = 'tick ' + (++n);
          document.title = 'Tick ' + n;
        });
        document.title = 'Booted';
    )JS"});
    CHECK(t0.title=="Booted" && t0.html.find("data-sbl=\"3\"")!=t0.html.npos);
    // Already handed over with markup: an idle tick answers nothing at all.
    auto t1 = titles.tick();
    CHECK(t1.title=="Booted" && t1.html.empty());
    CHECK(titles.tick().html.empty());
    // A title set after the page loads and before the next tick is still only a title.
    sbl::Script clock;
    auto timers = clock.start("https://title.test/", "Start", two, {R"JS(
        setTimeout(function () { document.title = 'Later'; }, 0);
    )JS"});
    CHECK(timers.title=="Start" && timers.next_ms==0 && timers.html.find("data-sbl=\"2\"")!=timers.html.npos);
    auto t2 = clock.tick();
    CHECK(t2.title=="Later" && t2.html.empty());
    titles.event(3,"click"); // first click sets "Tick 1" with real markup
    auto t3 = titles.event(3,"click");
    CHECK(t3.title=="Tick 2" && t3.html.find("tick 2")!=t3.html.npos);
    CHECK(t3.html.find("data-sbl=\"4\"")!=t3.html.npos && t3.html.find("href=\"/a\"")!=t3.html.npos);

    // Input fast path: the host's keystroke lands on the node, nothing else is reserialized.
    sbl::Script typing;
    const std::string form = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"id":"q","type":"text","name":"q"},""],[4,2,"p",{"id":"echo"},""],[5,2,"button",{"id":"swap"},""]])";
    auto f0 = typing.start("https://type.test/", "Form", form, {R"JS(
        document.getElementById('q').addEventListener('input', function (e) {
          document.title = 'input=' + e.value;
          if (e.value === 'grow') document.getElementById('echo').textContent = 'grew';
        });
    )JS"});
    CHECK(f0.html.find("data-sbl=\"3\"")!=f0.html.npos);
    auto typed = typing.event(3, "input", "abc");
    // The node holds the value the host typed, and only the title moved.
    CHECK(!typed.prevented && !typed.controls_changed && typed.title=="input=abc" && typed.html.empty());
    CHECK(typing.event(3, "change", "abc").html.empty());
    // A handler that changes other content still marks the tree.
    auto grow = typing.event(3, "input", "grow");
    CHECK(!grow.controls_changed && grow.title=="input=grow" && grow.html.find("grew")!=grow.html.npos);
    CHECK(typing.tick().html.empty());

    sbl::Script controls;
    auto init = controls.start("https://form.test/", "", R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"type":"checkbox","id":"c","value":"apple","checked":""},""],[4,2,"select",{"id":"s"},""],[5,4,"option",{"value":"a","selected":""},""],[6,4,"option",{"value":"b"},""]])", {R"JS(
        const box = document.getElementById('c'), menu = document.getElementById('s');
        function show(){ document.title = [box.checked,box.value,menu.selectedIndex,menu.value].join(':'); }
        box.onchange = menu.onchange = show;
        box.onclick = () => { menu.selectedIndex = -1; show(); };
        menu.onclick = () => { menu.value = 'missing'; show(); };
        show();
    )JS"});
    CHECK(init.title=="true:apple:0:a");
    controls.event(3,"input","0");
    CHECK(controls.event(3,"change","0").title=="false:apple:0:a");
    controls.event(4,"input","1");
    CHECK(controls.event(4,"change","1").title=="false:apple:1:b");
    auto clear = controls.event(3,"click");
    CHECK(clear.controls_changed && clear.title=="false:apple:-1:");
    CHECK(controls.event(4,"click").title=="false:apple:-1:");

    sbl::Script provisional;
    auto hydrated = provisional.start("https://form.test/", "Pending",
        R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"type":"checkbox","checked":""},""],[4,2,"select",{},""],[5,4,"option",{"value":"a"},""],[6,4,"option",{"value":"b"},""],[7,2,"textarea",{"oninput":"document.title='replayed'"},""],[8,7,"#text",{},"old"],[9,2,"input",{"id":"q"},""]])",
        {R"JS(
            const q = document.getElementById('q');
            if (document.title === 'Pending') document.title = [document.querySelector('input').checked,
                document.querySelector('select').value, document.querySelector('textarea').value, q.value].join(':');
            q.value = q.value.toUpperCase();
        )JS"}, {}, {{3,"0"}, {4,"1"}, {7,"first\nsecond"}, {9,"ac"}});
    CHECK(!hydrated.interrupted && hydrated.title=="false:b:first\nsecond:ac");
    CHECK(hydrated.controls_changed && hydrated.html.find("value=\"AC\"")!=hydrated.html.npos);

    // Repeatedly detached subtrees: the host dispatches at the live row, not the dropped ones.
    sbl::Script replace;
    const std::string rows = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"div",{"id":"host"},""],[4,2,"p",{"id":"live"},""]])";
    auto r0 = replace.start("https://replace.test/", "Rows", rows, {R"JS(
        var host = document.getElementById('host');
        document.getElementById('live').onclick = function () {
          document.getElementById('live').textContent = host.childNodes.length + ' row(s)';
        };
        for (var round = 0; round < 60; round++) {
          if (host.firstChild) host.removeChild(host.firstChild);
          var box = document.createElement('div');
          box.setAttribute('id', 'row-' + round);
          for (var i = 0; i < 10; i++) {
            var item = document.createElement('section');
            item.appendChild(document.createTextNode('row ' + round + ' item ' + i));
            box.appendChild(item);
          }
          host.appendChild(box);
        }
    )JS"});
    CHECK(!r0.interrupted && r0.html.find("row-59")!=r0.html.npos);
    auto reveal = replace.event(4,"click");
    CHECK(reveal.html.find("1 row(s)")!=reveal.html.npos);
    CHECK(replace.tick().html.empty());

    sbl::Script detach;
    detach.start("https://example.org/", "Ready", nodes, {R"JS(
        var go = document.getElementById('go');
        go.onclick = function(){document.title='removed'; go.parentNode.removeChild(go)};
        document.querySelector('.out').onclick = function(){document.body.appendChild(go); document.title='attached'};
    )JS"});
    CHECK(detach.event(3,"click").title=="removed");
    CHECK(detach.event(3,"click").html.empty());
    CHECK(detach.event(5,"click").title=="attached");
    CHECK(detach.event(3,"click").title=="removed");

    sbl::Script responsive;
    auto initial = responsive.start("https://example.org/", "", nodes, {R"JS(
        let count = 0;
        function dimensions() {
          return [innerWidth, window.innerHeight, document.documentElement.clientWidth,
                  document.documentElement.clientHeight, devicePixelRatio].join(':');
        }
        document.title = dimensions();
        window.onresize = e => {
          if (e.target !== window || e.bubbles || e.cancelable) return;
          document.title = ++count + ' ' + dimensions();
          Promise.resolve().then(()=>document.querySelector('.out').textContent=dimensions());
        };
    )JS"}, {800,600,120});
    CHECK(initial.title=="800:600:800:600:1.25");
    auto resized = responsive.resize({480,360,144});
    CHECK(resized.title=="1 480:360:480:360:1.5" && resized.html.find("480:360:480:360:1.5")!=resized.html.npos);
    auto same = responsive.resize({480,360,144});
    CHECK(same.title==resized.title && same.html.empty());
    CHECK(responsive.resize({480,360,96}).title=="2 480:360:480:360:1");
    CHECK(responsive.tick().html.empty());

    sbl::Script pictures;
    auto first = pictures.start("https://example.org/story/page", "", nodes, {R"JS(
        const img = document.createElement('img');
        img.src = 'art.png?a=1&b=2';
        document.body.appendChild(img);
        const submit = document.createElement('input');
        submit.setAttribute('type','image');
        submit.src = '/search.png';
        document.body.appendChild(submit);
        const button = document.getElementById('go');
        button.src = 'ignored.png';
        document.title = img.getAttribute('src') + ' ' + img.src;
        button.onclick = () => { img.src = '../next.png'; document.title = img.src; };
    )JS"});
    CHECK(first.html.find("src=\"art.png?a=1&amp;b=2\"")!=first.html.npos);
    CHECK(first.title=="art.png?a=1&b=2 https://example.org/story/art.png?a=1&b=2");
    CHECK(first.html.find("src=\"/search.png\"")!=first.html.npos && first.html.find("ignored.png")==first.html.npos);
    auto second = pictures.event(3,"click");
    CHECK(second.title=="https://example.org/next.png" && second.html.find("src=\"../next.png\"")!=second.html.npos);
    CHECK(pictures.tick().html.empty());

    sbl::Script suffix;
    auto roundtrip = suffix.start("https://example.org/story/page", "", nodes, {R"JS(
        const img = document.createElement('img');
        img.src = 'icons/../icon.png?path=a/../b#part/../end';
        img.src = img.src;
        document.body.appendChild(img);
        document.title = img.src;
    )JS"});
    CHECK(roundtrip.title=="https://example.org/story/icon.png?path=a/../b#part/../end");
    CHECK(roundtrip.html.find("src=\"https://example.org/story/icon.png?path=a/../b#part/../end\"")!=roundtrip.html.npos);

    sbl::Script based;
    auto relative = based.start("https://example.org/story/page", "",
        R"([[1,0,"html",{},""],[2,1,"head",{},""],[3,2,"base",{"href":"/assets/"},""],[4,1,"body",{},""],[5,4,"img",{"src":"icon.png"},""]])",
        {"document.title=document.querySelector('img').src"});
    CHECK(relative.title=="https://example.org/assets/icon.png");

    sbl::Script hashes;
    auto jumped = hashes.start("https://example.org/story?q=1#old", "", nodes, {R"JS(
        window.onpopstate = () => document.title += 'pop';
        window.onhashchange = e => document.title += e.oldURL + '>' + e.newURL + ';';
        location.hash = 'new';
        location.hash = '#new';
        document.getElementById('go').onclick = () => { location.hash = ''; };
    )JS"});
    CHECK(jumped.title=="https://example.org/story?q=1#old>https://example.org/story?q=1#new;");
    CHECK(hashes.event(3,"click").title==jumped.title+"https://example.org/story?q=1#new>https://example.org/story?q=1;");

    sbl::Script state_links;
    auto stayed = state_links.start("https://example.org/a", "start", nodes, {R"JS(
        window.onhashchange = window.onpopstate = () => document.title = 'unexpected event';
        history.pushState({page:1}, '', '#one');
        history.replaceState({page:2}, '', '#two');
        try { history.pushState(null, '', 'https://other.test/path'); } catch (e) {}
        document.title += ':' + location.href + ':' + history.state.page + ':' + history.length;
    )JS"});
    CHECK(stayed.title=="start:https://example.org/a#two:2:2");

    sbl::Script filenames;
    auto files = filenames.start("https://example.org/old/page", "", nodes, {R"JS(
        fetch('data.json');
        fetch('data:text/plain,test').catch(() => document.title = 'scheme rejected');
    )JS"});
    CHECK(files.fetches.size()==1 && files.fetches[0].url=="https://example.org/old/data.json" && files.title=="scheme rejected");

    sbl::Script fields;
    auto attributes = fields.start("https://example.org/", "", nodes, {R"JS(
        const btn = document.getElementById('go');
        btn.setAttribute('name','send');
        btn.setAttribute('disabled','disabled');
        document.title = btn.name + ':' + btn.disabled;
        btn.name = 'changed';
        btn.disabled = false;
        document.title += ':' + btn.getAttribute('name') + ':' + btn.hasAttribute('disabled');
        btn.disabled = true;
        document.title += ':' + btn.hasAttribute('disabled');
    )JS"});
    CHECK(attributes.title=="send:true:changed:false:true");

    sbl::Script busy;
    auto before=std::chrono::steady_clock::now();
    const auto stopped = busy.start("https://test/", "",nodes,{"while(true){}"});
    CHECK(stopped.interrupted && stopped.stop == sbl::ScriptUpdate::Stop::Time);
    CHECK(std::chrono::steady_clock::now()-before < std::chrono::seconds(2));
    // After an interrupt every update stays empty instead of touching a freed runtime.
    CHECK(busy.event(3,"click").html.empty() && busy.tick().html.empty());

    sbl::Script modules;
    const auto module_start = modules.start("https://example.org/app/main.html", "Start", nodes, {}, {}, {}, {},
        {{"https://example.org/app/main.js", R"JS(
            import { value } from './value.js';
            import { value as again } from './value.js';
            import './side.js';
            document.title = value + again + window.side;
        )JS"},
         {"https://example.org/app/value.js", "export const value = 'module';"},
         {"https://example.org/app/side.js", "window.side = (window.side || 0) + 1;"}},
        {"https://example.org/app/main.js"});
    CHECK(module_start.title == "modulemodule1");

    sbl::Script cyclic;
    const auto cycle_start = cyclic.start("https://example.org/", "Cycle", nodes, {}, {}, {}, {},
        {{"https://example.org/a.js", "import './b.js'; document.title = 'cycle';"},
         {"https://example.org/b.js", "import './a.js';"}},
        {"https://example.org/a.js"});
    CHECK(cycle_start.title == "cycle");

    sbl::Script cross_origin;
    const auto cross_module = cross_origin.start("https://example.org/", "Origin", nodes, {}, {}, {}, {},
        {{"https://example.org/main.js", "import {value} from 'https://other.test/value.js'; document.title = value;"},
         {"https://other.test/value.js", "export const value = 'cross-origin module';"}},
        {"https://example.org/main.js"});
    CHECK(cross_module.title == "cross-origin module");

    const auto ordered = modules.start("https://example.org/page", "Start", nodes,
        {"window.order = 'classic'; document.addEventListener('DOMContentLoaded', () => document.title = order);"}, {}, {}, {},
        {{"<inline-1>", "import {x} from './answer.js'; order += x;", "https://example.org/lib/"},
         {"https://example.org/lib/answer.js", "export const x = ':' + import.meta.url;"},
         {"<inline-2>", "order += ':end';", "https://example.org/lib/"}},
        {"<inline-1>", "<inline-1>", "<inline-2>"});
    CHECK(ordered.title == "classic:https://example.org/lib/answer.js:end");

    const auto missing = modules.start("https://example.org/", "Start", nodes,
        {"window.onerror = () => document.title += ':error';"}, {}, {}, {},
        {{"https://example.org/a.js", "import './missing.js'; document.title = 'bad';"},
         {"https://example.org/b.js", "document.title += ':ok';"}},
        {"https://example.org/a.js", "https://example.org/b.js"});
    CHECK(missing.title == "Start:error:ok");

    const auto recover = modules.start("https://example.org/", "Start", nodes,
        {"window.onerror = () => document.title += ':error';"}, {}, {}, {},
        {{"https://example.org/broken.js", "import './shared.js'; import './missing.js';"},
         {"https://example.org/shared.js", "document.title += ':shared';"},
         {"https://example.org/ok.js", "import './shared.js'; document.title += ':ok';"}},
        {"https://example.org/broken.js", "https://example.org/ok.js"});
    CHECK(recover.title == "Start:error:shared:ok");

    const auto failed_cycle = modules.start("https://example.org/", "Start", nodes,
        {"window.onerror = () => document.title += ':error';"}, {}, {}, {},
        {{"https://example.org/bad.js", "import './back.js'; import './missing.js';"},
         {"https://example.org/back.js", "import './bad.js'; document.title = 'bad';"}},
        {"https://example.org/bad.js", "https://example.org/back.js"});
    CHECK(failed_cycle.title == "Start:error:error");

    const auto loop = modules.start("https://example.org/", "Safe", nodes, {}, {}, {}, {},
        {{"https://example.org/loop.js", "while (true) {}"}}, {"https://example.org/loop.js"});
    CHECK(loop.interrupted && modules.tick().html.empty());
}
