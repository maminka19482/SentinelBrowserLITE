#include "fixture.h"
#include "document.h"
#include <chrono>
#include <thread>

static void test_animation_timing() {
    auto result = css_script(R"JS(
        function eq(a,b,label) { if (a !== b) throw Error((label || '') + ' ' + a + ' != ' + b); }
        function rejects(f) { try { f(); } catch { return; } throw Error('Expected rejection of ' + f); }
        try {
          const el = document.createElement('div'); document.body.append(el);
          const timeline = document.timeline;
          eq(timeline instanceof DocumentTimeline,true); eq(timeline instanceof AnimationTimeline,true);
          eq(timeline.currentTime >= 0,true); eq(new DocumentTimeline({originTime:1e6}).currentTime < 0,true);
          rejects(() => new KeyframeEffect({},[],0));
          rejects(() => new KeyframeEffect(el,[],{duration:-1}));
          rejects(() => new KeyframeEffect(el,[{offset:.2},{offset:.1}],100));
          rejects(() => new KeyframeEffect(el,[{easing:'steps(0)'}],100));
          const effect = new KeyframeEffect(el,[{opacity:0},{opacity:.5},{opacity:1}],
            {duration:100,delay:20,endDelay:5,fill:'both',iterations:2,direction:'alternate'});
          const frames = effect.getKeyframes();
          eq(frames.length,3); eq(frames[1].computedOffset,.5);
          frames[1].opacity = '0'; eq(effect.getKeyframes()[1].opacity,'0.5');
          eq(effect.getComputedTiming().progress,null); eq(effect.getComputedTiming().endTime,225);
          rejects(() => effect.updateTiming({delay:10, iterations:-1})); eq(effect.getTiming().delay,20);
          const a = new Animation(effect,timeline);
          eq(a.playState,'idle'); eq(a.currentTime,null); eq(a.ready instanceof Promise,true);
          a.currentTime = 10; eq(a.playState,'paused'); eq(effect.getComputedTiming().progress,0);
          a.currentTime = 70; eq(effect.getComputedTiming().progress,.5); eq(getComputedStyle(el).opacity,'0.5');
          a.currentTime = 145; eq(effect.getComputedTiming().currentIteration,1); eq(effect.getComputedTiming().progress,.75);
          a.currentTime = 225; eq(effect.getComputedTiming().progress,0);
          a.reverse(); eq(a.playbackRate,-1); eq(a.playState,'running');
          a.pause(); a.updatePlaybackRate(0); rejects(() => a.finish());
          a.updatePlaybackRate(1); a.currentTime = 70; a.commitStyles(); a.cancel();
          eq(el.style.opacity,'0.5'); eq(el.getAnimations().length,0);
          const second = el.animate({width:['10px','110px'],height:['30px','50px'],easing:'steps(4,end)'},
            {duration:1000,fill:'forwards',id:'second'});
          second.pause(); second.currentTime = 499;
          eq(getComputedStyle(el).width,'35px'); eq(getComputedStyle(el).height,'35px');
          eq(second.id,'second'); eq(el.getAnimations()[0],second); eq(document.getAnimations()[0],second);
          eq(document.body.getAnimations().length,0); eq(document.body.getAnimations({subtree:true})[0],second);
          const copy = new KeyframeEffect(second.effect);
          copy.setKeyframes([{width:'10px',height:'bogus'},{width:'1in'}]);
          eq(copy.getKeyframes()[0].height,undefined); eq(second.effect.getKeyframes()[1].width,'110px');
          second.cancel();
          const left = new KeyframeEffect(el,{width:['0px','100px']},100);
          const right = new KeyframeEffect(el,{width:['100px','200px']},100);
          const sequence = new SequenceEffect([left,right]);
          eq(sequence.firstChild,left); eq(left.nextSibling,right); eq(right.previousSibling,left);
          eq(sequence.children.item(1),right); eq(sequence.children.length,2); eq(sequence.children[0],left);
          eq(sequence.clone().children.length,2); eq(sequence.getComputedTiming().duration,200);
          const group = new GroupEffect(left.clone(),right.clone());
          eq(group.getComputedTiming().duration,100); rejects(() => group.append(group));
          const middle = left.clone(); right.before(middle); eq(sequence.children.length,3);
          middle.replace(group); eq(left.nextSibling,group); group.remove(); eq(sequence.children.length,2);
          const grouped = timeline.play(sequence); grouped.pause(); grouped.currentTime = 150;
          eq(right.getComputedTiming().localTime,50); eq(getComputedStyle(el).width,'150px'); grouped.cancel();
          const source = el.animate({opacity:[0,1]}, {duration:100,fill:'both'});
          const log = [];
          source.onfinish = e => log.push(e instanceof AnimationPlaybackEvent && e.currentTime === 100 ? 'finish':'fail');
          source.finished.then(a => log.push(a === source ? 'resolved':'wrong'));
          source.finish(); eq(source.playState,'finished'); eq(source.pending,false);
          source.onremove = () => log.push('remove');
          const replacement = el.animate({opacity:[1,0]}, {duration:100,fill:'both'});
          replacement.finish(); eq(source.replaceState,'removed'); replacement.persist(); eq(replacement.replaceState,'persisted');
          replacement.cancel();
          const cancelled = el.animate({opacity:[0,1]},100);
          cancelled.finished.catch(e => log.push(e.name));
          cancelled.oncancel = e => { log.push(e.type); document.title = log.join('/'); };
          cancelled.cancel();
          eq(log.length,0);
        } catch (e) { document.title = String(e) + e.stack; }
    )JS");
    if (result.title != "resolved/finish/remove/AbortError/cancel") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "resolved/finish/remove/AbortError/cancel");
    CHECK(result.next_ms == -1);
}

