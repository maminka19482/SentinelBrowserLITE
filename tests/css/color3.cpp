#include "fixture.h"
namespace {
constexpr COLORREF backdrop = RGB(0x33, 0x66, 0x99);
COLORREF render(const std::string& css, const std::string& base = "#336699") {
    CssPage page;
    page.load("<style>body{margin:0}</style><div style='width:60px;height:60px;background:" + base + "'>" + css + "</div>");
    page.paint();
    return page.pixel(10, 10);
}
COLORREF overlay(const std::string& value, const std::string& base = "#336699") {
    return render("<div style='width:40px;height:40px;background-color:" + value + "'></div>", base);
}
void expect_color(const std::string& value, COLORREF expected, const std::string& base = "#336699") {
    const auto actual = overlay(value, base);
    if(actual != expected) std::printf("  %s: expected %06lx, got %06lx\n", value.c_str(), expected, actual);
    CHECK(actual == expected);
    std::string v(value);
    CHECK(sbl::supports_property("color", &v));
}
void expect_invalid(const std::string& value) {
    const auto actual = overlay(value);
    if(actual != backdrop) std::printf("  invalid %s: expected %06lx, got %06lx\n", value.c_str(), backdrop, actual);
    CHECK(actual == backdrop);
    std::string v(value);
    CHECK(!sbl::supports_property("color", &v));
}
}
CSS_TEST(color3) {
    expect_color("rgb(255,0,0)", RGB(255, 0, 0), "#FFFFFF");
    expect_color("rgb(100%,0%,0%)", RGB(255, 0, 0), "#FFFFFF");
    expect_color("rgba(0,0,0,.5)", RGB(127, 127, 127), "#FFFFFF");
    expect_color("rgba(0,255,0,.25)", RGB(38, 140, 115));
    expect_color("rgb(255,0,0,.5)", RGB(153, 51, 76));
    expect_color("rgba(100%,0%,0%,50%)", RGB(153, 51, 76));
    expect_color("rgb(300,-20,0)", RGB(255, 0, 0), "#FFFFFF");
    expect_color("rgba(0,0,0,2)", RGB(0, 0, 0), "#FFFFFF");
    expect_color("rgba(0,0,0,-1)", backdrop);
    expect_color("hsl(120,100%,50%)", RGB(0, 255, 0), "#FFFFFF");
    expect_color("hsl(0.5turn,100%,50%)", RGB(0, 255, 255), "#FFFFFF");
    expect_color("hsl(480,100%,50%)", RGB(0, 255, 0), "#FFFFFF");
    expect_color("hsl(-120,100%,50%)", RGB(0, 0, 255), "#FFFFFF");
    expect_color("hsla(480,100%,50%,.5)", RGB(25, 179, 76));
    expect_color("hsl(0,100%,50%,.5)", RGB(153, 51, 76));
    expect_color("hsla(240,100%,50%,.5)", RGB(25, 51, 204));
    expect_color("hsla(240,100%,50%,0)", backdrop);
    expect_color("hsl(120,-20%,50%)", RGB(128, 128, 128), "#FFFFFF");
    expect_color("hsl(0,100%,150%)", RGB(255, 255, 255), "#FFFFFF");
    expect_color("transparent", backdrop);
    expect_color("currentColor", RGB(0, 0, 0));
    CHECK(render("<div style='width:40px;height:40px;color:rgb(0,128,255);background-color:currentColor'></div>") == RGB(0, 128, 255));
    expect_invalid("rgb(255,50%,0)");
    expect_invalid("rgba(255,0%,0,.5)");
    expect_invalid("hsl(120,50,50%)");
    expect_invalid("hsla(120,50%,50,.5)");
    expect_invalid("rgb(1e100,0,0)");
    expect_invalid("rgba(0,0,0,1e100)");
    expect_invalid("hsl(1e100,50%,50%)");
    expect_invalid("hsl(1e37turn,100%,50%)");
    expect_invalid("hsl(1e309,50%,50%)");
    expect_invalid("hsla(0,100%,50%,1e100)");
}
