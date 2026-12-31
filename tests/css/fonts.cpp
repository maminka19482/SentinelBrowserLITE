#include "fixture.h"
#include <algorithm>
#include <map>

namespace {
struct TextMetrics { int ink = 0, red = 0, green = 0, right = 0, advance = 0, top = 160, baseline = 0; unsigned pixels = 0; };
TextMetrics measure(CssPage& page, const std::string& options, const std::string& text = "AVAVAV",
                    const std::string& child = "", const std::string& sheet = "") {
    page.load("<style>" + sheet + "body{margin:0;background:white}div{font:40px Arial;line-height:80px;color:black;" + options +
        "}span{" + child + "}i{display:inline-block;background:red;width:3px;height:10px}</style>"
        "<div><span>" + text + "</span><i></i></div>");
    page.paint();
    TextMetrics result;
    for(int x = 0; x < 520; ++x) for(int y = 0; y < 160; ++y) {
        const auto color = page.pixel(x,y);
        result.pixels = result.pixels * 33u + color;
        if(color == RGB(255,0,0)) { result.advance = x - 2; result.baseline = y; }
        else if(GetRValue(color) > 170 && GetGValue(color) < 130 && GetBValue(color) < 130) ++result.red;
        else if(color == RGB(0,255,0)) ++result.green;
        else if(GetRValue(color) < 150 && GetGValue(color) < 150 && GetBValue(color) < 150) {
            result.right = x;
            result.top = std::min(result.top,y);
            ++result.ink;
        }
    }
    return result;
}

// Windows releases use different CPAL indices for the same emoji. Locate
// its most common fill in the palette supplied by the installed face.
std::string dominant_entry(const CssPage& page, int width) {
    std::map<COLORREF,int> fills;
    for(int x = 0; x < width; ++x) for(int y = 0; y < 100; ++y) {
        const auto color = page.pixel(x,y);
        if(color != RGB(255,255,255)) ++fills[color];
    }
    CHECK(!fills.empty());
    const auto color = std::max_element(fills.begin(),fills.end(),[](auto& a, auto& b) { return a.second < b.second; })->first;
    char hex[9]{};
    std::snprintf(hex,sizeof hex,"%02x%02x%02xff",GetRValue(color),GetGValue(color),GetBValue(color));
    const auto palettes = sbl::css_font_values("palettes","Segoe UI Emoji");
    CHECK(palettes.size() >= 5);
    const auto first = std::stoul(palettes[2]), count = std::stoul(palettes[1]);
    std::string entries;
    for(unsigned i = 0; i < count; ++i) if(palettes[0].compare((first+i)*8,8,hex) == 0) {
        if(!entries.empty()) entries += ",";
        entries += std::to_string(i) + " lime";
    }
    CHECK(!entries.empty());
    return entries;
}
}

