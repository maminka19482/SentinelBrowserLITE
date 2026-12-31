#include "fixture.h"

CSS_TEST(advanced_substitutions) {
    auto supports = [](const std::string& property, const std::string& value) {
        return sbl::supports_property(property, &value);
    };
    for (const auto* expression : {"calc(sibling-count() * 10px)", "calc(sibling-index() * 10px)",
            "inherit(--width)", "inherit(--custom, 2em)", "first-valid(foo, 14px)",
            "first-valid(unknown)", "first-valid(nope; 3px)"}) {
        if (!supports("width", expression)) std::fprintf(stderr, "rejected %s\n", expression);
        CHECK(supports("width", expression));
    }
    for (const auto* invalid : {"sibling-index()", "calc(sibling-count(1) * 10px)",
            "calc(sibling-index() * 10s)", "inherit(width)", "inherit(--x 5px)",
            "first-valid()", "first-valid(,)", "5px first-valid(6px)", "calc(first-valid(10px))"}) {
        if (supports("width", invalid)) std::fprintf(stderr, "accepted %s\n", invalid);
        CHECK(!supports("width", invalid));
    }
    CHECK(!supports("color", "sibling-count()"));
    CHECK(supports("line-height", "sibling-index()"));
    CssPage page;
    page.resize(400, 320);
    auto widths = [&](std::initializer_list<int> expected) {
        page.paint();
        int row = 0;
        for (int target : expected) {
            int x = 0;
            while (x < 400 && page.pixel(x, 8 * row + 4) == RGB(255, 0, 0)) ++x;
            if (x != target) std::fprintf(stderr, "row %d expected %d, got %d\n", row, target, x);
            CHECK(x == target);
            ++row;
        }
    };
    const std::string base = "<style>body{margin:0}div{width:6px;height:8px;background:red}"
                             "section::before,section::after{content:'';display:none}</style>";
    page.load(base + "<section> <!-- comment --><div style='width:calc(sibling-index() * 10px)'></div>"
              "<span style='display:none'></span> <div style='width:calc(3px + sibling-index() * 10px)'></div>"
              "<div style='width:calc(sibling-count() * 10px)'></div></section>"
              "<section style='--x:25px;--X:31px'><div style='--x:55px;width:inherit(--x)'></div>"
              "<div style='--x:calc(inherit(--x) + 7px);width:var(--x)'></div>"
              "<div style='width:inherit(--X,1px)'></div><div style='width:inherit(--absent,var(--x))'></div>"
              "<div style='width:inherit(--absent)'></div></section>"
              "<div style='width:first-valid(black, 23px, 32px)'></div>"
              "<div style='width:first-valid(var(--absent), 12px)'></div>"
              "<div style='width:first-valid(foo; calc(6px + 15px))'></div>"
              "<div style='width:first-valid(red)'></div>"
              "<div style='width:10px;padding:first-valid(foo,0 5px);padding-left:8px'></div>");
    widths({10, 33, 40, 25, 32, 31, 25, 400, 23, 12, 21, 400, 23});

    for (const auto* invalid : {"if()", "if(media(): 1px)", "if(media(screen) 20px)",
            "if(thing(): 1px)", "if(: 1px)", "if(style(--x) or:5px)",
            "if(media(screen): 22px;;else:1px)", "if(style(bad): 10px)"})
        CHECK(!supports("width", invalid));
    CHECK(supports("color", "if(media(screen): red; else: blue)"));
    CHECK(supports("line-height", "if(supports(display: flex): 1; else: 2)"));
    page.load(base + "<section style='--Mode:dark;--a:1'>"
              "<div style='width:if(media(width < 450px):14px;else:25px)'></div>"
              "<div style='width:if(media(screen and (min-width:450px)):15px;else:24px;)'></div>"
              "<div style='width:if(media(not screen):1px;media((height > 280px)):22px;else:32px)'></div>"
              "<div style='width:if(style(--Mode:dark):31px;else:26px)'></div>"
              "<div style='width:if(style(--Mode:light):1px;else:26px)'></div>"
              "<div style='width:if(style(not (--b)):37px;else:10px)'></div>"
              "<div style='width:if(style(--a and --b):1px;else:23px)'></div>"
              "<div style='width:if(style(((--a))) and media(screen):28px;else:2px)'></div>"
              "<div style='width:if(supports(display:flex):29px;else:2px)'></div>"
              "<div style='width:calc(1px + if(supports(width:pink):var(--bad);else:30px))'></div>"
              "<div style='width:if(media(print):19px)'></div>"
              "<div style='--len:if(style(--a):18px;else:2px);width:var(--len)'></div></section>");
    widths({14, 24, 22, 31, 26, 37, 23, 28, 29, 31, 400, 18});
    page.resize(500, 260);
    widths({25, 15, 32, 31, 26, 37, 23, 28, 29, 31, 400, 18});

    for (const auto* expression : {"attr(data-x)", "attr(data-x raw-string)", "attr(data-x type(*))",
            "attr(data-x px, 20px)", "attr(data-x %)", "attr(data-x number)", "attr(data-x deg)",
            "attr(data-x type(<length> | auto))", "attr(data-x type(<length>+))",
            "attr(data-x type(<length>#))", "attr(data-x type(\"<length>\"))"})
        CHECK(supports("width", expression));
    for (const auto* invalid : {"attr()", "attr(1px)", "attr(name bad)", "attr(name type())",
            "attr(name type(<bogus>))", "attr(name type(<url>))", "attr(name 5px)", "attr(x, !important)"})
        CHECK(!supports("width", invalid));
    page.resize(400, 320);
    page.load(base + "<div data-w=42 style='width:attr(data-w px)'></div>"
              "<div data-w=25 style='width:attr(DATA-W %)'></div>"
              "<div data-w=21px style='width:attr(data-w type(<length>))'></div>"
              "<div data-w=4 style='width:calc(attr(data-w number) * 17px)'></div>"
              "<div data-w=red style='--size:22px;width:attr(data-w type(<length>), var(--size))'></div>"
              "<div style='width:attr(data-w px,45px)'></div>"
              "<div data-w=42px style='width:attr(data-w px,46px)'></div>"
              "<div data-w=33px style='width:attr(data-w)'></div>"
              "<div data-w='0 15px' style='width:5px;padding:attr(data-w type(<length>+))'></div>"
              "<div data-c=red style='width:12px;background:blue;background-color:attr(data-c type(<color>))'></div>"
              "<section data-w=51 style='--w:attr(data-w px)'><div data-w=22 style='width:var(--w)'></div></section>");
    widths({42, 100, 21, 68, 22, 45, 46, 400, 35, 12, 51});
    page.data.resource_slots = 8;
    page.load("<style>body{margin:0}p{margin:0}p::before{content:attr(data-text, 'fallback');"
              "display:inline-block;background:red;font:16px/20px Arial;color:red}</style>"
              "<p data-text='XXXXX'></p><p></p>"
              "<div data-url=private.png style='--src:attr(data-url);background:image-set(var(--src))'></div>"
              "<div data-url='url(private.png)' style='background:attr(data-url type(*))'></div>"
              "<div data-url=private.png style='background-image:src(attr(data-url))'></div>");
    page.paint();
    CHECK(page.pixel(14, 9) == RGB(255, 0, 0));
    CHECK(page.pixel(14, 29) == RGB(255, 0, 0));
    CHECK(page.reader.take_image_requests().empty());

    for (const auto* expression : {"ident(foo)", "ident(\"slide-\" 3)", "ident(-- theme)",
            "ident(\"slide-\" var(--index))", "ident(\"slide-\" sibling-index())", "ident(5px)"})
        CHECK(supports("animation-name", expression));
    for (const auto* invalid : {"ident()", "ident( )", "ident(a, b)", "ident(a {})", "ident(a !important)",
            "ident(-- foo", "ident(a sibling-index(1))"})
        CHECK(!supports("animation-name", invalid));
    page.load(base + "<section style='--size1:34px;--size2:50px;--size3:33px'>"
              "<div style='width:var(ident(-- size sibling-index()))'></div>"
              "<div data-name=size2 style='width:var(ident(-- attr(data-name)))'></div>"
              "<div style='--prefix:size;width:var(ident(-- var(--prefix) calc(2 + 1)))'></div>"
              "<div style='background-color:ident(r ident(e d));width:21px'></div>"
              "<div style='--a:ident(5px);width:var(--a, 15px)'></div>"
              "<div style='--a:ident(\"\");width:var(--a, 25px)'></div></section>");
    widths({34, 50, 33, 21, 15, 25});
}
