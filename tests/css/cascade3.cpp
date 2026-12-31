#include "fixture.h"
#include <initializer_list>
#include <string>

namespace {
constexpr COLORREF red   = RGB(255, 0, 0);
constexpr COLORREF green = RGB(0, 255, 0);
constexpr COLORREF blue  = RGB(0, 0, 255);
constexpr COLORREF black = RGB(0, 0, 0);

struct Box {
    int left = -1, top = -1, right = -1, bottom = -1;
    bool operator==(const Box&) const = default;
};

Box scan(CssPage& page, COLORREF color, int w, int h)
{
    Box box;
    for(int y = 0; y < h; ++y)
    {
        for(int x = 0; x < w; ++x)
        {
            if(page.pixel(x, y) == color)
            {
                if(box.left < 0 || x < box.left) box.left = x;
                if(box.top < 0 || y < box.top) box.top = y;
                if(x > box.right) box.right = x;
                if(y > box.bottom) box.bottom = y;
            }
        }
    }
    CHECK(box.left >= 0);
    return box;
}

// The child's background:currentColor resolves to its computed `color`; sampling it
// observes color inheritance without anti-aliased text pixels.
COLORREF computed_color(const std::string& parent_css, const std::string& child_css)
{
    CssPage page;
    page.resize(200, 60);
    CHECK(page.load("<style>body{margin:0}#p{height:20px;" + parent_css + "}"
                    "#c{width:200px;height:20px;" + child_css +
                    ";display:block!important;width:200px!important;height:20px!important;background-color:currentColor!important}</style>"
                    "<div id=p><div id=c></div></div>"));
    page.paint();
    return page.pixel(10, 10);
}

int text_right(const std::string& parent_css, const std::string& child_css)
{
    CssPage page;
    page.resize(400, 60);
    CHECK(page.load("<style>body{margin:0;color:" + std::string("black") + "}#p{height:40px;" + parent_css + "}"
                    "#c{color:black;" + child_css + "}</style><div id=p><div id=c>WWWWWWWWWW</div></div>"));
    page.paint();
    return scan(page, black, 400, 60).right;
}

int box_width(const std::string& parent_css, const std::string& child_css)
{
    CssPage page;
    page.resize(300, 40);
    CHECK(page.load("<style>body{margin:0}#p{width:200px;" + parent_css + "}"
                    "#c{" + child_css + ";display:block!important;height:10px!important;background:red!important}</style>"
                    "<div id=p><div id=c></div></div>"));
    page.paint();
    const auto rect = scan(page, red, 300, 40);
    return rect.right - rect.left + 1;
}

COLORREF child_pixel(const std::string& parent_css, const std::string& child_css)
{
    CssPage page;
    page.resize(200, 60);
    CHECK(page.load("<style>body{margin:0}#p{width:200px;height:20px;" + parent_css + "}"
                    "#c{width:20px;height:20px;" + child_css + "}</style>"
                    "<div id=p><div id=c></div></div>"));
    page.paint();
    return page.pixel(10, 10);
}

Box all_direction_box(const std::string& direction_css, const std::string& all_css)
{
    CssPage page;
    page.resize(300, 60);
    CHECK(page.load("<style>body{margin:0}#p{width:200px;height:40px;" + direction_css + "}"
                    "#c{width:200px;height:40px;" + all_css + ";display:block;text-align:start}"
                    "#i{display:inline-block;width:30px;height:20px;background:red;vertical-align:top}</style>"
                    "<div id=p><div id=c><span id=i></span></div></div>"));
    page.paint();
    return scan(page, red, 300, 60);
}
} // namespace

