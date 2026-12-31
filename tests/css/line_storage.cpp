#include "fixture.h"

CSS_TEST(line_storage) {
    CssPage page;
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white;color:black;font:20px/24px 'Courier New'}
        header{line-height:48px}
        .top,.bottom{line-height:24px}
        .top{vertical-align:top;background:lime}
        .bottom{vertical-align:bottom;background:yellow}
        section{text-align:justify;line-clamp:3 '...'}
        .wrap{padding:0 4px;border:2px solid blue;box-decoration-break:clone}
        footer{height:4px;background:red}
    </style><header><span class=top data-sbl=1>A</span><span class=bottom data-sbl=2>B</span></header>
    <section><span class=wrap data-sbl=3>aa bb <span class=top>cc <span class=bottom>dd</span></span>
    ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt</span></section><footer></footer>)HTML");
    const auto top = page.reader.text_rects(1, 0, 1);
    const auto bottom = page.reader.text_rects(2, 0, 1);
    CHECK(top.size() == 1 && bottom.size() == 1);
    CHECK(top.front().bounds[1] < bottom.front().bounds[1]);

    // Exercise continuation edges, nested alignment and clamping when a
    // previous pass left more or fewer lines than the new measure requires.
    const auto capture = [&](int width) {
        page.resize(width, 340);
        page.paint();
        const auto boxes = page.reader.layout_box(3, true);
        CHECK(boxes.inline_box && boxes.fragments.size() >= 2);
        const auto runs = page.reader.text_rects(3, 0, 1000);
        CHECK(!runs.empty());
        std::vector<COLORREF> pixels;
        for(int y = 0; y < 190; ++y)
            for(int x = 0; x < width; ++x) pixels.push_back(page.pixel(x, y));
        return std::make_pair(boxes.fragments, std::move(pixels));
    };
    const auto wide = capture(480);
    const auto narrow = capture(144);
    CHECK(wide.first.size() == 2 && narrow.first.size() == 3);
    CHECK(wide == capture(480));
    CHECK(narrow == capture(144));
}
