#include "fixture.h"

CSS_TEST(inline_storage) {
    CssPage page;
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white}
        section{height:18px;background:lime}
        article{width:50%;margin:0 auto;padding:0 5%;border:2px solid blue;height:16px;background:red}
        aside{display:flex;width:100%;height:18px}
        i{display:block;width:40px;margin-left:auto;background:blue}
        @media(max-width:300px){article{margin:0;padding:0;border:0}}
    </style><section data-sbl=1></section><article data-sbl=2></article>
    <aside><i data-sbl=3></i></aside><section data-sbl=4></section>)HTML");
    using Rect = sbl::Reader::Rect;
    for (int width : {400, 200, 400, 200}) {
        page.resize(width, 200);
        page.paint();
        for (unsigned id : {1u, 4u}) {
            const auto empty = page.reader.layout_box(id);
            CHECK(empty.present && empty.margin == Rect{} && empty.padding == Rect{} && empty.border == Rect{});
        }
        const auto box = page.reader.layout_box(2);
        CHECK(box.present);
        if (width == 400) {
            CHECK((box.margin == Rect{78, 0, 78, 0}));
            CHECK((box.padding == Rect{20, 0, 20, 0}));
            CHECK((box.border == Rect{2, 2, 2, 2}));
            CHECK(page.pixel(78, 24) == RGB(0, 0, 255));
        } else {
            CHECK(box.margin == Rect{} && box.padding == Rect{} && box.border == Rect{});
            CHECK(page.pixel(0, 24) == RGB(255, 0, 0));
        }
        const auto item = page.reader.layout_box(3);
        CHECK(item.present && item.margin[0] == width - 40 && item.bounds[0] == width - 40);
    }
}
