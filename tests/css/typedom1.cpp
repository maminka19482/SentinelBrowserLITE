#include "fixture.h"

CSS_TEST(typedom1) {
    auto u = css_script(R"JS(
    try {
        let bad = 0;
        const eq = (a, b) => { if (a !== b) ++bad; };
        const near = (a, b) => { if (!Number.isFinite(a) || Math.abs(a - b) > 1e-6) ++bad; };
        const throws = (fn) => { try { fn(); ++bad; } catch (e) {} };

        if (typeof CSSUnitValue !== 'function' || typeof StylePropertyMap !== 'function' ||
            typeof StylePropertyMapReadOnly !== 'function') ++bad;
        throws(() => new StylePropertyMap());
        throws(() => new StylePropertyMapReadOnly());
        throws(() => new CSSUnitValue(10, 'furlong'));
        throws(() => new CSSUnitValue(NaN, 'px'));
        throws(() => new CSSKeywordValue(''));

        // Absolute unit conversion.
        eq(CSS.px(96).unit, 'px');
        eq(CSS.px(96).to('px').value, 96);
        eq(CSS.px(96).to('in').value, 1);
        near(CSS.px(96).to('cm').value, 2.54);
        eq(CSS.in(1).to('pt').value, 72);
        eq(CSS.deg(180).to('turn').value, 0.5);
        eq(CSS.s(1).to('ms').value, 1000);
        eq(CSS.Hz(1000).to('kHz').value, 1);
        throws(() => CSS.em(2).to('px'));
        eq(CSS.em(2).to('em').value, 2);
        eq(Object.getOwnPropertyDescriptor(CSSUnitValue.prototype, 'unit').set, undefined);
        throws(() => CSS.px(10).to('s'));
        eq(String(CSS.px(40)), '40px');
        eq(String(CSS.percent(50)), '50%');
        eq(String(new CSSKeywordValue('AUTO')), 'auto');
        eq(CSSStyleValue.parse('width', '25px').value, 25);
        eq(CSSStyleValue.parseAll('width', '25px').length, 1);
        throws(() => CSSStyleValue.parse('width', 'not-a-length'));

        const box = document.createElement('div');
        document.body.appendChild(box);
        const m = box.attributeStyleMap;
        if (!(m instanceof StylePropertyMap) || m !== box.attributeStyleMap) ++bad;
        eq(m.size, 0);
        eq(m.get('width'), undefined);
        eq(m.has('width'), false);
        eq(m.getAll('width').length, 0);

        // Typed length setters are backed by element.style.
        m.set('width', CSS.px(40));
        m.set('height', new CSSUnitValue(20, 'px'));
        eq(box.style.width, '40px');
        eq(box.style.height, '20px');
        eq(m.get('width').value, 40);
        eq(m.get('width').unit, 'px');
        eq(m.getAll('width').length, 1);
        eq(m.size, 2);
        eq([...m][0][1][0].value, 40);
        box.setAttribute('style', 'width: not-a-length');
        eq(m.has('width'), false);

        // A retained map reflects later edits through element.style / attributes.
        box.style.width = '80px';
        eq(m.get('width').value, 80);
        box.setAttribute('style', 'width: 60px; height: 30px');
        eq(m.get('width').value, 60);
        eq(m.get('height').value, 30);

        // Read-only computed map for values the engine resolves (including var()).
        box.style.setProperty('--w', '14px');
        box.style.width = 'var(--w)';
        const cs = box.computedStyleMap();
        if (!(cs instanceof StylePropertyMapReadOnly)) ++bad;
        eq(cs.get('width').value, 14);
        eq(cs.get('width').unit, 'px');
        eq(String(cs.get('--w')), '14px');
        eq(cs.has('height'), true);
        eq(cs.get('color'), undefined);
        eq(String(m.get('width')), 'var(--w)');
        throws(() => cs.set('width', CSS.px(1)));
        throws(() => cs.delete('width'));
        throws(() => cs.clear());
        eq(box.style.width, 'var(--w)');

        // Invalid assignments preserve prior style state.
        throws(() => m.set('width', CSS.deg(45)));
        throws(() => m.set('width', CSS.px(1), CSS.px(2)));
        throws(() => m.set('width', 42));
        throws(() => m.set('width'));
        throws(() => m.set('bogus-prop', CSS.px(10)));
        eq(box.style.width, 'var(--w)');
        eq(box.style.height, '30px');
        eq(String(cs.get('width')), '14px');

        // delete / clear on the attribute map.
        m.delete('height');
        eq(box.style.height, '');
        eq(m.has('height'), false);
        eq(cs.has('height'), false);
        m.clear();
        eq(box.getAttribute('style'), null);
        eq(m.size, 0);
        eq(cs.size, 0);

        m.set('opacity', CSS.number(0.5));
        eq(m.get('opacity').unit, 'number');
        m.delete('opacity');

        m.set('width', CSS.px(40));
        m.set('height', CSS.px(40));
        m.set('background', 'red');
        document.title = String(bad);
    } catch (e) { document.title = 'EX:' + e.message; }
    )JS");
    CHECK(u.title == "0");

    CssPage page;
    page.load_snapshot("<style>body{margin:0}</style>" + u.html);
    page.paint();
    CHECK(page.pixel(10, 10) == RGB(255, 0, 0));
    CHECK(page.pixel(50, 50) == RGB(255, 255, 255));
}
