#include "fixture.h"

CSS_TEST(advanced_sizing) {
    const auto accepts = [](const std::string& property, const std::string& value) {
        return sbl::supports_property(property, &value);
    };
    for (const auto* prop : {"width", "height", "inline-size", "block-size", "min-width", "max-width", "min-height",
                             "max-height", "max-inline-size", "min-block-size", "column-width", "flex-basis"}) {
        for (const auto* value : {"stretch", "contain", "stretch(60%)", "fit-content(10%)", "calc-size(stretch, size - 2em)",
                                  "calc-size(any, 1rem + 12%)", "calc-size(2em + 5%, size * 2)",
                                  "calc-size(calc-size(max-content, size), size + 1px)", "calc-size(any, 0px)"}) {
            if (!accepts(prop, value)) std::fprintf(stderr, "rejected %s = %s\n", prop, value);
            CHECK(accepts(prop, value));
        }
    }
    for (const auto* value : {"auto", "3", "2/1", "auto 3 / 2", "16/9 auto", "0 / 0", "calc(4 / 2)"})
        CHECK(accepts("aspect-ratio", value));
    for (const auto* value : {"auto auto", "1 auto 3", "auto 2 auto", "-1", "1 / -2", "2px / 1", "2 /", "none"})
        CHECK(!accepts("aspect-ratio", value));
    for (const auto* value : {"stretch()", "stretch(-1px)", "stretch(5px 4px)", "calc-size(none, 4px)",
                              "calc-size(size, 2px)", "calc-size(any, size + 1px)", "calc-size(auto, size * 1px)",
                              "calc-size(content, size)", "calc-size(auto, size, size)", "calc-size(4, 2px)",
                              "calc(size + 4px)", "calc-size(min-content, 30deg)", "calc-size(2px, calc-size(auto, 2px))"})
        CHECK(!accepts("width", value));
    CHECK(!accepts("max-height", "calc-size(auto, size)"));
    CHECK(!accepts("padding", "calc-size(3px, size)"));
    CHECK(accepts("flex-basis", "calc-size(content, size + 20px)"));
    CHECK(accepts("flex", "0 0 stretch"));
    CHECK(accepts("size", "auto fit-content"));
    CHECK(accepts("max-size", "none 2em"));
    CHECK(!accepts("min-size", "10px none"));
    CHECK(!accepts("size", "20px 10px 3em"));

    constexpr COLORREF red = RGB(255, 0, 0);
    const auto box = [&](const char* style, int width, int height, const char* content = "",
                         const char* parent = "", int x = 0, int y = 0, bool image = false) {
        CssPage page;
        if (image) {
            page.data.images["red.png"] = {1, 1, 24, 12, {0, 0, 255, 255}};
            page.data.resource_slots = 1;
        }
        const std::string tag = image ? "<img src='red.png'" : "<div";
        page.load(std::string("<!doctype html><style>body{margin:0;background:white}section{width:300px;"
                              "height:120px;display:flow-root;") + parent + "}div,img{display:block;background:red;"
                              "font-size:20px;" + style + "}</style><section>" + tag + ">" + content +
                              (image ? "" : "</div>") + "</section>");
        page.paint();
        int w = 0, h = 0;
        while (x + w < 520 && page.pixel(x + w, y) == red) ++w;
        while (y + h < 340 && page.pixel(x, y + h) == red) ++h;
        if (w != width || h != height)
            std::fprintf(stderr, "%s expected %dx%d at %d,%d got %dx%d\n", style, width, height, x, y, w, h);
        CHECK(w == width && h == height);
        if (x) CHECK(page.pixel(x - 1, y) != red);
        if (y) CHECK(page.pixel(x, y - 1) != red);
    };
    box("width:stretch;height:stretch;margin:0 10px;padding:4px;border:2px solid transparent;"
        "background-clip:padding-box", 276, 116, "", "", 12, 2);
    box("size:stretch;box-sizing:border-box;padding:10px;margin:0 5%", 270, 120, "", "", 15);
    box("display:inline-block;size:contain", 300, 120);
    box("size:stretch(50%);margin:0 4px", 142, 60, "", "", 4);
    box("inline-size:contain;block-size:contain;aspect-ratio:2", 240, 120);
    box("size:contain;max-width:180px;aspect-ratio:2/1", 180, 90);
    box("size:contain;max-height:50px;aspect-ratio:auto 3 / 2", 75, 50);
    box("width:150px;aspect-ratio:2", 150, 75);
    box("height:60px;aspect-ratio:2 auto", 120, 60);
    box("width:120px;box-sizing:border-box;padding:4px;aspect-ratio:2", 120, 60);
    box("width:120px;aspect-ratio:2;padding:4px", 128, 68);
    box("size:60px 10px;aspect-ratio:2", 60, 10);
    box("size:160px 80px;max-size:100px 30px", 100, 30);
    box("size:10px;min-size:stretch", 300, 120);
    box("size:500px;max-size:stretch", 300, 120);
    box("--dimensions:76px 20px;size:var(--dimensions)", 76, 20);
    box("size:60px 30px;size:100px bogus", 60, 30);
    box("size:calc-size(auto, size / 2) calc-size(auto, size + 10px)", 150, 40,
        "<p style='margin:0;height:30px'></p>");
    box("width:calc-size(max-content, size + 1em);height:calc-size(min-content, size * 2)", 100, 30,
        "<p style='margin:0;width:80px;height:15px'></p>");
    box("size:calc-size(50% + 5px, size * 1.2) calc-size(any, 1em + 25%)", 186, 50);
    box("size:calc-size(calc-size(1em, size + 30px), size + 10%) calc-size(stretch, size / 4)", 80, 30);
    box("size:calc-size(calc-size(any, 30px), size + 5px) calc-size(auto, 25px)", 35, 25);
    box("size:calc-size(stretch, size - 10%) calc-size(stretch, size - 1em);margin:0 5px", 260, 100, "", "", 5);
    box("size:350px 300px;max-size:calc-size(stretch, size / 2)", 150, 60);
    box("size:10px;min-height:calc-size(min-content, size + 10px)", 10, 32,
        "<p style='margin:0;height:22px'></p>");
    box("size:90px 80px;max-height:calc-size(max-content, size * 2)", 90, 44,
        "<p style='margin:0;height:22px'></p>");
    box("size:70px 35px;width:calc-size(any, size)", 70, 35);
    box("flex:0 0 stretch;height:20px;margin:0 10px", 280, 20, "", "display:flex", 10);
    box("flex:0 0 calc-size(stretch, size / 2);height:20px", 150, 20, "", "display:flex");
    box("flex:0 0 calc-size(content, size + 1em);height:20px", 90, 20,
        "<p style='margin:0;width:70px'></p>", "display:flex");
    box("flex:0 0 calc-size(auto, size + 15px);size:70px 20px", 85, 20, "", "display:flex");
    box("flex:0 0 calc-size(stretch, size / 2);width:80px", 80, 60, "", "display:flex;flex-direction:column");
    box("size:contain", 240, 120, "", "", 0, 0, true);
    box("size:stretch", 300, 120, "", "", 0, 0, true);
    box("width:100px;aspect-ratio:1", 100, 100, "", "", 0, 0, true);
    box("width:100px;aspect-ratio:auto 1", 100, 50, "", "", 0, 0, true);
    box("width:calc-size(auto, size * 2)", 48, 24, "", "", 0, 0, true);
    for (const std::string width : {"max-content", "min-content", "fit-content(100px)", "fit-content(50%)"}) {
        CssPage page;
        page.load("<!doctype html><style>body{margin:0}section{width:300px;column-gap:0;column-width:" + width +
                  "}div{width:90px;height:16px;background:red;color:red;line-height:16px}</style>"
                  "<section><div></div><div></div><div></div><div></div></section>"
                  "<section><div>a</div><div>b</div><div>c</div><div>d</div></section>");
        page.paint();
        CHECK(page.pixel(89, 4) == red && page.pixel(90, 4) != red && page.pixel(100, 4) == red);
        CHECK(page.pixel(89, 36) == red && page.pixel(90, 36) != red && page.pixel(100, 36) == red);
    }
    {
        CssPage page;
        page.resize(360, 240);
        page.load("<!doctype html><style>body{margin:0}div{height:20px;background:red;"
                  "width:calc-size(stretch, size / 2 + 1em);font-size:20px}</style><div></div>");
        page.paint();
        CHECK(page.pixel(199, 1) == red && page.pixel(200, 1) != red);
        page.resize(420, 240);
        page.paint();
        CHECK(page.pixel(229, 1) == red && page.pixel(230, 1) != red);
    }
}
