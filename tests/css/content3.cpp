#include "fixture.h"
#include <string>

namespace {

constexpr COLORREF kPaper = RGB(255, 255, 255);
constexpr COLORREF kRed   = RGB(255, 0, 0);
constexpr COLORREF kLime  = RGB(0, 255, 0);

struct Row {
    int width = 0; // exact background pixels inside the pseudo-element box
    int glyph = 0; // painted text pixels inside the box
    int green = 0; // painted image pixels inside the box
};

Row measure(const CssPage& page, int row)
{
    Row result;
    const int y = row * 20 + 10;
    for(int x = 0; x < 520; ++x)
    {
        const COLORREF px = page.pixel(x, y);
        if(px == kPaper)
        {
            break;
        }
        if(px == kRed)
        {
            ++result.width;
        } else if(px == kLime)
        {
            ++result.green;
        } else
        {
            ++result.glyph;
        }
    }
    return result;
}

const char* base_style =
    "<style>body{margin:0;counter-reset:sec 7}"
    "div{height:20px;line-height:20px;font-size:16px}"
    "</style>";

std::string rule(const std::string& id, const std::string& content)
{
    return "<style>#" + id + "::before{display:inline-block;background:rgb(255,0,0);"
           "color:rgb(0,0,255);content:" + content + "}</style><div id=" + id + "></div>";
}

} // namespace

