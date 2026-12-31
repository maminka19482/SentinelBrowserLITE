#include "fixture.h"

namespace {

COLORREF render_condition(const std::string& condition)
{
    CssPage page;
    page.load("<style>body{margin:0}#box{width:60px;height:60px;background:#ff0000}"
              "@supports " + condition + " {#box{background:#00cc00}}</style>"
              "<div id='box'></div>");
    page.paint();
    return page.pixel(10, 10);
}

void expect_true(const std::string& condition)
{
    const auto color = render_condition(condition);
    if(color != RGB(0, 204, 0))
        std::printf("  expected supported: %s (got %06lx)\n", condition.c_str(), color);
    CHECK(color == RGB(0, 204, 0));
}

void expect_false(const std::string& condition)
{
    const auto color = render_condition(condition);
    if(color != RGB(255, 0, 0))
        std::printf("  expected unsupported: %s (got %06lx)\n", condition.c_str(), color);
    CHECK(color == RGB(255, 0, 0));
}

} // namespace

CSS_TEST(conditional4)
{
    // Valid <complex-selector> arguments.
    expect_true("selector(::before)");
    expect_true("selector(div)");
    expect_true("selector(:hover)");
    expect_true("selector(div > span::after)");
    expect_true("SELECTOR(::before)");

    // Unknown pseudo-elements and pseudo-classes make selector() false, not invalid.
    expect_false("selector(::-webkit-unknown-pseudo)");
    expect_true("not selector(::-webkit-unknown-pseudo)");
    expect_false("selector(:unknown-pseudo)");
    expect_true("not selector(:unknown-pseudo)");
    expect_false("selector(div :unknown-pseudo)");
    expect_true("not selector(div :unknown-pseudo)");

    // <selector-list> is not a <complex-selector>: a list of two selectors is unsupported.
    expect_false("selector(div, div)");
    expect_true("not selector(div, div)");
    expect_false("selector(div, span::before)");
    expect_true("not selector(div, span::before)");
    expect_false("selector()");
    expect_true("not selector()");

    // Other functions remain unsupported.
    expect_false("unknown-fn(div)");
    expect_true("not unknown-fn(div)");

    // Forgiving functional selectors still reject unknown parts inside selector().
    expect_true("selector(:is(div, span))");
    expect_false("selector(:is(div, :unknown-pseudo))");
    expect_false("selector(:is(:unknown-pseudo, div))");
    expect_false("selector(:where(:unknown-pseudo))");
    expect_true("selector(:nth-child(2n of .item))");
    expect_false("selector(:nth-child(2n of :unknown-pseudo))");
    expect_true("not selector(:nth-child(2n of :unknown-pseudo))");
    expect_false("selector(a[xlink|href])");
    expect_true("selector([lang|=en])");
    expect_true("selector(*|div)");
    expect_true("selector( DIV:hover )");
    expect_true("selector(/* comment */ ::before)");

    // Compound conditions with and/or/not and declaration tests.
    expect_true("selector(::before) and (display: block)");
    expect_true("(display: block) and selector(:hover)");
    expect_false("(display: block) and selector(:unknown-pseudo)");
    expect_true("selector(::before) or selector(div, div)");
    expect_false("selector(div, div) or selector(::-webkit-unknown-pseudo)");
    expect_true("(not selector(div, div)) and (display: block)");
    expect_true("(not selector(:unknown-pseudo)) and (not unknown-fn(div))");

    const auto query = css_script(R"JS(
        const supports = s => CSS.supports('selector(' + s + ')');
        document.title = [supports(':is(div, :unsupported)'), supports(':where(:invalid-selector)'),
                          supports('li:nth-child(2 of a, :unsupported)'), supports('a[xlink|href]'),
                          supports('div, span'), supports(':is(a, button)'), supports('[lang|=en]'),
                          supports('li:has(> :where(.a, .b))')].join('/');
    )JS");
    CHECK(query.title == "false/false/false/false/false/true/true/true");

    const auto compound = css_script(R"JS(
        const tests = ['(display:grid) and selector(:is(p, a))', 'not (foo:bar)',
            '(display:flex) and (not (unknown:inherit))', '(unknown:var(--x))',
            '(width:1px) and (width:2px) or (height:1px)', '(height:1px) trailing',
            '(width:2px) OR (height:bad)', 'not selector(:no-such-selector)',
            'selector(:is(p, :unknown)) or (color:blue)', 'display: grid',
            'not (display:bogus) and (width:1px)', '(display: flex; color: red)',
            'not (width:0', '(not (display:bad))', '(--X: 2px) and (color: red)'];
        document.title = tests.map(t => +CSS.supports(t)).join('');
    )JS");
    CHECK(compound.title == "111000111100011");
    expect_false("(unknown:inherit)");
    expect_true("not (unknown:var(--x))");
    expect_true("(display:flex) and (not (unknown:inherit))");

    CssPage page;
    page.load("<style>body{margin:0}div{width:20px;height:20px}"
              ":is(div, :unsupported){background:blue}</style><div></div>");
    page.paint();
    CHECK(page.pixel(10, 10) == RGB(0, 0, 255));
}
