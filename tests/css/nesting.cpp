#include "fixture.h"

CSS_TEST(nesting) {
    constexpr auto lime = RGB(0, 255, 0), red = RGB(255, 0, 0), blue = RGB(0, 0, 255);
    const auto row = [&](std::string rules, std::string markup, COLORREF expected) {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}div{height:20px;background:red}" + rules +
                  "</style>" + markup);
        page.paint();
        if (page.pixel(5, 5) != expected)
            std::fprintf(stderr, "%s expected %06lx, got %06lx\n", rules.c_str(), expected, page.pixel(5, 5));
        CHECK(page.pixel(5, 5) == expected);
    };
    row("& > body > div{background:lime}", "<div></div>", lime);
    row(":scope > body > div{background:lime}", "<div></div>", lime);
    row("body{div{background:lime}}", "<div></div>", lime);
    row("body{> div{background:lime}}", "<article><div></div></article>", red);
    row("section{> div, > p{background:lime}}", "<section><div></div></section>", lime);
    row("section{.x{> div{background:lime}}}", "<section><article class=x><div></div></article></section>", lime);
    row(".box{body &{background:lime}}", "<div class=box></div>", lime);
    row(".box{:is(&,.other){background:lime}}", "<div class=box></div>", lime);
    row(".box{&:is(.hot,.cold){background:lime}}", "<div class='box hot'></div>", lime);
    row(".box{&&{background:lime}}div.box{background:blue}", "<div class=box></div>", lime);
    row(".box{& + &{background:lime}}", "<section class=box></section><div class=box></div>", lime);
    row(".box{& + &{background:lime}}", "<section></section><div class=box></div>", red);
    row(".box{~ div{background:lime}}", "<section class=box></section><div></div>", lime);
    row(".a, #b{.item{background:lime}}.a .item{background:blue}",
        "<section class=a><div class=item></div></section>", lime);
    row(".a, #b{:where(&) .item{background:lime}}.a .item{background:blue}",
        "<section class=a><div class=item></div></section>", blue);
    row(".a, #b{&{background:lime}background:blue}", "<div class=a></div>", lime);
    row(".a{background:blue;&{background:red}background:lime}", "<div class=a></div>", lime);
    row(".a{&:bogus{background:blue}background:lime; > .x{background:blue}}", "<div class=a></div>", lime);
    row(".a{--data:{key:val;};@supports selector(&){background:lime}}", "<div class=a></div>", lime);
    row(".a{@media print{background:blue}@supports selector(:host){background:lime}}", "<div class=a></div>", red);
    row(".a{@layer paint{background:lime}}", "<div class=a></div>", red); // unlayered base wins
    row("@layer A,a; @layer a {#x{background:lime!important}} @layer A {div{background:blue!important}}",
        "<div id=x></div>", blue);
    row("section{container:panel / inline-size;width:120px} .box{@container panel (width >= 100px){background:lime}}",
        "<section><div class=box></div></section>", lime);
    row(".a{&:nth-child(1 of .a,:bogus){background:lime}}", "<div class=a></div>", red);
    row(".a{&:nth-child(1 of #missing,.a){background:lime}}div.a.a.a{background:blue}", "<div class=a></div>", lime);
    row(".a::before{&{background:lime}}", "<div class=a></div>", red);
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{height:40px}div{height:20px;background:red}"
                  "section:hover { > div { background:lime } }"
                  "div { &:hover { &::before { content:'';display:block;width:10px;height:10px;background:blue } } }"
                  "</style><section><div></div></section>");
        page.paint();
        CHECK(page.pixel(4,4) == red && page.pixel(18,4) == red);
        page.reader.mouse(WM_MOUSEMOVE, 18, 4);
        page.paint();
        CHECK(page.pixel(4,4) == blue && page.pixel(18,4) == lime);
        page.reader.mouse(WM_MOUSEMOVE, 18, 34);
        page.paint();
        CHECK(page.pixel(4,4) == lime);
        page.reader.mouse(WM_MOUSEMOVE, 18, 60);
        page.paint();
        CHECK(page.pixel(4,4) == red);
    }
    {
        CssPage page;
        page.load(R"HTML(<!doctype html><style>
            @layer theme, base, utilities;
            @layer theme { :root, :host { --spacing: 4px; --accent: #00ff00 } }
            @layer base { body { margin:0 } #card { background:red } .badge { height:12px; background:red } }
            @layer utilities {
              .p-4 { padding:calc(var(--spacing) * 4) }
              .md\:card {
                @media (min-width:30rem) { background:blue }
                @supports selector(&) { & > :where(.tag, .badge) { background:var(--accent) } }
              }
            }
        </style><div class="md:card p-4" id=card><div class=badge></div></div>)HTML");
        page.paint();
        CHECK(page.pixel(15, 16) == blue && page.pixel(16, 16) == lime);
        CHECK(page.pixel(16, 27) == lime && page.pixel(16, 28) == blue);
        page.resize(380, 340);
        page.paint();
        CHECK(page.pixel(15, 16) == red && page.pixel(16, 16) == lime);
    }
    {
        CssPage page;
        page.data.base = L"https://example.org/";
        page.data.resource_slots = 4;
        const auto html = "<!doctype html><style>@import 'bad.css' supports(selector(::marker::marker));"
            "@import 'good.css' layer(app) supports(display:grid) screen;"
            "@import 'no.css' supports(unknown:1);@import 'ok.css' supports(selector(&));"
            "body{margin:0} div{height:20px}</style><div></div>";
        page.data.styles["https://example.org/good.css"].text = "body{>div{background:lime}}";
        page.load(html);
        CHECK(page.reader.take_style_requests() == std::vector<std::string>{"https://example.org/ok.css"});
        page.paint();
        CHECK(page.pixel(5, 5) == lime);
    }
    {
        const auto result = css_script(R"JS(
            try {
                const sheet = document.createElement('style');
                document.head.appendChild(sheet);
                sheet.textContent = 'body{margin:0} .card{height:30px;background:red;@media screen{background:blue;'
                    + ':is(&) > .label{height:10px;background:red}}background:lime}';
                const parent = sheet.sheet.cssRules[1], group = parent.cssRules[0], run = parent.cssRules[1];
                if (!(run instanceof CSSNestedDeclarations) || run.parentRule !== parent ||
                    group.cssRules[0].style.background !== 'blue' || run.style.background !== 'lime') throw Error('read');
                const child = group.cssRules[1];
                child.selectorText = '> .tag';
                child.style.background = 'lime';
                run.style.setProperty('background', 'blue', 'important');
                group.insertRule('& > .other { background: red }', 2);
                if (group.cssRules[1] !== child || group.cssRules.length !== 3 ||
                    run.style.getPropertyPriority('background') !== 'important') throw Error('write');
                document.body.innerHTML = '<div class="card"><div class="tag"></div></div>';
                document.title = 'edited';
            } catch(e) { document.title = String(e) + e.stack; }
        )JS");
        if (result.title != "edited") std::fprintf(stderr, "%s\n", result.title.c_str());
        CHECK(result.title == "edited");
        CssPage page;
        page.load_snapshot(result.html);
        page.paint();
        CHECK(page.pixel(5, 5) == lime && page.pixel(5, 15) == blue);
    }
    CHECK(sbl::supports_condition("selector(&)"));
    CHECK(sbl::supports_condition("selector(:is(&) > .tag)"));
    CHECK(!sbl::supports_condition("selector(&-suffix)"));
    for (const auto* pseudo : {":host", "::marker::marker", "::backdrop", "::file-selector-button"})
        CHECK(!sbl::supports_condition(std::string("selector(") + pseudo + ")"));
}
