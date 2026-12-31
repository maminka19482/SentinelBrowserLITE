#include "fixture.h"

namespace {
constexpr auto lime = RGB(0,255,0), red = RGB(255,0,0), blue = RGB(0,0,255), white = RGB(255,255,255);
using Fragments = std::vector<sbl::Reader::TextFragment>;
Fragments paragraph(CssPage& page, const std::string& css, const std::string& text) {
    page.load("<!doctype html><style>body{margin:0;background:white;color:black}"
              "div{font:20px/48px 'Courier New'}" + css + "</style><div data-sbl=1 data-index=1>" + text + "</div>");
    page.paint();
    return page.reader.text_rects(1,0,1000);
}
double width(const sbl::Reader::TextFragment& word) { return word.bounds[2] - word.bounds[0]; }

void list_markers(CssPage& page) {
    using Pseudo = sbl::Reader::PseudoBox;
    const std::string list = "div{display:list-item;list-style:square inside}";
    const auto square = paragraph(page,list + "@supports selector(::marker){::marker{color:red;font-size:30px}}", "item");
    CHECK(square.size() == 1 && square[0].bounds[0] == 30);
    CHECK(page.pixel(4,24) == red && page.pixel(11,24) == white);
    auto box = page.reader.layout_box(1,true,Pseudo::Marker);
    CHECK(box.present && box.inline_box && box.fragments.size() == 1);
    CHECK((box.bounds == sbl::Reader::Rect{0,19,10,29}));

    const auto label = paragraph(page,"div{display:list-item;list-style:none inside;--label:'XX '}"
        "div::marker{content:var(--label);color:red;background:blue}", "item");
    CHECK(label.size() == 1 && label[0].bounds[0] == 36);
    box = page.reader.layout_box(1,true,Pseudo::Marker);
    CHECK(box.present && box.bounds[0] == 0 && box.bounds[2] == 36);
    unsigned red_ink = 0;
    for(int y=0; y<48; ++y) for(int x=0; x<36; ++x) {
        const auto pixel = page.pixel(x,y);
        red_ink += GetRValue(pixel) > GetGValue(pixel) + 40;
        CHECK(pixel != blue);
    }
    CHECK(red_ink > 0);
    page.reader.select_all();
    CHECK(page.reader.selection() == "item");
    const auto suppressed = paragraph(page,list + "div::marker{content:none}", "item");
    CHECK(suppressed.size() == 1 && suppressed[0].bounds[0] == 0);
    CHECK(!page.reader.layout_box(1,true,Pseudo::Marker).present);
    const auto plain = paragraph(page,"div::marker{content:'XX'}div::before::marker{content:'YY'}", "item");
    CHECK(plain.size() == 1 && plain[0].bounds[0] == 0);
    CHECK(!page.reader.layout_box(1,true,Pseudo::Before).present);
    CHECK(!page.reader.layout_box(1,true,Pseudo::Marker).present);

    const auto counters = paragraph(page,list + "div{counter-reset:chapter 42}"
        "div::marker{content:attr(data-index) '/' counter(chapter) '/' counter(list-item)}", "item");
    CHECK(counters.size() == 1 && counters[0].bounds[0] == 72);
    const auto outside = paragraph(page,"div{display:list-item;list-style:square outside;margin-left:60px;padding-left:5px}"
        "div::marker{font-size:30px;color:red}", "item");
    CHECK(outside.size() == 1 && outside[0].bounds[0] == 65);
    CHECK(page.pixel(34,24) == red && page.pixel(63,24) == white);
    CHECK(page.reader.layout_box(1,true,Pseudo::Marker).bounds[0] == 30);
    paragraph(page,list + "div{direction:rtl;width:180px}div::marker{font-size:30px;color:blue}", "item");
    CHECK(page.pixel(175,24) == blue);
    CHECK(page.reader.layout_box(1,true,Pseudo::Marker).bounds[0] == 170);

    paragraph(page,"div::before,div::after{display:list-item;list-style:square inside;content:'B'}"
        "div::before::marker{color:red;font-size:30px}div::after::marker{color:blue;font-size:30px}", "item");
    const auto before = page.reader.layout_box(1,true,Pseudo::BeforeMarker);
    const auto after = page.reader.layout_box(1,true,Pseudo::AfterMarker);
    CHECK(before.present && after.present && before.bounds[1] < after.bounds[1]);
    CHECK(page.pixel(4,int(before.bounds[1]) + 4) == red && page.pixel(4,int(after.bounds[1]) + 4) == blue);
    CHECK(!page.reader.layout_box(1,true,Pseudo::Marker).present);

    paragraph(page,list + "div:hover::marker{content:'XX '}", "item");
    CHECK(page.reader.text_rects(1,0,1000).at(0).bounds[0] == 20);
    CHECK(page.reader.mouse(WM_MOUSEMOVE,40,20));
    page.paint();
    CHECK(page.reader.text_rects(1,0,1000).at(0).bounds[0] == 36);
    CHECK(page.reader.mouse(WM_MOUSEMOVE,40,100));
    page.paint();
    CHECK(page.reader.text_rects(1,0,1000).at(0).bounds[0] == 20);
}
}