CSS_TEST(content3)
{
    // Only visual content is painted; a valid `/ <string>` alternative is not painted.
    {
        CssPage page;
        CHECK(page.load(std::string(base_style)
                        + rule("a", "\"A\" / \"ALT TEXT FOR A\"")
                        + rule("b", "\"A\"")
                        + rule("c", "\"ALT TEXT FOR A\"")
                        + rule("d", "\"A\" / \"\"")));
        page.paint();
        const Row with_alt    = measure(page, 0);
        const Row plain       = measure(page, 1);
        const Row alt_as_text = measure(page, 2);
        const Row empty_alt   = measure(page, 3);
        CHECK(with_alt.width > 0);
        CHECK(with_alt.width == plain.width);
        CHECK(with_alt.width == empty_alt.width);
        CHECK(alt_as_text.width > with_alt.width);
        CHECK(with_alt.glyph > 0);
    }

    // Escaped strings (hex escapes, escaped quotes, slashes inside strings).
    {
        CssPage page;
        CHECK(page.load(std::string(base_style)
                        + rule("a", "\"\\25BA\" / \"\"")
                        + rule("b", "\"\\25BA\"")
                        + rule("c", "\"\\\\25BA\"")
                        + rule("d", "\"A\\\"B\" / \"alt\"")
                        + rule("e", "\"A\\\"B\"")
                        + rule("f", "\"X/Y\" / \"alt\"")
                        + rule("g", "\"X/Y\"")
                        + rule("h", "\"A\" / \"say \\\"hi\\\"\"")
                        + rule("i", "\"A\" / 'single quoted'")));
        page.paint();
        const Row triangle       = measure(page, 0);
        const Row triangle_plain = measure(page, 1);
        const Row literal_esc    = measure(page, 2);
        CHECK(triangle.width > 0 && triangle.glyph > 0);
        CHECK(triangle.width == triangle_plain.width);
        CHECK(triangle.width < literal_esc.width); // U+25BA is one glyph, not six characters
        CHECK(measure(page, 3).width == measure(page, 4).width);
        CHECK(measure(page, 5).width == measure(page, 6).width);
        CHECK(measure(page, 3).width > 0 && measure(page, 5).width > 0);
        CHECK(measure(page, 7).width == measure(page, 8).width);
        CHECK(measure(page, 7).width > 0);
    }

    // Malformed slash alternatives are invalid declarations: the earlier valid content remains.
    {
        CssPage page;
        const auto fallback = [](const char* id, const char* invalid) {
            return rule(id, std::string("\"FALLBACK\";content:") + invalid);
        };
        CHECK(page.load(std::string(base_style)
                        + rule("a", "\"FALLBACK\"")
                        + fallback("bad1", "\"BAD\" / ident")
                        + fallback("bad2", "\"BAD\" / \"ok\" extra")
                        + fallback("bad3", "\"BAD\" /")
                        + fallback("bad4", "\"BAD\" / \"one\" / \"two\"")
                        + fallback("bad5", "none / \"alt\"")
                        + fallback("bad6", "\"BAD\" / 'ok' junk")
                        + fallback("bad7", "/ 'missing visual'")
                        + fallback("bad8", "bogus / 'invalid visual'")
                        + rule("g", "\"BAD\"")));
        page.paint();
        const Row expected = measure(page, 0);
        CHECK(expected.width > 0 && expected.glyph > 0);
        for(int row = 1; row <= 8; ++row)
        {
            const Row got = measure(page, row);
            CHECK(got.width == expected.width);
            CHECK(got.glyph == expected.glyph);
        }
        CHECK(measure(page, 9).width < expected.width);
    }

    // Quotes and counters keep working alongside an alternative.
    {
        CssPage page;
        CHECK(page.load(std::string(base_style)
                        + rule("a", "counter(sec) \". \" open-quote \"Title\" close-quote / \"Section title\"")
                        + rule("b", "counter(sec) \". \" open-quote \"Title\" close-quote")
                        + rule("c", "\"Section title\"")));
        page.paint();
        const Row with_alt = measure(page, 0);
        CHECK(with_alt.width > 0 && with_alt.glyph > 0);
        CHECK(with_alt.width == measure(page, 1).width);
        CHECK(with_alt.width != measure(page, 2).width);
    }

    // The second nesting level expands one text node to several. Literal text between the
    // two quote spans must stay in place when the generated child sequence changes size.
    {
        CssPage page;
        CHECK(page.load(std::string(base_style)
                        + "<style>body{quotes:'A' 'B' 'inside left' 'inside right'}</style>"
                        + rule("outer", "no-open-quote")
                        + rule("inner", "open-quote 'X' close-quote")
                        + rule("literal", "'inside leftXinside right'")
                        + rule("short", "'AXB'")));
        page.paint();
        CHECK(measure(page, 1).width == measure(page, 2).width);
        CHECK(measure(page, 1).width > measure(page, 3).width);
    }

    // ::after shares the same alternative-text handling.
    {
        CssPage page;
        CHECK(page.load(std::string(base_style)
                        + "<style>#a::after,#b::after{display:inline-block;background:rgb(255,0,0);"
                          "color:rgb(0,0,255);content:\"Z\" / \"Zed\"}</style>"
                          "<div id=a></div>"
                        + "<style>#b::after{content:\"Z\"}</style><div id=b></div>"));
        page.paint();
        const Row with_alt = measure(page, 0);
        CHECK(with_alt.width > 0 && with_alt.glyph > 0);
        CHECK(with_alt.width == measure(page, 1).width);
        CHECK(with_alt.glyph == measure(page, 1).glyph);
    }

    // A replaced visual paints its image, while the slash alternative is never painted as text.
    {
        CssPage page;
        sbl::Raster raster;
        raster.width  = 16;
        raster.height = 16;
        raster.pixels.assign(16 * 16 * 4, 0);
        for(int i = 0; i < 16 * 16; ++i)
        {
            raster.pixels[i * 4 + 0] = 0;
            raster.pixels[i * 4 + 1] = 255;
            raster.pixels[i * 4 + 2] = 0;
            raster.pixels[i * 4 + 3] = 255;
        }
        page.data.images["./img/star.png"] = std::move(raster);
        CHECK(page.load(std::string(base_style)
                        + rule("a", "url(./img/star.png) / \"New!\"")
                        + rule("b", "url(./img/star.png)")));
        page.paint();
        const Row with_alt = measure(page, 0);
        const Row plain    = measure(page, 1);
        CHECK(with_alt.green >= 16);
        CHECK(with_alt.green == plain.green);
        CHECK(with_alt.glyph == 0); // "New!" is not painted
        CHECK(page.pixel(2, 10) == kLime);
        CHECK(page.pixel(30, 10) == kPaper);
    }
}
