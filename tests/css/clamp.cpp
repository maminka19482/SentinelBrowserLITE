#include "fixture.h"

CSS_TEST(clamp) {
    const auto accepts = [](std::string name, std::string value) { return sbl::supports_property(name, &value); };
    for (const char* value : {"none", "1", "5 clip", "3 ellipsis", "2 auto", "1 none", "3 '… continued'", "var(--lines)"})
        CHECK(accepts("line-clamp", value));
    for (const char* value : {"-1", "0", "1.0", "10%", "3px", "none clip", "1 2", "2 inherit", "ellipsis 2", "1 clip auto"})
        CHECK(!accepts("line-clamp", value));
    CHECK(accepts("max-lines", "none") && accepts("max-lines", "2"));
    CHECK(!accepts("max-lines", "0") && !accepts("max-lines", "1 clip"));
    CHECK(accepts("continue", "auto") && accepts("continue", "discard") && !accepts("continue", "clip"));
    CHECK(accepts("block-ellipsis", "none") && accepts("block-ellipsis", "auto") && accepts("block-ellipsis", "'more'"));
    CHECK(!accepts("block-ellipsis", "more") && !accepts("block-ellipsis", "auto auto"));

    CssPage page;
    const auto layout = [&](std::string style, std::string body = "aa<br>bb<br>cc") {
        page.load("<!doctype html><style>body{margin:0;background:white;color:black}main{font:20px/24px 'Courier New';"
                  "width:160px;" + style + "}footer{height:3px;background:lime}</style><main data-sbl=1>" + body +
                  "</main><footer></footer>");
        page.paint();
    };
    const auto height = [&](int expected) {
        int top = 0;
        while (top < 200 && page.pixel(4,top) != RGB(0,255,0)) ++top;
        if (top != expected) std::fprintf(stderr, "Expected height %d, found %d\n", expected, top);
        CHECK(top == expected);
    };
    const auto ink = [&](int left, int top, int right, int bottom) {
        int count = 0;
        for (int x = left; x < right; ++x) for (int y = top; y < bottom; ++y) {
            const auto p = page.pixel(x,y);
            if (GetRValue(p) < 180 && GetGValue(p) < 180 && GetBValue(p) < 180) ++count;
        }
        return count;
    };
    const auto runs = [&] { return page.reader.text_rects(1, 0, 1000); };
    layout("line-clamp:2");
    height(48); CHECK(runs().size() == 2); CHECK(ink(25,24,44,48) > 0);
    CHECK(ink(0,51,160,90) == 0);
    layout("line-clamp:2 clip");
    height(48); CHECK(ink(25,24,44,48) == 0);
    layout("line-clamp:1 'END'");
    height(24); CHECK(ink(30,0,60,24) > 20);
    layout("line-clamp:1 'END';line-clamp:none");
    height(72); CHECK(runs().size() == 3); CHECK(ink(25,0,90,72) == 0);
    layout("max-lines:1;block-ellipsis:'END'");
    height(72); CHECK(ink(25,0,90,72) == 0);
    layout("max-lines:1;continue:discard;block-ellipsis:'END'");
    height(24); CHECK(ink(30,0,60,24) > 20);
    layout("line-clamp:1;continue:auto");
    height(72);
    layout("line-clamp:1;max-lines:2;line-clamp:0");
    height(48);
    layout("line-clamp:3 'END'");
    height(72); CHECK(ink(25,0,90,72) == 0);
    layout("--limit:2 'END';line-clamp:var(--limit)");
    height(48); CHECK(ink(30,24,60,48) > 20);
    layout("height:36px;continue:discard;block-ellipsis:auto");
    height(36); CHECK(runs().size() == 1); CHECK(ink(25,0,44,24) > 0);
    layout("max-height:55px;continue:discard");
    height(48); CHECK(runs().size() == 2);
    layout("line-clamp:2 'END'", "<div>one</div><div>two<br>three</div><div style='background:red;height:30px'></div>");
    height(48); CHECK(ink(40,24,72,48) > 20); CHECK(page.pixel(12,75) == RGB(255,255,255));
    layout("line-clamp:1", "<div>one</div><div><span data-sbl=2>fully hidden</span></div>");
    height(24); CHECK(page.reader.text_rects(2, 0, 100).empty());
    layout("line-clamp:2", "<div style='overflow:hidden'>one<br>two</div><div>three<br>four<br>five</div>");
    height(96);
    layout("line-clamp:1 'END'", "<span style='background:red'>aa<br>bb</span>");
    height(24); CHECK(page.pixel(2,30) == RGB(255,255,255)); CHECK(ink(30,0,60,24) > 20);
    layout("line-clamp:1 'END';text-align:right");
    height(24); CHECK(ink(0,0,98,24) == 0); CHECK(ink(130,0,160,24) > 20);
    layout("line-clamp:1 'X';width:62px", "aa bb cc dd");
    height(24); CHECK(runs().size() == 1); CHECK(ink(25,0,36,24) > 0); CHECK(ink(39,0,65,24) == 0);
    layout("line-clamp:2 none;width:auto", "<div>aa bb cc dd</div><div><span data-sbl=2>last</span></div>");
    height(48); CHECK(!page.reader.text_rects(2, 0, 100).empty());
    page.resize(49,240); page.paint();
    height(48); CHECK(page.reader.text_rects(2, 0, 100).empty());
    page.resize(480,240); page.paint();
    height(48); CHECK(!page.reader.text_rects(2, 0, 100).empty());
    layout("line-clamp:2 none;width:auto", "aa bb cc dd");
    height(24);
    page.resize(49,240); page.paint();
    height(48); CHECK(runs().size() == 2);
    page.resize(480,240); page.paint();
    height(24); CHECK(runs().size() == 7);
}