CSS_TEST(cascade3)
{
    const auto normal_w = text_right("", "font-weight:normal");
    const auto bold_w   = text_right("", "font-weight:bold");
    CHECK(bold_w > normal_w);

    // `unset` on inherited properties computes to inherit; `initial` does not.
    CHECK(computed_color("color:red", "color:unset") == red);
    CHECK(computed_color("color:red", "color:initial") == black);
    CHECK(computed_color("color:red", "color:blue;color:unset") == red);
    CHECK(computed_color("color:red", "color:blue!important;color:unset") == blue);
    CHECK(computed_color("color:red", "color:unset!important;color:blue") == red);
    CHECK(computed_color("color:red", "color:blue;color:initial") == black);
    CHECK(computed_color("color:red", "color:blue!important;color:initial") == blue);
    CHECK(computed_color("color:red", "color:initial!important;color:blue") == black);
    CHECK(computed_color("", "color:unset") == black);

    CHECK(text_right("font-weight:bold", "font-weight:unset") == bold_w);
    CHECK(text_right("font-weight:bold", "font-weight:initial") == normal_w);
    CHECK(text_right("font-weight:normal", "font-weight:bold!important;font-weight:unset") == bold_w);
    CHECK(text_right("font-weight:normal", "font-weight:unset!important;font-weight:bold") == normal_w);
    CHECK(text_right("font-weight:normal", "font-weight:bold;color:unset") == bold_w);

    // `unset` and `initial` on non-inherited properties compute to the initial value.
    CHECK(box_width("width:100px", "width:40px;width:unset") == 100);
    CHECK(box_width("width:100px", "width:40px;width:initial") == 100);
    CHECK(box_width("", "width:unset!important;width:40px") == 200);
    CHECK(box_width("", "width:40px!important;width:unset") == 40);
    CHECK(box_width("", "width:initial!important;width:40px") == 200);
    CHECK(box_width("", "width:40px!important;width:initial") == 40);

    const std::string blue_image = "linear-gradient(rgb(0,0,255),rgb(0,0,255))";
    const std::string red_image  = "linear-gradient(rgb(255,0,0),rgb(255,0,0))";
    CHECK(child_pixel("background:" + blue_image,
                      "background-color:lime;background-image:" + red_image + ";background-image:unset") == green);
    CHECK(child_pixel("background:" + blue_image,
                      "background-color:lime;background-image:" + red_image + ";background-image:initial") == green);
    CHECK(child_pixel("background:" + blue_image, "background:lime;background:unset") == blue);
    CHECK(child_pixel("background:" + blue_image, "background:lime;background:initial") == blue);
    CHECK(child_pixel("background:" + blue_image, "background:lime!important;background:unset") == green);
    CHECK(child_pixel("background:" + blue_image, "background:unset!important;background:lime") == blue);

    // Shorthand resets participate in the cascade.
    CHECK(text_right("font-weight:bold", "font:unset") == bold_w);
    CHECK(text_right("font-weight:bold", "font:initial") == normal_w);
    CHECK(box_width("", "margin:20px 0 0 0;margin:unset") == 200);
    CHECK(child_pixel("background:" + blue_image, "background:" + red_image + ";background:unset") == blue);

    // `all:unset` resets inherited properties to inherit and all others to their initial values,
    // while preserving direction and custom properties.
    CHECK(computed_color("color:red;font-weight:bold", "color:blue;all:unset") == red);
    CHECK(computed_color("color:red;font-weight:bold", "color:blue!important;all:unset") == blue);
    CHECK(computed_color("color:red;font-weight:bold", "all:unset!important;color:blue") == red);
    CHECK(text_right("font-weight:bold", "font-weight:normal;all:unset") == bold_w);
    CHECK(box_width("", "width:40px;all:unset") == 200);
    CHECK(box_width("", "width:40px!important;all:unset") == 40);
    CHECK(box_width("", "all:unset!important;width:40px") == 200);
    CHECK(box_width("direction:rtl;--w:70px", "--x:70px;all:unset;width:var(--x)") == 70);
    CHECK(box_width("", "all:unset;width:40px") == 40);
    CHECK(child_pixel("background:" + blue_image, "background:" + red_image + ";all:unset") == blue);
    CHECK(box_width("--x:70px", "all:unset;width:var(--x,20px)") == 70);
    CHECK(all_direction_box("direction:rtl", "all:unset") == (Box{170, 0, 199, 19}));
    CHECK(all_direction_box("direction:ltr", "all:unset") == (Box{0, 0, 29, 19}));

    // `all:initial` resets inherited properties to their initial values as well;
    // direction and custom properties still survive.
    CHECK(computed_color("color:red;font-weight:bold", "color:blue;all:initial") == black);
    CHECK(computed_color("color:red;font-weight:bold", "color:blue!important;all:initial") == blue);
    CHECK(computed_color("color:red;font-weight:bold", "all:initial!important;color:blue") == black);
    CHECK(text_right("font-weight:bold", "font-weight:bold;all:initial") == normal_w);
    CHECK(box_width("", "width:40px;all:initial") == 200);
    CHECK(box_width("", "width:40px!important;all:initial") == 40);
    CHECK(box_width("", "all:initial!important;width:40px") == 200);
    CHECK(box_width("direction:rtl;--w:70px", "--x:70px;all:initial;width:var(--x)") == 70);
    CHECK(child_pixel("background:" + blue_image, "background:" + red_image + ";all:initial") == blue);
    CHECK(box_width("--x:70px", "all:initial;width:var(--x,20px)") == 70);
    CHECK(all_direction_box("direction:rtl", "all:initial") == (Box{170, 0, 199, 19}));

    // Custom-property keywords and invalid `all` values.
    CHECK(box_width("", "--x:55px;--x:initial;width:var(--x,20px)") == 20);
    CHECK(box_width("--x:55px", "--x:unset;width:var(--x,20px)") == 55);
    CHECK(box_width("", "width:40px;all:red") == 40);
    CHECK(box_width("", "width:40px;all:unset unset") == 40);
}
