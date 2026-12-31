#include "fixture.h"

namespace {
constexpr COLORREF red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);

void images(CssPage& page) {
    // Intrinsic dimensions can be larger than the memory-budgeted decoded bitmap.
    page.data.images["red.png"] = {1, 1, 24, 16, {0, 0, 255, 255}};
    page.data.images["blue.png"] = {1, 1, 24, 16, {255, 0, 0, 255}};
    page.data.resource_slots = 4;
}

void background(const std::string& value, COLORREF expected, int width = 24, int height = 16) {
    CssPage page;
    images(page);
    page.load("<style>body{margin:0}div{color:red;width:80px;height:60px;background:lime no-repeat;"
              "background-image:" + value + "}</style><div></div>");
    page.paint();
    CHECK(page.pixel(0, 0) == expected);
    CHECK(page.pixel(width - 1, height - 1) == expected);
    if (width < 80) CHECK(page.pixel(width, 0) == green);
    if (height < 60) CHECK(page.pixel(0, height) == green);
}
}

CSS_TEST(advanced_images) {
    const std::string gradient = "linear-gradient(red)";
    CHECK(!sbl::supports_property("list-style-type", &gradient));
    for (const auto* property : {"background-image", "mask-image", "list-style-image"}) {
        for (const std::string value : {"image(red)", "image('red.png', blue)", "image(url(red.png))",
                                        "image-set(url(red.png) type('image/png') 1x, 'blue.png' 2dppx)",
                                        "image-set(conic-gradient(currentColor) 144dpi)",
                                        "radial-gradient(in lab, red, blue)"})
            CHECK(sbl::supports_property(property, &value));
        for (const std::string value : {"image()", "image(red, blue)", "image('red.png',)",
                                        "image('a', 'b')", "image-set()", "image-set(red)",
                                        "image-set('red.png' 0px)", "image-set('red.png' -1x)",
                                        "image-set('red.png' 1x 2x)", "image-set('red.png' type(png))",
                                        "image-set('red.png' type('a') type('b'))", "image-set('red.png',)",
                                        "image-set(image-set('red.png'))", "image-set(none)"})
            CHECK(!sbl::supports_property(property, &value));
    }

    background("image-set('blue.png' .5x, 'red.png' 96dpi, 'blue.png' 1x)", red);
    background("image-set('blue.png' 3x, url(red.png) type('image/png') 2dppx)", red, 12, 8);
    background("image-set('red.png' 2x type('image/png'))", red, 12, 8);
    background("image-set('red.png' calc(192dpi / 1))", red, 12, 8);
    background("image-set('blue.png' 1x type('image/unknown'), 'red.png' 1x)", red);
    background("image-set('red.png' .5x, 'blue.png' .25x)", red, 48, 32);
    background("image-set('blue.png' 2x, 'red.png' 37.7952756dpcm)", red);
    background("image-set(linear-gradient(red), url(blue.png) 2x)", red, 80, 60);
    background("image('red.png', blue)", red);
    background("image('missing.png', blue)", blue, 80, 60);
    background("image(currentColor)", red, 80, 60);
    background("image-set(image('missing.png', red))", red, 80, 60);

    // Checking syntax or ignoring a low priority candidate must not enqueue downloads.
    {
        CssPage page;
        images(page);
        page.load("<style>div{background:image-set('ignore.png' 2x, 'chosen.png', 'skip.png' .5x)}"
                  "p{background-image:image-set('unsupported.png' type('image/unknown'))}</style><div></div><p></p>");
        const auto requests = page.reader.take_image_requests();
        CHECK(requests.size() == 1 && requests.front() == "chosen.png");
    }
    // Image markers override the bullet and inherit from a parent. Color-only images
    // have no intrinsic dimensions, so their default list marker size is 1em.
    {
        CssPage page;
        images(page);
        page.load("<style>body{margin:0;background:lime}ul{margin:0;padding:0;font:16px/24px Arial;"
                  "list-style:inside none linear-gradient(red)}li{height:24px}"
                  "li+li{list-style-image:image-set(url(blue.png) 2x)}</style><ul><li>a</li><li>b</li></ul>");
        page.paint();
        CHECK(page.pixel(0, 12) == red && page.pixel(15, 12) == red);
        CHECK(page.pixel(16, 12) == green);
        CHECK(page.pixel(0, 36) == blue && page.pixel(11, 36) == blue);
        CHECK(page.pixel(12, 36) == green);
    }
}
