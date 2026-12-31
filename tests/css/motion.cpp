#include "fixture.h"
#include <cmath>

namespace {
sbl::ScriptUpdate exercise_motion(const std::string& code) {
    auto result = css_script(R"JS(
        const style = document.createElement('style'), el = document.createElement('div');
        document.head.append(style); document.body.append(el);
        function eq(a,b) { if (a !== b) throw Error(JSON.stringify(a) + ' != ' + JSON.stringify(b)); }
        try {
    )JS" + code + R"JS(
            document.title = 'ok';
        } catch(e) { document.title = String(e) + e.stack; }
    )JS");
    if (result.title != "ok") std::fprintf(stderr, "%s\n%.100s\n", result.title.c_str(),code.c_str());
    CHECK(result.title == "ok");
    return result;
}
}

CSS_TEST(motion) {
    auto sample = [](const char* text,double t) { return sbl::css_easing(text,t).value_or(-99); };
    CHECK(sample("linear(0, .4 30%, .6, 1)", .65) > .5999);
    CHECK(std::abs(sample("cubic-bezier(.5,0,.5,1)",.5) - .5) < 1e-7);
    CHECK(sample("step-start",0) == 1);
    CHECK(sample("steps(2,jump-both)",0) == 1./3);
    CHECK(sample("steps(2,jump-none)",.5) == 1);
    CHECK(sample("linear(0, 1 50%, 0 50%, 1)",.5) == 0);
    for (auto invalid : {"linear(1)", "linear(1,,0)", "linear(1 2 3)", "steps(1, jump-none)",
            "steps(-1)", "steps(2.5, start)", "steps()", "cubic-bezier(.5,1,1.1,0)", "ease bogus"})
        CHECK(sample(invalid,.5) == -99);
    CHECK(!sbl::complete_css_query("{a}"));
    CHECK(sbl::complete_css_query("fn({a,b},c)"));
    CHECK(!sbl::complete_css_query("fn({a,b),c}"));
    CHECK(sbl::supports_condition("(animation: fade 1s 2s linear alternate both)"));
    CHECK(sbl::supports_condition("(transition: width 2s steps(4,end) 200ms)"));
    exercise_motion(R"JS(
        const s = el.style;
        s.animation = 'fade 2s ease-in -1s alternate infinite both paused, move 500ms steps(4, end)';
        eq(s.animationDuration,'2s, 500ms'); eq(s.animationDelay,'-1s, 0s'); eq(s.animationName,'fade, move');
        eq(s.animationDirection,'alternate, normal'); eq(s.animationPlayState,'paused, running');
        eq(getComputedStyle(el).animationDuration,'2s, 500ms');
        s.animationDuration = '1s'; s.animationDuration = '-3s'; eq(s.animationDuration,'1s');
        s.transition = 'width 2s ease-in -1s allow-discrete';
        eq(s.transitionDuration,'2s'); eq(s.transitionBehavior,'allow-discrete');
        for (const [k,v] of [['animation','foo bar'],['animation','-3s shake'],['animation-iteration-count','-2'],
            ['animation-name','a,'],['animation-duration','20px'],['animation-range','x 10%'],
            ['animation-timeline','scroll(foo)'],['animation-timeline','view(1px x 2px)'],
            ['scroll-timeline-name','foo'],['scroll-timeline','--a bad'],['view-timeline-inset','2s'],
            ['timeline-scope','none, --a'],['transition','width 1s 2s 3s'],['transition-property','none, all'],
            ['transition-behavior','automatic']]) if (CSS.supports(k,v)) throw Error(k+': '+v);
    )JS");
    const auto box = exercise_motion(R"JS(
        style.textContent = 'body{margin:0;background:white} @keyframes grow { from {width:10px} to {width:90px} } ' +
          '@supports (animation-name: grow) { #bar { animation: grow 1s linear both paused; background:red; height:10px } }';
        el.id = 'bar';
        const a = el.getAnimations()[0];
        eq(a instanceof CSSAnimation,true); eq(a.animationName,'grow'); eq(a.playState,'paused');
        eq(a.effect.getTiming().duration,1000); eq(a.effect.getKeyframes().length,2);
        eq(getComputedStyle(el).animationName,'grow');
        a.currentTime = 500; eq(getComputedStyle(el).width,'50px'); eq(el.style.width,'');
        const rule = style.sheet.cssRules[1];
        rule.findRule('to').style.width = '130px';
        eq(el.getAnimations()[0],a); eq(getComputedStyle(el).width,'70px');
        el.style.animationName = 'none'; eq(el.getAnimations().length,0); eq(a.playState,'idle');
        el.style.animationName = 'grow'; el.getAnimations()[0].currentTime = 250;
        eq(getComputedStyle(el).width,'40px');
    )JS");
    CssPage page;
    page.load_snapshot(box.html);
    page.paint();
    CHECK(page.pixel(39,4) == RGB(255,0,0));
    CHECK(page.pixel(40,4) == RGB(255,255,255));
    exercise_motion(R"JS(
        style.textContent = '@keyframes grow-2 {from {width:20px} to {width:80px}}';
        document.body.insertBefore(document.createElement('span'),el);
        el.setAttribute('data-prefix', 'grow-');
        el.style.cssText = '--prefix: "grow-"; animation-name:ident(var(--prefix) sibling-index());' +
          'animation-duration:1s; animation-fill-mode:both; animation-timing-function: linear; animation-play-state:paused';
        const first = el.getAnimations()[0];
        eq(first.animationName,'grow-2'); eq(getComputedStyle(el).animationName,'grow-2');
        first.currentTime = 500; eq(getComputedStyle(el).width,'50px');
        const computed = getComputedStyle(el);
        for (const [value, expected] of [['ident(3 xyz)','\\33 xyz'], ['ident(5px)','none'], ['ident("")','none'],
            ['ident("a b")','a\\ b'], ['ident(ident(-- foo) calc(1 + 2))','--foo3'],
            ['ident(attr(data-prefix type(*)) sibling-count())','grow-2']]) {
          el.style.viewTransitionName = value;
          eq(computed.viewTransitionName, expected);
        }
        el.style.setProperty('--grow-2','blue');
        el.style.setProperty('--result','var(ident(-- attr(data-prefix) sibling-count()))');
        eq(computed.getPropertyValue('--result'),'blue');
        document.body.insertBefore(document.createElement('span'),el);
        eq(computed.animationName,'grow-3'); eq(el.getAnimations().length,0);
    )JS");
    const auto transition = exercise_motion(R"JS(
        el.style.cssText = 'width:10px;height:12px;background:blue;transition:width 2s linear';
        document.body.style.margin = '0';
        el.style.width = '90px';
        const t = el.getAnimations()[0];
        eq(t instanceof CSSTransition,true); eq(t.transitionProperty,'width');
        t.pause(); t.currentTime = 1000;
        eq(getComputedStyle(el).width,'50px'); eq(el.style.width,'90px');
        el.style.width = '150px'; eq(t.playState,'idle');
        const u = el.getAnimations()[0]; u.pause(); u.currentTime = 1000;
        eq(getComputedStyle(el).width,'100px');
    )JS");
    page.load_snapshot(transition.html);
    page.paint();
    CHECK(page.pixel(99,6) == RGB(0,0,255));
    CHECK(page.pixel(100,6) == RGB(255,255,255));
    exercise_motion(R"JS(
        const sheet = new CSSStyleSheet();
        sheet.replaceSync('@keyframes shift { from {left:0} to {left:100px} } div {animation: shift 1s paused both; animation-timeline: --track; animation-range: entry 10% exit 75%}');
        document.adoptedStyleSheets = [sheet];
        document.body.style.scrollTimeline = '--track inline';
        eq(document.body.style.scrollTimelineAxis,'inline');
        const a = el.getAnimations()[0];
        eq(a.timeline instanceof ScrollTimeline,true); eq(a.timeline.axis,'inline'); eq(a.timeline.source,document.body);
        eq(a.rangeStart.rangeName,'entry'); eq(a.rangeEnd.offset.value,75);
        sheet.disabled = true; eq(el.getAnimations().length,0);
        sheet.disabled = false; eq(el.getAnimations().length,1);
        el.remove(); eq(el.getAnimations().length,0);
    )JS");
}
