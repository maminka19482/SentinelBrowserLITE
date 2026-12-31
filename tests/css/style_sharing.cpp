#include "fixture.h"

namespace {
constexpr COLORREF red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);

void check_width(CssPage& page, int row, int width) {
    CHECK(page.pixel(width - 1, row * 20 + 5) == red);
    CHECK(page.pixel(width, row * 20 + 5) != red);
}
}

CSS_TEST(style_sharing) {
    CssPage page;
    // Cross the streaming parser threshold. An absent first rule still
    // closes the @import prefix. Lists, escapes, strings, nested blocks,
    // comments and non-ASCII identifier continuations need normal tokenization.
    {
        CssPage linked;
        linked.data.base = L"https://example.org/";
        linked.data.resource_slots = 4;
        auto& css = linked.data.styles["https://example.org/main.css"];
        css.final_url = "https://example.org/css/main.css";
        css.text = "@import 'inner.css'; .absent{color:red} @import 'wrong.css';";
        for(int i = 0; i < 1500; ++i) css.text += ".m" + std::to_string(i) + " .n{color:rgb(1,2,3)}\n";
        css.text += R"CSS(.absent{content:"}div{display:none}"}
            .absent/**/{background:red}.absent,div{width:45px}
            .absent{& .x{height:1px}}.café{height:20px}
            .\78 {background:red} .absent{background:url(data:,})}
            DIV:hover{background:lime} #unmatched{color:blue})CSS";
        linked.data.styles["https://example.org/css/inner.css"].text = "body{margin:0}\r\n";
        linked.data.styles["https://example.org/css/wrong.css"].text = "div{display:none}";
        const auto original = css.text;
        for (int pass = 0; pass < 2; ++pass) {
            linked.load("<!doctype html><link rel=stylesheet href=main.css><div class='café x'></div>");
            linked.paint();
            check_width(linked, 0, 45);
            linked.reader.mouse(WM_MOUSEMOVE, 10, 10);
            linked.paint();
            CHECK(linked.pixel(10, 19) == green);
            linked.reader.mouse(WM_MOUSELEAVE, 0, 0);
            CHECK(css.text == original);
        }
    }
    // The first layout must preserve slot names and custom-element state.
    // Otherwise closed menus can paint over the entire page until JS runs.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}x-menu{display:block}div{height:20px;background:red}
        x-menu:not([loaded],:focus-within) [slot=panel]{display:none}
        x-menu [slot=button]{background:lime}x-menu[loaded] [part=label]{background:blue}
    </style><x-menu><div slot=button></div><div slot=panel></div></x-menu>
        <x-menu loaded><div part=label></div><div slot=panel></div></x-menu>)HTML");
    page.paint();
    CHECK(page.pixel(5, 5) == green && page.pixel(5, 25) == blue && page.pixel(5, 45) == red);
    const auto slots = css_script(R"JS(
        const el = document.createElement('div');
        if (el.slot !== '') throw Error('initial slot');
        el.slot = 'panel'; document.body.appendChild(el);
        if (document.querySelector('[slot=panel]') !== el) throw Error('slot selector');
        el.setAttribute('slot','button'); document.title = el.slot;
    )JS");
    CHECK(slots.title == "button" && slots.html.find("slot=\"button\"") != std::string::npos);

    // Explicit inherit must read the corresponding parent group even when
    // the child has other local properties. Narrowing removes those groups.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white}section{width:120px;color:blue}
        main{display:grid;grid-template-columns:inherit;gap:10px}
        main div{height:20px;background:red}main div+div{background:lime}
        article{width:100px;height:20px}article div{width:40px;height:20px;
           color:red;background-color:inherit;box-shadow:inherit}
        aside{width:120px;height:20px}aside div{width:60px;height:20px;background:red;
           mask-image:inherit;mask-size:inherit;mask-repeat:inherit}
        @media (min-width:400px){section{grid-template-columns:30px 1fr}
          article{color:blue;background-color:currentColor;box-shadow:10px 0 lime}
          aside{mask-image:linear-gradient(black,black);mask-size:50% 100%;mask-repeat:no-repeat}}
    </style><section><main><div></div><div></div></main></section>
        <article><div></div></article><aside><div></div></aside>)HTML");
    for (int width : {450, 360, 450, 360}) {
        page.resize(width, 160);
        page.paint();
        const bool wide = width >= 400;
        const int y = wide ? 25 : 55;
        CHECK(page.pixel(25, 5) == red);
        CHECK(page.pixel(35, 5) == (wide ? RGB(255,255,255) : red));
        CHECK(page.pixel(45, wide ? 5 : 35) == green);
        CHECK(page.pixel(5, y) == (wide ? blue : RGB(255,255,255)));
        CHECK(page.pixel(45, y) == (wide ? green : RGB(255,255,255)));
        CHECK(page.pixel(15, y + 20) == red);
        CHECK(page.pixel(45, y + 20) == (wide ? RGB(255,255,255) : red));
    }

    // Similar ancestor and pseudo-class branches differ in attribute value,
    // case sensitivity, nth coefficients and the leading :has combinator.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}section div{height:20px;background:red}
        section:is([data-x=aa i]) div:nth-child(2n+1){background:blue}
        section:is([data-x=bb i]) div:nth-child(2n+1){background:red}
        section:is([data-x=aa s]) div:nth-child(2n+1){background:red}
        section:has(> .a) div:nth-child(2n){background:lime}
        section:has(+ .a) div:nth-child(2n){background:red}
        section:has(> .a) div:nth-child(3n){background:red}
    </style><section data-x=AA><div class=a></div><div></div><div></div></section>)HTML");
    page.paint();
    CHECK(page.pixel(5, 5) == blue && page.pixel(5, 25) == green && page.pixel(5, 45) == red);

    // Initially identical selectors and declarations must diverge on hover and
    // converge again, even after a whole-document media re-evaluation.
    const std::string rows = R"HTML(<!doctype html><style>
        body{margin:0;background:white}section{color:red}div{height:20px;background:currentColor}
        @media (max-width:400px){section{color:blue}}
        div:hover{color:lime}div::selection{background:blue}
        div:hover::selection{background:lime}
    </style><section><div style="width:60px">A</div><div style="width:60px">B</div>
        <div style="width:34px">C</div></section>)HTML";
    for (int pass = 0; pass < 2; ++pass) {
        page.resize(450, 160);
        page.load(rows);
        for (int width : {450, 380, 420}) {
            page.resize(width, 160);
            const COLORREF base = width <= 400 ? blue : red;
            for (int row : {0, 1, 0, 2, -1}) {
                if (row < 0) page.reader.mouse(WM_MOUSELEAVE, 0, 0);
                else page.reader.mouse(WM_MOUSEMOVE, 24, 20 * row + 6);
                page.paint();
                for (int i = 0; i < 3; ++i) {
                    CHECK(page.pixel(24, 20 * i + 6) == (row == i ? green : base));
                    CHECK(page.pixel(42, 20 * i + 6) == (i == 2 ? RGB(255,255,255) : row == i ? green : base));
                }
            }
        }
    }

    // A custom property can be inherited through the same declaration chain
    // with a different resolved value on each parent, including the root.
    page.load(R"HTML(<!doctype html><html data-w="17"><style>
        html{--w:attr(data-w px)}body{margin:0}div{height:20px;background:red;width:var(--w)}
        section{--w:attr(data-w px)}article div{width:calc(10px * sibling-index())}
    </style><div></div><section data-w="31"><div></div></section>
    <section data-w="62"><div></div></section><article><div></div><div></div><div></div></article></html>)HTML");
    page.paint();
    int row = 0;
    for (int width : {17, 31, 62, 10, 20, 30}) check_width(page, row++, width);

    // Siblings share specified token vectors, while inherited substitutions
    // and nested fallbacks resolve separately for each parent and hover state.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white}section{--base:23px;--nested:var(--absent,var(--base))}
        section.second{--base:67px}div{height:20px;background:red;
          width:var(--choice,var(--missing,var(--nested)))}
        div.chosen{--choice:47px}div:hover{--choice:61px}
        @media(max-width:400px){section{--base:31px}section.second{--base:73px}}
    </style><section><div></div><div class="chosen"></div><div></div></section>
        <section class="second"><div></div><div class="chosen"></div><div></div></section>)HTML");
    for (int viewport : {450, 380, 450, 380}) {
        page.resize(viewport, 160);
        const int first = viewport > 400 ? 23 : 31, second = viewport > 400 ? 67 : 73;
        for (int hovered : {-1, 0, 5, 1, -1}) {
            if (hovered < 0) page.reader.mouse(WM_MOUSELEAVE, 0, 0);
            else page.reader.mouse(WM_MOUSEMOVE, 10, hovered * 20 + 5);
            page.paint();
            const int widths[] = {first, 47, first, second, 47, second};
            for (int sibling = 0; sibling < 6; ++sibling)
                check_width(page, sibling, sibling == hovered ? 61 : widths[sibling]);
        }
    }

    // A functional sizing basis and the surrounding calculation coexist. Both
    // must resolve per parent without mutating the shared specified lengths.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}section{width:300px;font-size:10px}section.big{font-size:20px}
        div{height:20px;background:red;width:calc-size(stretch(5em), size + 1em)}
        div.bad{width:calc-size(stretch(-1em), size + 4px)}
    </style><section><div></div><div class="bad"></div></section><section class="big"><div></div></section>)HTML");
    page.paint();
    check_width(page, 0, 60);
    check_width(page, 1, 60);
    check_width(page, 2, 120);

    // Equal computed text styles do not imply equal generated strings.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white;counter-reset:row}div{height:20px;font:16px/20px Arial}
        div.auto{counter-increment:row}div.auto::before{content:counter(row)}
    </style><div class="auto"></div><div>1</div><div class="auto"></div><div>2</div>)HTML");
    page.paint();
    unsigned differences = 0;
    for (int y = 0; y < 20; ++y) for (int x = 0; x < 45; ++x) {
        CHECK(page.pixel(x, y) == page.pixel(x, y + 20));
        CHECK(page.pixel(x, y + 40) == page.pixel(x, y + 60));
        differences += page.pixel(x, y) != page.pixel(x, y + 40);
    }
    CHECK(differences);

    // A parent can change only color while a descendant gains a box height.
    // Restyling the parent also consumes the child's new selector matches.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}article{height:60px;background:red}article:hover{background:lime}
        article:hover div{height:23px;background:blue}
    </style><article><section><div></div></section></article>)HTML");
    for(int i = 0; i != 2; ++i) {
        page.reader.mouse(WM_MOUSEMOVE, 12, 36);
        page.paint();
        CHECK(page.pixel(12,22) == blue && page.pixel(12,23) == green);
        page.reader.mouse(WM_MOUSELEAVE, 0, 0);
        page.paint();
        CHECK(page.pixel(12,22) == red && page.pixel(12,23) == red);
    }
}