static void test_animation_pixels() {
    const auto doc = sbl::parse_document(R"HTML(
      <style>body{margin:0;background:white} #box::before{content:"";position:absolute;top:30px;width:10px;height:10px}</style>
      <div id="box" style="width:10px;height:20px;background-color:red"></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function eq(a,b,label) { if (a !== b) throw Error((label || '') + ' ' + a + ' != ' + b); }
      const box = document.getElementById('box');
      try {
        const a = box.animate({width:['10px','90px'],backgroundColor:['red','blue']},{duration:1000,fill:'both'});
        const pseudo = box.animate({left:['0px','40px'],backgroundColor:['blue','blue']},
          {duration:1000, fill:'both', pseudoElement:'::before'});
        for (const effect of [a,pseudo]) { effect.pause(); effect.currentTime = 500; }
        eq(box.style.width,'10px'); eq(box.outerHTML.includes('50px'),false);
        eq(getComputedStyle(box).width,'50px'); eq(box.computedStyleMap().get('width').value,50);
        eq(getComputedStyle(box,'::before').left,'20px');
        document.addEventListener('reset',() => { a.cancel(); pseudo.cancel(); });
        document.addEventListener('live',() => {
          const live = box.animate({width:['10px','70px']},{duration:38,fill:'forwards'});
          live.addEventListener('finish', () => document.title = getComputedStyle(box).width);
        });
        document.title = 'sampled';
      } catch (e) { document.title = String(e) + e.stack; }
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    if (result.title != "sampled") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "sampled" && result.next_ms == -1);
    page.load_snapshot(result.html); page.paint();
    CHECK(page.pixel(49,5) == RGB(128,0,128));
    CHECK(page.pixel(51,5) == RGB(255,255,255));
    CHECK(page.pixel(23,33) == RGB(0,0,255));
    result = script.event(0,"reset");
    page.load_snapshot(result.html); page.paint();
    CHECK(page.pixel(5,5) == RGB(255,0,0));
    CHECK(page.pixel(20,5) == RGB(255,255,255));
    result = script.event(0,"live");
    CHECK(result.next_ms >= 0);
    for (int n = 0; result.next_ms >= 0 && n < 12; ++n) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        result = script.tick();
    }
    CHECK(!result.interrupted && result.next_ms == -1 && result.title == "70px");
    page.load_snapshot(result.html); page.paint();
    CHECK(page.pixel(69,5) == RGB(255,0,0));
}

