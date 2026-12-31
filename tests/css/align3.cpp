#include "fixture.h"

#include <string>

namespace {
constexpr COLORREF item_color = RGB(255, 0, 0);

struct Box {
    int left = -1, top = -1, right = -1, bottom = -1;
    bool operator==(const Box&) const = default;
};

Box scan_item(CssPage& page)
{
    Box box;
    for(int y = 0; y < 100; ++y)
    {
        for(int x = 0; x < 200; ++x)
        {
            if(page.pixel(x, y) == item_color)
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

Box render_item(const std::string& grid_css, const std::string& item_css = "")
{
    CssPage page;
    page.resize(300, 200);
    const std::string html =
        "<style>body{margin:0}"
        "#g{display:grid;width:200px;height:100px;"
        "grid-template-columns:100px 100px;grid-template-rows:50px 50px;"
        "background:rgb(0,0,255);" +
        grid_css + "}"
        "#i{width:20px;height:10px;background:red;" +
        item_css + "}</style>"
        "<div id=g><div id=i></div><div></div><div></div><div></div></div>";
    CHECK(page.load(html));
    page.paint();
    return scan_item(page);
}

Box render_content(const std::string& grid_css)
{
    CssPage page;
    page.resize(300, 200);
    const std::string html =
        "<style>body{margin:0}"
        "#g{display:grid;width:200px;height:100px;"
        "grid-template-columns:40px 40px;grid-template-rows:20px 20px;"
        "place-items:start;background:rgb(0,0,255);" +
        grid_css + "}"
        "#i{width:20px;height:10px;background:red}</style>"
        "<div id=g><div id=i></div><div></div><div></div><div></div></div>";
    CHECK(page.load(html));
    page.paint();
    return scan_item(page);
}

void same_as_longhands(const std::string& shorthand, const std::string& longhands)
{
    CHECK(render_item(shorthand) == render_item(longhands));
}
}

CSS_TEST(align3)
{
    const auto query = css_script(R"JS(
        const s = document.body.style;
        s.placeItems = 'center end';
        s.placeItems = 'center invalid';
        document.title = [s.placeItems, 'placeSelf' in s, CSS.supports('place-content', 'space-evenly'),
                          CSS.supports('place-self', 'auto center'), CSS.supports('place-items', 'auto')].join('/');
    )JS");
    CHECK(query.title == "center end/true/true/true/false");
    // place-items: one and two values must set align-items and justify-items together.
    same_as_longhands("place-items:normal", "align-items:normal;justify-items:normal");
    same_as_longhands("place-items:center", "align-items:center;justify-items:center");
    CHECK(render_item("place-items:center") == (Box{40, 20, 59, 29}));
    same_as_longhands("place-items:end center", "align-items:end;justify-items:center");
    CHECK(render_item("place-items:end center") == (Box{40, 40, 59, 49}));
    same_as_longhands("place-items:center flex-end", "align-items:center;justify-items:flex-end");
    same_as_longhands("place-items:stretch start", "align-items:stretch;justify-items:start");
    same_as_longhands("place-items:safe end unsafe center",
                      "align-items:safe end;justify-items:unsafe center");
    CHECK(render_item("place-items:safe end unsafe center") == (Box{40, 40, 59, 49}));
    CHECK(render_item("--pair:end center;place-items:var(--pair)") == (Box{40, 40, 59, 49}));
    CHECK(render_item("align-items:end!important;place-items:center") == (Box{40, 40, 59, 49}));
    CHECK(render_item("place-items:center;place-items:initial") == render_item("place-items:normal"));
    CHECK(render_item("place-items:end center;place-items:var(--missing, start end)") == (Box{80, 0, 99, 9}));
    CHECK(render_item("place-items:center") != render_item("place-items:start"));
    CHECK(render_item("place-items:end center") != render_item("place-items:center end"));

    // place-self overrides place-items on the item, matching the longhands.
    const Box overridden = render_item("place-items:start;", "place-self:end center");
    CHECK(overridden == render_item("align-items:start;justify-items:start;",
                                    "align-self:end;justify-self:center"));
    CHECK(overridden == (Box{40, 40, 59, 49}));
    CHECK(overridden != render_item("place-items:start;", ""));
    CHECK(render_item("place-items:start;", "place-self:center")
          == render_item("align-items:start;justify-items:start;", "align-self:center;justify-self:center"));

    // place-content: track distribution in both axes.
    CHECK(render_content("place-content:center end")
          == render_content("align-content:center;justify-content:end"));
    CHECK(render_content("place-content:center end") == (Box{120, 30, 139, 39}));
    CHECK(render_content("place-content:safe center unsafe end") == (Box{120, 30, 139, 39}));
    CHECK(render_content("place-content:center end") != render_content("align-content:start;justify-content:start"));
    CHECK(render_content("place-content:end center")
          == render_content("align-content:end;justify-content:center"));
    CHECK(render_content("place-content:center")
          == render_content("align-content:center;justify-content:center"));
    CHECK(render_content("place-content:space-between start")
          == render_content("align-content:space-between;justify-content:start"));

    // Invalid pairs are discarded atomically; neither longhand changes.
    const Box centered = render_item("place-items:end center");
    for(const std::string bad : {
        "place-items:start bogus", "place-items:bogus end", "place-items:left center",
        "place-items:auto", "place-items:center center center", "place-items:10px center",
        "place-items:center safe normal", "place-items:inherit end", "place-items:center inherit"})
    {
        CHECK(render_item("place-items:end center;" + bad) == centered);
    }
    const Box start_start = render_item("align-items:start;justify-items:start");
    CHECK(render_item("align-items:start;justify-items:start;place-items:end bogus") == start_start);

    CHECK(render_item("place-items:start;", "place-self:end center;place-self:end bogus")
          == render_item("place-items:start;", "place-self:end center"));
    CHECK(render_item("place-items:start;", "align-self:end;justify-self:center;place-self:bogus center")
          == render_item("place-items:start;", "align-self:end;justify-self:center"));

    const Box shifted = render_content("place-content:center end");
    for(const std::string bad : {"place-content:center bogus", "place-content:bogus end",
                                 "place-content:center end start", "place-content:center baseline",
                                 "place-content:baseline bogus"})
    {
        CHECK(render_content("place-content:center end;" + bad) == shifted);
    }
}
