#include "fixture.h"

CSS_TEST(env1) {
    CssPage page;
    page.resize(400, 340);

    auto box = [&](int row, int expected, COLORREF color) {
        const int y = row * 10 + 5;
        CHECK(expected > 1 && expected < 400);
        if (page.pixel(expected - 1, y) != color || page.pixel(expected, y) == color) {
            int actual = 0;
            while (actual < 400 && page.pixel(actual, y) == color) ++actual;
            std::fprintf(stderr, "env row %d: expected %dpx, painted %dpx\n", row, expected, actual);
        }
        CHECK(page.pixel(expected - 1, y) == color);
        CHECK(page.pixel(expected, y) != color);
    };
    auto no_box = [&](int row, COLORREF color) {
        const int y = row * 10 + 5;
        for(int x = 0; x < 60; ++x)
            CHECK(page.pixel(x, y) != color);
    };
    auto first_x = [&](int row, COLORREF color) {
        const int y = row * 10 + 5;
        for(int x = 0; x < 100; ++x)
            if(page.pixel(x, y) == color)
                return x;
        return -1;
    };

    const std::string deep = [&] {
        std::string s = "18px";
        for(int i = 0; i < 24; ++i)
            s = "env(--Deep, " + s + ")";
        return s;
    }();

    const std::string html =
        "<style>body{margin:0}div{height:10px;background:rgb(255,255,255)}"
        "span{display:block;width:1px;height:10px;background:rgb(0,0,255)}</style>"
        "<div style=\"width:40px;width:env(safe-area-inset-top);background:rgb(255,0,0)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-top,12px);background:rgb(0,255,0)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-right);background:rgb(0,0,255)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-right,12px);background:rgb(255,0,255)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-bottom);background:rgb(0,255,255)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-bottom,12px);background:rgb(255,255,0)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-left);background:rgb(0,0,128)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-left,12px);background:rgb(128,128,0)\"></div>"
        "<div style=\"width:40px;width:env(--Missing,10px);background:rgb(255,128,0)\"></div>"
        "<div style=\"width:40px;width:calc(env(--Missing,12px) + 8px);background:rgb(128,0,128)\"></div>"
        "<div style=\"width:40px;width:calc(20px + env(safe-area-inset-top,12px));background:rgb(0,128,128)\"></div>"
        "<div style=\"width:40px;width:env();background:rgb(192,0,0)\"></div>"
        "<div style=\"width:40px;width:env(--Missing);background:rgb(0,192,0)\"></div>"
        "<div style=\"width:40px;width:env(--Missing,bogus);background:rgb(192,192,0)\"></div>"
        "<div style=\"width:40px;width:env(,12px);background:rgb(0,192,192)\"></div>"
        "<div style=\"width:40px;width:env(safe-area-inset-top 12px);background:rgb(128,64,0)\"></div>"
        "<div style=\"width:40px;width:env(--MyInset,14px);background:rgb(64,0,128)\"></div>"
        "<div style=\"width:40px;width:env(--A,env(--B,16px));background:rgb(192,0,192)\"></div>"
        "<div style=\"width:40px;width:" + deep + ";background:rgb(0,192,64)\"></div>"
        "<div style=\"padding-left:env(safe-area-inset-left,12px);background:rgb(255,200,0)\"><span></span></div>"
        "<div style=\"padding-left:env(--Missing,10px);background:rgb(200,255,0)\"><span></span></div>";
    CHECK(page.load(html));
    page.paint();

    no_box(0, RGB(255, 0, 0));
    no_box(1, RGB(0, 255, 0));
    no_box(2, RGB(0, 0, 255));
    no_box(3, RGB(255, 0, 255));
    no_box(4, RGB(0, 255, 255));
    no_box(5, RGB(255, 255, 0));
    no_box(6, RGB(0, 0, 128));
    no_box(7, RGB(128, 128, 0));
    box(8, 10, RGB(255, 128, 0));
    box(9, 20, RGB(128, 0, 128));
    box(10, 20, RGB(0, 128, 128));
    box(11, 40, RGB(192, 0, 0));
    box(12, 40, RGB(0, 192, 0));
    box(13, 40, RGB(192, 192, 0));
    box(14, 40, RGB(0, 192, 192));
    box(15, 40, RGB(128, 64, 0));
    box(16, 14, RGB(64, 0, 128));
    box(17, 16, RGB(192, 0, 192));
    // Bounded nesting: a deep chain either resolves completely or is rejected, never hangs.
    const COLORREF deep_color = RGB(0, 192, 64);
    CHECK((page.pixel(17, 185) == deep_color && page.pixel(18, 185) != deep_color) ||
          (page.pixel(39, 185) == deep_color && page.pixel(40, 185) != deep_color));
    CHECK(first_x(19, RGB(0, 0, 255)) == 0);
    CHECK(first_x(20, RGB(0, 0, 255)) == 10);

    const auto query = css_script(R"JS(
        const s = document.body.style;
        s.width = 'calc(8px + env(safe-area-inset-top))';
        document.title = [CSS.supports('width', 'env(safe-area-inset-top, 12px)'),
                          CSS.supports('width', 'env(unknown 1 2, 18px)'),
                          CSS.supports('width', 'env(unknown 2px, 18px)'),
                          CSS.supports('width', 'env(unknown -1, 18px)'),
                          CSS.supports('width', 'env(initial, 18px)'), s.width].join('/');
    )JS");
    CHECK(query.title == "true/true/false/false/false/calc(8px + env(safe-area-inset-top))");

    page.load("<style>body{margin:0}div{height:10px;width:40px;background:red}"
              "#a{width:env(safe-area-inset-top 12px,20px)}#b{width:env(SAFE-AREA-INSET-TOP,23px)}"
              "#c{width:env(unknown 1 2,28px)}</style><div id=a></div><div id=b></div><div id=c></div>");
    page.paint();
    box(0, 40, RGB(255, 0, 0));
    box(1, 23, RGB(255, 0, 0));
    box(2, 28, RGB(255, 0, 0));
}