static void test_paint_samples() {
    const auto doc = sbl::parse_document(R"HTML(
      <style>body { margin:0; background:white } div { width:20px; height:20px; background:red }</style>
      <div id="first"></div><div id="second"></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      const box = document.getElementById('first');
      const fade = box.animate({opacity:[0,1]},{duration:1500,fill:'both'});
      fade.currentTime = 300;
      document.addEventListener('layout', () => box.animate({width:['20px','60px']},1500));
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    CHECK(!result.interrupted && !result.html.empty() && result.next_ms >= 0);
    page.load_snapshot(result.html);
    page.paint();
    const auto before = GetGValue(page.pixel(5,5));
    CHECK(before > 0 && before < 255);
    std::this_thread::sleep_for(std::chrono::milliseconds(55));
    result = script.tick();
    CHECK(!result.interrupted && result.repaint && result.html.empty());
    page.paint();
    CHECK(GetGValue(page.pixel(5,5)) < before);
    CHECK(page.pixel(5,25) == RGB(255,0,0));
    result = script.event(0,"layout");
    CHECK(!result.html.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    result = script.tick();
    CHECK(!result.interrupted && !result.html.empty());
}

static void test_pseudo_paint_samples() {
    const auto doc = sbl::parse_document(R"HTML(
      <style>body{margin:0;background:white}.pulse{position:relative;width:80px;height:80px}
        .pulse::before{content:'';position:absolute;left:40px;top:40px;width:36px;height:36px;
          background:red;opacity:.2;transform:scale(.2)}</style>
      <div id="pulse" class="pulse"></div><p>Unchanged article content</p><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      const box = document.getElementById('pulse');
      const pulse = box.animate({opacity:[.2,.7],transform:['scale(.2)','scale(.9)']},
        {duration:2000,iterations:Infinity,pseudoElement:'::before'});
      pulse.currentTime = 500;
      document.addEventListener('edit', () => { box.style.width = '90px'; });
      document.addEventListener('cancel', () => pulse.cancel());
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    CHECK(!result.interrupted && !result.html.empty() && result.next_ms >= 0);
    page.load_snapshot(result.html);
    page.paint();
    const auto before = GetGValue(page.pixel(58,58));
    const auto height = page.reader.height();
    for (int n = 0; n < 8; ++n) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        result = script.tick();
        CHECK(!result.interrupted && result.html.empty() && result.next_ms >= 0);
        CHECK(result.repaint && result.damage.has_value());
        const auto& r = *result.damage;
        page.paint({r[0],r[1],r[2],r[3]});
        CHECK(page.reader.height() == height);
    }
    CHECK(GetGValue(page.pixel(58,58)) < before);
    result = script.event(0,"edit");
    CHECK(!result.interrupted && !result.html.empty());
    page.load_snapshot(result.html);
    result = script.event(0,"cancel");
    CHECK(!result.interrupted && !result.html.empty() && result.next_ms == -1);
    page.load_snapshot(result.html);
    page.paint();
    CHECK(GetGValue(page.pixel(58,58)) >= 203 && GetGValue(page.pixel(58,58)) <= 205);
    result = script.tick();
    CHECK(!result.interrupted && result.html.empty() && result.next_ms == -1);
}

static void test_pseudo_paint_fixed_fallback() {
    const std::string markup = R"HTML(
      <style>body{margin:0;background:white}.pulse{position:relative;width:80px;height:80px}
        .pulse::before{content:'';position:absolute;left:40px;top:40px;width:36px;height:36px;
          background:red;opacity:.2;transform:scale(.2)}
        aside{position:fixed;left:120px;top:0}
        #direct::before{position:fixed;left:260px}</style>
      <div data-sbl=1 class="pulse"></div>
      <aside><section><div data-sbl=2 id="pulse" class="pulse"></div></section></aside>
      <div data-sbl=3 id="direct" class="pulse"></div><footer style="height:1000px"></footer><script>0</script>
    )HTML";
    CssPage page;
    page.load(markup);
    page.paint();
    const auto unchanged = page.pixel(58,58);
    CHECK(GetGValue(unchanged) >= 203 && GetGValue(unchanged) <= 205);
    // Reject the whole batch before mutating an earlier eligible pseudo when
    // a later target has a viewport-fixed renderer several ancestors above it.
    using Pseudo = sbl::Reader::PseudoBox;
    CHECK(!page.reader.sample_pseudo({{1,Pseudo::Before,.7f,"scale(.9)"},
                                      {2,Pseudo::Before,.7f,"scale(.9)"}}).has_value());
    CHECK(!page.reader.sample_pseudo({{3,Pseudo::Before,.7f,"scale(.9)"}}).has_value());
    page.paint();
    CHECK(page.pixel(58,58) == unchanged);
    CHECK(page.reader.sample_pseudo({{1,Pseudo::Before,.7f,"scale(.9)"}}) == true);
    page.paint();
    CHECK(GetGValue(page.pixel(58,58)) < GetGValue(unchanged));

    const auto doc = sbl::parse_document(markup);
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      const pulse = document.getElementById('pulse').animate(
        {opacity:[.2,.7],transform:['scale(.2)','scale(.9)']},
        {duration:2000,iterations:Infinity,pseudoElement:'::before'});
      pulse.currentTime = 500;
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    CHECK(!result.interrupted && !result.html.empty() && result.next_ms >= 0);
    page.load_snapshot(result.html);
    page.paint();
    const auto before = GetGValue(page.pixel(178,58));
    std::this_thread::sleep_for(std::chrono::milliseconds(55));
    result = script.tick();
    CHECK(!result.interrupted && !result.html.empty() && result.next_ms >= 0);
    page.load_snapshot(result.html);
    page.paint();
    CHECK(GetGValue(page.pixel(178,58)) < before);
}

static void test_scroll_timelines() {
    const auto doc = sbl::parse_document(R"HTML(
      <style>body{margin:0} #port{height:100px;width:120px;overflow:auto}
        #before,#after{height:150px} #item{height:20px;background:red}</style>
      <div id="port"><div id="before"></div><div id="item"></div><div id="after"></div></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function eq(a,b,label) { if (a !== b) throw Error((label || '') + ' ' + a + ' != ' + b); }
      try {
        const port = document.getElementById('port'), item = document.getElementById('item');
        const scroll = new ScrollTimeline({source:port}), view = new ViewTimeline({subject:item});
        eq(view.source,port); eq(view.startOffset.value,50); eq(view.endOffset.value,170);
        eq(new ViewTimeline({subject:item,inset:['10px','20%']}).startOffset.value,70);
        eq(scroll.duration.unit,'percent'); eq(scroll.currentTime.value,0);
        const a = item.animate({width:['20px','100px']},{timeline:scroll,fill:'both'});
        const b = item.animate({opacity:[0,1]},{timeline:view,rangeStart:'entry',rangeEnd:'entry 100%',fill:'both'});
        port.scrollTop = 60;
        eq(getComputedStyle(item).opacity,'0.5'); eq(b.currentTime.value,50);
        port.scrollTop = 110;
        eq(scroll.currentTime.value,50); eq(view.currentTime.value,50);
        eq(getComputedStyle(item).width,'60px');
        b.rangeStart = 'contain'; b.rangeEnd = 'contain 100%'; eq(b.currentTime.value,50);
        a.cancel(); b.cancel();
        document.title = 'observed';
        document.addEventListener('smooth', () => {
          let updates = 0;
          port.onscroll = () => updates++;
          port.onscrollend = () => document.title = port.scrollTop === 150 && updates > 0 ? 'scrolled' : 'failed';
          port.scrollTo({top:150,behavior:'smooth'});
        });
      } catch (e) { document.title = String(e) + e.stack; }
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    if (result.title != "observed") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "observed" && result.next_ms == -1);
    result = script.event(0,"smooth");
    CHECK(result.next_ms >= 0);
    for (int n = 0; result.next_ms >= 0 && n < 20; ++n) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        result = script.tick();
    }
    CHECK(!result.interrupted && result.next_ms == -1 && result.title == "scrolled");
}

