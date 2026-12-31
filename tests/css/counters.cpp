#include "fixture.h"

CSS_TEST(counters) {
    for(const auto* property : {"counter-set", "counter-reset", "counter-increment"}) {
        for(const std::string valid : {"none", "inherit", "item", "foo 1 bar -2", "chapter +3 subChapter"})
            CHECK(sbl::supports_property(property, &valid));
        for(const std::string invalid : {"none 2", "5", "x 1.5", "item 2 2", "inherit x", "a, b", "a 2px"})
            CHECK(!sbl::supports_property(property, &invalid));
    }
    CssPage page;
    page.load(R"HTML(<style>
        body{margin:0;counter-reset:chapter 5}
        div{height:24px;line-height:24px;font-family:Arial;font-size:18px;color:black}
        .item::before{content:counter(chapter) '/' counter(sub)}
        .step{counter-increment:chapter 2 sub -3}
        .step{color:black}
        .replace{counter-reset:sub 5;counter-increment:sub;counter-set:chapter 200;counter-set:chapter 3.2}
        .set::before{counter-set:chapter 9 sub 7}
        .hidden{display:none;counter-increment:chapter}
    </style><div class="item replace"></div><div>200/6</div>
    <div class="item step"></div><div>202/3</div>
    <div class="item" style="--n:105;counter-set:chapter var(--n) sub"></div><div>105/0</div>
    <div class="item set"></div><div>9/7</div>
    <div class="hidden"></div><div class="item step"></div><div>11/4</div>)HTML");
    page.paint();
    for(int row = 0; row < 5; ++row) {
        unsigned ink = 0, mismatch = 0;
        for(int y = row * 48; y < row * 48+24; ++y) for(int x = 0; x < 120; ++x) {
            ink += page.pixel(x,y) != RGB(255,255,255);
            mismatch += page.pixel(x,y) != page.pixel(x,y+24);
        }
        if(mismatch) std::fprintf(stderr, "Counter row %d differs in %u pixels\n", row, mismatch);
        CHECK(ink && !mismatch);
    }
}
