#include "fixture.h"
#include <string>

CSS_TEST(variables1) {
    CssPage page;
    page.resize(400, 320);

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

    std::string generated;
    for(int i = 0; i < 2200; ++i)
    {
        generated += "var(--empty)";
    }

    std::string deep = "width:40px;width:";
    for(int i = 0; i < 20; ++i)
    {
        deep += "var(--none,";
    }
    deep += "10px";
    for(int i = 0; i < 20; ++i)
    {
        deep += ")";
    }

    const std::string html =
        "<style>"
        "body{margin:0}"
        "div{height:10px;width:40px;background:rgb(10,20,30)}"
        ":root{--w:60px;--base:10px;--a:var(--b);--b:55px;--g:initial;--empty:;"
        "      --self:var(--self);--ca:var(--cb);--cb:var(--ca,42px);"
        "      --x:8px;--loop:var(--x,var(--loop));--outer:var(--loop,33px)}"
        "section{--pw:70px;--alias:var(--pw)}"
        "</style>"
        "<section id=parent><div id=inh style='width:var(--pw)'></div>"
        "<div id=over style='--pw:30px;width:var(--pw)'></div></section>"
        "<div id=case_ok style='width:var(--w)'></div>"
        "<div id=case_bad style='width:40px;width:var(--W)'></div>"
        "<div id=fallback style='width:var(--missing,45px)'></div>"
        "<div id=init style='width:var(--g,50px)'></div>"
        "<div id=alpha style='background:rgba(255,0,0,var(--alpha,.4))'></div>"
        "<div id=repeat style='width:calc(var(--w) + var(--w))'></div>"
        "<div id=nested style='width:calc((var(--base) * 3) + calc(var(--base) / 2))'></div>"
        "<div id=chain style='width:var(--a)'></div>"
        "<div id=calc_fb style='width:calc(var(--none,20px) + 10px)'></div>"
        "<div id=self style='width:var(--self,25px)'></div>"
        "<div id=pair style='width:var(--ca,35px)'></div>"
        "<div id=unused style='width:var(--outer)'></div>"
        "<div id=malformed style='width:40px;width:var(foo)'></div>"
        "<div id=nested_bad style='width:40px;width:var(--w,var(foo,10px))'></div>"
        "<div id=bad_fb style='width:40px;width:var(--missing,10px})'></div>"
        "<div id=func_name style='width:40px;width:var(--w())'></div>"
        "<div id=empty style='width:var(--empty,15px)'></div>"
        "<div id=nested_fb style='width:var(--missing,var(--also_missing,65px))'></div>"
        "<div id=token_join style='width:40px;width:var(--base)px'></div>"
        "<div id=plus style='width:calc(var(--base) + 25px)'></div>"
        "<div id=deep style='" + deep + "'></div>"
        "<div id=fanout style='width:" + generated + " 12px'></div>"
        "<section><div style='--pw:15px;width:var(--alias)'></div></section>"
        "<div style='width:var(--cb,27px)'></div>"
        "<div style='width:calc(var(--base) + env(unknown, 21px))'></div>"
        "<div style='width:env(unknown, var(--w))'></div>"
        "<div style='--a:env(unknown, 9px);width:calc(2 * var(--a))'></div>";

    CHECK(page.load(html));
    page.paint();

    const COLORREF c = RGB(10, 20, 30);
    struct Row { int row; COLORREF color; int width; bool auto_width; };
    const Row rows[] = {
        {0, c, 70, false},   // inh: parent custom property inherited
        {1, c, 30, false},   // over: child override shadows inherited value
        {2, c, 60, false},   // case_ok: exact case match
        {3, c, 0, true},     // case_bad: --W undefined -> IACVT auto
        {4, c, 45, false},   // fallback
        {5, c, 50, false},   // initial is guaranteed-invalid -> fallback
        {6, RGB(255, 153, 153), 0, false}, // rgba alpha .4 composites over white
        {7, c, 120, false},  // repeated reference inside calc
        {8, c, 35, false},   // nested calc with variable
        {9, c, 55, false},   // variable referencing another variable
        {10, c, 30, false},  // fallback inside calc
        {11, c, 25, false},  // self-cycle makes --self guaranteed-invalid -> fallback
        {12, c, 35, false},  // mutual cycle invalidates both custom properties
        {13, c, 33, false},  // cycle hidden in unused fallback invalidates --loop
        {14, c, 40, false},  // malformed var(foo) rejected at parse time
        {15, c, 40, false},  // nested malformed var() rejected at parse time
        {16, c, 40, false},  // malformed fallback rejected at parse time
        {17, c, 40, false},  // function token as custom property name rejected
        {18, c, 0, true},    // empty custom property substitutes nothing -> IACVT
        {19, c, 65, false},  // nested var() fallback
        {20, c, 0, true},    // var() cannot be glued to a unit token -> IACVT
        {21, c, 35, false},  // ordinary calc with variable
        {22, c, 0, true},    // deeply nested fallbacks hit the depth bound -> IACVT
        {23, c, 0, true},    // repeated empty references still consume aggregate work
        {24, c, 70, false},  // inherited aliases are computed before child overrides
        {25, c, 27, false},  // the second member of a cycle is also invalid
        {26, c, 31, false},
        {27, c, 60, false},
        {28, c, 18, false},
    };

    for(const auto& row : rows)
    {
        if(row.auto_width)
        {
            wide(row.row, row.color);
        } else if(row.row == 6)
        {
            CHECK(page.pixel(5, row.row * 10 + 5) == row.color);
        } else
        {
            box(row.row, row.width, row.color);
        }
    }
}