static void test_view_transitions() {
    const auto doc = sbl::parse_document(R"HTML(
      <style>
        :root { view-transition-name:none }
        body { margin:0; background:white }
        #box { width:80px; height:60px; background:red; view-transition-name:hero; view-transition-class:card }
        #badge { width:20px; height:20px; background:white }
        :active-view-transition-type(chapter) #badge { background:lime }
        ::view-transition-group(*.card) { animation-duration:1s }
      </style>
      <div id="box"></div><div id="badge"></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function check(ok,label) { if (!ok) throw Error(label); }
      const root = document.documentElement, box = document.getElementById('box');
      const fail = e => document.title = String(e) + e.stack;
      try {
        check(CSS.supports('view-transition-name','match-element'), 'match-element');
        check(!CSS.supports('view-transition-name','one two'), 'invalid name');
        check(CSS.supports('view-transition-class','one two'), 'class list');
        check(!CSS.supports('view-transition-class','none two'), 'invalid class list');
        check(CSS.supports('view-transition-group','nearest'), 'group');
        check(!CSS.supports('view-transition-group','3px'), 'invalid group');
        check(getComputedStyle(box).viewTransitionName === 'hero', 'cascade');
        check(!root.matches(':active-view-transition'), 'inactive');
        let updates = 0;
        const skipped = document.startViewTransition(() => ++updates);
        skipped.skipTransition();
        const aborted = skipped.ready.then(() => 'unexpected', e => e.name);
        const t = document.startViewTransition({types:['chapter'],update() {
          check(document.activeViewTransition === t && root.matches(':active-view-transition'), 'active');
          check(t.types instanceof ViewTransitionTypeSet && root.matches(':active-view-transition-type(chapter)'), 'type');
          t.types.add('card'); check(root.matches(':active-view-transition-type(card)'), 'add type');
          t.types.delete('card'); check(!root.matches(':active-view-transition-type(card)'), 'remove type');
          box.style.background = 'blue';
          ++updates;
        }});
        Promise.all([aborted,skipped.updateCallbackDone,skipped.finished,t.updateCallbackDone,t.ready]).then(([name]) => {
          check(updates === 2 && name === 'AbortError', 'promises');
          document.title = 'playing';
        }).catch(fail);
        t.finished.then(() => {
          check(!document.activeViewTransition && !root.matches(':active-view-transition'), 'finished state');
          document.title = 'done';
        }).catch(fail);
        document.addEventListener('stop', () => t.skipTransition());
      } catch (e) { fail(e); }
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    if (result.title != "playing") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(!result.interrupted && result.title == "playing" && result.next_ms >= 0);
    CHECK(page.reader.load_page(result.html,page.data,16,true));
    page.paint();
    CHECK(page.pixel(10,10) == RGB(255,0,0));
    CHECK(page.pixel(10,70) == RGB(0,255,0));
    CHECK(page.reader.peak_pixels_bytes() <= (1u << 20));
    std::this_thread::sleep_for(std::chrono::milliseconds(35));
    result = script.tick();
    CHECK(!result.interrupted && result.repaint && result.html.empty());
    page.paint();
    const auto blended = page.pixel(10,10);
    CHECK(GetBValue(blended) > 0 && GetRValue(blended) > 0 && GetGValue(blended) == 0);
    result = script.event(0,"stop");
    CHECK(!result.interrupted && result.next_ms == -1 && result.title == "done");
    page.paint();
    CHECK(page.pixel(10,10) == RGB(0,0,255));
    CHECK(page.pixel(10,70) == RGB(255,255,255));
}

static void test_transient_view_rules() {
    std::string html = "<style>span{color:red}</style><body>";
    for (int i = 0; i < 2400; ++i) html += "<span style='--progress:32%;--item:1'></span>";
    const auto doc = sbl::parse_document(html + "<script>0</script>");
    sbl::Script script;
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      const s = document.createElement('style');
      s.textContent = 'span { view-transition-name:duplicate }';
      document.head.append(s);
      const invalid = document.startViewTransition();
      invalid.ready.then(() => { document.title = 'unexpected'; },e => {
        document.title = e.name;
        s.remove();
        const t = document.startViewTransition();
        t.ready.then(() => { t.skipTransition(); document.title = e.name + '/ok'; }, error => { document.title += '/' + error; });
      }).catch(error => { document.title += '/' + error; });
    )JS"});
    while (script.starting()) result = script.tick();
    if (result.title != "InvalidStateError/ok") std::fprintf(stderr, "interrupted=%d title=%s\n", result.interrupted,result.title.c_str());
    CHECK(!result.interrupted && result.title == "InvalidStateError/ok");
}

CSS_TEST(animations_extended) {
    test_animation_timing();
    test_animation_pixels();
    test_paint_samples();
    test_pseudo_paint_samples();
    test_pseudo_paint_fixed_fallback();
    test_scroll_timelines();
    test_view_transitions();
    test_transient_view_rules();
}
