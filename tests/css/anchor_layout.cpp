#include "fixture.h"

CSS_TEST(anchor_layout) {
    auto accepts = [](const std::string& name, const std::string& value) { return sbl::supports_property(name, &value); };
    CHECK(accepts("anchor-name", "--top, --bottom"));
    CHECK(accepts("anchor-scope", "--frame, --panel"));
    CHECK(accepts("anchor-scope", "all"));
    CHECK(accepts("position-anchor", "--item"));
    for (const auto* prop : {"left", "right", "top", "bottom", "inset", "inset-block", "inset-inline-end"}) {
        CHECK(accepts(prop, "anchor(inside)"));
        CHECK(accepts(prop, "anchor(--name 35%, calc(15px + 10%))"));
        CHECK(accepts(prop, "anchor(bottom --name, 15px)"));
    }
    for (const auto* prop : {"width", "min-height", "max-inline-size", "block-size", "inset-block-start", "margin-inline", "margin"}) {
        CHECK(accepts(prop, "anchor-size(--name self-inline, 5%)"));
        CHECK(accepts(prop, "anchor-size(height)"));
    }
    for (const auto* prop : {"justify-items", "justify-self", "align-self", "align-items", "place-self", "place-items"})
        CHECK(accepts(prop, "anchor-center"));
    for (const auto* prop : {"position-area", "position-try", "position-try-fallbacks"}) {
        for (const auto* value : {"none", "center", "span-top", "left top", "span-x-start y-end", "span-all span-all",
                                  "self-inline-start self-block-end", "span-self-start self-end", "block-start inline-end"})
            CHECK(accepts(prop, value));
        for (const auto* value : {"left right", "top span-bottom", "x-end x-start", "left start", "top center left"})
            CHECK(!accepts(prop, value));
    }
    CHECK(accepts("position-try", "most-width --fallback flip-start, left, flip-block"));
    CHECK(accepts("position-try-order", "most-inline-size"));
    CHECK(accepts("position-visibility", "anchors-valid anchors-visible no-overflow"));
    CHECK(!accepts("position-try", "most-width"));
    CHECK(!accepts("position-try", "flip-inline flip-inline"));
    CHECK(!accepts("position-try", "left,"));
    CHECK(!accepts("position-try-fallbacks", "most-height top"));
    CHECK(!accepts("position-visibility", "always no-overflow"));
    CHECK(!accepts("position-visibility", "anchors-visible anchors-visible"));
    CHECK(!accepts("anchor-name", "--one --two"));
    CHECK(!accepts("anchor-scope", "all, --two"));
    CHECK(!accepts("position-anchor", "--one, --two"));
    CHECK(!accepts("width", "anchor(top)"));
    CHECK(!accepts("padding", "anchor-size(width)"));
    CHECK(!accepts("margin", "anchor(left)"));
    CHECK(!accepts("height", "anchor-size(left)"));
    CHECK(!accepts("left", "anchor(--element)"));
    CHECK(!accepts("bottom", "anchor(top, auto)"));
    CHECK(!accepts("top", "anchor(top left)"));

    CssPage page;
    const auto box = [&](std::string style, int x, int y, int width = 20, int height = 10,
                         std::string container = {}, std::string extra = {}) {
        page.load("<style>body{margin:0}main{position:relative;width:200px;height:120px;" + container +
                  "}div{position:absolute;left:50px;top:30px;width:40px;height:20px;background:blue;anchor-name:--Box,--alt}"
                  "aside{position:absolute;width:20px;height:10px;background:red;position-anchor:--Box;" + style +
                  "}" + extra + "</style><main><div></div><aside></aside></main>");
        page.paint();
        int found = 0, min_x = 520, min_y = 340, max_x = -1, max_y = -1;
        for (int j = 0; j < 160; ++j) for (int i = 0; i < 260; ++i) {
            if (page.pixel(i,j) != RGB(255,0,0)) continue;
            ++found;
            min_x = std::min(min_x, i); max_x = std::max(max_x, i);
            min_y = std::min(min_y, j); max_y = std::max(max_y, j);
        }
        const bool ok = found == width * height && (!found || (min_x == x && min_y == y && max_x == x + width - 1 && max_y == y + height - 1));
        if (!ok) std::fprintf(stderr, "%s expected %d,%d %d x %d, observed %d,%d..%d,%d (%d)\n", style.c_str(), x, y,
                              width, height, min_x, min_y, max_x, max_y, found);
        CHECK(ok);
    };
    box("top:anchor(bottom);left:anchor(--alt left)", 50, 50);
    box("bottom:anchor(top);right:anchor(right)", 70, 20);
    box("top:anchor(inside);left:anchor(outside)", 90, 30);
    box("left:anchor(25%);top:anchor(center)", 60, 40);
    box("left:anchor(--box left,12px);top:anchor(--missing bottom,25%)", 12, 30);
    box("left:anchor(top,15px);top:anchor(bottom)", 15, 50);
    box("left:anchor(start);top:anchor(end)", 90, 50, 20, 10, "direction:rtl");
    box("left:anchor(left);top:anchor(bottom);width:anchor-size(width);height:anchor-size(--alt self-block)", 50, 50, 40, 20);
    box("left:0;top:0;min-width:anchor-size(width);max-height:anchor-size(height);height:90px", 0, 0, 40, 20);
    box("left:0;top:0;margin-left:anchor-size(width);margin-top:anchor-size(height)", 40, 20);
    box("position-area:bottom", 60, 50);
    box("position-area:top left;position-area:wrong", 30, 20);
    box("position-area:span-right center", 50, 35);
    box("position-area:bottom;position-try:most-height top", 60, 50);
    box("position-area:top;position-try-order:most-height;position-try-fallbacks:bottom", 60, 50);
    box("place-self:anchor-center", 60, 35);
    box("position-area:bottom;position-try:flip-block", 60, 88, 20, 10, {}, "div{top:98px}");
    box("position-area:right;position-try:flip-inline", 132, 35, 20, 10, {}, "div{left:152px}");
    box("position-area:bottom;position-try:flip-start", 90, 103, 20, 10, {}, "div{top:98px}");
    box("top:anchor(bottom);left:anchor(left);position-try:flip-block", 50, 88, 20, 10, {}, "div{top:98px}");
    box("position-area:bottom;position-visibility:always", 60, 118, 20, 10, {}, "div{top:98px}");
    box("position-anchor:auto;left:anchor(--Box left);top:anchor(--Box bottom);position-visibility:anchors-visible", 50, 50);
    box("position-area:bottom;width:anchor-size(width);max-width:30px", 55, 50, 30, 10);
    box("position-area:bottom;position-try:--fallback", 30, 88, 20, 10, {},
        "div{top:98px}@position-try --fallback{position-area:top left}");
    box("position-area:bottom;position-try:--fallback", 50, 88, 20, 10, {},
        "div{top:98px}@position-try --fallback{bottom:anchor(top);left:anchor(left)}");
    box("position-area:bottom;position-visibility:no-overflow", 0, 0, 0, 0, {}, "div{top:98px}");
    box("position-area:bottom;position-visibility:anchors-visible", 0, 0, 0, 0, {}, "div{visibility:hidden}");
    box("position-anchor:--missing;position-visibility:anchors-valid", 0, 0, 0, 0);
    box("position-area:var(--where);--where:bottom", 65, 58, 20, 10, "margin:8px 5px");

    page.load("<style>body{margin:0}section{height:80px;anchor-scope:all}div{anchor-name:--item;width:50px;height:20px}"
              "aside{position:absolute;left:anchor(--item right,0);top:anchor(--item bottom,0);width:10px;height:10px;background:red}"
              "</style><section><div></div><aside></aside></section><section><div></div><aside></aside></section>");
    page.paint();
    CHECK(page.pixel(50,20) == RGB(255,0,0) && page.pixel(50,100) == RGB(255,0,0));
}
