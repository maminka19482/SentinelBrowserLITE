#include "fixture.h"
#include "document.h"

namespace {
void document_modes() {
    for (bool standards : {false, true}) {
        const auto doc = sbl::parse_document(std::string(standards ? "<!doctype html>" : "") +
            "<style>body{margin:0}div{height:20px;background:red}#section.nav.item{background:lime}</style>"
            "<div id=Section class='Nav\nItem'></div><script>0</script>");
        CssPage page;
        const auto paint = [&](const std::string& markup) {
            page.load_snapshot(markup);
            page.paint();
            CHECK(page.pixel(12, 8) == (standards ? RGB(255,0,0) : RGB(0,255,0)));
        };
        paint(doc.markup);
        sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
        auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
            const node = document.getElementById('Section');
            const quirks = document.compatMode === 'BackCompat';
            if (document.getElementById('section') || node.classList.contains('nav') ||
                node.matches('[id=section]') || !node.matches('#Section.Nav.Item')) throw Error('exact');
            if ((document.querySelector('#section') === node) !== quirks ||
                node.matches('#Section#section.nav.item') !== quirks ||
                !!document.body.getElementsByClassName('nav item').length !== quirks ||
                document.getElementsByClassName('Nav Item').length !== 1 ||
                document.getElementsByClassName('Nav Other').length) throw Error('selectors');
            document.title = document.compatMode;
        )JS"});
        while (script.starting()) result = script.tick();
        CHECK(!result.interrupted && result.title == (standards ? "CSS1Compat" : "BackCompat"));
        paint(result.html);
    }
}

void structural_syntax() {
    for (const auto* arg : {"+n", "N- 2", "-n + 3", "2n-1", "2n + 1", "odd", "EvEn", "\\6f dd", "2\\6e + 1",
                            "2n/**/+/**/1", "+3", "-5", "2 of :is(.x, .y),p > b", "-n+4 OF [data-tag='of']"}) {
        const auto expr = std::string("selector(:nth-last-child(") + arg + "))";
        if (!sbl::supports_condition(expr)) std::fprintf(stderr, "Rejected %s\n", expr.c_str());
        CHECK(sbl::supports_condition(expr));
    }
    for (const auto* arg : {"", "2n3", "n 2", "2 n", "+ n", "+ 2", "n + +2", "n- -2", "1.0n", "1e2n", "ev/**/en",
                            "1/**/2", "1 of ", "1 of a,", "1 of ::before", "1 of .x,:bogus", "1 of > div"}) {
        const auto expr = std::string("selector(:nth-child(") + arg + "))";
        if (sbl::supports_condition(expr)) std::fprintf(stderr, "Accepted %s\n", expr.c_str());
        CHECK(!sbl::supports_condition(expr));
    }
    CHECK(!sbl::supports_condition("selector(:nth-of-type(odd of b))"));
    CHECK(!sbl::supports_condition("selector(:nth-last-of-type(1 of *))"));
    CHECK(sbl::supports_condition("selector(div:has(> :is(.badge, .tag)))"));
    for (const auto* selector : {"div:has(> :is(.badge, :has(span)))", "div:has(:where(:has(a), b))",
                                 "div:has(:not(:has(a)))", "div::before::after", "input::placeholder::before",
                                 "p::selection::after", "div::before:hover::marker"})
        CHECK(!sbl::supports_condition(std::string("selector(") + selector + ")"));
}

