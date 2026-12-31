#include "fixture.h"
#include "document.h"

CSS_TEST(interaction_extended) {
    auto result = css_script(R"JS(
      try {
        for (const [key,valid,invalid] of [
          ['scroll-margin','-1px 2em 0 calc(4px + 1vw)','5%'],
          ['scroll-margin-block','1px 2px','1px 2px 3px'],
          ['scroll-padding','0 auto 10% 2em','3px -5px'],
          ['scroll-padding-inline','calc(50% - 3px) auto','auto auto auto'],
          ['scroll-snap-align','none center','both'], ['scroll-snap-type','both proximity','none mandatory'],
          ['scroll-snap-stop','always','always normal'], ['overscroll-behavior','none contain','auto 2px'],
          ['caret','red block','red green'], ['accent-color','auto','bar'], ['caret-shape','underscore','text'],
          ['nav-down',"#foo 'other'",'foo'], ['spatial-navigation-action','focus','jump'],
          ['fill-rule','evenodd','both'], ['fill-color','lime','none'], ['fill-opacity','45%','1px'],
          ['stroke','url(#ink)','url(outside.svg)'], ['stroke-color','blue','url(#ink)'],
          ['stroke-width','25%','-2px'], ['stroke-linecap','square','miter'], ['stroke-linejoin','bevel','butt'],
          ['stroke-miterlimit','4','0.5'], ['stroke-dasharray','4px 12%, 3em','3,,4'],
          ['stroke-dashoffset','-2em','4deg'], ['stroke-opacity','0.35','10px'], ['stop-opacity','45%','foo'],
          ['stop-color','red','none'], ['cx','-5px','10deg'], ['y','25%','auto'], ['r','0','-3px'],
          ['rx','auto','-1%'], ['d',"path('M0 0H8 V6Z')","'M2 3L4'"],
          ['overflow-clip-margin','border-box 2em','10%'], ['overflow-clip-margin-left','0 content-box','-1px'],
          ['overflow-clip-margin-inline','calc(1em + 2px)','padding-box border-box'],
          ['user-select','all','any'], ['pointer-events','none','allow']]) {
          if (!CSS.supports(key,valid) || CSS.supports(key,invalid)) throw Error(key);
        }
        document.title='ok';
      } catch(e) { document.title=String(e); }
    )JS");
    if(result.title != "ok") std::fprintf(stderr,"%s\n",result.title.c_str());
    CHECK(result.title == "ok");
    const auto doc = sbl::parse_document(R"HTML(
      <style>
        body{margin:0} #port{width:100px;height:50px;overflow:auto;scroll-padding:10% 4px;
          scroll-padding-inline-start:8px;overscroll-behavior-block:contain}
        #content{height:300px;width:320px;position:relative}
        #target{position:absolute;left:120px;top:160px;width:16px;height:16px;background:red;
          --gap:4px;scroll-margin:var(--gap) 6px;scroll-margin-top:3px;scroll-margin-block-start:7px}
        #glass{position:absolute;left:0;top:0;height:50px;width:100px;pointer-events:none}
        #override{pointer-events:auto;width:6px;height:6px}
        #snap{height:50px;width:100px;overflow:auto;scroll-snap-type:block mandatory;scroll-padding-top:5px}
        #snap div{height:75px;scroll-snap-align:start;scroll-margin-block-start:2px}
        #second{scroll-snap-stop:always;background:blue}
        #group{spatial-navigation-contain:contain;spatial-navigation-function:grid}
        #group button{width:55px;height:26px} #one{nav-down:#three current}
        #skip{user-select:none}
      </style>
      <div id="port"><div id="content"><div id="target"></div></div></div>
      <div id="glass"><div id="override"></div></div>
      <div id="snap"><div></div><div id="second"></div><div id="third"></div><div></div></div>
      <div id="group"><button id="one">One</button><button id="two">Two</button>
      <button disabled>Disabled</button><button id="three">Three</button></div>
      <p id="skip">Exclude</p><p>Include</p><script>0</script>
    )HTML");
    CssPage page;
    page.load_snapshot(doc.markup);
    sbl::Script script(std::make_shared<sbl::SiteData>(), {}, &page.reader);
    result = script.start("https://example.org/", "", doc.nodes, {R"JS(
      function eq(a,b,key) { if (a !== b) throw Error(key+' '+a+' != '+b); }
      const byId = id => document.getElementById(id), events = [];
      const port = byId('port'), snap = byId('snap'), target = byId('target');
      try {
        target.scrollIntoView({block:'start',inline:'start',container:'nearest'});
        eq(port.scrollTop,148,'padding and margin'); eq(port.scrollLeft,106,'left');
        eq(document.elementFromPoint(16,14),target,'pass through');
        eq(document.elementFromPoint(3,3),byId('override'),'override');
        eq(getComputedStyle(port).overscrollBehaviorY,'contain','logical axis');
        snap.onsnapchanging = e => events.push(e.snapTargetBlock.id);
        snap.onscrollsnapchange = e => events.push(e.snapTargetBlock.id);
        snap.scrollBy(0,180); eq(snap.scrollTop,68,'stop');
        snap.scrollTo(0,135); eq(snap.scrollTop,143,'closest');
        snap.scrollTop = 65; eq(snap.scrollTop,68,'mandatory');
        const one=byId('one'), two=byId('two'), three=byId('three'), group=byId('group');
        eq(one.getSpatialNavigationContainer(),group,'container');
        eq(group.focusableAreas().length,3,'focusable');
        eq(one.spatialNavigationSearch('right'),two,'right');
        one.focus();
        two.addEventListener('navbeforefocus',e=>e.preventDefault(),{once:true});
        navigate('right'); eq(document.activeElement,one,'prevented');
        navigate('down'); eq(document.activeElement,three,'explicit');
        navigate('left'); eq(document.activeElement,two,'left');
        queueMicrotask(()=>document.title=events.join('/'));
      } catch(e) { document.title = String(e)+e.stack; }
    )JS"}, {520,340,96});
    while(script.starting()) result = script.tick();
    if(result.title != "second/second") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(!result.interrupted && result.title == "second/second");
    page.paint();
    CHECK(page.pixel(16,14) == RGB(255,0,0));
    CHECK(page.pixel(16,60) == RGB(0,0,255));
    unsigned moved = 0;
    CHECK(page.reader.wheel(16,14,250,false,moved) && moved);
    CHECK(page.reader.layout_box(moved).scroll_top == 250);
    RECT damage{0,0,520,340};
    CHECK(page.reader.wheel(16,14,12,false,moved,&damage) && !moved && IsRectEmpty(&damage));
    CHECK(page.reader.wheel(16,14,250,true,moved) && moved);
    CHECK(!page.reader.wheel(16,14,12,true,moved));
    page.reader.select_all();
    const auto text = page.reader.selection();
    CHECK(text.find("Include") != text.npos && text.find("Exclude") == text.npos);

    page.load(R"HTML(<style>
        body{margin:0;background:white} #box{position:relative;width:40px;height:24px;overflow:clip;
          padding:5px;border:3px solid black;--extra:5px;overflow-clip-margin:var(--extra) border-box;
          overflow-clip-margin-inline-end:content-box;overflow-clip-margin-bottom:2px}
        #box div{position:absolute;inset:0;width:80px;height:80px;background:lime}
        #hidden{width:40px;height:12px;overflow:hidden;overflow-clip-margin:40px}
        #hidden div{width:80px;height:40px;background:blue}
      </style><div id="box"><div data-sbl="91"></div></div><div id="hidden"><div></div></div>)HTML");
    page.paint();
    CHECK(page.pixel(47,10) == RGB(0,255,0) && page.pixel(49,10) == RGB(255,255,255));
    CHECK(page.pixel(8,38) == RGB(0,255,0) && page.pixel(8,39) == RGB(0,0,0));
    CHECK(page.pixel(38,42) == RGB(0,0,255) && page.pixel(42,42) == RGB(255,255,255));
    CHECK(!page.reader.elements_at(47,10,true).empty() && page.reader.elements_at(49,10,true).empty());
}
