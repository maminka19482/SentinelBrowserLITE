#include "fixture.h"

CSS_TEST(typed_extended) {
    const auto result = css_script(R"JS(
        function eq(actual, expected) {
            if (actual !== expected) throw Error(String(actual) + ' != ' + String(expected));
        }
        function near(actual, expected) {
            if (Math.abs(actual - expected) > 1e-5 || !Number.isFinite(actual))
                throw Error(String(actual) + ' != ' + String(expected));
        }
        function rejects(f) {
            try { f(); } catch (e) { return; }
            throw Error('expected rejection of ' + String(f));
        }
        try {
            const el = document.createElement('style');
            document.head.append(el);
            el.textContent = '#box { --h: 12px; height: var(--h, var(--fallback, 5px)); width: calc(10% + 3px) }';
            const rule = el.sheet.cssRules[0];
            const map = rule.styleMap;
            eq(map === rule.styleMap, true);
            eq(map instanceof StylePropertyMap, true);
            eq(map.size, 3);
            eq(map.get('--h') instanceof CSSUnparsedValue, true);
            const ref = map.get('height')[0];
            eq(ref instanceof CSSVariableReferenceValue, true);
            eq(ref.variable, '--h');
            eq(ref.fallback[0].variable, '--fallback');
            eq(String(ref.fallback[0].fallback), '5px');
            rejects(() => new CSSVariableReferenceValue('color'));
            rejects(() => new CSSVariableReferenceValue('--p', 'red'));
            const fallback = new CSSUnparsedValue(['24px']);
            const use = new CSSUnparsedValue([new CSSVariableReferenceValue('--other', fallback)]);
            map.set('height', use);
            eq(rule.style.height, 'var(--other, 24px)');
            eq(map.get('width') instanceof CSSMathSum, true);
            eq(map.get('width').values instanceof CSSNumericArray, true);
            eq(map.get('width').values.length, 2);
            eq(map.get('width').type().percentHint, 'length');
            eq(map.get('width').type().length, 1);
            eq(map.get('width').toSum('px', 'percent').values[0].value, 3);
            rejects(() => map.get('width').to('px'));
            rejects(() => map.append('width', CSS.px(4)));
            rejects(() => map.set('width', CSS.deg(10)));
            eq(map.get('width').operator, 'sum');
            map.set('background-image', 'url("one,two.png")');
            map.append('background-image', 'linear-gradient(red, blue)');
            eq(map.getAll('background-image').length, 2);
            eq(map.get('background-image') instanceof CSSImageValue, true);
            map.delete('background-image');
            eq(rule.style.backgroundImage, '');
            const sheet = new CSSStyleSheet();
            sheet.replaceSync('div { margin-top: 8px }');
            const other = sheet.cssRules[0].styleMap;
            other.set('margin-top', CSS.cm(1));
            eq(sheet.cssRules[0].style.marginTop, '1cm');
            other.clear();
            eq(sheet.cssRules[0].style.length, 0);
            sheet.deleteRule(0);
            rejects(() => other.set('width', CSS.px(4)));
            eq(other.size, 0);

            const a = CSS.px(10), b = CSS.in(1);
            eq(a instanceof CSSNumericValue, true);
            eq(a.add(CSS.px(4)).value, 14);
            eq(a.sub(CSS.px(4)).value, 6);
            eq(a.mul(3).value, 30);
            eq(a.div(2).value, 5);
            eq(a.min(CSS.px(3)).value, 3);
            eq(a.max(CSS.px(20)).value, 20);
            eq(a.equals(CSS.px(10)), true);
            eq(b.equals(CSS.px(96)), false);
            near(a.add(b).to('px').value, 106);
            near(b.div(CSS.px(2)).to('number').value, 48);
            near(CSS.turn(0.25).add(CSS.deg(15)).to('deg').value, 105);
            near(CSS.Q(101.6).to('px').value, 96);
            eq(CSS.dvb(5).type().length, 1);
            eq(CSS.cqmin(1).unit, 'cqmin');
            eq(CSS.fr(2).type().flex, 1);
            eq(CSS.px(2).mul(CSS.cm(2)).type().length, 2);
            eq(new CSSMathInvert(CSS.ms(4)).type().time, -1);
            eq(new CSSMathNegate(3).to('number').value, -3);
            eq(new CSSMathProduct(2, 3).to('number').value, 6);
            const min = CSSNumericValue.parse('min(4px, 1in)');
            eq(min instanceof CSSMathMin, true);
            eq(min.to('px').value, 4);
            eq(CSSNumericValue.parse('max(1in, 20px)').to('px').value, 96);
            const clamp = CSSNumericValue.parse('clamp(3px, calc((2px + 1in) / 2), 40px)');
            eq(clamp instanceof CSSMathClamp, true);
            eq(clamp.lower.value, 3);
            eq(clamp.upper.value, 40);
            near(clamp.to('px').value, 40);
            eq(CSSNumericValue.parse('calc(100px - 20px * 2)').to('px').value, 60);
            rejects(() => new CSSMathSum());
            rejects(() => CSS.deg(4).add(CSS.px(1)));
            rejects(() => CSS.px(2).mul(CSS.px(2)).to('px'));
            rejects(() => CSS.px(1).div(0));
            rejects(() => CSSNumericValue.parse('calc(2px+ 1px)'));
            rejects(() => CSSNumericValue.parse('min(1px, 2s)'));
            rejects(() => CSSNumericValue.parse('1px 1px'));
            rejects(() => CSSNumericValue.parse('calc('.repeat(40) + '1px' + ')'.repeat(40)));
            const color = CSSColorValue.parse('#0044ffaa');
            eq(color instanceof CSSRGB, true);
            eq(color.g.value, 68);
            near(color.alpha.value, 100 * 170 / 255);
            eq(CSSColorValue.parse('currentcolor').value, 'currentcolor');
            rejects(() => CSSColorValue.parse('red; width:25px'));
            rejects(() => new CSSRGB(CSS.px(20), 0, 0));
            const colorSamples = [
                [CSSRGB, 'rgba(255, 0, 0, .5)'],
                [CSSHSL, 'hsl(120 100% 50% / .6)'],
                [CSSHWB, 'hwb(30deg 20% 30%)'],
                [CSSLab, 'lab(60% 15 5)'],
                [CSSLCH, 'lch(45% 20 160deg)'],
                [CSSOKLab, 'oklab(42% 0.05 -0.1)'],
                [CSSOKLCH, 'oklch(42% 0.1 40)'],
                [CSSColor, 'color(display-p3 1 .2 .3)']
            ];
            for (const [ctor, text] of colorSamples) {
                sheet.replaceSync(':root {color: ' + text + '}');
                const authored = sheet.cssRules[0].styleMap.get('color');
                eq(authored instanceof ctor, true);
                eq(String(authored), String(CSSColorValue.parse(text)));
                map.set('color', text);
                const value = map.get('color');
                eq(value instanceof ctor, true);
                eq(value instanceof CSSColorValue, true);
                value.alpha = 0.25;
                map.set('color', value);
                eq(map.get('color').alpha.value, 25);
            }
            const p3 = map.get('color');
            eq(p3.colorSpace.value, 'display-p3');
            eq(p3.channels[1].value, 20);
            p3.channels[1] = .5;
            eq(p3.channels[1].value, 50);
            rejects(() => p3.channels[0] = CSS.em(1));

            // Plain CSS Lab and HWB channels use a 0..100 scale. OKLab and
            // the typed percentage constructors take 0..1 fractions.
            eq(CSSColorValue.parse('lab(50 0 0)').l.value, 50);
            eq(CSSColorValue.parse('oklab(.5 0 0)').l.value, 50);
            eq(CSSColorValue.parse('hwb(120 25 50)').w.value, 25);
            eq(CSSColorValue.parse('lch(50 30 .5turn)').h.to('deg').value, 180);
            eq(CSSColorValue.parse('oklch(.5 .1 none)').h.value, 'none');
            eq(CSSColorValue.parse('hwb(from red 120 w b)').g.value, 255);
            eq(String(CSSColorValue.parse('/* swatch */ Lab(50%/**/-12 20 / /* alpha */ .5)')),
                'lab(50% -12 20 / 50%)');
            for (const name of ['ButtonBorder', 'Mark', 'MarkText', 'SelectedItem', 'SelectedItemText',
                                'AccentColor', 'AccentColorText']) {
                const keyword = CSSStyleValue.parse('color', name);
                eq(keyword instanceof CSSKeywordValue, true);
                eq(keyword.value, name.toLowerCase());
            }
            rejects(() => new CSSHWB(CSS.px(30), 0, 0));
            rejects(() => new CSSHWB(new CSSMathSum(CSS.deg(30), CSS.percent(10)), 0, 0));
            rejects(() => new CSSLab(CSS.number(.5), 0, 0));
            rejects(() => new CSSLCH(.5, CSS.deg(10), CSS.deg(0)));
            rejects(() => new CSSOKLab(.5, CSS.px(3), 0));
            rejects(() => new CSSOKLCH(.5, .1, CSS.percent(30)));
            for (const text of ['hwb(0, 0%, 0%)', 'lab(50%, 0, 0)', 'lch(50%, 1, 0deg)',
                                'oklab(.5, 0, 0)', 'oklch(.5, .1, 20deg)']) {
                rejects(() => CSSColorValue.parse(text));
                rejects(() => map.set('color', text));
                eq(map.get('color') instanceof CSSColor, true);
                sheet.replaceSync(':root {color: ' + text + '}');
                eq(sheet.cssRules[0].styleMap.get('color'), undefined);
            }

            const tx = CSSStyleValue.parse('transform', 'translate(3px, 4px)');
            eq(tx instanceof CSSTransformValue, true);
            eq(tx[0] instanceof CSSTranslate, true);
            eq(tx[0] instanceof CSSTransformComponent, true);
            eq(tx[0].z.value, 0);
            eq(tx.is2D, true);
            tx[0].x = CSS.px(10);
            eq(tx.toMatrix().e, 10);
            const scale = new CSSScale(2, 3);
            const rotate = new CSSRotate(CSS.deg(90));
            const transforms = new CSSTransformValue([tx[0], rotate, scale]);
            eq([...transforms.keys()].length, 3);
            eq(transforms[1].angle.value, 90);
            const m = transforms.toMatrix();
            eq(m instanceof DOMMatrix, true);
            near(m.a, 0); near(m.b, 2); near(m.c, -3); near(m.d, 0);
            near(m.e, 10); near(m.f, 4);
            const p = m.transformPoint({x: 1, y: 2});
            near(p.x, 4); near(p.y, 6);
            const back = p.matrixTransform(m.inverse());
            near(back.x, 1); near(back.y, 2);
            const nested = new DOMMatrix('translate(calc(10px + min(2px, 4px)), 1in) scale(2)');
            near(nested.e, 12); near(nested.f, 96); near(nested.a, 2);
            const singular = new DOMMatrix([0,0,0,1,1,2]).inverse();
            eq(singular.is2D, false); eq([...singular.toFloat64Array()].every(Number.isNaN), true);
            rejects(() => String(singular));
            rejects(() => DOMMatrix.fromMatrix({a:1, m11:2}));
            rejects(() => DOMMatrix.fromMatrix({is2D:true, m31:1}));
            rejects(() => new DOMMatrix('translate(20%)'));
            rejects(() => new DOMMatrix('rotate(20px)'));
            rejects(() => new DOMMatrix('scale(2,)'));
            rejects(() => new DOMMatrix('translate(2px'));
            const component = new CSSMatrixComponent(m);
            near(component.toMatrix().transformPoint({x: 1}).y, 6);
            near(new CSSSkewX(CSS.deg(45)).toMatrix().c, 1);
            near(new CSSSkewY(CSS.deg(-45)).toMatrix().b, -1);
            near(new CSSSkew(CSS.deg(45), CSS.deg(45)).toMatrix().b, 1);
            near(new CSSPerspective(CSS.px(20)).toMatrix().m34, -.05);
            const spatial = new CSSRotate(1, 0, 0, CSS.deg(90)).toMatrix();
            eq(spatial.is2D, false);
            near(spatial.transformPoint({y: 2}).z, 2);
            const complex = spatial.translate(3, 4, 5).rotateAxisAngle(2, 3, 4, 70).scale(0.5, 2, 3);
            const q = complex.inverse().transformPoint(complex.transformPoint({x:-5, y:2, z:10}));
            near(q.x, -5); near(q.y, 2); near(q.z, 10); near(q.w, 1);
            rejects(() => new CSSTranslate(CSS.px(10), CSS.percent(20)).toMatrix());
            rejects(() => tx[0].x = CSS.deg(10));
            rejects(() => new CSSScale(1, CSS.px(3)));
            rejects(() => new CSSRotate(CSS.px(30)));
            rejects(() => new CSSTransformValue([CSS.px(1)]));
            rule.style.width = '30px';
            eq(map.get('width').value, 30);
            map.set('width', new CSSMathSum(CSS.px(15), CSS.px(25)));
            const red = new CSSHSL(240, 1, .5);
            red.h = CSS.deg(0);
            map.set('background-color', red);
            const box = document.createElement('div');
            box.id = 'box';
            document.body.style.margin = '0';
            document.body.append(box);
            const baseAngle = CSS.deg(120);
            const hue = new CSSMathSum(baseAngle, CSS.turn(.25));
            const swatches = [new CSSHWB(hue, 0, 0), new CSSLab(CSS.percent(54.2905), 80.805, 69.891),
                new CSSLCH(CSS.percent(87.8184), 113.33, CSS.deg(134.39)),
                new CSSOKLab(.452014, -.032457, -.311528),
                new CSSOKLCH(.9054, .15455, CSS.deg(194.77)),
                new CSSHWB(CSS.deg(0), 0, 0, new CSSMathSum(CSS.percent(30), CSS.percent(20)))];
            eq(swatches[0].h, hue);
            eq(String(swatches[0]), 'hwb(210deg 0% 0%)');
            baseAngle.value = 210;
            eq(String(swatches[0]), 'hwb(300deg 0% 0%)');
            for (const [i, value] of swatches.entries()) {
                rejects(() => value.alpha = CSS.deg(10));
                eq(CSS.supports('background-color', String(value)), true);
                const sample = document.createElement('div');
                sample.id = 'sample' + i;
                sample.style.cssText = 'height:10px;width:20px';
                document.body.append(sample);
                let target = sample.attributeStyleMap;
                if (i % 2) {
                    const sheet = el.sheet;
                    const index = sheet.insertRule('#sample' + i + ' {background-color:black}', sheet.cssRules.length);
                    target = sheet.cssRules[index].styleMap;
                }
                target.set('background-color', value);
                const saved = target.get('background-color');
                eq(saved instanceof value.constructor, true);
                eq(String(saved), String(value));
                if (!(i % 2)) eq(String(sample.computedStyleMap().get('background-color')), String(saved));
                value.alpha = 0;
                eq(String(target.get('background-color')), String(saved));
            }
            // Copy a declaration between color schemes. Both branches must
            // survive until the renderer knows the receiving element's scheme.
            const adaptive = document.createElement('div');
            adaptive.style.cssText = 'color-scheme:dark;height:10px;width:20px';
            document.body.append(adaptive);
            const choice = 'light-dark(red, hwb(120 0% 0%))';
            map.set('background-color', choice);
            adaptive.attributeStyleMap.set('background-color', map.get('background-color'));
            map.set('background-color', red);
            document.title = 'ok';
        } catch (e) { document.title = String(e) + e.stack; }
    )JS");
    if (result.title != "ok") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "ok");
    CssPage page;
    page.load_snapshot(result.html);
    page.paint();
    CHECK(page.pixel(39, 23) == RGB(255, 0, 0));
    CHECK(page.pixel(40, 23) == RGB(255, 255, 255));
    CHECK(page.pixel(39, 24) == RGB(255, 255, 255));
    int y = 29;
    for(const auto expected : {RGB(255,0,255), RGB(255,0,0), RGB(0,255,0), RGB(0,0,255), RGB(0,255,255), RGB(255,127,127)}) {
        const auto color = page.pixel(10,y);
        CHECK(std::abs(GetRValue(color) - GetRValue(expected)) <= 1);
        CHECK(std::abs(GetGValue(color) - GetGValue(expected)) <= 1);
        CHECK(std::abs(GetBValue(color) - GetBValue(expected)) <= 1);
        y += 10;
    }
    CHECK(page.pixel(10, y) == RGB(0,255,0));
}