void structural_dom() {
    const auto result = css_script(R"JS(
      function expect(ok, name) { if (!ok) throw Error(name); }
      try {
        const detached = document.createElement('div');
        expect(detached.matches(':only-child:only-of-type:nth-child(1 of :scope):nth-last-child(odd)') &&
               !detached.matches(':root,:nth-child(1 of .x)'), 'detached');
        expect(document.documentElement.matches(':only-child:nth-last-child(1 of :root)'), 'root');
        for (const [method, arg] of [['querySelector',':nth-child(n 2)'], ['querySelectorAll','a,'],
                                     ['matches',':nth-child(2 of .x,:bogus)'], ['closest','foo|a'],
                                     ['matches',':has(:has(.x))'], ['matches',':has(:not(:has(.x)))']]) {
          try { detached[method](arg); throw Error('accepted ' + arg); }
          catch (e) { expect(e instanceof DOMException && e.name === 'SyntaxError',method + ': ' + e); }
        }
        document.body.innerHTML = '<section lang="de-Latn-DE" dir="rtl">text' +
          '<div id=a class="row a:b" data-note="A, )"></div> gap <span id=b class=row hidden></span>' +
          '<div id=c></div><span id=d class=row><i></i></span><div id=e class=row></div>' +
          '<b id=f></b><div id=g></div><span id=h></span><div id=j class=row></div>' +
          '<input type=checkbox id=k><div id=l></div></section>';
        const root = document.querySelector('section');
        const find = id => document.getElementById(id), a = find('a'), j = find('j'), k = find('k');
        function ids(sel, expected) {
          const actual = Array.from(root.querySelectorAll(sel), node => node.id).join('');
          expect(actual === expected,sel + ': ' + actual + ' != ' + expected);
        }
        ids(':scope > :nth-child(odd of .row, #missing)','adj');
        ids(':scope > :nth-last-child(2n of :where(.row:not([hidden])))','ae');
        ids(':scope > :nth-child(-n+2 of .row,span:has(> i))','ab');
        ids(':scope > :nth-child(2 of :scope > span, #e)','d');
        ids(':scope > :nth-child(2 of :has(> i), #e)','e');
        ids(':scope > :nth-of-type(2)','cd');
        ids(':scope > :nth-last-of-type(2)','dj');
        ids(':scope > .row:has(+ span[hidden])','a');
        ids(':scope > .row:has(~ #e) + div','ce');
        ids(':scope > .a\\:b[data-note="a, )" i]:lang(de-DE):dir(rtl)','a');
        ids(':scope > :is(.row,:bogus)','abdej');
        ids(':scope > :has(> :is(i,:has(span)))','d');
        ids(':scope > :has(> :where(:has(span),i))','d');
        ids(':scope > :nth-child(1 of :has(> :is(i,:has(span))))','d');
        ids(':scope > :is(foo|span, [bad|hidden], #a)','a');
        ids(':scope > :nth-child(1 of :checked, #l)','l');
        k.checked = true;
        ids(':scope > :nth-child(1 of :checked, #l)','k');
        expect(a.matches(':first-child') && a.closest('section:has(> #j)') === root, 'closest');
        const sheet = document.createElement('style');
        sheet.textContent = 'div:nth-child(1 of .row,#absent){background-clip:text}' +
          'div.row.row{background-clip:padding-box}';
        document.head.appendChild(sheet);
        const clip = node => getComputedStyle(node).backgroundClip;
        expect(clip(a) === 'text' && clip(j) === 'padding-box', 'specificity');
        const before = root.querySelectorAll(':scope > :nth-child(1 of .row)');
        root.insertBefore(j,a);
        ids(':scope > :nth-child(1 of .row)','j');
        expect(before.length === 1 && before[0] === a && clip(j) === 'text', 'reorder');
        j.className = 'other';
        ids(':scope > :nth-child(1 of .row)','a');
        const rule = sheet.sheet.cssRules[0];
        rule.selectorText = 'div:nth-child(1 of :where(.row, #absent))';
        expect(clip(a) === 'padding-box', 'where specificity');
        rule.selectorText = 'div:nth-child(1 of .row, #absent)';
        try { rule.selectorText = ':nth-child(1 of a,)'; } catch (e) {}
        expect(clip(a) === 'text', 'invalid selector assignment');
        document.title = 'passed';
      } catch(e) { document.title = String(e) + e.stack; }
    )JS");
    if (result.title != "passed") std::fprintf(stderr, "Structural DOM selectors %s\n", result.title.c_str());
    CHECK(result.title == "passed");
}

void structural_paint() {
    constexpr auto lime = RGB(0,255,0), red = RGB(255,0,0);
    CssPage page;
    page.load(R"HTML(<!doctype html><style>
      body{margin:0}section::before,section::after{content:'';display:block;height:0}
      div{height:20px;background:red}span{display:none}
      div:nth-child(1 of .item,#absent){background:lime}div.item.item{background:blue}
      div:nth-child(2 of .item){background:red}
      div:nth-last-child(2 of .item):nth-child(3){background:lime}
      div:nth-child(1 of :where(.last,#absent)){background:blue}
      div.last.last{background:lime}
      html:only-child:nth-child(1 of :root) body div:nth-of-type(4){background:lime}
      div:nth-child(2147483647n-2147483646 of .wide){background:lime}
      div:nth-child(-2147483648n+2 of .wide){background:lime}
      div:has(+ div > b em),div:has(> a + b > em){background:lime}
      div:has(> em),div:has(+ div > a > em){background:blue!important}
      div:nth-child(n 1),div:nth-child(1 of .item,:bogus){background:blue!important}
    </style><section><!-- comment --> <div class=item></div><span class=item></span>
      <div class=item></div><div class="item last"></div><div></div>
      <div class=wide></div><div class=wide></div><div></div>
      <div><a></a><!-- gap --><b><em></em></b></div><div class=wide></div></section>)HTML");
    page.paint();
    for (int i = 0; i < 9; ++i) {
        const auto color = page.pixel(40, i * 20 + 8);
        if (color != (i < 8 ? lime : red)) std::fprintf(stderr, "Structural row %d got %06lx\n", i, color);
        CHECK(color == (i < 8 ? lime : red));
    }
}

void forgiving_lists() {
    CssPage page;
    page.load(R"HTML(<!doctype html><style>
      body{margin:0}div{height:20px;background:red}
      div:has(> :is(.badge,:has(span))){background:lime}
      div:has(> :where(:has(span),.tag)){background:lime}
      .box { :is(.row, &:bogus) {background:lime} :is(.extra, &::before) {background:lime} }
      div:is(bogus|div, [bogus|data-x]){background:blue!important}
      div:has(> :not(:has(span))),.bad{background:blue!important}
      *|div[*|data-wild]{background:lime}
    </style><div class=bad><i class=badge></i></div><div><i class=tag></i></div>
      <div data-x><i><span></span></i></div>
      <section class=box><div class=row></div><div class=extra></div></section>
      <div class=row></div><div class=extra></div><div data-wild></div>)HTML");
    page.paint();
    constexpr auto lime = RGB(0,255,0), red = RGB(255,0,0);
    int y = 8;
    for (const auto color : {lime, lime, red, lime, lime, red, red, lime}) {
        if (page.pixel(40,y) != color) std::fprintf(stderr, "Forgiving list at %d got %06lx\n", y, page.pixel(40,y));
        CHECK(page.pixel(40,y) == color);
        y += 20;
    }
}

void placeholder_state() {
    const auto result = css_script(R"JS(
        document.body.innerHTML = '<section><input id=a placeholder><input id=b type=NUMBER placeholder="0">' +
            '<textarea id=c placeholder=""></textarea><input id=d type=range placeholder="X">' +
            '<input id=e type=checkbox placeholder="X"><input id=f type=other placeholder="X">' +
            '<input id=g><input id=h type=date placeholder="X"></section>';
        const states = () => Array.from(document.querySelectorAll(':placeholder-shown'), n => n.id).join('');
        const field = document.getElementById('b');
        const values = [states()];
        field.value = '2'; values.push(states());
        field.value = ''; document.getElementById('a').removeAttribute('placeholder'); values.push(states());
        document.title = values.join('/');
    )JS");
    CHECK(result.title == "abcf/acf/bcf");
    CssPage page;
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}input,textarea{display:none}#n{display:block;box-sizing:border-box;width:80px;
        height:20px;margin:0;border:0;padding:0}i{display:block;height:12px;background:red}
        :placeholder-shown + i,section:has(> input:placeholder-shown) + i{background:lime}
        </style><section><input id=n type=NUMBER placeholder="0"><i></i></section><i></i>
        <input placeholder><i></i><textarea placeholder=""></textarea><i></i>
        <input type=range placeholder="X"><i></i><input type=date placeholder="X"><i></i>
        <input type=unknown placeholder="X"><i></i><input><i></i>)HTML");
    constexpr auto lime = RGB(0,255,0), red = RGB(255,0,0);
    const auto paint = [&](COLORREF active) {
        page.paint();
        int y = 26;
        for (const auto color : {active, active, lime, lime, red, red, lime, red}) {
            if (page.pixel(120,y) != color) std::fprintf(stderr, "Placeholder at %d got %06lx\n", y, page.pixel(120,y));
            CHECK(page.pixel(120,y) == color);
            y += 12;
        }
    };
    paint(lime);
    CHECK(page.reader.focus_next(false));
    CHECK(page.reader.character(L'1'));
    paint(red);
    CHECK(page.reader.key(VK_BACK,false,false));
    paint(lime);
}

