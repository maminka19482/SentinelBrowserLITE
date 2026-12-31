#include "fixture.h"

#include <string>

namespace {
bool overflow_visible_outside(const std::string& declarations, bool horizontal, const std::string& parent = "")
{
    CssPage page;
    page.resize(240, 170);
    const std::string child = horizontal ? "width:160px;height:50px" : "width:80px;height:110px";
    CHECK(page.load("<style>body{margin:0}#p{width:220px;height:160px;" + parent + "}"
                    "#c{position:relative;margin-right:auto;width:80px;height:50px;" + declarations + "}"
                    "#child{position:absolute;left:0;top:0;" + child + ";background:red}"
                    "</style><div id=p><div id=c><div id=child></div></div></div>"));
    page.paint();
    CHECK(page.pixel(40, 25) == RGB(255, 0, 0));
    return page.pixel(horizontal ? 120 : 40, horizontal ? 25 : 80) == RGB(255, 0, 0);
}
} // namespace

CSS_TEST(overflow3)
{
    CHECK(overflow_visible_outside("overflow-y:clip", true));
    CHECK(overflow_visible_outside("overflow-x:clip", false));
    CHECK(overflow_visible_outside("overflow-block:clip", true));
    CHECK(overflow_visible_outside("overflow-inline:clip", false));
    CHECK(!overflow_visible_outside("overflow-inline:clip", false, "overflow-y:clip;height:60px"));
    CHECK(!overflow_visible_outside("overflow-block:clip", true, "overflow-x:clip;width:90px"));
    const auto query = css_script(R"JS(
        const s = document.body.style;
        s.overflowInline = 'clip';
        s.overflowInline = 'clip hidden';
        document.title = [s.overflowInline, 'overflowBlock' in s, CSS.supports('(overflow-block: hidden)'),
                          CSS.supports('overflow-inline', 'none')].join('/');
    )JS");
    CHECK(query.title == "clip/true/true/false");
    for(bool horizontal : {true, false})
    {
        const std::string logical = horizontal ? "overflow-inline:" : "overflow-block:";
        const std::string physical = horizontal ? "overflow-x:" : "overflow-y:";
        const auto outside = [horizontal](const std::string& css, const std::string& parent = "") {
            return overflow_visible_outside(css, horizontal, parent);
        };
        CHECK(outside(""));
        for(const std::string value : {"visible", "hidden", "clip", "scroll", "auto"})
        {
            CHECK(outside(logical + value) == (value == "visible"));
        }

        // Reset only the matching physical axis so a swapped logical mapping fails even with full-box clipping.
        CHECK(outside(logical + "clip;" + physical + "visible"));
        CHECK(outside(physical + "clip;" + logical + "visible"));
        CHECK(!outside(logical + "clip!important;" + physical + "visible"));
        CHECK(!outside("overflow:visible;" + logical + "hidden"));
        CHECK(outside(logical + "hidden;overflow:visible"));
        CHECK(outside(std::string(horizontal ? "overflow:clip visible;" : "overflow:visible clip;") + logical + "visible"));
        CHECK(!outside(logical + "clip", "direction:rtl"));

        for(const std::string keyword : {"initial", "unset"})
        {
            CHECK(outside(logical + "hidden;" + logical + keyword, logical + "hidden"));
        }
        CHECK(!outside(logical + "inherit", logical + "hidden"));
        CHECK(outside(logical + "hidden;" + logical + "inherit", logical + "visible"));
        for(const std::string bad : {"hidden hidden", "clip auto", "visible hidden", "hidden,hidden", "10px", "none"})
        {
            CHECK(outside(logical + "visible;" + logical + bad));
            CHECK(!outside(logical + "hidden;" + logical + bad));
        }
        CHECK(!outside("--o:clip;" + logical + "var(--o)"));
        CHECK(outside("--o:hidden hidden;" + logical + "var(--o)"));
        CHECK(!outside(logical + "var(--missing,hidden)"));
    }
    CHECK(!overflow_visible_outside("OVERFLOW-INLINE:HIDDEN", true));
    CHECK(!overflow_visible_outside("Overflow-Block:Clip", false));
}
