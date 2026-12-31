#include "fixture.h"
#include "css_mathml.h"
#include "document.h"
#include <cmath>

CSS_TEST(mathml) {
    const auto accepts = [](const std::string& name, const std::string& value) { return sbl::supports_property(name, &value); };
    for (const auto* v : {"inline math", "block math", "math", "math block"}) CHECK(accepts("display", v));
    for (const auto* v : {"math flex", "list-item math", "math math", "inline math block"}) CHECK(!accepts("display", v));
    for (const auto* v : {"0", "-2", "add(0)", "add( -1 )", "auto-add", "var(--depth)"}) CHECK(accepts("math-depth", v));
    for (const auto* v : {"1.0", "1px", "add(4,5)", "add(auto)", "add()", "add(2%)", "1 2"}) CHECK(!accepts("math-depth", v));
    for (const auto* prop : {"math-style", "math-shift"}) {
        CHECK(accepts(prop, "normal") && accepts(prop, "compact"));
        CHECK(!accepts(prop, "auto") && !accepts(prop, "compact normal"));
    }
    CHECK(accepts("font-size", "math") && accepts("font-size", "xxx-large"));
    CHECK(!accepts("font-size", "xxxx-large"));
    CHECK(!accepts("text-transform", "math-none") && !accepts("text-transform", "math-bold uppercase"));
    const auto transform = [&](const char* name, std::string source, const char* expected) {
        CHECK(accepts("text-transform", name));
        litehtml::transform_math_text(source, litehtml::math_transform_keyword(name));
        CHECK(source == expected);
    };
    transform("math-auto", "abc", "abc");
    transform("math-auto", "h", "ℎ");
    transform("math-italic", "Aα", "𝐴𝛼");
    transform("math-bold", "9a!", "𝟗𝐚!");
    transform("math-bold-italic", "A", "𝑨");
    transform("math-double-struck", "NQ0", "ℕℚ𝟘");
    transform("math-script", "Bo", "ℬℴ");
    transform("math-bold-script", "A", "𝓐");
    transform("math-fraktur", "HZ", "ℌℨ");
    transform("math-bold-fraktur", "A", "𝕬");
    transform("math-monospace", "A", "𝙰");
    transform("math-sans-serif", "A", "𝖠");
    transform("math-bold-sans-serif", "A", "𝗔");
    transform("math-sans-serif-italic", "A", "𝘈");
    transform("math-sans-serif-bold-italic", "A", "𝘼");
    transform("math-initial", "اب", "ا\U0001ee21");
    transform("math-tailed", "ج", "\U0001ee42");
    transform("math-stretched", "ب", "\U0001ee61");
    transform("math-looped", "ا", "\U0001ee80");

    CssPage page;
    const auto render = [&](const std::string& body, const std::string& rules = "") {
        page.load("<!doctype html><style>body{background:white;margin:0;font:40px Arial;color:black}" + rules + "</style>" + body);
        page.paint();
    };
    const auto box = [&](int id) { return page.reader.client_rect(id); };
    const auto width = [&](int id) { const auto r = box(id); return r[2] - r[0]; };
    const auto height = [&](int id) { const auto r = box(id); return r[3] - r[1]; };
    render("<div><i data-sbl=1></i><b data-sbl=2></b><u data-sbl=3></u></div>",
           "div{math-style:compact;--n:add(2)}i,b,u{width:1em;height:1em;display:block;font-size:math}"
           "i{math-depth:auto-add;math-depth:2px}b{math-depth:var(--n)}u{math-depth:0}");
    CHECK(std::abs(width(1) - 28.4) < 1 && std::abs(width(2) - 20.16) < 1 && width(3) == 40);
    render("<div><i data-sbl=1></i><b data-sbl=2></b></div>",
           "div{math-depth:1}i,b{display:block;width:1em;height:2px;font-size:math}i{math-depth:add(-1)}b{math-depth:auto-add}");
    CHECK(std::abs(width(1) - 56.34) < 1 && width(2) == 40);
    render("<div data-sbl=1></div>", "div{font-size:xxx-large;width:1em;height:4px}");
    CHECK(width(1) == 48);
    render("<i data-sbl=1>A</i><b data-sbl=2>B</b>", "i{display:inline math}b{display:math}");
    CHECK(page.reader.layout_box(1).inline_box && width(2) == 520 && box(2)[1] >= box(1)[3]);
    const auto pixels = [&](const std::string& body, const std::string& rules = "") {
        render(body, rules);
        unsigned result = 0;
        for (int y = 0; y < 100; ++y) for (int x = 0; x < 150; ++x) result = result * 33u + page.pixel(x, y);
        return result;
    };
    CHECK(pixels("<math><mi>X</mi></math>") == pixels("<math><mi>𝑋</mi></math>"));
    CHECK(pixels("<math><mi>X</mi></math>") != pixels("<math><mi mathvariant='normal'>X</mi></math>"));
    CHECK(pixels("<math><mi>sin</mi></math>") == pixels("<math><mi mathvariant='normal'>sin</mi></math>"));
    const std::string power = "<math><msup data-sbl=1><mi data-sbl=2>x</mi><mn data-sbl=3>2</mn></msup></math>";
    render(power);
    CHECK(width(2) > 0 && width(3) > 0 && box(2)[2] <= box(3)[0] + .1);
    CHECK(box(3)[1] < box(2)[1] && height(3) < height(2));
    const auto shift = box(2)[1] - box(3)[1];
    render(power, "math{math-shift:compact}");
    CHECK(box(2)[1] - box(3)[1] < shift);
    render("<math><msubsup><mi data-sbl=1>x</mi> <mn data-sbl=2>8</mn><mn data-sbl=3>2</mn></msubsup></math>");
    CHECK(box(1)[2] <= box(2)[0] + .1 && box(3)[3] < box(2)[1]);
    const std::string fraction = "<math data-sbl=1><mfrac><mn data-sbl=2>22</mn><mn data-sbl=3>1</mn></mfrac></math>";
    render(fraction, "mfrac{color:red}");
    CHECK(box(2)[3] < box(3)[1] && box(2)[0] < box(3)[0]);
    const auto middle = (box(2)[3] + box(3)[1]) / 2;
    CHECK(page.pixel(int(box(2)[0] + 2), int(middle)) == RGB(255,0,0));
    const auto compact = height(2);
    render(fraction, "math{display:block math;math-style:normal}");
    CHECK(width(1) == 520 && box(2)[0] > 200 && height(2) > compact);
    render("<math display=block data-sbl=1><mn data-sbl=2>2</mn></math>");
    CHECK(width(1) == 520 && box(2)[0] > 200);
    render("<math><mfrac><mn data-sbl=1>1</mn></mfrac></math>");
    CHECK(width(1) > 0 && height(1) > 0);

    // The loader used to drop the entire namespace before layout. Compare
    // ordinary HTML and a script snapshot to the direct renderer path.
    const std::string article = "<!doctype html><style>body{margin:0;font-size:40px}mfrac{color:red}</style>"
        "<math display='block'><mfrac><mi mathvariant='normal' id='num'>X</mi><mn id='den'>2</mn></mfrac></math>";
    const auto article_pixels = [&](const std::string& html) {
        page.load_snapshot(html);
        page.paint();
        unsigned red = 0;
        for (int y = 0; y < 120; ++y) for (int x = 210; x < 310; ++x)
            red += page.pixel(x, y) == RGB(255,0,0);
        return red;
    };
    const auto reference = article_pixels(article);
    CHECK(reference > 10);
    auto parsed = sbl::parse_document(article);
    CHECK(parsed.nodes.empty() && article_pixels(parsed.markup) == reference);
    auto scripted = sbl::parse_document(article + "<script>0</script>");
    CHECK(article_pixels(scripted.markup) == reference);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto update = script.start("https://example.org/", "", scripted.nodes, {R"JS(
        const topTerm = document.getElementById('num');
        const bottomTerm = document.getElementById('den');
        if (topTerm.getBoundingClientRect().bottom < bottomTerm.getBoundingClientRect().top &&
            topTerm.getAttribute('mathvariant') === 'normal') document.title = 'fraction';
        topTerm.setAttribute('class', 'term');
    )JS"});
    while (script.starting()) update = script.tick();
    CHECK(!update.interrupted && update.title == "fraction" && article_pixels(update.html) == reference);
    const auto inert = sbl::parse_document("<math onload='ignored()'><semantics><mi>x</mi>"
        "<annotation-xml encoding='text/html'><script src='absent.js'></script>"
        "<img src='absent.png'></annotation-xml></semantics></math>");
    CHECK(inert.nodes.empty() && inert.resources.empty() && inert.markup.find("absent") == std::string::npos);
}