void structural_hover() {
    constexpr auto lime = RGB(0,255,0), red = RGB(255,0,0);
    const auto doc = sbl::parse_document(R"HTML(<!doctype html><style>body{margin:0}
        div{height:20px;background:red}div:nth-child(1 of :hover,.pinned){background:lime}
        </style><section><div id=a></div><div id=b class=pinned></div></section><script>0</script>)HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
        document.addEventListener('probe', () => {
          document.title = document.querySelector('div:nth-child(1 of :hover,.pinned)')?.id || '-';
        });
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    CHECK(!result.interrupted);
    const auto state = [&](bool hover) {
        page.paint();
        CHECK(page.pixel(18,4) == (hover ? lime : red));
        CHECK(page.pixel(18,24) == (hover ? red : lime));
        CHECK(script.event(0,"probe").title == (hover ? "a" : "b"));
    };
    state(false);
    page.reader.mouse(WM_MOUSEMOVE,18,4);
    state(true);
    page.reader.mouse(WM_MOUSELEAVE,0,0);
    state(false);
}
}

CSS_TEST(selectors4) {
    document_modes();
    structural_syntax();
    structural_dom();
    structural_paint();
    forgiving_lists();
    placeholder_state();
    structural_hover();
    const auto strict = css_script(R"JS(
        const s = x => +CSS.supports('selector(' + x + ')');
        document.title = [s(':required'), s(':optional'), s(':read-only'), s(':read-write'),
                          s('input:not(:required)'), s(':is(:required, :optional)'),
                          s('input:read-only:disabled'),
                          s(':required()'), s(':optional(a)'), s(':read-only()'), s(':read-write(a)'),
                          s(':unknown-form-pseudo')].join('');
    )JS");
    CHECK(strict.title == "111111100000");

    const auto queries = css_script(R"JS(
        // A div would implicitly close a p during HTML fragment parsing.
        document.body.innerHTML = '<section><div id="one"></div><div> </div><article><div></div></article></section>' +
            '<a href=""></a><area href="#one"><a name=old></a><a href="/?q=1"></a><b href="#one"></b>' +
            '<i id="two words"></i><i id="one"></i>';
        const root = document.querySelector('section'), one = document.getElementById('one');
        function expect(ok, name) { if (!ok) throw Error(name); }
        try {
            expect(document.querySelector(':scope') === document.documentElement, 'doc scope');
            expect(root.querySelector(':scope > div') === one && root.querySelector(':scope') === null, 'scope');
            expect(root.querySelectorAll(':scope > div').length === 2, 'direct children');
            expect(one.matches(':scope:empty') && one.closest(':scope') === one && !one.closest('section:scope'), 'self');
            one.appendChild(document.createTextNode(''));
            expect(root.querySelectorAll(':scope > div:empty').length === 1, 'empty text');
            one.appendChild(document.createElement('br'));
            expect(!one.matches(':empty') && !root.matches(':empty'), 'child');
            expect(document.querySelectorAll(':any-link').length === 3 && !document.querySelector('b:link'), 'link');
            expect(document.querySelectorAll(':local-link').length === 2, 'local');
            expect(!document.querySelector(':target'), 'no target');
            location.hash = '#one';
            expect(document.querySelectorAll(':target').length === 1 && root.matches(':target-within'), 'duplicate');
            history.pushState(null, '', '/?q=1#old');
            expect(one.matches(':target') && document.querySelectorAll(':local-link').length === 3, 'pushState');
            location.hash = '#two%20words';
            expect(document.querySelector(':target').id === 'two words' && !root.matches(':target-within'), 'decode');
            location.hash = '#old';
            expect(document.querySelector('a:target').name === 'old', 'named anchor');
            location.hash = '';
            expect(!document.querySelector(':target-within'), 'clear');
            document.title = 'passed';
        } catch (e) { document.title = String(e); }
    )JS");
    if(queries.title != "passed") std::fprintf(stderr, "selectors: %s\n", queries.title.c_str());
    CHECK(queries.title == "passed");

    for(const auto* selector : {":dir(rtl)", ":DIR( LTR )", ":lang(en)", ":lang(zh, \"*-Hant\")", ":lang(\"\")",
                                ":empty", ":target", ":target-within", ":link", ":any-link", ":local-link"})
        CHECK(sbl::supports_condition(std::string("selector(") + selector + ")"));
    for(const auto* selector : {":dir()", ":dir(auto)", ":dir(\"rtl\")", ":dir(ltr,rtl)", ":lang()", ":lang(*)",
                                ":lang(en,)", ":lang(en es)", ":lang(\"en--x\")", ":lang(42)", ":visited"})
        CHECK(!sbl::supports_condition(std::string("selector(") + selector + ")"));

    constexpr COLORREF lime = RGB(0,255,0), scarlet = RGB(255,0,0), navy_blue = RGB(0,0,255);
    {
        const auto sizing = css_script(R"JS(
            const field = document.createElement('input');
            document.body.append(field);
            const initial = getComputedStyle(field).fieldSizing;
            field.style.fieldSizing = 'content';
            field.style.fieldSizing = 'unknown';
            document.title = [initial, getComputedStyle(field).fieldSizing, CSS.supports('field-sizing','fixed'),
                              CSS.supports('field-sizing','content'), CSS.supports('field-sizing','fixed content')].join('/');
        )JS");
        if(sizing.title != "fixed/content/true/true/false") std::fprintf(stderr,"field-sizing: %s\n",sizing.title.c_str());
        CHECK(sizing.title == "fixed/content/true/true/false");
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}input,select,textarea{field-sizing:content;field-sizing:wrong;"
                  "display:block;font:16px/20px Arial;padding:0;border:0;margin:0;background:lime;border-radius:0}"
                  "#fixed{field-sizing:fixed}#sized{width:123px}#min{min-width:77px}#wrap{width:58px}</style>"
                  "<input data-sbl=1 size=44><input data-sbl=2 size=36 placeholder=WWWW>"
                  "<input data-sbl=3 value=WWWW><input data-sbl=4 id=fixed value=WWWW>"
                  "<input data-sbl=5 id=sized size=50 value=WWWW><input data-sbl=6 id=min>"
                  "<textarea data-sbl=7 cols=23 rows=8>w\nw</textarea>"
                  "<textarea id=wrap data-sbl=8 rows=5>www www www</textarea>"
                  "<select data-sbl=9><option>i</option><option>WWWWWWWWWW</option></select>");
        auto width = [&](unsigned id) { const auto r = page.reader.client_rect(id); return r[2] - r[0]; };
        auto height = [&](unsigned id) { const auto r = page.reader.client_rect(id); return r[3] - r[1]; };
        CHECK(width(1) == 1 && width(2) == width(3) && width(2) > 40 && width(4) > width(3));
        CHECK(width(5) == 123 && width(6) == 77);
        CHECK(width(7) < 20 && height(7) == 40 && width(8) == 58 && height(8) == 60);
        const auto short_option = width(9);
        page.paint();
        CHECK(page.pixel(7, 2) != lime);
        CHECK(page.reader.focus_next(false) && page.reader.character(L'W'));
        CHECK(width(1) > 10);
        page.paint();
        CHECK(page.pixel(7, 2) == lime);
        CHECK(page.reader.key(VK_BACK,false,false) && width(1) == 1);
        for(unsigned i = 2; i <= 9; ++i) CHECK(page.reader.focus_next(false));
        CHECK(page.reader.key(VK_DOWN,false,false));
        CHECK(width(9) > 3 * short_option);
        CHECK(height(7) == 40 && height(8) == 60);
    }
    {
        CssPage page;
        std::string long_value;
        for(unsigned i = 0; i != 1024; ++i) long_value += "é";
        page.load("<!doctype html><style>body,form{margin:0}input,textarea{display:block;margin:0;padding:0;"
                  "border:0;font:16px/20px Arial;field-sizing:content}"
                  "#narrow{width:1px}#long{max-width:48px}#tall{height:64px}</style>"
                  "<form><input data-sbl=1 value=i><input type=reset></form>"
                  "<textarea data-sbl=2 id=narrow>é漢🙂x</textarea>"
                  "<textarea data-sbl=3>A\n\nB\n</textarea><input data-sbl=4 id=tall value=i>"
                  "<textarea data-sbl=5 id=long>" + long_value + "</textarea>");
        auto width = [&](unsigned id) { const auto r = page.reader.client_rect(id); return r[2] - r[0]; };
        auto height = [&](unsigned id) { const auto r = page.reader.client_rect(id); return r[3] - r[1]; };
        const auto original = width(1);
        CHECK(original > 1 && width(4) == original && height(4) == 64);
        CHECK(width(2) == 1 && height(2) == 80 && height(3) == 80);
        CHECK(width(5) == 48 && height(5) > 2000 && height(5) <= 20480);
        CHECK(page.reader.focus_next(false) && page.reader.character(L'W'));
        CHECK(width(1) > original + 10);
        CHECK(page.reader.focus_next(false) && page.reader.key(VK_SPACE,false,false));
        CHECK(width(1) == original && height(2) == 80 && height(3) == 80);
    }
    for(const auto* selector : {":defined", ":low-value", ":high-value", ":optimal-value", ":default", ":indeterminate",
                                ":blank", ":valid", ":invalid", ":in-range", ":out-of-range", ":user-valid", ":user-invalid"}) {
        CHECK(sbl::supports_condition(std::string("selector(") + selector + ")"));
        CHECK(!sbl::supports_condition(std::string("selector(") + selector + "(a))"));
    }
    {
        const auto custom = css_script(R"JS(
            document.body.innerHTML = '<style>body{margin:0}x-badge{display:block;height:20px;background:red}' +
              'x-badge:defined{background:lime}</style><x-badge></x-badge>';
            customElements.define('x-badge', class extends HTMLElement {});
            document.title = document.querySelector('x-badge:defined') ? 'defined' : 'failed';
        )JS");
        CHECK(custom.title == "defined");
        CssPage page;
        page.load_snapshot(custom.html);
        page.paint();
        CHECK(page.pixel(8,8) == lime);
    }
    {
        const auto controls = css_script(R"JS(
            document.body.innerHTML = '<style>body{margin:0}i{display:block;width:40px;height:16px;background:red}' +
              'form,input,select,meter,x-hidden,button,progress{display:none}input:indeterminate:default + i,' +
              'select:valid + i,input:checked + i,meter:optimal-value:low-value + i{background:lime}</style>' +
              '<form id=f><input type=radio name=x required><input type=radio name=x>' +
              '<button>First</button><input type=submit></form>' +
              '<input id=c type=checkbox checked><i></i>' +
              '<select id=s required><option selected value="">Choose</option><option value="one">First</option></select><i></i>' +
              '<input type=radio name=x form=f id=r><i></i>' +
              '<meter low=.25 high=.75 optimum=.1 value=.2></meter><i></i>' +
              '<x-hidden></x-hidden><progress></progress><input type=number id=n min=2 max=8 step=2>';
            function expect(ok, name) { if (!ok) throw Error(name); }
            try {
                const get = id => document.getElementById(id), f = get('f'), c = get('c'), r = get('r'), s = get('s'), n = get('n');
                const area = document.createElement('textarea');
                expect(n instanceof HTMLInputElement && n.type === 'number' && area instanceof HTMLTextAreaElement &&
                       s instanceof HTMLSelectElement && s.type === 'select-one' && r.form === f && !c.form, 'control classes');
                area.minLength = 2; area.maxLength = 4;
                expect(area.minLength === 2 && area.maxLength === 4 && area.getAttribute('minlength') === '2', 'text length');
                try { area.minLength = -1; throw Error('negative length'); } catch (e) { expect(e.name === 'IndexSizeError','length error'); }
                expect(f.matches(':invalid') && f.querySelectorAll('input:indeterminate').length === 2, 'radio group');
                expect(f.querySelector('button:default') && !f.querySelector('input:default'), 'submit');
                expect(r.matches(':indeterminate:invalid:optional'), 'associated');
                r.checked = true;
                expect(f.matches(':valid') && !document.querySelector('input:indeterminate'), 'radio update');
                expect(!document.querySelector('x-hidden:defined') && document.querySelector('progress:defined:indeterminate'), 'defined');
                c.checked = false; c.indeterminate = true;
                expect(c.matches(':indeterminate:default:blank') && !c.matches(':checked') && c.defaultChecked, 'checkbox');
                expect(s.matches(':invalid:blank'), 'empty select');
                const selection = s.validity;
                let invalid = 0;
                s.addEventListener('invalid', ev => {
                    if (ev.cancelable && !ev.bubbles && ev.target === s) ++invalid;
                    ev.preventDefault();
                });
                expect(selection instanceof ValidityState && selection.valueMissing && !s.checkValidity() && invalid === 1, 'invalid event');
                s.selectedIndex = 1;
                expect(selection === s.validity && selection.valid && !selection.valueMissing && s.checkValidity() && invalid === 1, 'live validity');
                expect(s.matches(':valid') && s.options[0].matches(':default') && s.options[1].matches(':checked'), 'select');
                expect(document.querySelector('meter:optimal-value:low-value') && !document.querySelector('meter:high-value'), 'meter');
                expect(n.matches(':in-range:valid:blank'), 'number');
                n.value = '5';
                expect(n.matches(':invalid:in-range') && !n.matches(':user-invalid') && n.validity.stepMismatch, 'step');
                n.step = 'aNy';
                expect(n.validity.valid && n.min === '2' && n.max === '8' && n.step === 'aNy', 'step any');
                n.value = '9';
                expect(n.matches(':invalid:out-of-range') && n.validity.rangeOverflow && !n.validity.rangeUnderflow, 'high');
                n.value = '4';
                expect(n.matches(':valid:in-range') && !n.matches(':user-valid'), 'assignment');
                n.disabled = true;
                expect(!n.matches(':valid') && !n.matches(':in-range') && !n.willValidate && n.checkValidity(), 'disabled');
                n.disabled = false; n.type = 'EMAIL'; n.value = 'invalid';
                expect(n.type === 'email' && n.willValidate && n.validity.typeMismatch && !n.checkValidity(), 'email');
                n.type = 'unknown';
                expect(n.type === 'text' && n.checkValidity(), 'invalid type');
                document.title = 'passed';
            } catch (e) { document.title = String(e); }
        )JS");
        if(controls.title != "passed") std::fprintf(stderr, "controls: %s\n", controls.title.c_str());
        CHECK(controls.title == "passed");
        CssPage page;
        page.load_snapshot(controls.html);
        page.paint();
        for(int i = 0; i < 4; ++i) {
            if(page.pixel(10, i * 16 + 8) != lime) std::fprintf(stderr,"control snapshot row %d\n",i);
            CHECK(page.pixel(10, i * 16 + 8) == lime);
        }
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}form,fieldset,legend,div{display:block;border:0;padding:0;margin:0}"
                  "input,textarea,meter,progress,x-test,button,select{display:none}i{display:block;height:15px;background:red}"
                  "meter:optimal-value:not(:low-value):not(:high-value) + i,meter:high-value:optimal-value + i,"
                  "meter:low-value:not(:optimal-value) + i,progress:indeterminate + i,progress:not(:indeterminate) + i,"
                  "x-test:not(:defined) + i,button:default + i,input[type=submit]:not(:default) + i,"
                  "input:valid:in-range + i,input:invalid:out-of-range + i,textarea:blank:invalid + i,"
                  "input[type=email]:invalid + i,input[type=url]:valid + i,select:invalid + i,"
                  "legend input:enabled:invalid + i, input:disabled:not(:valid):not(:invalid) + i,"
                  "input[readonly]:not(:valid):not(:invalid) + i,fieldset:invalid + i,form:invalid + i{background:lime}"
                  "progress[value]:indeterminate + i,progress:not([value]):not(:indeterminate) + i{background:red}</style>"
                  "<meter low=.3 high=.7 value=.3></meter><i></i><meter low=.3 high=.7 value=.7></meter><i></i>"
                  "<meter low=.3 high=.7 value=2 optimum=.8></meter><i></i><meter low=.3 high=.7 value=-1></meter><i></i>"
                  "<progress></progress><i></i><progress value=0></progress><i></i><x-test></x-test><i></i>"
                  "<form><button></button><i></i><input type=submit><i></i>"
                  "<input type=number min=0 max=1 step=.1 value=.3><i></i><input type=number min=0 max=1 value=3><i></i>"
                  "<textarea required></textarea><i></i><input type=email multiple value='valid@example.com, broken'><i></i>"
                  "<input type=url value='https://example.org/test'><i></i>"
                  "<select required><option value=''>Choose</option><option value=a>A</option></select><i></i>"
                  "<fieldset disabled><legend><input required><i></i></legend><legend><input required><i></i></legend>"
                  "<input required><i></i></fieldset><i></i><input required readonly><i></i></form><i></i>");
        page.paint();
        for(int i=0; i<21; ++i) {
            if(page.pixel(50, i*15+7) != lime) std::fprintf(stderr,"control row %d, got %06lx\n",i,page.pixel(50,i*15+7));
            CHECK(page.pixel(50, i*15+7) == lime);
        }
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body,form{margin:0}input{display:block;width:100px;height:20px;border:0;padding:0}"
                  "i{display:block;height:16px;background:red}input:valid + i, form:valid + i{background:lime}"
                  "input:user-invalid + i{background:blue}input:user-valid + i{background:yellow}</style>"
                  "<form><input required minlength=2><i></i></form><i></i><input>");
        auto paint = [&](COLORREF control, COLORREF form) {
            page.paint();
            CHECK(page.pixel(120,28) == control);
            CHECK(page.pixel(120,44) == form);
        };
        paint(scarlet,scarlet);
        CHECK(page.reader.focus_next(false));
        CHECK(page.reader.character(L'a'));
        paint(scarlet,scarlet);
        CHECK(page.reader.focus_next(false));
        paint(navy_blue,scarlet);
        CHECK(page.reader.focus_next(true));
        CHECK(page.reader.character(L'b'));
        paint(RGB(255,255,0),lime);
        CHECK(page.reader.key(VK_BACK,false,false));
        paint(navy_blue,scarlet);
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body,form{margin:0}input{display:block;box-sizing:border-box;width:20px;height:20px;"
                  "margin:0;padding:0;border:0}i{display:block;height:12px;background:red}input:indeterminate + i{background:blue}"
                  "input:checked + i,form:valid + i{background:lime}input:checked:user-valid + i{background:yellow}</style>"
                  "<form><input type=radio name=x required><i></i><input type=radio name=x><i></i>"
                  "<input type=reset></form><i></i><form><input type=radio name=x checked><i></i></form>");
        auto paint = [&](COLORREF first, COLORREF second, COLORREF form) {
            page.paint();
            CHECK(page.pixel(90,26) == first && page.pixel(90,58) == second);
            CHECK(page.pixel(90,90) == form && page.pixel(90,122) == lime);
        };
        auto press = [&] {
            CHECK(page.reader.focus_next(false));
            CHECK(page.reader.key(VK_SPACE,false,false));
        };
        paint(navy_blue,navy_blue,scarlet);
        press();
        paint(RGB(255,255,0),scarlet,lime);
        press();
        paint(scarlet,RGB(255,255,0),lime);
        press();
        paint(navy_blue,navy_blue,scarlet);
    }
    const auto style_row = [&](std::string selector, std::string markup, bool match) {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}div{height:20px;background:red}div" + selector +
                  "{background:lime}</style>" + markup);
        page.paint();
        if(page.pixel(490, 6) != (match ? lime : scarlet))
            std::fprintf(stderr, "%s %s expected %d, got %06lx\n", selector.c_str(), markup.c_str(), match, page.pixel(490, 6));
        CHECK(page.pixel(490, 6) == (match ? lime : scarlet));
    };
    style_row(":empty", "<div><!-- ignored --></div>", true);
    style_row(":empty", "<div> </div>", false);
    style_row(":empty", "<div><b hidden></b></div>", false);
    style_row(":lang(de-DE)", "<main lang=de-Latn-DE><div></div></main>", true);
    style_row(":lang(zh, \"*-Hant\")", "<main lang=yue-hant-HK><div></div></main>", true);
    style_row(":lang(de-DE)", "<div lang=de-x-DE></div>", false);
    style_row(":lang(FR)", "<div lang=french></div>", false);
    style_row(":lang(En)", "<main lang=EN-us><div lang=''></div></main>", false);
    style_row(":lang(\"\")", "<main lang=en-US><div lang=''></div></main>", true);
    style_row(":lang(\"*\")", "<div></div>", false);
    style_row(":dir(rtl)", "<main dir=RTL><div style='direction:ltr'></div></main>", true);
    style_row(":dir(ltr)", "<main dir=rtl><div dir=ltr></div></main>", true);
    style_row(":dir(rtl)", "<div dir=auto>42. <b>שלום</b> English</div>", true);
    style_row(":dir(rtl)", "<div dir=auto><b dir=rtl>שלום</b> English</div>", false);
    style_row(":dir(rtl)", "<div dir=auto><bdi>שלום</bdi> English</div>", false);
    style_row(":has(:any-link)", "<div><a href=''></a></div>", true);
    style_row(":has(:any-link)", "<div><a name=test></a><b href='test'></b></div>", false);
    style_row(":has(:link)", "<div><area href='#ok'></div>", true);
    {
        CssPage page;
        page.data.base = L"https://example.org/assets/";
        page.data.document_url = L"https://example.org/index.html?q=1#one";
        const auto markup = "<!doctype html><style>body{margin:0}a{display:block;background:red;height:18px}"
            "a:local-link{background:lime}a:visited{background:blue}</style>"
            "<a href='#one'></a><a href='../index.html?q=1#two'></a><a href='../index.html'></a>"
            "<a href='https://else.org/index.html?q=1'></a><a href='mailto:a@b'></a>";
        page.load(markup);
        page.paint();
        for(int n = 0; n != 5; ++n) CHECK(page.pixel(6, n * 18 + 5) == (n == 1 ? lime : scarlet));
        page.data.document_url = L"https://example.org/index.html";
        CHECK(page.reader.refresh_local_links());
        page.paint();
        for(int n = 0; n != 5; ++n) CHECK(page.pixel(6, n * 18 + 5) == (n == 2 ? lime : scarlet));
    }
    {
        CssPage page;
        page.data.base = L"https://example.org/page#one";
        const auto markup = "<!doctype html><style>body{margin:0}section,div{background:red;height:18px}"
            "section{height:36px}section:target-within{background:blue}div:target{background:lime}"
            "div:target:empty::before{content:'';display:block;width:8px;height:8px;background:blue}"
            "</style><section><div id=one></div></section><div id='two words'></div><div id=one></div>";
        page.load(markup);
        page.paint();
        CHECK(page.pixel(4,4) == navy_blue && page.pixel(15,4) == lime && page.pixel(4,24) == navy_blue);
        CHECK(page.pixel(15,41) == scarlet && page.pixel(15,59) == scarlet);
        CHECK(page.reader.scroll_anchor("two%20words"));
        page.paint();
        CHECK(page.pixel(4,4) == scarlet && page.pixel(4,41) == navy_blue);
        CHECK(page.pixel(15,4) == scarlet && page.pixel(4,24) == scarlet && page.pixel(15,41) == lime);
        CHECK(page.reader.load_page(markup, page.data, 16, true));
        page.paint();
        CHECK(page.pixel(15,41) == lime);
        CHECK(!page.reader.scroll_anchor("absent"));
        page.paint();
        CHECK(page.pixel(15,41) == scarlet);
        CHECK(page.reader.scroll_anchor("one"));
        CHECK(!page.reader.scroll_anchor(""));
        page.paint();
        CHECK(page.pixel(15,4) == scarlet && page.pixel(4,24) == scarlet);
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}a,div{display:block;height:20px;background:red}"
                  ":target{background:lime}section:target-within{padding-top:36px}</style>"
                  "<a name=old></a><a name=other></a><div style='height:450px'></div>"
                  "<section><div id=other></div></section><div style='height:450px'></div>");
        CHECK(page.reader.scroll_anchor("other"));
        page.paint();
        CHECK(page.reader.scroll() == 526 && page.pixel(5,5) == lime);
        CHECK(page.reader.scroll_anchor("old"));
        page.paint();
        CHECK(page.reader.scroll() == 0 && page.pixel(5,5) == lime && page.pixel(5,25) == scarlet);
        CHECK(!page.reader.refresh_local_links());
    }

    {
        CssPage page;
        const std::string html =
            "<style>body{margin:0}div{height:16px}"
            "input,select,textarea{display:none}"
            "b{display:block;width:40px;height:16px;background:rgb(0,0,0)}"
            "input:required + b,select:required + b,textarea:required + b{background:rgb(255,0,0)}"
            "input:optional + b,select:optional + b,textarea:optional + b{background:rgb(0,255,0)}"
            ":not(:required):not(:optional) + b{background:rgb(0,0,255)}"
            "input#neg_req:not(:optional) + b{background:rgb(255,0,255)}"
            "input#neg_opt:not(:required) + b{background:rgb(0,255,255)}"
            "</style>"
            "<div><input id=neg_req required><b></b></div>"
            "<div><input id=neg_opt><b></b></div>"
            "<div><input type=checkbox required><b></b></div>"
            "<div><input type=checkbox><b></b></div>"
            "<div><input type=\"TEXT\" required><b></b></div>"
            "<div><input type=submit required><b></b></div>"
            "<div><input type=button required><b></b></div>"
            "<div><input type=reset required><b></b></div>"
            "<div><input type=range required><b></b></div>"
            "<div><input type=color required><b></b></div>"
            "<div><input type=image required><b></b></div>"
            "<div><input type=hidden required><b></b></div>"
            "<div><select required></select><b></b></div>"
            "<div><select></select><b></b></div>"
            "<div><textarea required></textarea><b></b></div>"
            "<div><textarea></textarea><b></b></div>"
            "<div><input required disabled><b></b></div>"
            "<div><input type=checkbox required readonly><b></b></div>"
            "<div><span></span><b></b></div>"
            "<div><input type=\" submit \" required><b></b></div>";
        CHECK(page.load(html));
        page.paint();
        const COLORREF red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);
        const COLORREF magenta = RGB(255, 0, 255), cyan = RGB(0, 255, 255);
        auto row = [&](int n, COLORREF color) { CHECK(page.pixel(20, n * 16 + 8) == color); };
        row(0, magenta);  // :not(:optional) excludes required input
        row(1, cyan);     // :not(:required) excludes optional input
        row(2, red);      // required checkbox
        row(3, green);    // optional checkbox
        row(4, red);      // type is ASCII case-insensitive
        row(5, blue);     // submit does not support required
        row(6, blue);     // button does not support required
        row(7, blue);     // reset does not support required
        row(8, blue);     // range does not support required
        row(9, blue);     // color does not support required
        row(10, blue);    // image does not support required
        row(11, blue);    // hidden with required matches neither
        row(12, red);     // required select
        row(13, green);   // optional select
        row(14, red);     // required textarea
        row(15, green);   // optional textarea
        row(16, red);     // disabled control is still required
        row(17, red);     // readonly checkbox is still required
        row(18, blue);    // non-control matches neither
        row(19, red);     // invalid type with spaces defaults to text, which supports required
    }

    {
        CssPage page;
        const std::string html =
            "<style>body{margin:0}div{height:16px}p{margin:0}"
            "input,select,textarea{display:none}"
            "b{display:block;width:40px;height:16px;background:rgb(0,0,0)}"
            "input:read-only + b,textarea:read-only + b,p:read-only + b,span:read-only + b,select:read-only + b{background:rgb(0,255,0)}"
            "input:read-write + b,textarea:read-write + b,p:read-write + b,span:read-write + b,select:read-write + b{background:rgb(255,0,0)}"
            "input:disabled + b{background:rgb(0,0,255)}"
            "div[contenteditable] b:read-write{background:rgb(255,0,255)}"
            "div[contenteditable] b:read-only{background:rgb(0,255,255)}"
            "</style>"
            "<div><input value=x><b></b></div>"
            "<div><input readonly><b></b></div>"
            "<div><input disabled><b></b></div>"
            "<div><input type=checkbox><b></b></div>"
            "<div><input type=checkbox readonly><b></b></div>"
            "<div><textarea></textarea><b></b></div>"
            "<div><textarea readonly></textarea><b></b></div>"
            "<div><textarea disabled></textarea><b></b></div>"
            "<div><span></span><b></b></div>"
            "<div><p contenteditable=true></p><b></b></div>"
            "<div><p contenteditable=false></p><b></b></div>"
            "<div><p contenteditable></p><b></b></div>"
            "<div contenteditable=true><b></b></div>"
            "<div contenteditable=true><span contenteditable=false style=\"display:inline-block\"><b></b></span></div>"
            "<div><select></select><b></b></div>"
            "<div><input type=range><b></b></div>"
            "<div><input type=\"TEXT\" readonly><b></b></div>"
            "<div><input type=checkbox disabled><b></b></div>";
        CHECK(page.load(html));
        page.paint();
        const COLORREF red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);
        const COLORREF magenta = RGB(255, 0, 255), cyan = RGB(0, 255, 255);
        auto row = [&](int n, COLORREF color) { CHECK(page.pixel(20, n * 16 + 8) == color); };
        row(0, red);      // mutable text input
        row(1, green);    // readonly input
        row(2, blue);     // :disabled still applies; disabled input is also read-only
        row(3, green);    // checkbox has no editable text field
        row(4, green);    // readonly attribute does not apply to checkbox
        row(5, red);      // mutable textarea
        row(6, green);    // readonly textarea
        row(7, green);    // disabled textarea
        row(8, green);    // ordinary non-editable element
        row(9, red);      // contenteditable=true
        row(10, green);   // contenteditable=false
        row(11, red);     // empty contenteditable means true
        row(12, magenta); // inherited editing host
        row(13, cyan);    // nested contenteditable=false
        row(14, green);   // select is not user-alterable
        row(15, green);   // range is not user-alterable
        row(16, green);   // type is ASCII case-insensitive
        row(17, blue);    // :disabled still applies to checkboxes
    }
}
