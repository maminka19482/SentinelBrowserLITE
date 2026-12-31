#include "fixture.h"
#include "document.h"
#include <algorithm>
#include <chrono>

namespace {
void observer_stress() {
    std::string html = "<style>body{margin:0}div{height:20px}</style>";
    for (int i = 0; i < 512; ++i) html += "<div></div>";
    auto doc = sbl::parse_document(html + "<script>0</script>");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(),{},&page.reader);
    auto result = script.start("https://example.org/","",std::move(doc.nodes),{R"JS(
        onerror = msg => document.title = 'error ' + msg;
        const rows = document.getElementsByTagName('div');
        let calls = 0, entries = 0, visible = 0, resized = 0;
        const seen = new WeakSet();
        const io = new IntersectionObserver(batch => {
          ++calls;
          entries += batch.length;
          for (const e of batch) {
            if (e.intersectionRatio === 1) {
              if (!seen.has(e.target)) { ++visible; seen.add(e.target); }
            } else if (seen.delete(e.target)) --visible;
          }
          if (visible !== 17) throw Error('visible ' + visible);
        },{threshold:[0,0.5,1]});
        const ro = new ResizeObserver(batch => resized += batch.length);
        for (const el of rows) io.observe(el);
        for (let i = 0; i < 128; ++i) ro.observe(rows[i]);
        document.addEventListener('stop',() => {
          if (!document.title) document.title = [calls,entries,visible,resized].join();
          io.disconnect(); ro.disconnect();
        });
    )JS"},{520,340,96},{},{},{},{},true);
    while (script.starting()) result = script.tick();
    CHECK(!result.interrupted && result.next_ms == 0);
    result = script.tick();
    CHECK(!result.interrupted && result.next_ms == -1 && result.title.empty());
    using Clock = std::chrono::steady_clock;
    std::array<double,120> timings{};
    const auto initial = script.heap_sample();
    CHECK(initial);
    for (int i = 0; i < static_cast<int>(timings.size()); ++i) {
        page.reader.scroll_to(20*(i+1));
        const auto start = Clock::now();
        script.viewport_scrolled();
        script.viewport_scrolled();
        result = script.tick();
        timings[i] = std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        CHECK(!result.interrupted && result.next_ms == -1 && result.title.empty());
    }
    const auto final = script.heap_sample();
    CHECK(final);
    std::sort(timings.begin(),timings.end());
    std::printf("512 targets, 120 scrolls: p50=%.3fms p95=%.3fms heap=%zu -> %zu bytes\n",
                timings[59],timings[113],initial->allocated,final->allocated);
    CHECK(final->allocated <= initial->allocated + 65536);
    CHECK(script.layout_changed());
    result = script.tick();
    CHECK(!result.interrupted && result.next_ms == -1 && result.title.empty());
    result = script.event(0,"stop");
    // One initial batch, three transitions at the first step, four thereafter.
    if (result.title != "121,991,17,128") std::fprintf(stderr,"got %s\n",result.title.c_str());
    CHECK(result.title == "121,991,17,128");
    CHECK(!script.layout_changed() && result.next_ms == -1 && script.tick().next_ms == -1);
}
}

