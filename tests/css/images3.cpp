#include "fixture.h"
#include <string>

namespace {

constexpr COLORREF kRed   = RGB(255, 0, 0);
constexpr COLORREF kLime  = RGB(0, 255, 0);

template <class Fn>
void with_gradient(const std::string& value, Fn&& fn)
{
    CssPage page;
    page.load("<style>body{margin:0}</style>"
              "<div style='width:100px;height:60px;background-color:lime;background-image:" + value + "'></div>");
    page.paint();
    fn(page);
}

void expect_solid(const std::string& value, COLORREF expected)
{
    with_gradient(value, [&](const CssPage& page) {
        CHECK(page.pixel(1, 1) == expected);
        CHECK(page.pixel(50, 30) == expected);
        CHECK(page.pixel(98, 58) == expected);
    });
}

void expect_fallback(const std::string& value)
{
    expect_solid(value, kLime);
}

} // namespace

CSS_TEST(images3)
{
    // Single color stop, with and without position, across all four gradient functions.
    expect_solid("linear-gradient(red)", kRed);
    expect_solid("linear-gradient(red 0)", kRed);
    expect_solid("linear-gradient(red 50px)", kRed);
    expect_solid("linear-gradient(0, red)", kRed);
    expect_solid("radial-gradient(red)", kRed);
    expect_solid("radial-gradient(red 0)", kRed);
    expect_solid("radial-gradient(red 50px)", kRed);
    expect_solid("radial-gradient(20px, red)", kRed);
    expect_solid("radial-gradient(50% 60%, red)", kRed);
    expect_solid("radial-gradient(circle, red)", kRed);
    expect_solid("radial-gradient(circle closest-corner, red)", kRed);
    expect_solid("repeating-linear-gradient(red)", kRed);
    expect_solid("repeating-radial-gradient(red)", kRed);
    expect_solid("repeating-linear-gradient(red 50%)", kRed);
    expect_solid("repeating-radial-gradient(red 50%)", kRed);

    // A single double-position stop is still a solid color, regardless of period.
    expect_solid("repeating-linear-gradient(red 50% 50%)", kRed);
    expect_solid("repeating-radial-gradient(red 150% 150%)", kRed);
    expect_solid("repeating-linear-gradient(red 75% 15%)", kRed);

    // Two-stop and multi-stop gradients keep their painted output and hints.
    with_gradient("linear-gradient(white, black)", [](const CssPage& page) {
        const auto top = page.pixel(10, 2), bottom = page.pixel(10, 57);
        CHECK(GetRValue(top) > 200 && GetRValue(bottom) < 30);
        CHECK(GetRValue(top) > GetRValue(bottom));
    });
    with_gradient("linear-gradient(to right, white, black)", [](const CssPage& page) {
        const auto left = page.pixel(2, 30), right = page.pixel(97, 30);
        CHECK(GetRValue(left) > 200 && GetRValue(right) < 30);
    });
    with_gradient("radial-gradient(circle closest-corner, white, black)", [](const CssPage& page) {
        const auto center = page.pixel(50, 30), corner = page.pixel(99, 59);
        CHECK(GetRValue(center) > 200 && GetRValue(corner) < 30);
    });
    with_gradient("linear-gradient(red, #f06, blue)", [](const CssPage& page) {
        const auto top = page.pixel(10, 2), mid = page.pixel(10, 30), bottom = page.pixel(10, 57);
        CHECK(GetRValue(top) > 200 && GetBValue(top) < 60);
        CHECK(GetRValue(mid) > 200 && GetBValue(mid) > 60 && GetBValue(mid) < 160);
        CHECK(GetBValue(bottom) > 200 && GetRValue(bottom) < 60);
    });
    with_gradient("linear-gradient(red 0%, 50%, blue 100%)", [](const CssPage& page) {
        const auto top = page.pixel(10, 2), mid = page.pixel(10, 30), bottom = page.pixel(10, 57);
        CHECK(GetRValue(top) > 200 && GetBValue(top) < 60);
        CHECK(GetRValue(mid) > 80 && GetRValue(mid) < 180 && GetBValue(mid) > 80 && GetBValue(mid) < 180);
        CHECK(GetBValue(bottom) > 200 && GetRValue(bottom) < 60);
    });
    with_gradient("repeating-linear-gradient(red 0%, blue 50%)", [](const CssPage& page) {
        const auto top = page.pixel(10, 2), mid = page.pixel(10, 30), bottom = page.pixel(10, 57);
        CHECK(GetRValue(top) > 200 && GetBValue(top) < 60);
        CHECK(GetRValue(mid) > 200 && GetBValue(mid) < 60);
        CHECK(GetBValue(bottom) > 150 && GetRValue(bottom) < 100);
    });
    with_gradient("radial-gradient(white, black)", [](const CssPage& page) {
        CHECK(GetRValue(page.pixel(50, 30)) > 200);
        CHECK(GetRValue(page.pixel(99, 59)) < 30);
    });

    // Missing stops, orphan hints and empty comma items keep the fallback.
    expect_fallback("linear-gradient()");
    expect_fallback("linear-gradient(45deg)");
    expect_fallback("linear-gradient(,red)");
    expect_fallback("linear-gradient(red,)");
    expect_fallback("linear-gradient(to right,)");
    expect_fallback("linear-gradient(, red, blue)");
    expect_fallback("linear-gradient(red,, blue)");
    expect_fallback("linear-gradient(red, blue,)");
    expect_fallback("linear-gradient(red, 50%)");
    expect_fallback("linear-gradient(red, 50%,)");
    expect_fallback("linear-gradient(red, blue, 50%)");
    expect_fallback("linear-gradient(50%, red, blue)");
    expect_fallback("radial-gradient()");
    expect_fallback("radial-gradient(circle,)");
    expect_fallback("radial-gradient(circle,,red,blue)");
    expect_fallback("radial-gradient(red, blue,)");
    expect_fallback("radial-gradient(red, 50%)");
    expect_fallback("repeating-linear-gradient()");
    expect_fallback("repeating-linear-gradient(red, 50%)");
    expect_fallback("repeating-radial-gradient(red,,blue)");
}
