#include "fixture.h"

CSS_TEST(flexbox1) {
    CssPage page;
    // Wrappable boxes give distinct, font-independent intrinsic widths (60px and 240px).
    const std::string boxes = "<i></i><i></i><i></i><i></i>";
    std::string html = "<style>body{margin:0}div{display:flex;width:400px;height:20px}"
                       "section{flex:0 0 80px;background:red;min-width:0;height:20px;font-size:0}"
                       "i{display:inline-block;width:60px;height:1px}</style>";
    const struct { const char* css; int width; } cases[] = {
        {"flex-basis:120px", 120},
        {"flex-basis:25%", 100},
        {"flex-basis:fit-content(150px)", 150},
        {"flex-basis:fit-content(30%)", 120},
        {"flex-basis:fit-content(0)", 60},
        {"flex-basis:fit-content(320px)", 240},
        {"flex-basis:max-content", 240},
        {"flex:0 0 fit-content(150px)", 150},
        {"flex:fit-content(100px) 0 0", 100},
        {"flex:130px 0 0", 130},
        {"flex:auto 1 0", 400},
        {"flex:1 fit-content(200px)", 400},
        {"flex-basis:fit-content(20px 30px)", 80},
        {"flex-basis:fit-content(-10px)", 80},
        {"flex:1 0 fit-content()", 80},
        {"flex:1 fit-content(90px) 0", 80},
        {"flex:2 3 4 5", 80},
    };
    for (const auto& test : cases)
        html += std::string("<div><section style='") + test.css + "'>" + boxes + "</section></div>";
    CHECK(page.load(html));
    page.paint();
    int y = 10;
    for (const auto& test : cases) {
        int width = 0;
        while (width < 410 && page.pixel(width, y) == RGB(255, 0, 0)) ++width;
        if (width != test.width) std::fprintf(stderr, "%s: expected %d, got %d\n", test.css, test.width, width);
        CHECK(width == test.width);
        y += 20;
    }
}
