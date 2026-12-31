#include "fixture.h"

namespace {
struct WidthCase {
    const char* expression;
    int width;
};

void check_widths(const std::vector<WidthCase>& cases) {
    CssPage page;
    page.resize(400, 320);
    std::string html = "<style>body{margin:0}div{height:8px;background:red;width:3px}</style>";
    for (const auto& value : cases) {
        const std::string expression = value.expression;
        if (!sbl::supports_property("width", &expression)) std::fprintf(stderr, "rejected %s\n", value.expression);
        CHECK(sbl::supports_property("width", &expression));
        CHECK(sbl::supports_property("padding", &expression));
        html += "<div style='width:" + expression + "'></div>";
    }
    page.load(html);
    page.paint();
    int y = 4;
    for (const auto& value : cases) {
        int width = 0;
        while (width < 400 && page.pixel(width, y) == RGB(255, 0, 0)) ++width;
        if (width != value.width) std::fprintf(stderr, "%s expected %d pixels, found %d\n", value.expression, value.width, width);
        CHECK(width == value.width);
        y += 8;
    }
}
}

CSS_TEST(advanced_values) {
    check_widths({
        {"round(17px, 4px)", 16}, {"round(nearest, 18px, 4px)", 20},
        {"round(up, 17px, 4px)", 20}, {"round(down, 17px, 4px)", 16},
        {"calc(30px + round(to-zero, -17px, 4px))", 14},
        {"calc(30px + round(nearest, -18px, 4px))", 14},
        {"calc(10px * round(1.6))", 20}, {"round(5%, 12px)", 24},
        {"mod(-18px, 5px)", 2}, {"calc(8px + mod(18px, -5px))", 6},
        {"calc(8px + rem(-18px, 5px))", 5}, {"rem(18px, -5px)", 3},
        {"calc(80px * sin(30deg))", 40}, {"calc(80px * cos(0.5turn) + 100px)", 20},
        {"calc(30px * tan(50grad))", 30}, {"calc(25px * sin(pi / 2))", 25},
        {"calc(40px * cos(0rad))", 40}, {"calc(120px * sin(asin(0.25)))", 30},
        {"calc(50px * cos(acos(0.6)))", 30}, {"calc(20px * tan(atan(2)))", 40},
        {"calc(50px * sin(atan2(3em, 4em)))", 30}, {"calc(20px * tan(atan2(90deg, 0.25turn)))", 20},
        {"calc(60px * pow(1.5, -1))", 40}, {"calc(10px * sqrt(16))", 40},
        {"hypot(3px, 4px, 12px)", 13}, {"hypot(-14px)", 14},
        {"calc(10px * log(16, 2))", 40}, {"calc(20px * log(exp(2)))", 40},
        {"calc(20px * sign(5%))", 20}, {"calc(30px + 10px * sign(-3em))", 20},
        {"calc(120px * progress(90deg, 0turn, 200grad))", 60},
        {"calc(30px * sin(atan(infinity)))", 30}, {"calc(50px + 30px * sin(atan(-infinity)))", 20},
        {"calc(25px * sin(atan(NaN)))", 0}, {"calc(30px * sqrt(-1))", 0},
        {"calc(20px * (90deg / .25turn))", 20}, {"calc(40px * sign(1s - 50ms))", 40},
        {"calc(10px * (192dpi / 1dppx))", 20},
    });
    check_widths({
        {"calc-mix(.25, 100px, 50%)", 125}, {"calc-mix(50%, 10% + 20px, 2 * 50px)", 80},
        {"calc(100px * media-progress(width, 200px, 600px))", 50},
        {"calc(100px * media-progress(height, 300px, 400px))", 20},
        {"calc(100px * media-progress(resolution, 48dpi, 1.5dppx))", 50},
        {"calc(80px * container-progress(width, 200px, 600px))", 40},
    });
    for (const std::string value : {"round(5px)", "round(left, 7px, 2px)", "round(1px, 2px, 3px)",
            "round(1px, 2)", "mod(20px, 10deg)", "rem(20px)", "calc(5px * sin(10px))",
            "calc(5px * asin(2deg))", "sin(3)", "calc(1px * atan(1))", "calc(1px + 45deg)",
            "calc(10px * atan2(1px, 1))", "hypot(1px, 2s)", "hypot()", "sqrt(5px)",
            "calc(20px * log(3, 2, 1))", "calc(20px * exp(1, 2))", "calc(1px * pow(2,))",
            "calc(20px * sign(1px, 2px))", "calc(20px * progress(1deg, 2px, 3deg))",
            "calc(1px * media-progress(color, 10px, 20px))", "calc(1px * media-progress(width, 1, 2))",
            "calc-mix(2px, 30px, 50px)", "calc-mix(50%, 10deg, 20px)"}) {
        if (sbl::supports_property("width", &value)) std::fprintf(stderr, "accepted %s\n", value.c_str());
        CHECK(!sbl::supports_property("width", &value));
    }
    CssPage page;
    page.load("<style>body{margin:0}div{background:red;height:8px;width:22px;width:round(1px, 1s);"
              "width:calc(1px * sin(1em));width:hypot(1px, 4deg)}</style><div></div>");
    page.paint();
    CHECK(page.pixel(21, 3) == RGB(255, 0, 0));
    CHECK(page.pixel(22, 3) != RGB(255, 0, 0));

    check_widths({{"25cqw", 100}, {"25cqh", 80}, {"25cqi", 100}, {"25cqb", 80},
                  {"25cqmin", 80}, {"25cqmax", 100}, {"calc(4cqw + 5cqh)", 32}});
    const std::string invalid_unit = "1cqwidth";
    CHECK(!sbl::supports_property("width", &invalid_unit));

    auto red_width = [&](int row, int x = 0) {
        int width = 0;
        while (width < 300 && page.pixel(x + width, 4 + row * 8) == RGB(255, 0, 0)) ++width;
        return width;
    };
    page.resize(400, 300);
    page.load("<style>body{margin:0}div{height:8px;background:red}"
              "#outer{container-type:size;width:75%;height:160px}"
              "#inner{container-type:inline-size;width:50%}"
              "#pad{container-type:size;width:140px;padding:0 10px;box-sizing:border-box}"
              "</style><section id=outer><div style='width:50cqw'></div><section id=inner>"
              "<div style='width:50cqi'></div><div style='width:50cqb'></div>"
              "<div style='width:50cqmin'></div><div style='width:50cqmax'></div>"
              "<div style='width:calc(100px * container-progress(width, 100px, 200px))'></div>"
              "</section><section id=pad><div style='width:50cqw'></div></section></section>");
    page.paint();
    CHECK(red_width(0) == 150);
    CHECK(red_width(1) == 75);
    CHECK(red_width(2) == 80);
    CHECK(red_width(3) == 75);
    CHECK(red_width(4) == 80);
    CHECK(red_width(5) == 50);
    CHECK(red_width(6, 10) == 60);
    page.resize(480, 300);
    page.paint();
    CHECK(red_width(0) == 180);
    CHECK(red_width(1) == 90);
    CHECK(red_width(2) == 80);
    CHECK(red_width(3) == 80);
    CHECK(red_width(4) == 90);
    CHECK(red_width(5) == 80);

    // Use the same face at two sizes to avoid relying on installed font metrics.
    page.load("<style>html{font:32px Arial}body{margin:0}div{height:8px;background:red}"
              "section{font-size:16px}</style>"
              "<div style='width:2ex'></div><div style='width:2cap'></div>"
              "<div style='width:2ch'></div><div style='width:2ic'></div>"
              "<section><div style='width:2rex'></div><div style='width:2rcap'></div>"
              "<div style='width:2rch'></div><div style='width:2ric'></div>"
              "<div style='width:2ex'></div><div style='width:2cap'></div>"
              "<div style='width:2ch'></div><div style='width:2ic'></div>"
              "<div style='width:1em;font-size:2rcap'></div>"
              "<div style='width:1em;font-size:2ch'></div></section>");
    page.paint();
    for (int i = 0; i < 4; ++i) {
        CHECK(red_width(i) == red_width(i + 4));
        CHECK(red_width(i) > red_width(i + 8));
        CHECK(red_width(i + 8) > 0);
    }
    CHECK(red_width(12) == red_width(1));
    CHECK(red_width(13) == red_width(10));
}