CSS_TEST(intersections) {
    const auto doc = sbl::parse_document(R"HTML(
        <style>body{margin:0} #clip{width:100px;height:40px;overflow:auto;border:2px solid}
        #spacer{height:60px} #mark{width:50px;height:40px} #after{height:80px}
        #bottom{position:absolute;top:360px;left:0;width:60px;height:40px}
        #hidden{display:none} #end{height:1200px}</style>
        <div id="clip"><div id="spacer"></div><div id="mark"></div><div id="after"></div></div>
        <div id="bottom"></div><div id="hidden"></div><div id="end"></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(),{},&page.reader);
    auto result = script.start("https://example.org/","",doc.nodes,{R"JS(
        function check(value,msg) { if (!value) throw Error(msg); }
        function fails(fn,name) { try { fn(); } catch(e) { if (e.name === name) return; } throw Error('expected '+name); }
        const clip = document.getElementById('clip'), mark = document.getElementById('mark');
        const bottom = document.getElementById('bottom'), hidden = document.getElementById('hidden');
        const detached = document.createElement('img');
        onerror = message => document.title = 'ERROR ' + message;
        const noop = () => {};
        fails(() => new IntersectionObserver(null),'TypeError');
        fails(() => new IntersectionObserver(noop,{root:window}),'TypeError');
        fails(() => new IntersectionObserver(noop,{threshold:[1.1]}),'RangeError');
        fails(() => new IntersectionObserver(noop,{threshold:NaN}),'TypeError');
        fails(() => new IntersectionObserver(noop,{rootMargin:'1em'}),'SyntaxError');
        fails(() => new IntersectionObserver(noop,{scrollMargin:'0px 0px 0px 0px 0px'}),'SyntaxError');
        const test = new IntersectionObserver(noop,{threshold:[],rootMargin:'2px 10% -1px'});
        check(test.root === null && test.thresholds.join() === '0' && test.rootMargin === '2px 10% -1px 10%' &&
            test.scrollMargin === '0px 0px 0px 0px','options');
        fails(() => test.observe({}),'TypeError'); fails(() => test.unobserve(null),'TypeError');
        const manual = new IntersectionObserverEntry({target:mark,time:2,rootBounds:null,intersectionRatio:0,
          intersectionRect:{},boundingClientRect:{width:40},isIntersecting:false});
        check(manual.rootBounds === null && manual.boundingClientRect.right === 40,'entry');
        let logs = [], initial = true;
        const primary = new IntersectionObserver(function(entries,self) {
          check(self === primary && self === this && !self.takeRecords().length,'callback');
          if (initial) {
            check(entries.length === 4 && entries[0].target === mark && entries[1].target === bottom &&
              entries[2].target === hidden && entries[3].target === detached,'batch order');
            const rect = entries[0].boundingClientRect;
            check(entries.every(e => e instanceof IntersectionObserverEntry && !e.isIntersecting && e.intersectionRatio === 0 &&
              e.time >= 0 && e.rootBounds.width === 520 && e.rootBounds.height === 340 && !e.intersectionRect.width),'initial visibility');
            check(rect instanceof DOMRectReadOnly && rect.left === 2 && rect.top === 62 && rect.width === 50 &&
              !entries[2].boundingClientRect.width && !entries[3].boundingClientRect.width,'boxes');
            const other = drain.takeRecords();
            check(other.length === 1 && other[0].intersectionRatio === 0.8 && other[0].rootBounds.bottom === 392,'margin');
            drain.disconnect(); initial = false;
          }
          for (const e of entries) logs.push((e.target.id || 'detached') + (e.isIntersecting ? '+' : '-') + e.intersectionRatio);
          document.title = logs.join(',');
        },{threshold:[1,0.5,0]});
        check(Object.isFrozen(primary.thresholds) && primary.thresholds.join() === '0,0.5,1','thresholds');
        primary.observe(mark); primary.observe(bottom); primary.observe(mark); primary.observe(hidden); primary.observe(detached);
        primary.observe(clip); primary.unobserve(clip); primary.unobserve(clip);
        const drain = new IntersectionObserver(() => { throw Error('drained'); },{root:document,rootMargin:'0px 0px 10%'});
        drain.observe(bottom);
        const nested = new IntersectionObserver(([entry],self) => {
          check(entry.target === mark && entry.rootBounds.x === 2 && entry.rootBounds.y === 2 &&
            entry.rootBounds.bottom === 72 && entry.intersectionRatio === 0.25 && entry.intersectionRect.height === 10,'element root');
          self.disconnect();
        },{root:clip,rootMargin:'0px 0px 20px',scrollMargin:'0px 0px 10%'});
        nested.observe(mark);
        const expanded = new IntersectionObserver(([entry],self) => {
          check(entry.intersectionRatio === 0.5 && entry.intersectionRect.top === 62,'nested margin');
          self.disconnect();
        },{scrollMargin:'0px 0px 40px'});
        expanded.observe(mark);
        const resize = new ResizeObserver(noop); resize.observe(clip); resize.disconnect();
        const canceled = new IntersectionObserver(() => { throw Error('canceled'); });
        canceled.observe(mark); canceled.disconnect();
        document.addEventListener('nested',() => { clip.scrollTop = 15; clip.scrollTop = 40; });
        document.addEventListener('remove',() => bottom.remove());
        document.addEventListener('stop',() => { resize.observe(clip); primary.disconnect(); });
        document.addEventListener('end',() => resize.disconnect());
        check(!primary.takeRecords().length && !logs.length,'async');
        document.title = 'waiting';
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    auto expect = [&](const std::string& title) {
        if (result.title != title) std::fprintf(stderr,"got %s, expected %s\n",result.title.c_str(),title.c_str());
        CHECK(!result.interrupted && result.title == title);
    };
    expect("waiting");
    CHECK(result.next_ms == 0);
    result = script.tick();
    std::string log = "mark-0,bottom-0,hidden-0,detached-0";
    expect(log);
    CHECK(result.next_ms == -1 && script.layout_changed());
    result = script.tick(); expect(log);
    result = script.event(0,"nested"); expect(log);
    result = script.tick(); expect(log += ",mark+0.5");
    auto scroll = [&](int y) {
        page.reader.scroll_to(y);
        script.viewport_scrolled(); script.viewport_scrolled();
        result = script.tick();
        CHECK(result.next_ms == -1);
    };
    scroll(20); expect(log += ",bottom+0");
    scroll(21); expect(log);
    scroll(40); expect(log += ",mark+0.05,bottom+0.5");
    scroll(60); expect(log += ",mark-0,bottom+1");
    page.resize(300,320);
    result = script.resize({300,320,96}); expect(log);
    result = script.tick(); expect(log += ",bottom+0.5");
    CHECK(page.reader.load_page(doc.markup,page.data,16,true));
    CHECK(script.layout_changed());
    result = script.tick(); expect(log);
    result = script.event(0,"remove");
    CHECK(!result.html.empty());
    page.load_snapshot(result.html);
    CHECK(script.layout_changed());
    // A fresh layout resets clip.scrollTop to zero, hiding mark again.
    // It was already outside the viewport before the reload.
    result = script.tick(); expect(log += ",bottom-0");
    result = script.event(0,"nested"); expect(log);
    result = script.tick(); expect(log += ",mark+0.5");
    script.event(0,"stop");
    CHECK(script.layout_changed());
    script.event(0,"end");
    CHECK(!script.layout_changed() && script.tick().next_ms == -1);
    observer_stress();
}