CSS_TEST(fonts) {
    auto result = css_script(R"JS(
      try {
        for(const [k,v,bad] of [
            ['font-family','generic(fangsong), serif','generic()'],
            ['font-family','generic(kai)','generic(kai serif)'],
            ['font-family','generic(khmer-mul)','generic("khmer-mul")'],
            ['font-family','generic(nastaliq)','generic(nonexistent)'],
            ['font-style','oblique -15deg','italic 14deg'],
            ['font-style','oblique 0deg','oblique 91deg'],
            ['font-style','oblique 0.125turn','oblique 0.5turn'],
            ['font','oblique 15deg 700 30px Arial','oblique -95deg 20px Arial'],
            ['font-variant-emoji','normal','none'], ['font-variant-emoji','unicode','default'],
            ['font-variant-emoji','text','text emoji'], ['font-variant-emoji','emoji','normal emoji'],
            ['font-variant','emoji small-caps','text unicode'],
            ['font-palette','--Custom','Custom'], ['font-palette','normal','--'],
            ['font-palette','dark','dark light'], ['font-palette','light','0'],
            ['text-rendering','auto','normal'], ['text-rendering','optimizeSpeed','speed'],
            ['text-rendering','optimizeLegibility','optimizeSpeed auto'],
            ['text-rendering','geometricPrecision','precise'],
            ['font-stretch','semi-expanded','-10%'], ['font-stretch','56%','condensed normal'],
            ['font-size-adjust','ex-height 0.6','ex-height -1'], ['font-size-adjust','ic-width from-font','from-font 1'],
            ['font-kerning','none','default'], ['font-variant-ligatures','common-ligatures contextual','no-contextual contextual'],
            ['font-variant-caps','petite-caps','small-caps all-small-caps'], ['font-variant-position','super','sup'],
            ['font-variant-numeric','slashed-zero ordinal oldstyle-nums tabular-nums','oldstyle-nums lining-nums'],
            ['font-variant-east-asian','ruby simplified full-width','jis04 traditional'],
            ['font-variant-alternates','historical-forms styleset(a, b) swash(loop)','styleset(a,)'],
            ['font-variant-alternates','character-variant(first, second) annotation(round)','annotation(a,b)'],
            ['font-variant-alternates','ornaments(small)','styleset(a b)'],
            ['font-variant-alternates','stylistic(test)','stylistic(test) stylistic(test)'],
            ['font-variant','stylistic(a) small-caps styleset(zig, zag)','swash(x) swash(y)'],
            ['font-variant','ornaments(name) historical-forms','ornaments(inherit)'],
            ['font-variant','super small-caps ordinal','none ordinal'], ['font-language-override',"'SRB'","'abcde'"],
            ['font-feature-settings',"'liga' off,'smcp' on, 'swsh' 2","'liga' 1.2"],
            ['font-feature-settings',"'kern' 0","'kern' -1"], ['font-feature-settings',"'kern' 1","'abc'"],
            ['font-variation-settings',"'wdth' 50, 'wght' 750.5","'wdth' on"],
            ['font-synthesis','weight style small-caps','weight weight'], ['font-synthesis-style','oblique-only','oblique'],
            ['font-synthesis-weight','none','weight'], ['font-synthesis-small-caps','auto','small-caps']
        ]) if(!CSS.supports(k,v) || CSS.supports(k,bad)) throw Error(k+' '+v);
        let el = document.createElement('span'); el.style.fontKerning='normal'; el.style.fontKerning='bogus';
        if(el.style.fontKerning !== 'normal') throw Error('fallback');
        document.title = 'ok';
      } catch(e) {document.title = String(e);}
    )JS");
    if(result.title != "ok") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "ok");
    CssPage page;
    const auto normal = measure(page, ""), narrow = measure(page, "font-stretch:condensed;font-stretch:bogus"),
        wide = measure(page, "--width:150%;font-stretch:var(--width)"), adjusted = measure(page,"font-size-adjust:cap-height .4"),
        hidden = measure(page,"font-size-adjust:0"), reset = measure(page,"font-stretch:150%","AVAVAV","font-stretch:initial"),
        axis = measure(page,"font-variation-settings:'wdth' 150"), kern = measure(page, "font-kerning:normal"),
        plain = measure(page,"font-kerning:none"), feature = measure(page,"font-feature-settings:'kern' on"),
        caps = measure(page,"font-variant-caps:small-caps","example"),
        nosynth = measure(page,"font-variant-caps:small-caps;font-synthesis:none","example");
    CHECK(normal.ink > 100 && narrow.ink && wide.ink);
    CHECK(narrow.right < normal.right && normal.right < wide.right);
    CHECK(narrow.advance < normal.advance && normal.advance < wide.advance);
    CHECK(adjusted.advance < normal.advance && adjusted.right < normal.right);
    CHECK(hidden.ink == 0 && hidden.advance == 0);
    const std::string latin = "@font-face{font-family:Split;src:local(Consolas);unicode-range:U+49,U+41-43}";
    const auto split = [&](const std::string& text, const std::string& sheet, const std::string& options = "") {
        return measure(page,"font-family:Split, Arial;" + options,text,"",sheet);
    };
    const auto letter_i = measure(page,"font-family:Consolas","I"), letter_w = measure(page,"","W");
    const auto pair = split("IWIW",latin);
    CHECK(pair.advance == (letter_i.advance + letter_w.advance)*2);
    CHECK(pair.ink == (letter_i.ink + letter_w.ink)*2);
    CHECK(split("WW",latin,"font-size-adjust:cap-height from-font").advance <
          split("WW",latin).advance);
    CHECK(split("II",latin,"font-size-adjust:cap-height from-font").advance == 2*letter_i.advance);
    CHECK(split("I",latin).pixels == letter_i.pixels);
    CHECK(split("WW",latin).advance == 2*letter_w.advance);
    CHECK(split("IWIW",latin,"letter-spacing:2px").advance == pair.advance + 8);
    const auto composite = split("IWIW",latin + "@font-face{font-family:Split;src:local(Arial);unicode-range:U+5?}");
    CHECK(composite.advance == pair.advance && composite.ink == pair.ink);
    CHECK(split("I",latin + "@font-face{font-family:Split;src:local(Arial);unicode-range:U+4?}").advance ==
          measure(page,"","I").advance);
    CHECK(split("W","@font-face{font-family:Split;src:local(Consolas);unicode-range:U+49;unicode-range:U+93-12}").advance == letter_w.advance);
    CHECK(split("I","@font-face{font-family:Split;src:local(Arial);font-weight:390}"
                    "@font-face{font-family:Split;src:local(Consolas);font-weight:500}").advance == letter_i.advance);
    CHECK(split("I","@font-face{font-family:Split;src:local(Consolas);size-adjust:0%}").advance == 0);
    CHECK(reset.advance == normal.advance && reset.ink == normal.ink);
    const auto reset_all = measure(page, "font-stretch:150%;font-variation-settings:'wdth' 150;font-size-adjust:0;"
        "font-variant-position:super;font-kerning:none", "AVAVAV", "all:initial;font:40px/80px Arial");
    CHECK(reset_all.advance == normal.advance && reset_all.ink == normal.ink);
    CHECK(axis.advance == wide.advance);
    CHECK(kern.ink > 100 && kern.advance < plain.advance && kern.right < plain.right);
    CHECK(feature.advance == kern.advance && feature.ink == kern.ink);
    const auto legible = measure(page,"text-rendering:optimizeLegibility;text-rendering:invalid");
    const auto fast = measure(page,"--render:optimizeSpeed;text-rendering:var(--render)");
    const auto precise = measure(page,"text-rendering:geometricPrecision");
    CHECK(legible.advance == kern.advance && legible.pixels == kern.pixels);
    CHECK(precise.ink > 100 && precise.advance < plain.advance);
    CHECK(fast.ink > 100 && fast.advance > legible.advance && fast.pixels != legible.pixels);
    CHECK(measure(page,"text-rendering:optimizeLegibility","AVAVAV","font-kerning:none").advance == plain.advance);
    CHECK(measure(page,"text-rendering:optimizeLegibility","AVAVAV","text-rendering:initial").pixels == normal.pixels);
    CHECK(measure(page,"text-rendering:optimizeLegibility","AVAVAV","text-rendering:unset").pixels == legible.pixels);
    const auto forward = measure(page,"font-style:oblique 20deg;font-style:oblique 100deg");
    const auto backward = measure(page,"--angle:-20deg;font-style:oblique var(--angle)");
    CHECK(forward.advance == normal.advance && backward.advance == normal.advance);
    CHECK(forward.pixels != normal.pixels && backward.pixels != normal.pixels && forward.pixels != backward.pixels);
    CHECK(measure(page,"font-style:oblique 20deg","AVAVAV","font-style:normal").pixels == normal.pixels);
    CHECK(measure(page,"font-style:oblique 0deg").pixels == normal.pixels);
    CHECK(measure(page,"font:oblique 20deg 40px/80px Arial").pixels == forward.pixels);
    // A missing symbol in a single-family declaration should paint and
    // advance exactly as it would with an explicit system fallback. Check
    // both an isolated glyph and a run that must return to the first face.
    for(const auto* text : {"&#x25b6;", "A&#x2b05;B", "&#x2708;"}) {
        const auto automatic = measure(page,"font-family:Georgia",text);
        const auto explicit_face = measure(page,"font-family:Georgia,'Segoe UI Symbol'",text);
        CHECK(automatic.ink && automatic.advance > 0);
        CHECK(automatic.advance == explicit_face.advance && automatic.pixels == explicit_face.pixels);
    }
    const auto symbol = measure(page,"font-variant-emoji:text","&#x2764;");
    const auto emoji = measure(page,"font-variant-emoji:emoji","&#x2764;");
    CHECK(symbol.ink && emoji.red > 100 && symbol.pixels != emoji.pixels);
    CHECK(measure(page,"font-variant:unicode","&#x2764;").pixels == symbol.pixels);
    CHECK(measure(page,"font-variant:emoji","&#x2764;").pixels == emoji.pixels);
    CHECK(measure(page,"font-variant:text","&#x2764;&#xfe0f;").pixels ==
          measure(page,"font-variant:emoji","&#x2764;&#xfe0f;").pixels);
    CHECK(measure(page,"font-variant:emoji","&#x2764;","font-variant-emoji:initial").pixels ==
          measure(page,"","&#x2764;").pixels);
    CHECK(measure(page,"font-variant:emoji").pixels == normal.pixels);
    const std::string color_face = "font-family:'Segoe UI Emoji';";
    const auto base = measure(page,color_face,"&#x2764;");
    CHECK(base.red > 100 && base.advance > 0);
    const auto colors = dominant_entry(page,base.advance);
    const std::string rule = "@font-palette-values --Tint{font-family:Missing,'Segoe UI Emoji';base-palette:0;"
        "override-colors:" + colors + ";override-colors:-1 red}";
    const auto tinted = [&](const std::string& sheet, const std::string& child = "") {
        return measure(page,color_face+"font-palette:--Tint;font-palette:invalid","&#x2764;",child,sheet);
    };
    const auto green = tinted(rule);
    CHECK(green.green > 100 && green.advance == base.advance);
    CHECK(tinted(rule,"font-palette:inherit").pixels == green.pixels);
    CHECK(tinted(rule,"font-palette:initial").pixels == base.pixels);
    CHECK(tinted(rule,"font-palette:--tint").pixels == base.pixels);
    CHECK(tinted("").pixels == base.pixels);
    CHECK(tinted("@media print{" + rule + "}").pixels == base.pixels);
    CHECK(tinted("@font-palette-values --Tint{font-family:Arial;override-colors:" + colors + "}").pixels == base.pixels);
    CHECK(measure(page,"font-palette:--Tint","AVAVAV","",rule).pixels == normal.pixels);
    const auto lower = measure(page,"font-kerning:normal","example");
    CHECK(caps.ink && nosynth.ink && caps.ink != lower.ink);
    const auto superior = measure(page, "font-variant-position:super", "1234");
    const auto figures = measure(page, "font-kerning:normal", "1234");
    CHECK(superior.ink && superior.advance < figures.advance);
    const auto script = [&](const std::string& variant, const std::string& metrics, const std::string& child = "") {
        return measure(page,"font-family:Script;" + variant,"ABCD",child,
            "@font-face{font-family:Script;src:local(Arial);" + metrics + "}");
    };
    for(const auto type : {std::string("sub"), std::string("super")}) {
        const auto variant = "font-variant-position:" + type, size = type + "script-size-override:",
                   position = type + "script-position-override:", align = "vertical-align:" + type;
        const auto small = script(variant,size + "45% normal;" + size + "-25%");
        const auto large = script(variant,size + "90%");
        CHECK(small.ink && small.advance < large.advance && small.ink < large.ink);
        CHECK(script(variant,size + "0%").ink == 0);
        CHECK(script(variant,size + "from-font;" + position + "from-font").ink > 0);
        const auto baseline = script(variant,position + "0%"), moved = script(variant,position + "25%");
        CHECK(moved.top - baseline.top == (type == "sub" ? 10 : -10));
        const auto origin = script("",position + "0%",align), shifted = script("",position + "30%",align);
        CHECK((shifted.top-shifted.baseline) - (origin.top-origin.baseline) == (type == "sub" ? 12 : -12));
        CHECK(script(variant,size + "0%","font-synthesis-position:none").ink > 0);
    }

    const std::string definitions = "@font-feature-values 'Missing', cOnSoLaS {"
        "@stylistic{Alternate:1;Alternate:-2}@styleset{Eng:1}}"
        "@media print{@font-feature-values Consolas{@stylistic{Alternate:0}}}";
    const std::string request = "font-variant-alternates:stylistic(Alternate)";
    const auto glyphs = [&](const std::string& options, const std::string& sheet, const std::string& child = "") {
        return measure(page,"font-family:Consolas;" + options,"fijlr",child,sheet).pixels;
    };
    const auto standard = glyphs("font-feature-settings:'salt' off",definitions);
    const auto alternate = glyphs("font-feature-settings:'salt' on",definitions);
    CHECK(standard != alternate);
    CHECK(glyphs(request,definitions) == alternate);
    CHECK(glyphs("font-variant:stylistic(Alternate)",definitions) == alternate);
    CHECK(glyphs(request + ";font-feature-settings:'salt' 0",definitions) == standard);
    const auto unspecified = glyphs("",definitions);
    CHECK(glyphs("font-variant-alternates:stylistic(alternate)",definitions) == unspecified);
    CHECK(glyphs(request,"") == unspecified);
    CHECK(glyphs(request,definitions,"font-variant-alternates:initial") == unspecified);
    CHECK(glyphs(request,definitions,"font-family:Arial") == glyphs("",definitions,"font-family:Arial"));
    CHECK(glyphs(request,definitions + "@font-feature-values Consolas{@stylistic{Alternate:0}}") == standard);
    CHECK(glyphs(request,"@media screen{" + definitions + "}") == alternate);
    const auto styleset = measure(page,"font-family:Consolas;font-variant:styleset(Eng)","&#330;","",definitions);
    CHECK(styleset.pixels == measure(page,"font-family:Consolas;font-feature-settings:'ss01' 1","&#330;").pixels);
    CHECK(styleset.pixels != measure(page,"font-family:Consolas;font-feature-settings:'ss01' 0","&#330;").pixels);
}
