#include "fixture.h"
#include <algorithm>
#include <cmath>

namespace {
using Fragments = std::vector<sbl::Reader::TextFragment>;
Fragments layout(CssPage& page, const std::string& style, const std::string& body, const std::string& parent = "") {
    page.load("<!doctype html><style>body{margin:0;background:white;color:black;" + parent + "}"
              "div{font:20px/24px 'Courier New';width:240px;" + style + "}</style>"
              "<div data-sbl=1>" + body + "</div>");
    return page.reader.text_rects(1, 0, 1000);
}
double start(const Fragments& words) {
    CHECK(!words.empty());
    return words.front().bounds[0];
}
double end(const Fragments& words) {
    CHECK(!words.empty());
    return words.back().bounds[2];
}
double height(const Fragments& words) {
    CHECK(!words.empty());
    return words.back().bounds[1] - words.front().bounds[1];
}
int rightmost_ink(CssPage& page) {
    page.paint();
    for(int x = 510; x >= 0; --x) for(int y = 0; y < 96; ++y) {
        const auto color = page.pixel(x,y);
        if(GetRValue(color) < 130 && GetGValue(color) < 130 && GetBValue(color) < 130) return x;
    }
    return -1;
}
}

CSS_TEST(text_layout) {
    const auto result = css_script(R"JS(
      try {
        for(const [name,valid,invalid] of [
            ['white-space','preserve nowrap discard-before discard-inner','preserve collapse'],
            ['white-space','break-spaces','normal wrap'], ['white-space-collapse','preserve-spaces','pre'],
            ['white-space-trim','discard-after discard-inner','none discard-before'],
            ['text-wrap','balance wrap','wrap nowrap'], ['text-wrap-style','pretty','pretty stable'],
            ['text-wrap-mode','nowrap','pretty'], ['text-indent','each-line 1em hanging','1em hanging hanging'],
            ['text-indent','25% hanging','each-line'], ['text-align','justify-all','justify all'],
            ['text-align-all','match-parent','auto'], ['text-align-last','auto','justify-all'],
            ['text-justify','inter-character','center'], ['tab-size','3.5','-1'], ['tab-size','2em','20%'],
            ['line-height-step','30px','-5px'], ['line-padding','1em','-1em'],
            ['letter-spacing','-1px','1'], ['word-spacing','25%','wide'],
            ['text-transform','full-size-kana uppercase full-width','uppercase lowercase'],
            ['word-space-transform','ideographic-space','word'], ['word-break','keep-all','none'],
            ['word-wrap','break-word','keep-all'], ['overflow-wrap','anywhere','break-all'], ['line-break','strict','yes'],
            ['hyphens','manual','manual none'], ['hyphens','none','all'],
            ['hyphenate-character','auto','-'], ['hyphenate-character',"'++'","'+' '+'"],
            ['hyphenate-character',"''",'12px'],
            ['text-overflow','ellipsis','auto'], ['text-overflow','clip ellipsis','clip clip clip'],
            ['text-overflow',"'more' fade(10%)",'fade(1)'], ['text-overflow','fade','fade()'],
            ['text-decoration','underline overline red dotted 2px','underline solid dashed'],
            ['text-decoration-line','overline line-through','underline underline'],
            ['text-decoration-line','none','none overline'],
            ['text-decoration-skip','objects leading-spaces trailing-spaces edges box-decoration','objects objects'],
            ['text-decoration-skip','objects spaces','spaces trailing-spaces'],
            ['text-decoration-skip-ink','auto','auto none'], ['text-decoration-skip-box','none','objects'],
            ['text-decoration-skip-self','skip-underline skip-line-through','skip-all skip-overline'],
            ['text-decoration-skip-spaces','start end','start start'],
            ['text-decoration-trim','2px 0.5em','1px 2px 3px'], ['text-underline-offset','10%','3'],
            ['text-underline-position','from-font right','under from-font'],
            ['text-overflow',"fade(10px) 'more'",'fade(1px 2px)']
        ]) if(!CSS.supports(name,valid) || CSS.supports(name,invalid)) throw Error(name+' '+valid);
        const el = document.createElement('div');
        el.style.whiteSpaceCollapse = 'preserve';
        el.style.whiteSpaceCollapse = 'preserve collapse';
        if(el.style.whiteSpaceCollapse !== 'preserve') throw Error('invalid overwrite');
        const style = document.createElement('style');
        style.textContent = 'body{hyphens:none;--marker:"++";hyphenate-character:var(--marker)}';
        document.head.appendChild(style);
        document.body.appendChild(el);
        const computed = getComputedStyle(el);
        if(computed.hyphens !== 'none' || computed.hyphenateCharacter !== '"++"') throw Error('hyphen inheritance');
        el.style.hyphens = 'initial';
        el.style.hyphenateCharacter = 'initial';
        el.style.hyphens = 'manual none';
        if(computed.hyphens !== 'manual' || computed.hyphenateCharacter !== 'auto') throw Error('hyphen reset');
        document.title = 'ok';
      } catch(e) { document.title = String(e); }
    )JS");
    if(result.title != "ok") std::fprintf(stderr,"%s\n",result.title.c_str());
    CHECK(result.title == "ok");
    CssPage page;
    const auto plain = layout(page, "", "abcd");
    const auto ink = rightmost_ink(page);
    const auto spaced = layout(page, "letter-spacing:5px;letter-spacing:invalid", "abcd");
    CHECK(ink > 0 && rightmost_ink(page) >= ink + 13);
    CHECK(std::abs(end(spaced) - end(plain) - 20) < 2);
    CHECK(std::abs(end(layout(page,"letter-spacing:25%", "abcd")) - end(spaced)) < 2);
    CHECK(end(layout(page,"letter-spacing:initial", "abcd", "letter-spacing:10px")) == end(plain));
    const auto gap = end(layout(page, "", "a b"));
    const std::string reset = "all:initial;display:block;font:20px/24px 'Courier New';width:240px;";
    const std::string inherited = "white-space:pre;letter-spacing:5px;word-spacing:10px;text-indent:25px each-line;"
        "text-align:right;line-height-step:40px;line-padding:10px;tab-size:20px";
    const auto reset_text = layout(page, reset, "a   b<br>a b", inherited);
    CHECK(start(reset_text) == 0 && end(reset_text) == gap && height(reset_text) == 24);
    CHECK(end(layout(page,reset + "white-space:pre", "x\ty", inherited)) == end(layout(page, "white-space:pre", "x\ty")));
    CHECK(end(layout(page,"word-spacing:15px", "a b")) == gap + 15);
    CHECK(end(layout(page,"word-space-transform:ideographic-space", "a b")) == gap);
    CHECK(end(layout(page,"word-space-transform:ideographic-space", "a&#x200b;b")) > gap);
    CHECK(end(layout(page,"word-space-transform:space", "a&#x200b;b")) == gap);
    CHECK(end(layout(page,"word-space-transform:none", "a&#x200b;b")) == end(layout(page,"", "ab")));
    CHECK(height(layout(page,"width:20px", "a&#x200b;b")) == 24);
    CHECK(end(layout(page,"white-space:discard", "a    b")) == end(layout(page,"", "ab")));
    CHECK(end(layout(page,"white-space:preserve-spaces", "a\t\nb")) == end(layout(page,"white-space:pre", "a  b")));
    CHECK(end(layout(page,"white-space:break-spaces discard-inner", "  a b  ")) == gap);
    CHECK(end(layout(page,"white-space:pre", "a <span style='white-space-trim:discard-before discard-after'></span> b")) == end(layout(page,"", "ab")));
    CHECK(start(layout(page, "text-indent:30px", "first")) == 30);
    const auto hanging = layout(page,"text-indent:34px hanging", "one<br>two");
    CHECK(start(hanging) == 0 && hanging.back().bounds[0] == 34);
    const auto each = layout(page,"--indent:22px each-line;text-indent:var(--indent)", "one<br>two");
    CHECK(start(each) == 22 && each.back().bounds[0] == 22);
    CHECK(height(layout(page,"line-height-step:30px", "one<br>two")) == 30);
    CHECK(start(layout(page,"line-padding:15px", "abc")) == 15);
    CHECK(start(layout(page,"direction:ltr;text-align:match-parent", "abc", "direction:rtl;text-align:start")) > 180);
    CHECK(end(layout(page,"text-align:left;text-align-last:end", "abc")) == 240);
    CHECK(end(layout(page,"text-align-last:right;text-align:center", "abc")) < 180);
    CHECK(end(layout(page,"text-align:justify-all", "a b")) == 240);
    CHECK(end(layout(page,"text-align:justify-all;text-justify:none", "a b")) == gap);
    CHECK(end(layout(page,"text-align-last:justify;text-justify:inter-word", "a b")) == 240);
    CHECK(end(layout(page,"white-space:pre;tab-size:55px", "x\ty")) == 55 + end(layout(page,"", "y")));
    CHECK(end(layout(page,"white-space:pre;tab-size:4", "x\ty")) == end(layout(page,"", "xxxxy")));
    CHECK(height(layout(page,"white-space:preserve-breaks nowrap", "a  b\nc")) == 24);
    CHECK(height(layout(page,"width:65px;text-wrap:nowrap", "abc def")) == 0);
    CHECK(height(layout(page,"width:65px;white-space:nowrap;text-wrap-mode:wrap", "abc def")) == 24);
    const auto greedy = layout(page,"width:104px;text-wrap:wrap", "aa bb cc dd");
    const auto balanced = layout(page,"width:104px;text-wrap:balance", "aa bb cc dd");
    CHECK(height(greedy) == 24 && height(balanced) == 24 && end(balanced) > end(greedy));
    CHECK(end(layout(page,"width:104px;text-wrap:pretty", "aa bb cc dd")) == end(balanced));
    CHECK(end(layout(page,"width:104px;text-wrap:stable", "aa bb cc dd")) == end(greedy));
    layout(page,"text-transform:uppercase full-width", "ab");
    page.reader.select_all();
    CHECK(page.reader.selection() == "ＡＢ");
    layout(page,"text-transform:full-size-kana", "ぁゃ");
    page.reader.select_all();
    CHECK(page.reader.selection() == "あや");
    CHECK(height(layout(page,"width:16px;line-break:normal", "中ぁ")) == 24);
    CHECK(height(layout(page,"width:16px;line-break:strict", "中ぁ")) == 0);
    CHECK(height(layout(page,"width:16px;line-break:normal", "中々")) == 0);
    CHECK(height(layout(page,"width:16px;line-break:loose", "中々")) == 24);
    CHECK(height(layout(page,"line-height-step:1e-38px", "one<br>two")) == 24);
    CHECK(height(layout(page,"width:54px", "abcdefghij")) == 0);
    for(const auto& rule : {"word-break:break-all", "overflow-wrap:anywhere", "word-wrap:break-word", "line-break:anywhere"}) {
        const auto wraps = layout(page, std::string("width:54px;") + rule, "abcdefghij");
        CHECK(wraps.size() == 3 && height(wraps) == 48 && end(wraps) <= 54);
        CHECK(wraps[0].end == 4 && wraps[1].start == 4 && wraps[2].start == 8 && wraps[2].end == 10);
        CHECK(rightmost_ink(page) > 20 && rightmost_ink(page) < 54);
        const auto middle = page.reader.text_rects(1, 3, 5);
        CHECK(middle.size() == 2 && middle[0].end == 4 && middle[1].start == 4);
    }
    CHECK(height(layout(page, "width:54px;overflow-wrap:anywhere;white-space:nowrap", "abcdefghij")) == 0);
    CHECK(height(layout(page,"width:16px;word-break:normal", "中文字")) > 0);
    CHECK(height(layout(page,"width:16px;word-break:keep-all", "中文字")) == 0);
    CHECK(end(layout(page,"text-align-last:justify;text-justify:inter-character", "abcd")) == 240);
    const auto combined = layout(page,"width:16px;word-break:break-all", "ééé");
    CHECK(combined.front().end == 2 && combined.back().end == 6);

    const auto hyphen_ink = [&](const std::string& rule, const std::string& text, const std::string& parent = "") {
        layout(page, "width:62px;" + rule, text, parent);
        page.paint();
        std::vector<COLORREF> ink;
        for(int y = 0; y < 83; ++y) for(int x = 0; x < 145; ++x) ink.push_back(page.pixel(x,y));
        return ink;
    };
    const std::string soft = "ab&shy;cd&shy;efgh";
    const auto unbroken = hyphen_ink("", "abcdefgh");
    const auto wrapped = hyphen_ink("", "abcd-<br>efgh");
    CHECK(unbroken != wrapped);
    CHECK(hyphen_ink("width:96px", soft) == unbroken);
    CHECK(hyphen_ink("hyphens:none", soft) == unbroken);
    CHECK(hyphen_ink("", soft, "hyphens:none") == unbroken);
    CHECK(hyphen_ink("white-space:nowrap", soft) == unbroken);
    CHECK(hyphen_ink("white-space:pre", soft) == unbroken);
    CHECK(hyphen_ink("hyphens:initial;hyphenate-character:auto", soft, "hyphens:none;hyphenate-character:'++'") == wrapped);
    CHECK(hyphen_ink("--mode:manual;hyphens:var(--mode);hyphens:junk", soft, "hyphens:none") == wrapped);
    CHECK(hyphen_ink("", "&shy;abcd&shy;&shy;efgh&shy;") == wrapped);
    CHECK(hyphen_ink("", soft) == wrapped);
    const auto broken = page.reader.text_rects(1,0,10);
    CHECK(broken.size() == 2 && broken[0].end == 6 && broken[1].start == 6 && broken[1].end == 10);
    CHECK(broken[0].bounds[2] == 60 && end(broken) == 48 && height(broken) == 24);
    const auto hidden = page.reader.text_rects(1,2,3);
    CHECK(hidden.size() == 1 && start(hidden) == 24 && end(hidden) == 24);
    const auto mark = page.reader.text_rects(1,5,6);
    CHECK(mark.size() == 1 && start(mark) == 48 && end(mark) == 60);
    page.reader.select_all();
    CHECK(page.reader.selection() == "ab\u00adcd\u00adefgh");
    CHECK(hyphen_ink("hyphenate-character:''", soft) == hyphen_ink("", "abcd<br>efgh"));
    const auto multiple = hyphen_ink("", "ab++<br>cd++<br>efgh");
    CHECK(hyphen_ink("--mark:'++';hyphenate-character:var(--mark);hyphenate-character:bad", soft) == multiple);
    CHECK(hyphen_ink("", soft, "hyphenate-character:'++'") == multiple);
    CHECK(hyphen_ink("", "x ab&shy;cde") == hyphen_ink("", "x ab-<br>cde"));
    CHECK(hyphen_ink("", "xx ab&shy;cde") == hyphen_ink("", "xx<br>abcde"));
    CHECK(hyphen_ink("width:74px;text-indent:12px", soft) == hyphen_ink("width:74px;text-indent:12px", "abcd-<br>efgh"));
    CHECK(hyphen_ink("word-break:break-all", soft) == hyphen_ink("", "abcde<br>fgh"));
    CHECK(hyphen_ink("overflow-wrap:anywhere", soft) == wrapped);
    CHECK(hyphen_ink("width:98px;text-transform:capitalize", soft) == hyphen_ink("", "Abcdefgh"));
    CHECK(hyphen_ink("width:98px;text-transform:capitalize", "&shy;" + soft) == hyphen_ink("", "Abcdefgh"));
    const auto justified = layout(page, "width:66px;text-align:justify-all;text-justify:inter-character", soft);
    CHECK(justified.size() == 8 && justified[3].end == 6 && justified[3].bounds[2] == 66);
    CHECK(height(justified) == 24 && end(justified) == 66);

    const auto pixels = [&](const std::string& rule, const std::string& value) {
        layout(page, "width:60px;overflow:hidden;white-space:nowrap;" + rule, value);
        page.paint();
        std::vector<unsigned char> ink;
        for(int x = 0; x < 96; ++x) for(int y = 0; y < 26; ++y)
            ink.push_back(static_cast<unsigned char>(255 - GetGValue(page.pixel(x,y))));
        return ink;
    };
    const std::string long_word = "MMMMMMMMMM";
    const auto clipped = pixels("text-overflow:clip", long_word);
    CHECK(clipped == pixels("", "MMMMM"));
    const auto ellipsis = pixels("text-overflow:ellipsis", long_word);
    CHECK(ellipsis != clipped && ellipsis == pixels("", "MMMM…"));
    CHECK(ellipsis == pixels("text-overflow:ellipsis", "MM&shy;MMMMMMMM"));
    CHECK(ellipsis == pixels("text-overflow:clip ellipsis;text-overflow:unknown", long_word));
    CHECK(ellipsis == pixels("--over:ellipsis;text-overflow:var(--over)", long_word));
    CHECK(clipped == pixels("text-overflow:ellipsis clip", long_word));
    CHECK(pixels("text-overflow:'++'", long_word) == pixels("", "MMM++"));
    CHECK(pixels("text-overflow:'++'", "MM MMMM MMMM") == pixels("", "MM ++"));
    CHECK(pixels("text-overflow:ellipsis", "MM") == pixels("", "MM"));
    CHECK(pixels("text-overflow:ellipsis;overflow:visible", long_word) == pixels("overflow:visible", long_word));
    const auto fade = pixels("text-overflow:fade(50%)", long_word);
    CHECK(fade != clipped && fade == pixels("text-overflow:fade(30px)", long_word));
    CHECK(std::equal(fade.begin(), fade.begin() + 30 * 26, clipped.begin()));
    for(int i = 30 * 26; i < 60 * 26; ++i) CHECK(fade[i] <= clipped[i]);
    CHECK(pixels("text-overflow:fade(-5px)", long_word) == clipped);
    CHECK(pixels("text-overflow:fade(1em)", long_word) == pixels("text-overflow:fade", long_word));
    CHECK(pixels("direction:rtl;text-overflow:ellipsis", long_word) == pixels("", "…MMMM"));
    CHECK(pixels("direction:rtl;text-overflow:clip ellipsis", long_word) == clipped);
    pixels("text-overflow:ellipsis", long_word);
    CHECK(end(page.reader.text_rects(1,0,1000)) == 120);
    page.reader.select_all();
    CHECK(page.reader.selection() == long_word);

    struct Decoration {
        int min_x = 520, max_x = -1, min_y = 340, max_y = -1, area = 0;
    };
    const auto decoration = [&](const std::string& style, const std::string& value = "MMMM") {
        layout(page, "line-height:48px;text-decoration:underline red 2px;text-decoration-skip-ink:none;" + style, value);
        page.paint();
        Decoration sample;
        for(int x = 0; x < 182; ++x) for(int y = 0; y < 60; ++y) {
            if(page.pixel(x,y) != RGB(255,0,0)) continue;
            sample.min_x = std::min(sample.min_x, x);
            sample.max_x = std::max(sample.max_x, x);
            sample.min_y = std::min(sample.min_y, y);
            sample.max_y = std::max(sample.max_y, y);
            ++sample.area;
        }
        return sample;
    };
    const auto base = decoration("text-underline-offset:0");
    CHECK(base.min_x == 0 && base.max_x == 47 && base.max_y - base.min_y == 1 && base.area == 96);
    CHECK(decoration("text-decoration:underline green wrong").area == base.area);
    CHECK(decoration("text-decoration:none").area == 0);
    CHECK(decoration("text-underline-offset:25%").min_y == base.min_y + 5);
    CHECK(decoration("text-underline-offset:-2px").min_y == base.min_y - 2);
    CHECK(decoration("text-underline-position:under").min_y > base.min_y + 2);
    CHECK(decoration("text-underline-position:from-font;text-decoration-thickness:from-font").area > 0);
    CHECK(decoration("text-decoration-thickness:20%").area == 192);
    const auto trimmed = decoration("text-decoration-trim:5px 3px", "M MM");
    CHECK(trimmed.min_x == 5 && trimmed.max_x == 44 && trimmed.area == 80);
    CHECK(decoration("text-decoration-skip:edges").area == 88);
    CHECK(decoration("text-decoration-skip-spaces:all", "M MM").area == 72);
    CHECK(decoration("white-space:pre;text-decoration-skip-spaces:start", " MM ").area == 72);
    CHECK(decoration("white-space:pre;text-decoration-skip-spaces:start end", " MM ").area == 48);
    CHECK(decoration("", "M<span style='text-decoration-skip-self:skip-underline'>MM</span>M").area == 48);
    const std::string object = "M<span style='display:inline-block;width:20px;height:10px'></span>M";
    CHECK(decoration("text-decoration-skip-box:all",object).area == 48);
    CHECK(decoration("text-decoration-skip-box:none",object).area == 88);
    CHECK(decoration("text-decoration-line:overline").min_y < base.min_y - 8);
    CHECK(decoration("text-decoration-line:line-through").min_y < base.min_y);
    CHECK(decoration("text-decoration-style:double").area == 2 * base.area);
    CHECK(decoration("text-decoration-style:wavy").max_y - decoration("text-decoration-style:wavy").min_y >= 3);
    for(auto pattern : {"dotted","dashed"}) {
        const auto dots = decoration(std::string("text-decoration-style:") + pattern);
        CHECK(dots.area > 0 && dots.area < base.area);
    }
    const auto skip = decoration("text-underline-offset:0;text-decoration-skip-ink:auto", "gypqj");
    CHECK(skip.area > 0 && skip.area < decoration("text-underline-offset:0;text-decoration-skip-ink:none", "gypqj").area);
}
