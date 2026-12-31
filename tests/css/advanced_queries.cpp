#include "fixture.h"

CSS_TEST(advanced_queries) {
    const auto accepts = [](const std::string& property, const std::string& value) {
        return sbl::supports_property(property, &value);
    };
    for (const auto* value : {"none", "card", "--product Card", "foo / normal", "x y / size", "x / inline-size"})
        CHECK(accepts("container", value));
    for (const auto* value : {"/ size", "none x", "not / size", "and", "foo /", "x / bogus", "x / size extra"})
        CHECK(!accepts("container", value));
    CHECK(!accepts("container-name", "none none"));
    CHECK(!accepts("container-name", "card / size"));
    CHECK(!accepts("container-type", "none"));
    CHECK(!accepts("container-type", "size inline-size"));
    CHECK(accepts("container-type", "size"));
    CHECK(accepts("container-type", "inline-size"));
    CHECK(accepts("width", "calc(100px * container-progress(width of --sheet, 100px, 300px))"));
    CHECK(!accepts("width", "calc(100px * container-progress(width of, 0px, 10px))"));
    constexpr COLORREF red = RGB(255, 0, 0);
    const auto query = [&](const std::string& condition, bool expected,
                           const std::string& more = "", const std::string& inner = "") {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{container:card Sheet / size;--ok:1;--mode:wide;"
                  "font-size:20px;size:200px 100px;" + more + "}article{" + inner + "}"
                  "div{background:red;height:15px;width:25px}@container " + condition + "{div{width:75px}}"
                  "</style><section><article><div></div></article></section>");
        page.paint();
        int width = 0;
        while (width < 300 && page.pixel(width, 1) == red) ++width;
        if (width != (expected ? 75 : 25)) std::fprintf(stderr, "%s expected %d, got %d\n", condition.c_str(), expected ? 75 : 25, width);
        CHECK(width == (expected ? 75 : 25));
    };
    query("card (width > 100px)", true);
    query("Sheet (width:200px)", true);
    query("sheet (width:200px)", false);
    query("card (width)", true);
    query("(min-inline-size:200px)", true);
    query("(min-block-size:100px)", true);
    query("(width > 10em)", false);
    query("(9em < width <= calc(11em - 5px))", true);
    query("(aspect-ratio:2 / 1) and (orientation:landscape)", true);
    query("(height >= 101px) or (width >= 200px)", true);
    query("not ((height = 100px) and (width = 200px))", false);
    query("not (unavailable > 0px)", false);
    query("(min-width:220px), card (height = 100px)", true);
    query("(width > 100px) and (height > 2px) or (width = 200px)", false);
    query("(width > = 100px)", false);
    query("(height = 100px)", false, "container-type:inline-size");
    query("(width = 60px)", true, "", "container-type:inline-size;width:60px");
    query("(width = 200px) and (height = 100px)", true, "", "container-type:inline-size;width:60px");
    query("card (width = 200px)", true, "", "container:inner / size;size:60px 30px");
    query("card (width = 200px)", false, "container-name:other");
    query("card (width = 200px)", false, "container:card");
    query("(width = 200px)", true, "--box:card / inline-size;container:var(--box)");
    query("card (width = 200px)", true, "container:card / size;container:none x / bogus");
    query("card style(--ok: 1)", true);
    query("card style(--missing)", false);
    query("card style(--mode: narrow)", false);
    query("card style((--mode: wide) and (--ok)) and (width >= 200px)", true);
    query("style(--mode: wide)", false, "", "--mode:narrow");
    query("card style(--mode: wide)", true, "", "--mode:narrow");
    query("parent", false);
    query("Sheet", true);
    query("card style(--empty: something)", false, "--empty: ");
    query("card style(--mode: wide)", true, "--actual:wide;--mode:var(--actual)");
    query("card (width = 200px)", false, "container:Card / size");
    query("card (width = 200px)", true, "padding-right:4px;border-right:8px solid green");
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{container:card / inline-size;width:50%;height:40px}"
                  "@container card (width >= 200px) {section::before{content:'';display:block;background:red;size:32px 12px}}"
                  "</style><section></section>");
        for (int width : {380, 420, 380, 420}) {
            page.resize(width, 160);
            page.paint();
            CHECK((page.pixel(31, 11) == red) == (width >= 400));
            CHECK(page.pixel(32, 11) != red);
        }
    }
    {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{container-name:holder;--show:no;size:100px 60px}"
                  "section:hover{--show:yes}div{background:red;size:10px}"
                  "@container holder style(--show:yes){div{width:40px}}</style><section><div></div></section>");
        page.paint();
        CHECK(page.pixel(39, 5) != red);
        CHECK(page.reader.mouse(WM_MOUSEMOVE, 5, 5));
        page.paint();
        CHECK(page.pixel(39, 5) == red && page.pixel(40, 5) != red);
        CHECK(page.reader.mouse(WM_MOUSELEAVE, 0, 0));
        page.paint();
        CHECK(page.pixel(39, 5) != red);
    }
    {
        CssPage page;
        page.resize(400, 260);
        page.load("<!doctype html><style>body{margin:0}section{container:Outer / size;width:50%;height:120px}"
                  "article{container:Inner / inline-size;width:50%}div{background:red;height:10px;width:20px}"
                  "@container Outer (width > 205px) { @container Inner (width < 120px){div{width:45px}} }"
                  "@container Inner (width >= 120px){div{width:85px}}"
                  "p{background:red;margin:0;height:10px;width:calc(100px * container-progress(width of Outer,100px,300px))}"
                  "</style><section><article><div></div><p></p></article></section>");
        const auto check = [&](int viewport, int width, int progress) {
            page.resize(viewport, 260);
            page.paint();
            CHECK(page.pixel(width - 1, 4) == red && page.pixel(width, 4) != red);
            CHECK(page.pixel(progress - 1, 14) == red && page.pixel(progress, 14) != red);
        };
        check(400, 20, 50);
        check(440, 45, 60);
        check(480, 85, 70);
        check(400, 20, 50);
    }
}
