#include "fixture.h"
#include "document.h"

static void test_scrolling() {
    const auto doc = sbl::parse_document(R"HTML(
        <style>
        body{margin:0} #clip{width:80px;height:32px;overflow:auto;background:blue}
        #inner{height:200px;width:160px;position:relative}
        #mark{position:absolute;top:100px;left:90px;width:10px;height:10px;background:red}
        #end{margin-top:800px;height:20px;background:green}
        </style>
        <div id="clip"><div id="inner"><div id="mark"></div></div></div>
        <div id="end"></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    page.paint();
    CHECK(page.pixel(71, 2) == RGB(0, 0, 255));
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function eq(a,b,tag) { if (a !== b) throw Error((tag || '') + ' ' + a + ' != ' + b); }
      const clip = document.getElementById('clip'), inner = document.getElementById('inner');
      const mark = document.getElementById('mark'), end = document.getElementById('end');
      const events = [];
      try {
        eq(clip.scrollWidth, 160, 'overflow width'); eq(clip.scrollHeight, 200, 'overflow height');
        eq(clip.clientWidth, 80); eq(clip.clientHeight,32);
        const top = inner.getBoundingClientRect().top;
        clip.onscroll = () => events.push('nested');
        clip.scroll(999, 999); eq(clip.scrollTop, 168); eq(clip.scrollLeft,80);
        clip.scrollBy({top:-8}); eq(clip.scrollTop,160); eq(clip.scrollLeft,80);
        clip.scrollTop = 10; eq(inner.getBoundingClientRect().top, top - 10);
        clip.scrollLeft = 0; eq(clip.scrollTop, 10);
        clip.scrollTo(0,0); eq(clip.scrollTop, 0);
        mark.scrollIntoView({block:'start',inline:'nearest',container:'nearest'});
        eq(clip.scrollTop, 100); eq(clip.scrollLeft, 20);
        eq(mark.getBoundingClientRect().left,70); eq(document.elementFromPoint(71,2), mark);
        eq(window.scrollY,0);
        window.onscroll = () => events.push('window');
        visualViewport.onscroll = () => events.push('viewport');
        visualViewport.onscrollend = () => document.title = events.join('/');
        window.scrollTo(0,60); eq(pageYOffset,60); eq(document.scrollingElement.scrollTop,60);
        window.scrollBy({top:10}); eq(visualViewport.pageTop,70);
        document.scrollingElement.scrollTop = 0; eq(scrollY,0);
        end.scrollIntoView(false); eq(end.getBoundingClientRect().bottom,innerHeight);
        eq(scrollY,document.scrollingElement.scrollHeight-innerHeight);
        window.scroll(0,0); eq(scrollY,0);
        eq(events.length,0,'asynchronous scroll');
      } catch(e) { visualViewport.onscrollend = null; document.title = String(e) + e.stack; }
    )JS"}, {520,340,96});
    while (script.starting()) result = script.tick();
    if (result.title != "nested/window/viewport") std::fprintf(stderr, "%s\n",result.title.c_str());
    CHECK(result.scrolled && result.title == "nested/window/viewport");
    page.paint();
    CHECK(page.pixel(71, 2) == RGB(255, 0, 0));
    CHECK(page.reader.load_page(doc.markup,page.data,16,true));
    page.paint();
    CHECK(page.pixel(71, 2) == RGB(255, 0, 0));
    page.reader.scroll_to(100);
    script.viewport_scrolled();
    result = script.tick();
    CHECK(!result.scrolled && result.title == "nested/window/viewport/window/viewport");
    CHECK(result.next_ms == -1);
}

