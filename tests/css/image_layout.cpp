#include "fixture.h"

namespace {
constexpr auto red = RGB(255, 0, 0), blue = RGB(0, 0, 255), green = RGB(0, 255, 0);

void picture(CssPage& page, const std::string& style, std::string inherited = {},
             unsigned orientation = 0, float density = 0) {
    auto& stripes = page.data.images["stripes.png"];
    stripes = {2, 1, 40, 20, {0, 0, 255, 255, 255, 0, 0, 255}};
    stripes.orientation = orientation;
    stripes.resolution = density;
    page.load("<style>body{margin:0;background:lime;" + inherited + "}img{display:block;" + style +
              "}</style><img src='stripes.png'>");
    page.paint();
}

bool accepts(const std::string& name, const std::string& value) {
    return sbl::supports_property(name, &value);
}
}

CSS_TEST(image_layout) {
    {
        using Update = sbl::Reader::ImageUpdate;
        CssPage late;
        late.data.resource_slots = 8;
        late.data.images["fixed.png"] = {};
        late.load("<style>body{margin:0;background:lime}img{display:block}"
                  "div{height:30px;background:url(tile.png)}footer{height:450px}</style>"
                  "<img src=fixed.png width=40 height=20><div></div><img src=dynamic.png><footer></footer>");
        late.paint();
        CHECK(late.pixel(5,5)==green && late.pixel(5,25)==green);
        CHECK(late.reader.take_image_requests().size()==2);
        const auto height=late.reader.height();
        for(const std::string key : {"fixed.png", "tile.png", "dynamic.png"}) {
            late.data.images[key] = {1,1,40,25,{0,0,255,255}};
            CHECK(late.reader.image_ready(key)==(key=="dynamic.png" ? Update::Layout : Update::Paint));
            CHECK(late.reader.image_ready(key)==Update::None);
        }
        late.paint();
        CHECK(late.pixel(5,5)==red && late.pixel(5,25)==red && late.reader.height()==height);
        late.reader.reflow_images();
        late.paint();
        CHECK(late.reader.height()==height+25 && late.pixel(5,55)==red && late.pixel(5,80)==green);
        late.load("<style>body{margin:0}div{height:30px;background:image('fallback.png',blue)}</style><div></div>");
        late.paint();
        CHECK(late.pixel(5,5)==blue);
        late.data.images["fallback.png"] = {1,1,1,1,{0,0,255,255}};
        CHECK(late.reader.image_ready("fallback.png")==Update::Rebuild);
    }
    for (auto* value : {"fill", "none", "contain", "cover", "scale-down", "cover scale-down"})
        CHECK(accepts("object-fit", value));
    for (auto* value : {"center", "right top", "50% 50%", "bottom 10px right 20px", "calc(50% - 2em) 0"})
        CHECK(accepts("object-position", value));
    for (auto* value : {"from-image", "0deg", "90deg", "45deg flip", "flip -1turn", "100grad", "2rad"})
        CHECK(accepts("image-orientation", value));
    for (auto* value : {"auto", "smooth", "high-quality", "crisp-edges", "pixelated"})
        CHECK(accepts("image-rendering", value));
    for (auto* value : {"from-image", "snap from-image", "2dppx", "50dpcm", "300dpi from-image snap"})
        CHECK(accepts("image-resolution", value));
    for (auto* value : {"none", "inset(10% round 10% 40% 10% 40%)", "rect(10% 20px 30% 40px)",
                       "xywh(10% 40% 100px 200px round 10% 40% / 20px)"})
        CHECK(accepts("object-view-box", value));
    CHECK(!accepts("object-fit", "fill cover"));
    CHECK(!accepts("object-position", "left 1px right 2px"));
    CHECK(!accepts("object-position", "top bottom"));
    CHECK(!accepts("image-orientation", "45deg 90deg"));
    CHECK(!accepts("image-orientation", "flip flip"));
    CHECK(!accepts("image-rendering", "crisp"));
    CHECK(!accepts("image-resolution", "snap"));
    CHECK(!accepts("image-resolution", "from-image 1x 2x"));
    CHECK(!accepts("image-resolution", "-1dpi"));
    for (auto* value : {"inset()", "inset(1px round)", "inset(1px round 10% /)", "rect(10% 20px)",
                       "xywh(0 0 -2px 20px)", "circle(5px)"})
        CHECK(!accepts("object-view-box", value));

    CssPage page;
    picture(page, "width:100px;height:100px;object-fit:contain;object-fit:bad");
    CHECK(page.pixel(0, 24) == green && page.pixel(0, 25) == red);
    CHECK(page.pixel(99, 74) == blue && page.pixel(99, 75) == green);
    picture(page, "width:100px;height:100px;object-fit:cover;object-position:top right");
    CHECK(page.pixel(0, 0) == blue && page.pixel(99, 99) == blue && page.pixel(100, 99) == green);
    picture(page, "width:100px;height:100px;object-fit:cover;object-position:0% 0%");
    CHECK(page.pixel(99, 99) == red);
    picture(page, "width:100px;height:100px;object-fit:none;object-position:bottom 10px right 20px");
    CHECK(page.pixel(39, 70) == green && page.pixel(40, 70) == red);
    CHECK(page.pixel(79, 89) == blue && page.pixel(80, 89) == green);
    picture(page, "width:100px;height:100px;object-fit:scale-down;object-position:inherit", "object-position:left top");
    CHECK(page.pixel(39, 19) == blue && page.pixel(40, 0) == green);
    picture(page, "width:100px;height:100px;object-fit:scale-down;object-position:unset", "object-position:left top");
    CHECK(page.pixel(0, 0) == green && page.pixel(30, 40) == red);
    picture(page, "width:30px;height:25px;object-fit:var(--mode);--mode:scale-down;object-position:0 0");
    CHECK(page.pixel(29, 14) == blue && page.pixel(29, 15) == green);

    picture(page, "image-orientation:45deg");
    CHECK(page.pixel(19, 0) == red && page.pixel(0, 39) == blue && page.pixel(20, 0) == green);
    picture(page, "image-orientation:flip");
    CHECK(page.pixel(0, 0) == blue && page.pixel(39, 19) == red);
    picture(page, "", "image-orientation:from-image;image-resolution:from-image 4x", 3, 2);
    CHECK(page.pixel(0, 0) == blue && page.pixel(9, 19) == red && page.pixel(10, 0) == green);
    picture(page, "image-orientation:none;image-resolution:from-image 192dpi", "", 3);
    CHECK(page.pixel(0, 0) == red && page.pixel(19, 9) == blue && page.pixel(20, 0) == green);
    // A transformed photo uses the same metadata, sampling and source pixels.
    picture(page, "transform:translate(40px,10px);image-rendering:smooth", "image-orientation:from-image", 3);
    CHECK(page.pixel(40,10)==blue && page.pixel(59,49)==red && page.pixel(60,10)==green);
    CHECK(GetRValue(page.pixel(45,29))>110 && GetBValue(page.pixel(45,29))>110);
    picture(page, "transform:translate(70px,0) rotate(90deg);transform-origin:0 0;image-orientation:flip;image-rendering:crisp-edges");
    CHECK(page.pixel(55,19)==blue && page.pixel(55,20)==red && page.pixel(49,20)==green);
    picture(page, "image-resolution:0.6x snap");
    CHECK(page.pixel(79, 39) == blue && page.pixel(80, 0) == green);
    for (const std::string value : {"inset(0 0 0 50%)", "rect(0 auto auto 20px)", "xywh(50% 0 50% 100%)"}) {
        picture(page, "object-view-box:" + value + ";object-view-box:invalid");
        CHECK(page.pixel(0, 0) == blue && page.pixel(19, 19) == blue && page.pixel(20, 0) == green);
    }
    picture(page, "width:100px;height:50px;object-view-box:xywh(0 0 50% 100%);object-fit:contain");
    CHECK(page.pixel(24, 0) == green && page.pixel(25, 0) == red && page.pixel(75, 0) == blue);

    for (const std::string value : {"smooth", "high-quality"}) {
        picture(page, "", "image-rendering:" + value);
        const auto mid = page.pixel(19, 10);
        CHECK(GetRValue(mid) > 110 && GetRValue(mid) < 145 && GetBValue(mid) > 110 && GetGValue(mid) == 0);
    }
    for (const std::string value : {"crisp-edges", "pixelated"}) {
        picture(page, "image-rendering:" + value, "image-rendering:smooth");
        CHECK(page.pixel(19, 10) == red && page.pixel(20, 10) == blue);
    }
    // Background tiles use the same sampling, density and orientation as images.
    page.load("<style>body{margin:0;background:lime}div{width:80px;height:80px;background:url(stripes.png) no-repeat;"
              "image-orientation:90deg;image-rendering:smooth;image-resolution:2x}</style><div></div>");
    page.paint();
    CHECK(page.pixel(0, 0) == red && page.pixel(9, 19) == blue && page.pixel(10, 0) == green);
    CHECK(GetRValue(page.pixel(5, 10)) > 90 && GetBValue(page.pixel(5, 10)) > 90);

    // Inline SVG has its own loader. Its natural dimensions stay in CSS pixels.
    auto& vector = page.data.images["sbl-svg:1"];
    vector = page.data.images.at("stripes.png");
    vector.vector = true;
    page.load_snapshot("<style>body{margin:0;background:lime}svg{display:block;width:100px;height:60px;"
              "object-fit:none;object-position:right bottom;image-resolution:2x}</style>"
              "<svg data-vector=\"sbl-svg:1\"></svg>");
    page.paint();
    CHECK(page.pixel(59, 40) == green && page.pixel(60, 40) == red && page.pixel(99, 59) == blue);
}
