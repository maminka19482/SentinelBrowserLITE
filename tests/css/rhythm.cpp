#include "fixture.h"

CSS_TEST(rhythm) {
    const auto accepts = [](std::string name, std::string value) { return sbl::supports_property(name, &value); };
    for (const char* size : {"none", "0", "1.2em", "16px", "calc(2em - 4px)"}) CHECK(accepts("block-step-size", size));
    for (const char* value : {"padding", "end", "down", "none", "20px margin", "30px padding center",
                              "2em padding start nearest", "end 32px nearest padding-box", "up content-box"})
        CHECK(accepts("block-step", value));
    for (const char* bad : {"-1px", "3", "5%", "nearest 5px up", "10px none", "start start", "padding margin",
                            "padding 10px unknown", "inherit start", "none, start"}) CHECK(!accepts("block-step", bad));
    CHECK(!accepts("block-step-size", "50%"));
    CHECK(!accepts("block-step-size", "padding"));
    CHECK(!accepts("block-step-round", "none"));
    CHECK(!accepts("block-step-insert", "border-box"));
    CHECK(!accepts("block-step-align", "nearest"));
    for (const char* value : {"none", "block", "inline", "inline block", "inline-end block-start", "block-end inline-start",
                              "block-start inline-start inline-end block-end"}) CHECK(accepts("margin-trim", value));
    for (const char* bad : {"none block", "inline inline-start", "block block", "block-start block-start", "top"})
        CHECK(!accepts("margin-trim", bad));

    CssPage page;
    const auto paint = [&](std::string main, std::string child, std::string body = "<div><span></span></div>") {
        page.load("<style>body{margin:0}main{width:120px;overflow:hidden;" + main +
                  "}div{background:red;width:20px;height:12px;" + child +
                  "}span{display:block;background:blue;height:3px;width:4px}footer{height:3px;background:lime}</style>"
                  "<main>" + body + "</main><footer></footer>");
        page.paint();
    };
    const auto expect = [&](COLORREF color, int x, int y, int width, int height) {
        int count = 0, left = 160, top = 140, right = 0, bottom = 0;
        for (int j = 0; j < 140; ++j) for (int i = 0; i < 160; ++i) if (page.pixel(i, j) == color) {
            ++count;
            left = std::min(i, left); top = std::min(j, top); right = std::max(i, right); bottom = std::max(j, bottom);
        }
        const bool ok = count == width * height && left == x && top == y && right == x + width - 1 && bottom == y + height - 1;
        if (!ok) std::fprintf(stderr, "Expected %lu at %d,%d %dx%d found %d,%d..%d,%d count %d\n", color, x, y, width, height,
                               left, top, right, bottom, count);
        CHECK(ok);
    };
    const auto marker = [&](int y) { expect(RGB(0,255,0), 0, y, 160, 3); };
    const auto inner = [&](int x, int y) { expect(RGB(0,0,255), x, y, 4, 3); };
    paint("", "block-step:20px");
    marker(20); inner(0, 4);
    paint("", "block-step:20px end padding");
    marker(20); inner(0, 8); CHECK(page.pixel(14, 0) == RGB(255,0,0));
    paint("", "block-step:20px padding-box;block-step-align:start");
    marker(20); inner(0, 0); CHECK(page.pixel(14, 19) == RGB(255,0,0));
    paint("", "block-step:20px content-box");
    marker(20); inner(0, 0); CHECK(page.pixel(14, 19) == RGB(255,0,0));
    paint("", "height:32px;block-step:20px down start");
    marker(20); inner(0, 0);
    paint("", "height:30px;block-step:20px nearest");
    marker(40); inner(0, 5);
    paint("", "height:24px;block-step:20px nearest");
    marker(20);
    paint("", "height:0;block-step:18px padding start", "<div></div>");
    marker(18);
    paint("", "--step:30px padding center;block-step:var(--step);block-step:1px end start");
    marker(30); inner(0, 9);
    paint("", "font-size:10px;block-step-size:2em;block-step-insert:margin-box;block-step-align:end;block-step-round:up");
    marker(20); inner(0, 8);
    paint("", "block-step:20px;block-step:end");
    marker(12); inner(0, 0);
    paint("", "block-step:1e-38px");
    marker(12); inner(0, 0);
    paint("margin-trim:block", "margin:6px 10px 8px");
    marker(12); inner(10, 0);
    paint("margin-trim:block-start", "margin:6px 10px 8px");
    marker(20); inner(10, 0);
    paint("margin-trim:block-end", "margin:6px 10px 8px");
    marker(18); inner(10, 6);
    paint("margin-trim:block", "margin:6px 10px 8px", "<article><div><span></span></div></article>");
    marker(12); inner(10, 0);
    paint("margin-trim:block", "margin:6px 10px 8px", "<div><span></span></div><div></div>");
    marker(32); inner(10, 0);
    paint("margin-trim:block inline;display:flex", "margin:6px 10px 8px", "<div></div><div><span></span></div>");
    marker(12); inner(40, 0);
    paint("margin-trim:inline-start;display:flex;flex-direction:row-reverse", "margin:6px 10px 8px", "<div></div><div><span></span></div>");
    marker(26); inner(50, 6);
    paint("margin-trim:inline block;display:flex;flex-wrap:wrap;width:60px", "margin:6px 10px 8px", "<div></div><div><span></span></div>");
    marker(12); inner(40, 0);
    paint("margin-trim:block inline;display:grid;grid-template-columns:50px 50px", "margin:6px 10px 8px", "<div></div><div><span></span></div>");
    marker(12); inner(60, 0);
    paint("margin-trim:inline-start;display:grid;direction:rtl;grid-template-columns:1fr", "margin:6px 10px 8px;direction:ltr");
    marker(26); inner(100, 6);
}
