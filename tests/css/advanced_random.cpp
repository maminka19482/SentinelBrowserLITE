#include "fixture.h"

CSS_TEST(advanced_random) {
    const auto accepts = [](const std::string& property, const std::string& value) {
        return sbl::supports_property(property, &value);
    };
    for (const auto* css : {"random(2em, 10%)", "random(auto, 2px, 90px)", "random(--size, 3px, 20px)",
                            "random(element-shared, 3px, 20px)", "random(auto element-shared, 3px, 20px)",
                            "random(--size element-shared, 3px, 20px)", "random(fixed 0.5, 0px, 1em, 3px)",
                            "random(1em + 2em, (3em + 4em) / 2, 0.2em + 0.3em)",
                            "random(--len element-scoped property-index-scoped, 2px, 3px)",
                            "random-item(--len; 5px; 2em; 20%)", "random-item(element-scoped, 5px, 1em, 5%)"}) {
        if (!accepts("width", css)) std::fprintf(stderr, "rejected %s\n", css);
        CHECK(accepts("width", css));
    }
    for (const auto* css : {"random()", "random(3px)", "random(1deg, 2px)", "random(3px, 2em, 1)",
                            "random(fixed -0.2, 3px, 2em)", "random(fixed 1.1, 3px, 2em)",
                            "random(fixed, 1px, 2px)", "random(--x --y, 1px, 2px)",
                            "random(auto element-scoped, 1px, 2px)", "random(3px, 4px, 5px, 6px)",
                            "random(2, 4)", "random-item()", "random-item(bad, 3px)", "random-item(--x)",
                            "random-item(fixed 2, 3px)", "random-item(--x, !important)"}) {
        if (accepts("width", css)) std::fprintf(stderr, "accepted %s\n", css);
        CHECK(!accepts("width", css));
    }
    CHECK(accepts("background-image", "linear-gradient(random(0deg, 1turn),red,blue)"));
    CHECK(!accepts("background-image", "linear-gradient(random(0deg, 1px),red,blue)"));

    CssPage page;
    page.resize(400, 320);
    page.load("<style>body{margin:0}div{height:8px;width:4px;background:red;font-size:20px}"
              ".named{width:random(--name, 10px, 100px, 10px)}"
              ".shared{width:random(property-scoped, 10px, 100px, 10px)}"
              "@media(width > 450px){body{color:orange}}</style>"
              "<div style='width:random(fixed .25,20px,100px)'></div>"
              "<div style='width:random(fixed .5,0px,100px,50px)'></div>"
              "<div style='width:random(fixed 1,10px,80px,30px)'></div>"
              "<div style='width:random(fixed 1,0px,100px,33.333px)'></div>"
              "<div style='width:random(fixed .5,1em,50%)'></div>"
              "<div style='width:random(fixed .7,30px,10px)'></div>"
              "<div style='width:random(fixed .5,2px,20px,-1px)'></div>"
              "<div style='width:calc(60px * sin(random(fixed .5,0deg,0.5turn)))'></div>"
              "<div style='width:random-item(fixed .5; 4px; 23px; 31px)'></div>"
              "<div style='width:random-item(fixed 1, 4px, {32px})'></div>"
              "<div style='width:calc(5px + random-item(fixed 0,12px,var(--missing)))'></div>"
              "<div style='--k:fixed .8;width:random-item(var(--k),1px,38px)'></div>"
              "<div style='width:20px;background:random-item(fixed 1,blue,red)'></div>"
              "<div style='width:21px;background-image:random-item(fixed .5; linear-gradient(blue,blue);"
              "linear-gradient(red,red))'></div>"
              "<div style='width:16px;width:random(2px,1s)'></div>"
              "<div class=named></div><div class=named></div><div class=shared></div><div class=shared></div>"
              "<div style='--w:random(--name,10px,100px,10px);width:var(--w)'></div>"
              "<div style='width:random-item(--name,10px,20px,30px,40px,50px,60px,70px,80px,90px,100px)'></div>");
    const auto width = [&](int row) {
        int x = 0;
        while (x < 400 && page.pixel(x, row * 8 + 4) == RGB(255, 0, 0)) ++x;
        return x;
    };
    page.paint();
    int row = 0;
    for (int expected : {40, 50, 70, 100, 110, 30, 11, 60, 23, 32, 17, 38, 20, 21, 16}) {
        if (width(row) != expected) std::fprintf(stderr, "row %d expected %d, got %d\n", row, expected, width(row));
        CHECK(width(row) == expected);
        ++row;
    }
    const int named = width(15), shared = width(17);
    CHECK(named >= 10 && named <= 100 && named % 10 == 0);
    CHECK(shared >= 10 && shared <= 100 && shared % 10 == 0);
    CHECK(width(16) == named && width(18) == shared && width(19) == named && width(20) == named);
    page.resize(480, 320);
    page.paint();
    CHECK(width(4) == 130);
    CHECK(width(15) == named && width(17) == shared);
}