CSS_TEST(typographic) {
    using Pseudo = sbl::Reader::PseudoBox;
    for(const char* name : {"::first-line", ":first-line", "::first-letter", "div:first-letter",
                            "::first-letter::prefix", "div::first-letter::suffix", "p::FIRST-LINE", "::marker",
                            "li:hover::MARKER", "::before::marker", "div::after::marker"}) {
        if(!sbl::supports_condition(std::string("selector(") + name + ")")) std::fprintf(stderr,"%s\n",name);
        CHECK(sbl::supports_condition(std::string("selector(") + name + ")"));
    }
    for(const char* name : {"::first-line()", "::first-letter(x)", "::first-line::after", "::before::first-letter",
                            "::prefix", "p::suffix", "p::first-line::prefix", "::first-letter::prefix::suffix",
                            "::first-line:hover", "::first-letter:first-line", ":marker", "::marker()", "::marker::marker",
                            "::marker::after", "::first-line::marker", "::marker:hover", "::placeholder::marker"}) {
        if(sbl::supports_condition(std::string("selector(") + name + ")")) std::fprintf(stderr,"%s\n",name);
        CHECK(!sbl::supports_condition(std::string("selector(") + name + ")"));
    }
    CssPage page;
    list_markers(page);
    const auto ordinary = paragraph(page,"","Abcd");
    CHECK(ordinary.size() == 1 && width(ordinary[0]) == 48);
    const auto initial = paragraph(page,"div::first-letter{background:lime;font-size:40px}","Abcd");
    CHECK(initial.size() == 2 && initial[0].end == 1 && initial[1].start == 1);
    CHECK(width(initial[0]) == 24 && width(initial[1]) == 36);
    CHECK(page.pixel(1,15) == lime && page.pixel(25,15) == white);
    const auto grapheme = paragraph(page,"div:first-letter{background:lime}","e&#x301;te");
    CHECK(grapheme.size() == 2 && grapheme[0].end == 2 && grapheme[1].start == 2);
    const auto punctuation = paragraph(page,"div::first-letter{background:lime}"
        "div::first-letter::prefix{background:red}div::first-letter::suffix{background:blue}","&quot;a!bc");
    CHECK(punctuation.size() == 4 && punctuation.back().start == 3);
    CHECK(page.pixel(1,15) == red && page.pixel(13,15) == lime && page.pixel(25,15) == blue && page.pixel(37,15) == white);
    CHECK(page.reader.layout_box(1,true,Pseudo::FirstLetter).fragments.size() == 3);
    CHECK(page.reader.layout_box(1,true,Pseudo::Prefix).bounds == punctuation.front().bounds);
    CHECK(page.reader.layout_box(1,true,Pseudo::Suffix).bounds == punctuation[2].bounds);
    page.reader.select_all();
    CHECK(page.reader.selection() == "\"a!bc");
    const auto line = paragraph(page,"@supports selector(::first-line){div:first-line{font-size:30px;background:lime}}", "abc<br>def");
    CHECK(line.size() == 2 && width(line.front()) == 54 && width(line.back()) == 36);
    CHECK(page.pixel(1,15) == lime && page.pixel(1,63) == white);
    CHECK(page.reader.layout_box(1,true,Pseudo::FirstLine).bounds == line.front().bounds);
    CHECK(!page.reader.layout_box(1,true,Pseudo::FirstLetter).present);
    const auto split = paragraph(page,"div{width:58px;word-break:break-all}div::first-line{font-size:30px}","abcdefghij");
    CHECK(split.size() == 3 && split[0].end == 3 && split[1].end == 7 && split[2].end == 10);
    CHECK(width(split[0]) == 54 && width(split[1]) == 48 && width(split[2]) == 36);
    CHECK(page.reader.layout_box(1,true,Pseudo::FirstLine).bounds == split.front().bounds);
    paragraph(page,"div::first-line{background:lime;font-size:30px}", "abc def ghi");
    for(int i = 0; i < 3; ++i) {
        page.resize(110,340);
        const auto narrow = page.reader.text_rects(1,0,1000);
        CHECK(narrow.size() >= 3 && width(narrow.front()) == 54 && width(narrow.back()) == 36);
        CHECK(narrow.back().bounds[1] > narrow.front().bounds[1]);
        page.resize(350,340);
        const auto wide = page.reader.text_rects(1,0,1000);
        CHECK(wide.size() >= 3 && width(wide.back()) == 54 && wide.back().bounds[1] == wide.front().bounds[1]);
    }
    paragraph(page,"div::first-line{background:lime;font-size:30px}","<span data-sbl=2 style='font-size:10px'>abc</span> def");
    const auto span = page.reader.text_rects(2,0,1000);
    CHECK(span.size() == 1 && width(span.front()) == 18);
    paragraph(page,"div::first-letter{background:lime}","<section>abc</section><section>def</section>");
    CHECK(page.pixel(1,15) == lime && page.pixel(1,63) == white);
    paragraph(page,"div::before{content:'A'}div::first-letter{background:lime}","bcd");
    CHECK(page.pixel(1,15) == lime && page.pixel(13,15) == white);
    paragraph(page,"div:hover::first-letter{background:lime}","abc");
    CHECK(page.pixel(1,15) == white);
    CHECK(page.reader.mouse(WM_MOUSEMOVE,10,20));
    page.paint();
    CHECK(page.pixel(1,15) == lime);
    CHECK(page.reader.mouse(WM_MOUSEMOVE,10,100));
    page.paint();
    CHECK(page.pixel(1,15) == white);
    const auto script = css_script(R"JS(
        try {
            const rules = document.createElement('style');
            rules.textContent = 'div:first-line{color:red} div::first-letter{font-size:28px} div::first-letter::prefix{color:blue}' +
                'div::marker{color:green} div::before{color:purple} div::before::marker{font-size:17px}';
            document.head.appendChild(rules);
            const node = document.createElement('div');
            node.style.letterSpacing = '3px';
            document.body.appendChild(node);
            const initial = node.pseudo(':first-letter'), prefix = initial.pseudo('::prefix');
            if (!prefix || prefix.parent !== initial || prefix.element !== node || prefix !== node.pseudo('::first-letter::prefix') ||
                node.pseudo('::prefix') || initial.pseudo('::first-line') || node.pseudo('::first-line').pseudo('::suffix')) throw Error('nesting');
            const style = getComputedStyle(node, '::FIRST-LETTER');
            if (style.color !== 'red' || style.fontSize !== '28px' || style.letterSpacing !== '3px')
                throw Error('inherit '+style.color+' '+style.fontSize+' '+style.letterSpacing);
            if (getComputedStyle(node,':first-letter::prefix').color !== 'blue') throw Error('prefix');
            if (getComputedStyle(node,'::first-letter::suffix').fontSize !== '28px') throw Error('suffix');
            const marker = node.pseudo('::MARKER'), before = node.pseudo(':before'), nested = before.pseudo('::marker');
            if (!marker || marker.parent !== node || marker.pseudo('::marker') || initial.pseudo('::marker') ||
                !nested || nested !== node.pseudo('::before::marker') || nested.parent !== before || nested.element !== node)
                throw Error('marker nesting');
            if (getComputedStyle(node,'::marker').color !== 'green' || getComputedStyle(node,'::before::marker').color !== 'purple' ||
                getComputedStyle(node,'::before::marker').fontSize !== '17px') throw Error('marker inheritance');
            document.title = 'ok';
        } catch (e) { document.title = String(e) + e.stack; }
    )JS");
    if(script.title != "ok") std::fprintf(stderr,"%s\n",script.title.c_str());
    CHECK(script.title == "ok");
}
