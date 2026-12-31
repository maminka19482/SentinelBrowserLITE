#include "fixture.h"
#include "document.h"
#include <memory>

namespace {

COLORREF render(const std::string& html, int width = 400)
{
    CssPage page;
    page.resize(width, 340);
    page.load_snapshot(html);
    page.paint();
    return page.pixel(10, 10);
}

} // namespace

CSS_TEST(conditional3)
{
    // A long sheet can be consumed rule by rule. Missing names inside an
    // alternative or negation must not discard the matching selector. The
    // trailing import is too late even if the preceding rule cannot match.
    {
        CssPage page;
        page.data.resource_slots = 4;
        std::string html = "<!doctype html><style>/* lead */.absent{color:red}@import 'late.css';";
        for (int i = 0; i < 5000; ++i)
            html += ".unused" + std::to_string(i) + " > #x{background:url('data:,;}');color:blue}";
        html += "@media(min-width:400px){@supports(display:block){.absent,div:is(.hit,.no):not(#none){"
                "background:red;& > span{display:block;width:15px;height:15px;background:blue}}}}"
                "body{margin:0}</style><div class=hit><span></span></div>";
        page.load(html);
        page.paint();
        CHECK(page.pixel(10,10) == RGB(0,0,255) && page.pixel(20,10) == RGB(255,0,0));
        CHECK(page.reader.take_style_requests().empty() && page.reader.take_image_requests().empty());
        page.resize(310,200);
        page.paint();
        CHECK(page.pixel(10,10) == RGB(255,255,255));
    }
    // CSSRule constants and condition rule interfaces on a connected style sheet.
    {
        const auto u = css_script(R"JS(
            const style = document.createElement('style');
            document.head.appendChild(style);
            style.textContent = '@media (min-width: 500px) { div { color: red } }'
                + '@supports (display: grid) { span { color: blue } }';
            const sheet = style.sheet, rules = sheet.cssRules;
            if (CSSRule.MEDIA_RULE !== 4 || CSSRule.SUPPORTS_RULE !== 12) throw Error('constants');
            const media = rules[0], supports = rules[1];
            if (!(media instanceof CSSMediaRule) || !(media instanceof CSSConditionRule) ||
                !(media instanceof CSSGroupingRule) || media.type !== CSSRule.MEDIA_RULE ||
                media.conditionText !== '(min-width: 500px)' || media.parentStyleSheet !== sheet ||
                media.parentRule !== null || media.cssRules.length !== 1 ||
                !(media.cssRules[0] instanceof CSSStyleRule)) throw Error('media rule');
            if (!(supports instanceof CSSSupportsRule) || !(supports instanceof CSSConditionRule) ||
                supports.type !== CSSRule.SUPPORTS_RULE ||
                supports.conditionText !== '(display: grid)' ||
                supports.parentStyleSheet !== sheet || supports.cssRules.length !== 1)
                throw Error('supports rule');
            if (!CSS.supports('(display: grid)') || CSS.supports('(unknown-feature: 1)'))
                throw Error('CSS.supports');
            if (supports.matches !== true) throw Error('supports match');
            if (supports.insertRule('p { color: green }', 0) !== 0 ||
                supports.cssRules.length !== 2 || supports.cssRules[0].style.color !== 'green')
                throw Error('insertRule');
            supports.deleteRule(0);
            if (supports.cssRules.length !== 1 || !style.textContent.includes('span { color: blue }'))
                throw Error('deleteRule');
            supports.conditionText = '(unknown-feature: 1)';
            if (supports.matches !== false || supports.conditionText !== '(unknown-feature: 1)' ||
                !style.textContent.includes('@supports (unknown-feature: 1)'))
                throw Error('supports edit');
            document.title = 'ok';
        )JS");
        CHECK(u.title == "ok");
    }

    // Connected CSSMediaRule.media identity, edits through both interfaces and rollback.
    {
        const auto u = css_script(R"JS(
            const style = document.createElement('style');
            document.head.appendChild(style);
            style.textContent = '@media screen, print { p { color: red } } @media print {}';
            const rule = style.sheet.cssRules[0], ml = rule.media;
            const sibling = style.sheet.cssRules[1];
            if (!(ml instanceof MediaList) || rule.media !== ml || ml.length !== 2 ||
                ml.item(0) !== 'screen' || ml.item(1) !== 'print' ||
                ml.toString() !== 'screen, print') throw Error('media list');
            ml.appendMedium('all');
            ml.deleteMedium('print');
            if (sibling.conditionText !== 'print' || rule.media !== ml || ml.mediaText !== 'screen, all' ||
                !style.textContent.includes('@media screen, all')) throw Error('list edits');
            rule.conditionText = 'screen and (min-width: 100px)';
            if (rule.media !== ml || ml.mediaText !== 'screen and (min-width: 100px)' ||
                !style.textContent.includes('(min-width: 100px)')) throw Error('conditionText sync');
            ml.mediaText = 'print';
            if (rule.media !== ml || rule.conditionText !== 'print' ||
                !style.textContent.includes('@media print')) throw Error('mediaText edit');
            rule.cssText = '@media (min-width: 700px) { p { color: blue } }';
            if (rule.media !== ml || ml.mediaText !== '(min-width: 700px)' ||
                rule.cssRules[0].style.color !== 'blue') throw Error('cssText retains media');
            rule.media = 'all';
            if (rule.media !== ml || ml.mediaText !== 'all' || rule.conditionText !== 'all')
                throw Error('media assignment');
            document.title = 'ok';
        )JS");
        CHECK(u.title == "ok");

        const auto rollback = css_script(R"JS(
            const style = document.createElement('style');
            document.head.appendChild(style);
            const before = '@media screen { p { color: red } } ' + 'p { color: #123456 } '.repeat(47);
            style.textContent = before;
            const rule = style.sheet.cssRules[0], ml = rule.media;
            if (ml.mediaText !== 'screen') throw Error('setup');
            let threw = 0;
            try { ml.mediaText = 'screen, all'; } catch (e) { ++threw; }
            try { ml.appendMedium('all'); } catch (e) { ++threw; }
            if (threw !== 2 || ml.mediaText !== 'screen' || rule.conditionText !== 'screen' ||
                style.textContent !== before) throw Error('rollback');
            document.title = 'ok';
        )JS");
        CHECK(rollback.title == "ok");
    }

    // Width-dependent condition evaluation and rendered result after editing a condition.
    {
        const std::string markup = R"HTML(<style>body{margin:0}
#box{width:40px;height:40px;background:#ff0000}
@media (min-width: 480px) {#box{background:#00cc00}}
#s{color:red}
@supports (display: grid) {#s{color:green}}
@supports (unknown-feature: 1) {#s{color:blue}}
</style><div id="box"></div><span id="s"></span><script>0</script>)HTML";
        const auto doc = sbl::parse_document(markup);
        sbl::PageData data;
        sbl::Reader view;
        view.resize(400, 340);
        CHECK(view.load_page(doc.markup, data, 16));
        sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &view);
        const auto start = script.start("https://example.org/", "", doc.nodes, {R"JS(
            const sheet = document.styleSheets[0], rules = sheet.cssRules;
            const media = rules[2], ok = rules[4], no = rules[5], ml = media.media;
            if (media.type !== CSSRule.MEDIA_RULE || ok.type !== CSSRule.SUPPORTS_RULE ||
                no.type !== CSSRule.SUPPORTS_RULE) throw Error('types');
            function report() {
                document.title = [media.matches, ok.matches, no.matches,
                                  media.media === ml, media.media.mediaText].join('/');
            }
            window.onresize = function () {
                if (innerWidth === 350) media.conditionText = '(min-width: 300px)';
                report();
            };
            report();
        )JS"}, {400, 340, 96});
        CHECK(start.title == "false/true/false/true/(min-width: 480px)");
        CHECK(render(start.html, 400) == RGB(255, 0, 0));

        view.resize(500, 340);
        CHECK(script.resize({500, 340, 96}).title == "true/true/false/true/(min-width: 480px)");
        CHECK(render(start.html, 500) == RGB(0, 204, 0));

        view.resize(350, 340);
        const auto edited = script.resize({350, 340, 96});
        CHECK(edited.title == "true/true/false/true/(min-width: 300px)");
        CHECK(edited.html.find("(min-width: 300px)") != edited.html.npos);
        CHECK(render(edited.html, 400) == RGB(0, 204, 0));

        view.resize(200, 340);
        CHECK(script.resize({200, 340, 96}).title == "false/true/false/true/(min-width: 300px)");
    }
}
