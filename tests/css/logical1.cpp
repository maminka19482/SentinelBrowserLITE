#include "fixture.h"

#include <string>

namespace {
constexpr COLORREF red = RGB(255, 0, 0);
constexpr COLORREF blue = RGB(0, 0, 255);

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

struct Pair {
    Box floated;
    Box after;
    bool operator==(const Pair&) const = default;
};

Pair render_float(const std::string& body_css, const std::string& container_css, const std::string& float_css,
                  const std::string& after_css = "", int float_w = 60, int float_h = 40, int after_w = 30,
                  int after_h = 20)
{
    CssPage page;
    // Keep each test block at the left edge of the space remaining beside
    // the float, so direction affects only the logical float/clear mapping.
    page.resize(300, 160);
    const std::string html = "<style>body{margin:0;" + body_css + "}"
                             "#c{width:200px;margin-right:auto;" + container_css + "}"
                             "#f{width:" + std::to_string(float_w) + "px;height:" + std::to_string(float_h) +
                             "px;background:red;" + float_css + "}"
                             "#a{overflow:hidden;margin-right:auto;width:" + std::to_string(after_w) + "px;height:" +
                             std::to_string(after_h) + "px;background:blue;" + after_css + "}</style>"
                             "<div id=c><div id=f></div><div id=a></div></div>";
    CHECK(page.load(html));
    page.paint();
    return {scan(page, red, 300, 160), scan(page, blue, 300, 160)};
}

Box render_text_align(const std::string& body_css, const std::string& container_css)
{
    CssPage page;
    page.resize(300, 100);
    const std::string html = "<style>body{margin:0;" + body_css + "}"
                             "#c{width:200px;margin-right:auto;background:white;" + container_css + "}"
                             "#i{display:inline-block;width:30px;height:20px;background:blue;vertical-align:top}"
                             "</style><div id=c><span id=i></span></div>";
    CHECK(page.load(html));
    page.paint();
    return scan(page, blue, 300, 100);
}
} // namespace

