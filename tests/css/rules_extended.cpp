#include "fixture.h"

namespace {
sbl::ScriptUpdate exercise(const std::string& code) {
    const auto result = css_script(R"JS(
        const node = document.createElement('style');
        document.head.appendChild(node);
        const sheet = node.sheet, list = sheet.cssRules;
        function check(ok, what) { if (!ok) throw Error(what); }
        function rejects(fn) { try { fn(); } catch (_) { return true; } return false; }
        try {
    )JS" + code + R"JS(
            document.title = 'ok';
        } catch (e) { document.title = e + ' ' + e.stack; }
    )JS");
    if (result.title != "ok") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "ok");
    CHECK(result.fetches.empty());
    return result;
}
}

CSS_TEST(rules_extended) {
    exercise(R"JS(
        const box = document.body, parts = box.part;
        box.part = 'icon label icon'; box.className = 'main';
        check(parts instanceof DOMTokenList && parts === box.part && parts.length === 2 && parts[1] === 'label', 'part tokens');
        parts.replace('icon', 'logo'); parts.add('active'); parts.toggle('label');
        check([...parts].join() === 'logo,active' && box.getAttribute('part') === 'logo active', 'part mutation');
        check(rejects(() => parts.add('ok', 'bad token')) && !parts.contains('ok'), 'part validation');
        box.classList.add('active'); box.classList.toggle('main', true);
        check(box.className === 'main active' && String(parts) === 'logo active', 'independent token lists');
    )JS");

    exercise(R"JS(
        const target = document.body, seen = [];
        target.onanimationstart = e => seen.push(e.animationName, e.pseudoElement, e.elapsedTime);
        target.ontransitionrun = e => seen.push(e.propertyName);
        target.onscrollsnapchange = e => seen.push(e.snapTargetBlock === target && !e.snapTargetInline);
        target.oncontentvisibilityautostatechange = e => seen.push(e.skipped);
        window.onanimationstart = e => seen.push(e.target === target && e.currentTarget === window);
        const start = new AnimationEvent('animationstart', {
            animationName:'fade', pseudoElement:'::before', elapsedTime:.5, bubbles:true
        });
        check(start instanceof Event && !start.cancelable && start.bubbles, 'event inheritance');
        target.dispatchEvent(start);
        target.dispatchEvent(new TransitionEvent('transitionrun', {propertyName:'width'}));
        target.dispatchEvent(new SnapEvent('scrollsnapchange', {snapTargetBlock:target}));
        target.dispatchEvent(new ContentVisibilityAutoStateChangeEvent('contentvisibilityautostatechange', {skipped:true}));
        check(seen.join() === 'fade,::before,0.5,true,width,true,true', 'CSS event dispatch');
        check(rejects(() => new TransitionEvent('transitionend', {elapsedTime:Infinity})) &&
              rejects(() => new SnapEvent('scrollsnapchange', {snapTargetInline:{}})), 'invalid event');
    )JS");

    const auto face = exercise(R"JS(
        node.textContent = '@font-face { font-family: "Title Sans"; src: local("Title"), url("test.woff2") format("woff2") tech(variations); font-weight: 250 710; unicode-range: U+0-7F, U+41?; font-display: swap; }';
        const rule = list[0], s = rule.style;
        check(rule instanceof CSSFontFaceRule && sheet instanceof StyleSheet &&
              rule.type === CSSRule.FONT_FACE_RULE && rule.parentStyleSheet === sheet, 'face type');
        check(s instanceof CSSStyleDeclaration && s.parentRule === rule && s.length === 5 &&
              s.fontWeight === '250 710' && s[0] === 'font-family' && s.src.includes('test.woff2'), 'face descriptors');
        s.fontWeight = '2000'; s.fontDisplay = 'fade'; s.unicodeRange = 'U+9F-30';
        s.src = 'url(font) format()'; s.setProperty('font-display', 'block', 'important');
        check(s.fontWeight === '250 710' && s.fontDisplay === 'swap' && s.src.includes('test.woff2') &&
              s.unicodeRange === 'U+0-7F, U+41?', 'invalid descriptors must preserve fallback');
        s.fontWeight = '400';
        check(s.removeProperty('font-display') === 'swap' && !s.fontDisplay && s.length === 4, 'remove');
        sheet.insertRule('div { color: red }', 0);
        check(s === list[1].style && s.fontWeight === '400', 'retained face declaration');
        node.textContent = '@font-face { src: bogus; font-weight: 500; font-weight: -3; unknown: 2 }';
        check(list[0].style.length === 1 && list[0].style.fontWeight === '500', 'last valid value');
        node.textContent = '@font-face {}';
        list[0].style.cssText = 'font-size: .5 .9; size-adjust: 102%; ascent-override: normal 100%; font-feature-settings: "liga" on; font-variation-settings: "wght" 600; font-style: oblique 10deg; unknown: nope';
        check(list[0].style.length === 6, 'face cssText');
    )JS");
    CHECK(face.html.find("size-adjust: 102%") != face.html.npos);

    exercise(R"JS(
        node.textContent = '@namespace svg url("http://www.w3.org/2000/svg"); @page report:first { margin: 12pt; size: A4 landscape; @top-left { content: "Report"; } }';
        const ns = list[0], p = list[1], header = p.cssRules[0];
        check(ns instanceof CSSNamespaceRule && ns.namespaceURI === 'http://www.w3.org/2000/svg' && ns.prefix === 'svg', 'namespace');
        check(p instanceof CSSPageRule && p.selectorText === 'report:first' && p.style.size === 'A4 landscape' &&
            header instanceof CSSMarginRule && header.name === 'top-left' && header.parentRule === p, 'page');
        p.style.size = '-3in'; p.style.marks = 'crop crop';
        check(p.style.size === 'A4 landscape' && !p.style.marks, 'bad page descriptors');
        p.selectorText = 'report:left'; p.style.bleed = '2pt';
        p.insertRule('@bottom-right { content: counter(page) }', 0);
        header.style.content = '"Edited"';
        check(p.cssRules[1] === header && node.textContent.includes('"Edited"') &&
            p.cssText.includes('bleed: 2pt') && p.selectorText === 'report:left', 'page edit');
        p.deleteRule(0);
        const before = node.textContent;
        check(rejects(() => p.insertRule('@foo {}')) && rejects(() => p.insertRule('span {}')) &&
            rejects(() => { p.selectorText = 'report:bogus'; }) && before === node.textContent, 'page rollback');
    )JS");

    exercise(R"JS(
        node.textContent = '@counter-style roman { system: additive; additive-symbols: 5 V, 1 I; prefix: "["; suffix: "]"; }';
        const c = list[0];
        check(c instanceof CSSCounterStyleRule && c.type === CSSRule.COUNTER_STYLE_RULE && c.name === 'roman', 'counter');
        c.negative = '"(" ")"'; c.range = '1 9, 12 infinite'; c.pad = '2 "0"'; c.speakAs = 'numbers';
        c.additiveSymbols = '1 I, 5 V'; c.range = '8 7'; c.name = 'renamed';
        check(c.additiveSymbols === '5 V, 1 I' && c.range === '1 9, 12 infinite' && c.pad === '2 "0"' &&
              c.name === 'renamed' && node.textContent.includes('speak-as: numbers'), 'counter edits');
        node.textContent = '@counter-style nope { system: numeric; symbols: A } @counter-style ok { system: extends decimal }';
        check(list.length === 1 && list[0].name === 'ok', 'incomplete counter');
    )JS");

    exercise(R"JS(
        node.textContent = '@keyframes fade { from { opacity: 0 } 35%, 70% { opacity: .3 } to { opacity: 1 } }';
        const k = list[0], frames = k.cssRules, first = k.findRule('0%');
        check(k instanceof CSSKeyframesRule && k.type === CSSRule.KEYFRAMES_RULE && k.length === 3 &&
              first instanceof CSSKeyframeRule && first.type === CSSRule.KEYFRAME_RULE && first === frames[0], 'keyframe');
        check(k.findRule('35%,70%') === frames[1] && k.findRule('35%') === null, 'key list');
        k.name = 'fadeOut'; first.keyText = '5%'; first.style.opacity = '.4';
        k.appendRule('100% { opacity: .9 }');
        check(k.findRule('to').style.opacity === '.9', 'last key wins');
        k.deleteRule('to');
        check(k.findRule('100%').style.opacity === '1' && frames.length === 3 && frames[0] === first &&
              first.style.opacity === '.4' && node.textContent.includes('fadeOut'), 'keyframe edits');
        const before = node.textContent;
        k.appendRule('110% { color: red }'); k.appendRule('from {} to {}');
        check(node.textContent === before && k.findRule('from') === null, 'invalid keyframe');
    )JS");

    exercise(R"JS(
        node.textContent = '@scope (#main) to (.end) { @container card (width > 20em) and style(--ok: 1) { p { color: navy } } } @starting-style { b { width: 1px } } @view-transition { navigation: auto; types: article hero }';
        const scope = list[0], query = scope.cssRules[0], start = list[1], vt = list[2];
        check(scope instanceof CSSScopeRule && scope.start === '#main' && scope.end === '.end', 'scope');
        check(query instanceof CSSContainerRule && query.containerName === 'card' &&
            query.containerQuery === '(width > 20em) and style(--ok: 1)' && query.conditionText.startsWith('card'), 'container');
        query.insertRule('b { color: blue }', 1); query.cssRules[1].style.color = 'red';
        check(scope.cssText.includes('color: red') && query.cssRules[0].style.color === 'navy', 'nested edit');
        check(start instanceof CSSStartingStyleRule && start.cssRules[0].style.width === '1px', 'starting');
        check(vt instanceof CSSViewTransitionRule && vt.navigation === 'auto' && vt.types.join('/') === 'article/hero', 'view transition');
        node.textContent = '@container () {} @scope (#a) to x {} @starting-style foo {} @keyframes none {} @font-face Foo {} @namespace 42;';
        check(list.length === 0, 'invalid preludes');
        node.textContent = 'div { @page :left {} @font-feature-values Example {} @font-face {} }';
        check(list[0].cssRules.length === 0, 'disallow global definitions in a style rule');
    )JS");

    exercise(R"JS(
        node.textContent = '@font-feature-values Example Sans { @styleset { Nice: 1 2; } @annotation { marker: 7; } } @font-palette-values --brand { font-family: Example Sans; base-palette: 2; override-colors: 0 #fff, 1 teal; }';
        const ff = list[0], sets = ff.styleset, pal = list[1];
        check(ff instanceof CSSFontFeatureValuesRule && sets instanceof CSSFontFeatureValuesMap &&
              sets.get('Nice').join() === '1,2' && !sets.has('nice') && ff.annotation.size === 1, 'features');
        sets.set('More', [3, 4, 5]); sets.delete('Nice'); ff.annotation.clear();
        check(sets === ff.styleset && sets.size === 1 && [...sets.keys()][0] === 'More' &&
              node.textContent.includes('More: 3 4 5') && !ff.annotation.size, 'feature changes');
        check(rejects(() => ff.swash.set('bad', [2, 3])) && sets.size === 1, 'invalid feature');
        check(pal instanceof CSSFontPaletteValuesRule && pal.name === '--brand' && pal.basePalette === '2' &&
              pal.overrideColors.includes('teal') && pal.fontFamily === 'Example Sans', 'palette');
    )JS");

    const auto registered = exercise(R"JS(
        const box = document.createElement('div'); document.body.appendChild(box);
        document.body.style.cssText = 'margin: 0; --size: 120px; --tone: blue';
        box.style.cssText = 'width: var(--size); height: 40px; background-color: var(--tone)';
        CSS.registerProperty({ name: '--size', syntax: '<length>', inherits: false, initialValue: '64px' });
        CSS.registerProperty({ name: '--tone', syntax: '<color>', inherits: true, initialValue: 'red' });
        const cs = getComputedStyle(box);
        check(cs.width === '64px' && cs.backgroundColor === 'blue', 'registered defaults');
        box.style.setProperty('--size', '30%'); box.style.setProperty('--tone', 'invalid');
        check(cs.width === '64px' && cs.backgroundColor === 'blue', 'registered invalid');
        box.style.setProperty('--size', '2em');
        check(cs.width === '2em', 'relative computed unit');
        box.style.removeProperty('--size');
        for (const def of [
            {name: '--size', inherits: true}, {name: 'x', inherits: true},
            {name: '--bad', syntax: '<length>', initialValue: '1em', inherits: false},
            {name: '--bad', syntax: '<bogus>', initialValue: '1', inherits: false},
            {name: '--bad', syntax: '<length>', initialValue: 'red', inherits: false},
            {name: '--bad', syntax: '<color>', inherits: true},
        ]) check(rejects(() => CSS.registerProperty(def)), 'invalid registration');
    )JS");
    CssPage page;
    page.load_snapshot(registered.html);
    page.paint();
    CHECK(page.pixel(60, 10) == RGB(0, 0, 255));
    CHECK(page.pixel(68, 10) != RGB(0, 0, 255));

    const auto defaults = exercise(R"JS(
        node.textContent = '@property --size { syntax: "\\3c length>"; inherits: false; inherits: maybe; initial-value: 44px } ' +
            '@property --list { syntax: "<length>+ | auto"; inherits: true; initial-value: 1px 2px } ' +
            '@property --n { syntax: "<number>#"; inherits: true; initial-value: 1, 2, 3 } ' +
            '@property --move { syntax: "<transform-list>"; inherits: false; initial-value: translateX(1px) translateY(2px) }';
        const box = document.createElement('div'); document.body.appendChild(box);
        const cs = getComputedStyle(box), value = k => cs.getPropertyValue(k);
        check(list.length === 4 && list[0].syntax === '<length>' && !list[0].inherits, 'decoded registration');
        check(value('--list') === '1px 2px' && value('--n') === '1, 2, 3' &&
            value('--move').startsWith('translateX'), 'typed list initial');
        box.style.cssText = '--list: auto; --n: 3.4; --move: translateX(3px); --size: var(--size); ' +
            'width: var(--size); height: 20px; background: red';
        check(value('--list') === 'auto' && value('--n') === '3.4' &&
            value('--move') === 'translateX(3px)' && cs.width === '44px', 'validated typed list');
        box.style.setProperty('--n', '2 3'); box.style.setProperty('--list', 'red');
        check(value('--list') === '1px 2px' && value('--n') === '1, 2, 3', 'invalid typed list');
        document.body.style.cssText = 'margin:0';
        node.textContent = '@property --size { syntax: "<length>"; inherits: false; initial-value: 35px }';
        check(cs.width === '35px' && value('--n') === '2 3', 'stylesheet edit');
        sheet.disabled = true;
        check(cs.width === '', 'inactive registration');
        sheet.disabled = false;
        check(cs.width === '35px', 'active registration');
    )JS");
    page.load_snapshot(defaults.html);
    page.paint();
    CHECK(page.pixel(31, 10) == RGB(255, 0, 0));
    CHECK(page.pixel(39, 10) != RGB(255, 0, 0));

    const auto adopted = exercise(R"JS(
        node.textContent = '@property --gap { syntax: "<length>"; inherits: false; initial-value: 44px; } body { margin: 0 } div { background: red; height: 30px; width: var(--gap) }';
        const property = list[0];
        check(property instanceof CSSPropertyRule && property.inherits === false && property.initialValue === '44px' &&
            property.name === '--gap' && property.syntax === '<length>', 'property');
        const box = document.createElement('div'); document.body.appendChild(box);
        const a = new CSSStyleSheet(), b = new CSSStyleSheet();
        a.replaceSync('div { background: blue }'); b.replaceSync('div { background: #00ff00 }');
        document.adoptedStyleSheets = [a];
        const sheets = document.adoptedStyleSheets;
        sheets.push(b); b.disabled = true;
        check(sheets[0] === a && sheets[1] === b && document.styleSheets.length === 1, 'adopt');
        check(rejects(() => { document.adoptedStyleSheets = [sheet]; }) && sheets.length === 2 &&
              rejects(() => sheets.push(null)), 'reject linked sheets');
        check(rejects(() => Object.defineProperty(sheets, 0, {value:sheet})) && sheets[0] === a &&
            !Reflect.deleteProperty(sheets, 0) && sheets.length === 2, 'preserve indexed sheets');
        check(sheets.pop() === b && sheets.length === 1, 'remove adopted sheet');
        a.cssRules[0].style.background = '#00cc00';
    )JS");
    page.load_snapshot(adopted.html);
    page.paint();
    CHECK(page.pixel(38, 10) == RGB(0, 204, 0));
    CHECK(page.pixel(48, 10) != RGB(0, 204, 0));
}