CSS_TEST(view_extended) {
    test_scrolling();
    const auto doc = sbl::parse_document(R"HTML(
        <style>
        body{margin:0}
        #outer{position:relative;width:50%;height:100px;padding:4px 8px;border:2px solid;margin:10px 12px}
        #outer::before{content:"";position:absolute;left:90px;top:5px;width:16px;height:8px;background:green}
        #child{position:absolute;left:12px;top:20px;width:40px;height:30px}
        #hidden{display:none} #faded{opacity:0} #invisible{visibility:hidden}
        #clip{height:32px;width:80px;overflow:auto}
        #inner{height:200px;width:160px;background:linear-gradient(red,blue)}
        #wrap{width:85px}
        #end{margin-top:800px;height:20px}
        </style>
        <div id="outer"><div id="child"></div></div>
        <div id="hidden"></div><div id="faded"><div id="clear"></div></div><div id="invisible"></div>
        <div id="clip"><div id="inner"></div></div>
        <div id="wrap"><span id="words">Hello there, how are you?</span></div>
        <div id="end"><div><div><div>Tail</div></div></div></div><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    auto result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function eq(a,b,tag) { if (a !== b) throw Error((tag || '') + ' ' + a + ' != ' + b); }
      function rejects(f) { try { f(); } catch { return; } throw Error('expected rejection ' + f); }
      function byId(id) { return document.getElementById(id); }
      const log = [];
      let observer, mq;
      try {
        const outer = byId('outer'), child = byId('child'), hidden = byId('hidden');
        eq(document instanceof Document, true);
        eq(document.createTextNode('x') instanceof Text, true);
        eq(document.scrollingElement, document.documentElement);
        eq(outer.offsetWidth, 280, 'width'); eq(outer.offsetHeight, 112, 'height');
        eq(outer.clientWidth, 276); eq(outer.clientHeight, 108);
        eq(outer.clientTop, 2); eq(outer.clientLeft, 2);
        eq(child.offsetParent, outer); eq(child.offsetTop, 20); eq(child.offsetLeft, 12);
        eq(outer.offsetParent, document.body);
        eq(hidden.offsetParent, null); eq(hidden.getClientRects().length, 0);
        eq(document.createElement('img').x, 0);
        eq(hidden.checkVisibility(), false); eq(outer.checkVisibility(), true);
        eq(byId('invisible').checkVisibility({visibilityProperty:true}), false);
        eq(byId('clear').checkVisibility({opacityProperty:true}), false);
        eq(byId('invisible').checkVisibility(), true);
        const boxes = outer.getClientRects();
        eq(boxes instanceof DOMRectList, true); eq(boxes.length, 1); eq(boxes.item(0), boxes[0]);
        eq(boxes.item(1), null); eq(boxes[0].left, 12); eq(boxes[0].top, 10);
        eq(byId('words').getClientRects().length > 1, true, 'inline fragments');
        const text = byId('words').firstChild, range = document.createRange();
        eq(range instanceof Range, true);
        range.selectNodeContents(text);
        eq(String(range), text.data);
        eq(range.getClientRects().length > 1, true, 'multi-line range');
        eq(text.getBoxQuads().length, range.getClientRects().length);
        const all = range.getBoundingClientRect();
        range.setStart(text, 1); range.setEnd(text, 4);
        eq(String(range), 'ell'); eq(range.getClientRects().length, 1);
        const part = range.getBoundingClientRect();
        eq(part.width > 0 && part.width < all.width && part.x > all.x, true, 'substring');
        const caret = document.caretPositionFromPoint(part.x, part.y + part.height / 2);
        eq(caret instanceof CaretPosition, true); eq(caret.offsetNode, text); eq(caret.offset, 1);
        eq(caret.getClientRect().x, part.x);
        eq(document.caretPositionFromPoint(-1, 0), null);
        const collapsed = range.cloneRange(); collapsed.collapse(true);
        eq(collapsed.collapsed, true); eq(collapsed.getBoundingClientRect().width, 0);
        rejects(() => range.setStart(text, 99));
        range.selectNode(byId('end'));
        eq(String(range), 'Tail'); eq(range.getClientRects().length, 2, 'selected parent and text');
        eq(document.elementFromPoint(30, 36), child);
        eq(document.elementsFromPoint(30, 36).includes(outer), true);
        eq(document.elementFromPoint(-1,0), null); eq(document.elementsFromPoint(600, 30).length, 0);
        const content = outer.getBoxQuads({box:'content'})[0];
        eq(content instanceof DOMQuad, true); eq(content.p1.x, 22); eq(content.p1.y, 16);
        eq(content.getBounds().width, 260); eq(content.getBounds().height, 100);
        const before = outer.pseudo('::before');
        eq(before,outer.pseudo(':before')); eq(before.type,'::before');
        eq(before instanceof CSSPseudoElement,true); eq(before.parent,outer); eq(before.element,outer);
        eq(outer.pseudo('::not-real'),null); eq(outer.pseudo('::after').getBoxQuads().length,0);
        const marker = before.getBoxQuads({relativeTo:outer})[0].getBounds();
        eq(marker.x,92); eq(marker.y,7); eq(marker.width,16); eq(marker.height,8);
        eq(outer.convertPointFromNode({},before).x,92);
        eq(byId('words').pseudo('::selection').getBoxQuads().length,0);
        document.addEventListener('selected', () => {
          document.title = String(byId('words').pseudo('::selection').getBoxQuads().length > 0);
        });
        const relative = child.getBoxQuads({relativeTo:outer})[0];
        eq(relative.p1.x, 14); eq(relative.p1.y, 22);
        eq(document.convertPointFromNode({x:1,y:2}, child).x, 27);
        eq(outer.convertQuadFromNode(content, document).p1.y, 6);
        eq(child.convertRectFromNode({x:2,width:5}, outer).getBounds().x, -12);
        rejects(() => child.getBoxQuads({box:'bad'}));
        eq(screen instanceof Screen, true); eq(visualViewport instanceof VisualViewport, true);
        eq(screenX,-1500); eq(screenLeft,screenX); eq(screenTop,120); eq(screenY,screenTop);
        eq(screen.width,1920); eq(screen.height,1080); eq(screen.availWidth,1920); eq(screen.availHeight,1040);
        eq(outerWidth,640); eq(outerHeight,420); eq(screen.colorDepth,24); eq(screen.pixelDepth,24);
        eq(visualViewport.width, innerWidth); eq(visualViewport.scale, 1);
        const event = new MouseEvent('click', {clientX:30, clientY:36, screenX:400, screenY:36});
        eq(event.clientX, 30); eq(event.x, 30); eq(event.y, 36); eq(event.pageX, 30); eq(event.screenX, 400);
        child.addEventListener('click', e => { log.push('click:'+e.offsetX+','+e.offsetY); });
        child.dispatchEvent(event); eq(log.pop(), 'click:4,4');
        mq = matchMedia('(max-width: 400px)');
        eq(mq instanceof MediaQueryList, true); eq(mq.matches, false);
        eq(matchMedia('').matches, true); eq(matchMedia('screen and').media, 'not all');
        let called = false;
        const ignore = () => called = true;
        mq.addListener(ignore); mq.removeListener(ignore);
        mq.onchange = e => log.push([e instanceof MediaQueryListEvent, e.matches, e.media, called].join(','));
        visualViewport.onresize = () => log.push('size:'+visualViewport.width);
        observer = new ResizeObserver((entries, self) => {
          const entry = entries[0];
          if (entries.length !== 1 || self !== observer || entry.target !== outer ||
              !(entry instanceof ResizeObserverEntry) || !(entry.contentBoxSize[0] instanceof ResizeObserverSize))
            throw Error('invalid observer entry');
          const r = entry.contentRect;
          log.push([r.x,r.y,r.width,r.height,entry.contentBoxSize[0].inlineSize,
            entry.borderBoxSize[0].inlineSize,entry.devicePixelContentBoxSize[0].blockSize].join(','));
          document.title = log.join('/');
        });
        rejects(() => new ResizeObserver(0)); rejects(() => observer.observe({}));
        rejects(() => observer.observe(outer, {box:'bad'}));
        observer.observe(outer); observer.observe(outer);
        observer.observe(child); observer.unobserve(child);
        outer.addEventListener('grow', () => outer.style.height = '120px');
        outer.addEventListener('hide', () => outer.style.display = 'none');
        outer.addEventListener('stop', () => observer.disconnect());
        eq(log.length, 0);
        document.title = 'waiting';
      } catch (e) { document.title = String(e) + e.stack; }
    )JS"}, {520,340,96,-1500,120,640,420,1920,1080,1920,1040,24});
    while (script.starting()) result = script.tick();
    if (result.title != "8,4,260,100,260,280,100") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(!result.interrupted && result.title == "8,4,260,100,260,280,100");
    page.reader.select_all();
    CHECK(script.event(0, "selected").title == "true");
    page.resize(300, 250);
    result = script.resize({300, 250, 144});
    if (result.title.find("8,4,150,100,150,170,150") == result.title.npos) std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title.find("true,true,(max-width: 400px),false") != result.title.npos);
    CHECK(result.title.find("size:300") != result.title.npos);
    CHECK(result.title.find("8,4,150,100,150,170,150") != result.title.npos);
    CHECK(script.resize({300,250,144}).title == result.title);
    CHECK(script.tick().next_ms == -1);
    CHECK(script.layout_changed());
    CHECK(script.tick().title == result.title);
    const auto id = page.reader.elements_at(16, 16, true).at(0);
    result = script.event(id, "grow");
    CHECK(!result.html.empty());
    page.load_snapshot(result.html);
    CHECK(script.layout_changed());
    CHECK(script.layout_changed());
    result = script.tick();
    CHECK(result.title.ends_with("8,4,150,120,150,170,180"));
    CHECK(result.next_ms == -1);
    result = script.event(id, "hide");
    CHECK(!result.html.empty());
    page.load_snapshot(result.html);
    CHECK(script.layout_changed());
    result = script.tick();
    CHECK(result.title.ends_with("0,0,0,0,0,0,0"));
    script.event(id, "stop");
    CHECK(!script.layout_changed());
    CHECK(script.tick().title == result.title);
}
