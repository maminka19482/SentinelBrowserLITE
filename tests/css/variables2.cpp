#include "fixture.h"
#include <string>

CSS_TEST(variables2) {
    CssPage page;
    page.resize(400, 320);

    const COLORREF c = RGB(10, 20, 30);
    const COLORREF marker = RGB(200, 30, 40);

    auto box = [&](int row, int expected, COLORREF color) {
        const int y = row * 10 + 5;
        CHECK(expected > 1 && expected < 390);
        CHECK(page.pixel(expected - 1, y) == color);
        CHECK(page.pixel(expected, y) != color);
    };
    auto wide = [&](int row, COLORREF color) {
        const int y = row * 10 + 5;
        CHECK(page.pixel(200, y) == color);
        CHECK(page.pixel(350, y) == color);
    };

    std::string chain = ":root{--chain0:10px;";
    for(int i = 1; i <= 24; ++i)
    {
        chain += "--chain" + std::to_string(i) + ":1--chain" + std::to_string(i - 1) + ";";
    }
    chain += "}";

    const std::string html =
        "<style>"
        + chain +
        "body{margin:0}"
        "div{height:10px;width:40px;background:rgb(10,20,30)}"
        ":root{--bs:10px;--BS:7px;--Unit:4px + 6px;--BUnit:10px;--percent:25%;"
        "      --bad:red;--empty:;--cyc:1--cyc;--a:1--b;--b:1--a;--nested:1--bs;"
        "      --loop:var(--bs,1--loop)}"
        ".marker{background:rgb(200,30,40)}"
        "</style>"
        "<div style='width:1.5--bs'></div>"
        "<div style='width:2--Unit'></div>"
        "<div style='width:1.5--Unit'></div>"
        "<div style='width:.5--bs'></div>"
        "<div style='width:2--BS'></div>"
        "<div style='width:40px;width:2--bunit'></div>"
        "<div style='width:40px;width:2--missing'></div>"
        "<div style='width:40px;width:2--bad'></div>"
        "<div style='width:40px;width:2--cyc'></div>"
        "<div style='width:40px;width:2--a'></div>"
        "<section style='--local:6px'><div style='width:1.5--local'></div></section>"
        "<section style='--local:6px'><div style='--local:8px;width:1.5--local'></div></section>"
        "<div style='width:calc(1--bs + 5px)'></div>"
        "<div style='width:calc(2 * (1--bs))'></div>"
        "<div style='width:40px;width:2--empty'></div>"
        "<div style='width:2--percent'></div>"
        "<div style='--nested:1--bs;width:2--nested'></div>"
        "<div style='width:40px;width:2--loop'></div>"
        "<div style='width:var(--absent,2--bs)'></div>"
        "<div style='width:40px;width:1--chain24'></div>"
        "<div style='margin-left:-2--bs'></div>"
        "<div style='margin-left:2--bs'></div>"
        "<div class=marker style='margin-block:2--Unit;height:10px;width:40px'></div>";

    CHECK(page.load(html));
    page.paint();

    // Exact boundaries distinguish 20px from ungrouped 14px and 15px from 12px.
    struct Row { int row; int width; bool auto_width; };
    const Row rows[] = {
        {0, 15, false},  // 1.5 * 10px
        {1, 20, false},  // 2 * (4px + 6px), not 2 * 4px + 6px = 14px
        {2, 15, false},  // 1.5 * (4px + 6px), not 12px
        {3, 5, false},   // fractional factor
        {4, 14, false},  // --BS is distinct from --bs (case-sensitive)
        {5, 0, true},    // --bunit is not --BUnit -> IACVT
        {6, 0, true},    // missing custom unit -> IACVT
        {7, 0, true},    // non-numeric custom unit -> IACVT
        {8, 0, true},    // self-cyclic unit -> IACVT
        {9, 0, true},    // mutually cyclic units -> IACVT
        {10, 9, false},  // inherited --local
        {11, 12, false}, // child overrides inherited --local
        {12, 15, false}, // variable unit inside calc()
        {13, 20, false}, // nested calc() with variable unit
        {14, 0, true},   // empty custom unit -> IACVT
        {15, 200, false},// 2 * 25% = 50% of 400px in typed calc math
        {16, 20, false}, // nested variable unit from a custom property
        {17, 0, true},   // cycle hidden in unused fallback -> IACVT
        {18, 20, false}, // variable unit in a var() fallback
        {19, 0, true},   // deep variable-unit chain hits the recursion bound
    };
    for(const auto& row : rows)
    {
        if(row.auto_width)
        {
            wide(row.row, c);
        } else
        {
            box(row.row, row.width, c);
        }
    }

    // Negative margin allowed on margin-left: block shifts to x = -20..20.
    CHECK(page.pixel(18, 20 * 10 + 5) == c);
    CHECK(page.pixel(22, 20 * 10 + 5) != c);
    // Positive margin: block shifts to x = 20..60.
    CHECK(page.pixel(22, 21 * 10 + 5) == c);
    CHECK(page.pixel(58, 21 * 10 + 5) == c);
    CHECK(page.pixel(62, 21 * 10 + 5) != c);

    // margin-block: 2--Unit = 2 * (4px + 6px) = 20px top margin (not 14px).
    const int marker_y = 22 * 10 + 20;
    CHECK(page.pixel(5, marker_y - 1) != marker);
    CHECK(page.pixel(5, marker_y) == marker);
    CHECK(page.pixel(5, marker_y + 9) == marker);
    CHECK(page.pixel(5, marker_y + 10) != marker);
}
