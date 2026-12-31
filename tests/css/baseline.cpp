#include "fixture.h"

CSS_TEST(baseline) {
    const auto update = css_script(R"JS(
        const box = document.createElement('div');
        box.style.cssText = 'background-color:#123456;height:20px;width:50%';
        box.style.width = 'bad';
        document.body.appendChild(box);
        document.body.style.margin = '0';
        document.title = box.style.width;
    )JS");
    CHECK(update.title == "50%");
    CssPage page;
    page.load_snapshot(update.html);
    for (int width : {520, 240}) {
        page.resize(width, 340);
        page.paint();
        CHECK(page.pixel(width / 2 - 1, 10) == RGB(18, 52, 86));
        CHECK(page.pixel(width / 2, 10) == RGB(255, 255, 255));
    }

    const auto syntax = css_script(R"JS(
        const rule = document.createElement('style');
        document.head.append(rule);
        rule.textContent = '/* } */ .' + CSS.escape('1.red') + ' { background: r\\65 d; width:20px; height:12px }';
        const node = document.createElement('div');
        node.className = '1.red';
        document.body.style.margin = '0';
        document.body.append(node);
        document.title = [CSS.supports('color', 'r\\65 d'), CSS.supports('color', '/* ) */ red'),
            CSS.supports('selector(.' + CSS.escape('1.red') + ')'), CSS.supports('selector(/* ] */ ::before)'),
            CSS.supports('content', '"a\\";b"'), CSS.supports('width', '1px/*unfinished'),
            CSS.supports('color', 'red/*x*/;display:none'), CSS.supports('color', 'red\\'),
            CSS.supports('color', 'red/*\0*/'), CSS.supports('color', 'red\\\n'),
            CSS.supports('selector(div/*)*/) trailing'), rule.sheet.cssRules.length].map(Number).join('');
    )JS");
    CHECK(syntax.title == "111110000001");
    page.load_snapshot(syntax.html);
    page.paint();
    CHECK(page.pixel(5, 5) == RGB(255, 0, 0));
}