CSS_TEST(logical1)
{
    // float: inline-start / inline-end follow the computed direction.
    const auto ltr_start = render_float("", "", "float:inline-start");
    CHECK(ltr_start == render_float("", "", "float:left"));
    CHECK(ltr_start.floated == (Box{0, 0, 59, 39}));
    CHECK(ltr_start.after == (Box{60, 0, 89, 19}));

    const auto ltr_end = render_float("", "", "float:inline-end");
    CHECK(ltr_end == render_float("", "", "float:right"));
    CHECK(ltr_end.floated == (Box{140, 0, 199, 39}));
    CHECK(ltr_end.after == (Box{0, 0, 29, 19}));

    const auto rtl_start = render_float("direction:rtl", "", "float:inline-start");
    CHECK(rtl_start == render_float("direction:rtl", "", "float:right"));
    CHECK(rtl_start.floated == (Box{140, 0, 199, 39}));
    CHECK(rtl_start.after == (Box{0, 0, 29, 19}));

    const auto rtl_end = render_float("direction:rtl", "", "float:inline-end");
    CHECK(rtl_end == render_float("direction:rtl", "", "float:left"));
    CHECK(rtl_end.floated == (Box{0, 0, 59, 39}));
    CHECK(rtl_end.after == (Box{60, 0, 89, 19}));

    // Inherited direction (from body and from the containing block) applies to logical floats.
    CHECK(render_float("direction:rtl", "", "float:inline-start;direction:ltr") == ltr_start);
    CHECK(render_float("", "direction:rtl", "float:inline-start") == rtl_start);
    CHECK(render_float("", "direction:rtl", "float:inline-end") == rtl_end);
    CHECK(render_float("direction:ltr", "direction:rtl", "float:inline-start") == rtl_start);
    CHECK(render_float("", "direction:rtl", "float:inline-start", "", 80, 30, 30, 20) ==
          render_float("", "direction:rtl", "float:right", "", 80, 30, 30, 20));
    CHECK(render_float("direction:rtl", "", "--f:inline-start;float:var(--f)") == rtl_start);

    // clear: inline-start / inline-end produce asymmetric clearance against physical floats.
    const auto clear_start_ltr = render_float("", "", "float:left;width:80px;height:30px", "clear:inline-start");
    CHECK(clear_start_ltr == render_float("", "", "float:left;width:80px;height:30px", "clear:left"));
    CHECK(clear_start_ltr.floated == (Box{0, 0, 79, 29}));
    CHECK(clear_start_ltr.after == (Box{0, 30, 29, 49}));

    const auto clear_start_rtl = render_float("direction:rtl", "", "float:left;width:80px;height:30px",
                                              "clear:inline-start");
    CHECK(clear_start_rtl == render_float("direction:rtl", "", "float:left;width:80px;height:30px", "clear:right"));
    CHECK(clear_start_rtl.floated == (Box{0, 0, 79, 29}));
    CHECK(clear_start_rtl.after == (Box{80, 0, 109, 19}));

    const auto clear_end_ltr = render_float("", "", "float:right;width:40px;height:70px", "clear:inline-end");
    CHECK(clear_end_ltr == render_float("", "", "float:right;width:40px;height:70px", "clear:right"));
    CHECK(clear_end_ltr.floated == (Box{160, 0, 199, 69}));
    CHECK(clear_end_ltr.after == (Box{0, 70, 29, 89}));

    const auto clear_end_rtl = render_float("", "direction:rtl", "float:right;width:40px;height:70px",
                                            "clear:inline-end");
    CHECK(clear_end_rtl == render_float("", "direction:rtl", "float:right;width:40px;height:70px", "clear:left"));
    CHECK(clear_end_rtl.floated == (Box{160, 0, 199, 69}));
    CHECK(clear_end_rtl.after == (Box{0, 0, 29, 19}));

    // text-align: start / end resolve against the computed direction.
    CHECK(render_text_align("", "text-align:start") == render_text_align("", "text-align:left"));
    CHECK(render_text_align("", "text-align:start") == (Box{0, 0, 29, 19}));
    CHECK(render_text_align("", "text-align:end") == render_text_align("", "text-align:right"));
    CHECK(render_text_align("", "text-align:end") == (Box{170, 0, 199, 19}));
    CHECK(render_text_align("direction:rtl", "text-align:start") ==
          render_text_align("direction:rtl", "text-align:right"));
    CHECK(render_text_align("direction:rtl", "text-align:start") == (Box{170, 0, 199, 19}));
    CHECK(render_text_align("direction:rtl", "text-align:end") ==
          render_text_align("direction:rtl", "text-align:left"));
    CHECK(render_text_align("direction:rtl", "text-align:end") == (Box{0, 0, 29, 19}));
    CHECK(render_text_align("", "direction:rtl;text-align:start") == (Box{170, 0, 199, 19}));
    CHECK(render_text_align("direction:rtl", "--a:end;text-align:var(--a)") == (Box{0, 0, 29, 19}));
    CHECK(render_text_align("text-align:start", "direction:rtl") == (Box{170, 0, 199, 19}));
    CHECK(render_text_align("direction:rtl;text-align:end", "direction:ltr") == (Box{170, 0, 199, 19}));
    CHECK(render_text_align("text-align:left", "direction:rtl") == (Box{0, 0, 29, 19}));

    // Invalid values are discarded; physical values keep working.
    const auto none_float = render_float("", "", "float:none");
    CHECK(none_float.floated == (Box{0, 0, 59, 39}));
    CHECK(none_float.after == (Box{0, 40, 29, 59}));
    CHECK(render_float("", "", "float:inline-start bogus") == none_float);
    CHECK(render_float("", "", "float:inline-startside") == none_float);
    CHECK(render_float("", "", "float:start") == none_float);
    CHECK(render_float("", "", "float:inline-start 10px") == none_float);
    const auto no_clear = render_float("", "", "float:left;width:80px;height:30px", "clear:none");
    CHECK(no_clear.after == (Box{80, 0, 109, 19}));
    CHECK(render_float("", "", "float:left;width:80px;height:30px", "clear:inline-start bogus") == no_clear);
    CHECK(render_float("", "", "float:left;width:80px;height:30px", "clear:start") == no_clear);
    CHECK(render_float("", "", "float:left;width:80px;height:30px", "clear:inline-start;clear:invalid") == clear_start_ltr);
    CHECK(render_text_align("", "text-align:right;text-align:inline-start") == render_text_align("", "text-align:right"));
    CHECK(render_text_align("", "text-align:right;text-align:start bogus") == render_text_align("", "text-align:right"));
    CHECK(render_text_align("", "text-align:center") == (Box{85, 0, 114, 19}));
    CHECK(render_float("", "", "float:left;width:80px;height:30px", "clear:both") == clear_start_ltr);
}
