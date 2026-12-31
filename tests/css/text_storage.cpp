#include "fixture.h"

CSS_TEST(text_storage) {
    CssPage page;
    // Rebuild the render tree while changing case on the same DOM nodes.
    // The first word exceeds the inline capacity of std::string on MSVC.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0}div{font:16px/24px 'Courier New'}
        @media(max-width:400px){section{display:contents;text-transform:uppercase}}
    </style><section><div data-sbl=1>LongMixedCaseExample<!-- comment --> aB&shy;Cd</div></section>)HTML");
    for(int width : {500,380,460,390,520}) {
        page.resize(width,150);
        page.reader.select_all();
        const auto expected = width <= 400 ? "LONGMIXEDCASEEXAMPLE AB\u00adCD" : "LongMixedCaseExample aB\u00adCd";
        CHECK(page.reader.selection() == expected);
        const auto runs = page.reader.text_rects(1,0,1000);
        CHECK(!runs.empty() && runs.front().start == 0 && runs.back().end == 26);
        page.paint();
    }

    // Preserved whitespace has its own display value and source offset.
    page.load("<!doctype html><div data-sbl=2 style='white-space:pre'>a\t  b</div>");
    page.reader.select_all();
    CHECK(page.reader.selection() == "a      b");
    const auto tail = page.reader.text_rects(2,4,5);
    CHECK(tail.size() == 1 && tail.front().start == 4 && tail.front().end == 5);

    // A whitespace-only parser node can initially collapse and later need
    // individual tab stops and line breaks after a viewport change.
    page.load("<!doctype html><style>@media(max-width:400px){div{white-space:pre}}</style>"
              "<div data-sbl=3><span>a</span>  \t  <span>b</span></div>");
    for(int width : {500,380,460,390,520}) {
        page.resize(width,150);
        page.reader.select_all();
        CHECK(page.reader.selection() == (width <= 400 ? "a        b" : "a b"));
        page.paint();
    }

    // A single mixed text node uses the same collapse and expansion path.
    // The last word starts after the original characters, even while collapsed.
    page.load("<!doctype html><style>@media(max-width:400px){div{white-space:pre}}</style>"
              "<div data-sbl=4>a  \t  b</div>");
    for(int width : {500,380,460,390,520}) {
        page.resize(width,150);
        page.reader.select_all();
        CHECK(page.reader.selection() == (width <= 400 ? "a        b" : "a b"));
        const auto word = page.reader.text_rects(4,6,7);
        CHECK(word.size() == 1 && word[0].start == 6 && word[0].end == 7);
        page.paint();
    }
    page.load("<!doctype html><div data-sbl=5 style='white-space:pre;word-space-transform:space'>"
              "x  &#x200b;  y\n  中文</div>");
    const auto middle = page.reader.text_rects(5,3,4);
    const auto last = page.reader.text_rects(5,11,12);
    CHECK(middle.size() == 1 && middle[0].bounds[2] > middle[0].bounds[0]);
    CHECK(last.size() == 1 && last[0].start == 11 && last[0].bounds[1] > middle[0].bounds[1]);

    // Compare generated counter text with literal characters after both
    // adding and removing a pseudo-element on a media change.
    page.load(R"HTML(<!doctype html><style>
        body{margin:0;background:white}div{height:24px;font:18px/24px 'Courier New';color:black}
        #sample{counter-reset:chapter 7;text-transform:uppercase}
        #sample::before{content:'x' counter(chapter)}#sample::after{content:'z'}
        @media(max-width:400px){#sample{text-transform:none}#sample::after{content:none}}
    </style><div id=sample>MiX</div><div>X7MIXZ</div><div>x7MiX</div>)HTML");
    for(int width : {520,380,460,390,520}) {
        page.resize(width,150);
        page.paint();
        const int reference = width <= 400 ? 48 : 24;
        unsigned ink = 0;
        for(int y = 0; y < 24; ++y) for(int x = 0; x < 120; ++x) {
            ink += page.pixel(x,y) != RGB(255,255,255);
            CHECK(page.pixel(x,y) == page.pixel(x,y + reference));
        }
        CHECK(ink > 0);
    }
}
