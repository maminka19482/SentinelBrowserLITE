#include "script.h"
#include "check.h"
#include <chrono>
#include <string>
int main() {
    const std::string nodes = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"id":"go"},""],[4,3,"#text",{},"Before"],[5,2,"p",{"class":"out"},""]])";
    sbl::Script s;
    auto u = s.start("https://example.org/", "Initial", nodes, {R"JS(
        document.title = 'Ready';
        document.getElementById('go').onclick = e => {
          e.preventDefault(); document.querySelector('.out').textContent='A < B'; document.title='Clicked';
          window.open('/popup', '_blank');
        };
        window.onload = () => {document.querySelector('button').textContent = 'After'};
        fetch('/hello').then(r => r.text()).then(t => document.title=t);
    )JS"});
    CHECK(u.title=="Ready" && u.html.find("After")!=u.html.npos && u.html.find("data-sbl=\"3\"")!=u.html.npos);
    CHECK(u.fetches.size()==1 && u.fetches[0].url=="/hello" && !u.fetches[0].head_only);
    // A response that only retitles is a title change: the host keeps the markup it has.
    auto answer = s.response(u.fetches[0].id,200,"Result");
    CHECK(answer.title=="Result" && answer.html.empty());
    auto c = s.event(3,"click");
    CHECK(c.prevented && c.title=="Clicked" && c.popup=="/popup");
    CHECK(c.html.find("A &lt; B")!=c.html.npos && c.html.find("data-sbl=\"5\"")!=c.html.npos);
    auto idle = s.tick();
    CHECK(idle.html.empty() && idle.next_ms==-1);

    // Browser scripts mix global and window-qualified API calls across script tags.
    sbl::Script globals;
    auto boot = globals.start("https://example.org/", "Starting", nodes, {
        "var pageName = 'story'; window.suffix = ' loaded';",
        R"JS(
            onload = function (event) {
                if (this !== window || event.target !== window || window !== globalThis ||
                    window.document.defaultView !== window || window.Array !== Array) return;
                window.queueMicrotask(() => { document.title = window.pageName + suffix; });
                window.setTimeout(function () {
                    if (this === window) window.fetch('/news').then(r=>r.text()).then(t=>document.title=t);
                }, 0);
            };
            window.addEventListener('resize', function (event) {
                if (this === window && event.currentTarget === window) document.title = 'Resized';
            });
        )JS"
    });
    CHECK(boot.title=="story loaded" && boot.next_ms==0);
    auto delayed = globals.tick();
    CHECK(delayed.fetches.size()==1 && delayed.fetches[0].url=="/news" && delayed.html.empty());
    CHECK(globals.response(delayed.fetches[0].id,200,"News").title=="News");
    CHECK(globals.resize({900,480,96}).title=="Resized");

    sbl::Script page_globals;
    auto loaded = page_globals.start("https://example.org/", "Start",
        R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"onclick":"document.title = prefix + _handlers + _inline"},""]])", {
        R"JS(
            var prefix = 'page: ';
            function removed() { document.title += 'removed'; }
            addEventListener('load', removed);
            window.removeEventListener('load', removed);
            window.addEventListener('load', () => document.title += ' loaded');
            onload = () => document.title += ' inline';
            window.onerror = message => document.title = prefix + message;
            addEventListener('resize', () => { throw new Error('resize'); });
        )JS",
        "var _handlers = 'one', _inline = 'two';"
    });
    CHECK(loaded.title=="Start loaded inline");
    CHECK(page_globals.event(3,"click").title=="page: onetwo");
    CHECK(page_globals.resize({900,480,96}).title=="page: resize");

    sbl::Script listeners;
    listeners.start("https://example.org/", "", nodes, {R"JS(
        function later() { document.title += 'late'; }
        addEventListener('resize', () => {
            document.title += 'first';
            removeEventListener('resize', later);
        }, {once:true});
        window.addEventListener('resize', later);
        addEventListener('resize', () => document.title += 'repeat', true);
    )JS"});
    CHECK(listeners.resize({900,480,96}).title=="firstrepeat");
    CHECK(listeners.resize({800,480,96}).title=="firstrepeatrepeat");

    sbl::Script replaced;
    replaced.start("https://example.org/", "", nodes, {R"JS(
        function later() { document.title += 'later'; }
        addEventListener('resize', () => {
            document.title += 'replace';
            removeEventListener('resize', later);
            addEventListener('resize', later);
        }, {once:true});
        addEventListener('resize', later);
    )JS"});
    CHECK(replaced.resize({900,480,96}).title=="replace");
    CHECK(replaced.resize({800,480,96}).title=="replacelater");

    sbl::Script nested;
    nested.start("https://example.org/", "", nodes, {R"JS(
        const button = document.getElementById('go');
        button.addEventListener('click', () => {
            document.title += 'once';
            if (document.title === 'once') button.click();
        }, {once:true});
        button.addEventListener('click', () => document.title += 'repeat');
    )JS"});
    CHECK(nested.event(3,"click").title=="oncerepeatrepeat");

    // Title-only fast path: the title reaches the host, the markup it rendered stands.
    sbl::Script titles;
    const std::string two = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"id":"tick"},""],[4,2,"a",{"id":"link","href":"/a"},"Link"],[5,2,"p",{"id":"out"},""]])";
    auto t0 = titles.start("https://title.test/", "Start", two, {R"JS(
        var n = 0;
        document.getElementById('tick').addEventListener('click', function () {
          document.getElementById('out').textContent = 'tick ' + (++n);
          document.title = 'Tick ' + n;
        });
        document.title = 'Booted';
    )JS"});
    CHECK(t0.title=="Booted" && t0.html.find("data-sbl=\"3\"")!=t0.html.npos);
    // Already handed over with markup: an idle tick answers nothing at all.
    auto t1 = titles.tick();
    CHECK(t1.title=="Booted" && t1.html.empty());
    CHECK(titles.tick().html.empty());
    // A title set after the page loads and before the next tick is still only a title.
    sbl::Script clock;
    auto timers = clock.start("https://title.test/", "Start", two, {R"JS(
        setTimeout(function () { document.title = 'Later'; }, 0);
    )JS"});
    CHECK(timers.title=="Start" && timers.next_ms==0 && timers.html.find("data-sbl=\"2\"")!=timers.html.npos);
    auto t2 = clock.tick();
    CHECK(t2.title=="Later" && t2.html.empty());
    titles.event(3,"click"); // first click sets "Tick 1" with real markup
    auto t3 = titles.event(3,"click");
    CHECK(t3.title=="Tick 2" && t3.html.find("tick 2")!=t3.html.npos);
    CHECK(t3.html.find("data-sbl=\"4\"")!=t3.html.npos && t3.html.find("href=\"/a\"")!=t3.html.npos);

    // Input fast path: the host's keystroke lands on the node, nothing else is reserialized.
    sbl::Script typing;
    const std::string form = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"id":"q","type":"text","name":"q"},""],[4,2,"p",{"id":"echo"},""],[5,2,"button",{"id":"swap"},""]])";
    auto f0 = typing.start("https://type.test/", "Form", form, {R"JS(
        document.getElementById('q').addEventListener('input', function (e) {
          document.title = 'input=' + e.value;
          if (e.value === 'grow') document.getElementById('echo').textContent = 'grew';
        });
    )JS"});
    CHECK(f0.html.find("data-sbl=\"3\"")!=f0.html.npos);
    auto typed = typing.event(3, "input", "abc");
    // The node holds the value the host typed, and only the title moved.
    CHECK(!typed.prevented && !typed.controls_changed && typed.title=="input=abc" && typed.html.empty());
    CHECK(typing.event(3, "change", "abc").html.empty());
    // A handler that changes other content still marks the tree.
    auto grow = typing.event(3, "input", "grow");
    CHECK(!grow.controls_changed && grow.title=="input=grow" && grow.html.find("grew")!=grow.html.npos);
    CHECK(typing.tick().html.empty());

    sbl::Script controls;
    auto init = controls.start("https://form.test/", "", R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"type":"checkbox","id":"c","value":"apple","checked":""},""],[4,2,"select",{"id":"s"},""],[5,4,"option",{"value":"a","selected":""},""],[6,4,"option",{"value":"b"},""]])", {R"JS(
        const box = document.getElementById('c'), menu = document.getElementById('s');
        function show(){ document.title = [box.checked,box.value,menu.selectedIndex,menu.value].join(':'); }
        box.onchange = menu.onchange = show;
        box.onclick = () => { menu.selectedIndex = -1; show(); };
        menu.onclick = () => { menu.value = 'missing'; show(); };
        show();
    )JS"});
    CHECK(init.title=="true:apple:0:a");
    controls.event(3,"input","0");
    CHECK(controls.event(3,"change","0").title=="false:apple:0:a");
    controls.event(4,"input","1");
    CHECK(controls.event(4,"change","1").title=="false:apple:1:b");
    auto clear = controls.event(3,"click");
    CHECK(clear.controls_changed && clear.title=="false:apple:-1:");
    CHECK(controls.event(4,"click").title=="false:apple:-1:");

    sbl::Script provisional;
    auto hydrated = provisional.start("https://form.test/", "Pending",
        R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"input",{"type":"checkbox","checked":""},""],[4,2,"select",{},""],[5,4,"option",{"value":"a"},""],[6,4,"option",{"value":"b"},""],[7,2,"textarea",{"oninput":"document.title='replayed'"},""],[8,7,"#text",{},"old"],[9,2,"input",{"id":"q"},""]])",
        {R"JS(
            const q = document.getElementById('q');
            if (document.title === 'Pending') document.title = [document.querySelector('input').checked,
                document.querySelector('select').value, document.querySelector('textarea').value, q.value].join(':');
            q.value = q.value.toUpperCase();
        )JS"}, {}, {{3,"0"}, {4,"1"}, {7,"first\nsecond"}, {9,"ac"}});
    CHECK(!hydrated.interrupted && hydrated.title=="false:b:first\nsecond:ac");
    CHECK(hydrated.controls_changed && hydrated.html.find("value=\"AC\"")!=hydrated.html.npos);

    // Repeatedly detached subtrees: the host dispatches at the live row, not the dropped ones.
    sbl::Script replace;
    const std::string rows = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"div",{"id":"host"},""],[4,2,"p",{"id":"live"},""]])";
    auto r0 = replace.start("https://replace.test/", "Rows", rows, {R"JS(
        var host = document.getElementById('host');
        document.getElementById('live').onclick = function () {
          document.getElementById('live').textContent = host.childNodes.length + ' row(s)';
        };
        for (var round = 0; round < 60; round++) {
          if (host.firstChild) host.removeChild(host.firstChild);
          var box = document.createElement('div');
          box.setAttribute('id', 'row-' + round);
          for (var i = 0; i < 10; i++) {
            var item = document.createElement('section');
            item.appendChild(document.createTextNode('row ' + round + ' item ' + i));
            box.appendChild(item);
          }
          host.appendChild(box);
        }
    )JS"});
    CHECK(!r0.interrupted && r0.html.find("row-59")!=r0.html.npos);
    auto reveal = replace.event(4,"click");
    CHECK(reveal.html.find("1 row(s)")!=reveal.html.npos);
    CHECK(replace.tick().html.empty());

    sbl::Script detach;
    detach.start("https://example.org/", "Ready", nodes, {R"JS(
        var go = document.getElementById('go');
        go.onclick = function(){document.title='removed'; go.parentNode.removeChild(go)};
        document.querySelector('.out').onclick = function(){document.body.appendChild(go); document.title='attached'};
    )JS"});
    CHECK(detach.event(3,"click").title=="removed");
    CHECK(detach.event(3,"click").html.empty());
    CHECK(detach.event(5,"click").title=="attached");
    CHECK(detach.event(3,"click").title=="removed");

    sbl::Script responsive;
    auto initial = responsive.start("https://example.org/", "", nodes, {R"JS(
        let count = 0;
        function dimensions() {
          return [innerWidth, window.innerHeight, document.documentElement.clientWidth,
                  document.documentElement.clientHeight, devicePixelRatio].join(':');
        }
        document.title = dimensions();
        window.onresize = e => {
          if (e.target !== window || e.bubbles || e.cancelable) return;
          document.title = ++count + ' ' + dimensions();
          Promise.resolve().then(()=>document.querySelector('.out').textContent=dimensions());
        };
    )JS"}, {800,600,120});
    CHECK(initial.title=="800:600:800:600:1.25");
    auto resized = responsive.resize({480,360,144});
    CHECK(resized.title=="1 480:360:480:360:1.5" && resized.html.find("480:360:480:360:1.5")!=resized.html.npos);
    auto same = responsive.resize({480,360,144});
    CHECK(same.title==resized.title && same.html.empty());
    CHECK(responsive.resize({480,360,96}).title=="2 480:360:480:360:1");
    CHECK(responsive.tick().html.empty());

    sbl::Script pictures;
    auto first = pictures.start("https://example.org/story/page", "", nodes, {R"JS(
        const img = document.createElement('img');
        img.src = 'art.png?a=1&b=2';
        document.body.appendChild(img);
        const submit = document.createElement('input');
        submit.setAttribute('type','image');
        submit.src = '/search.png';
        document.body.appendChild(submit);
        const button = document.getElementById('go');
        button.src = 'ignored.png';
        document.title = img.getAttribute('src') + ' ' + img.src;
        button.onclick = () => { img.src = '../next.png'; document.title = img.src; };
    )JS"});
    CHECK(first.html.find("src=\"art.png?a=1&amp;b=2\"")!=first.html.npos);
    CHECK(first.title=="art.png?a=1&b=2 https://example.org/story/art.png?a=1&b=2");
    CHECK(first.html.find("src=\"/search.png\"")!=first.html.npos && first.html.find("ignored.png")==first.html.npos);
    auto second = pictures.event(3,"click");
    CHECK(second.title=="https://example.org/next.png" && second.html.find("src=\"../next.png\"")!=second.html.npos);
    CHECK(pictures.tick().html.empty());

    sbl::Script suffix;
    auto roundtrip = suffix.start("https://example.org/story/page", "", nodes, {R"JS(
        const img = document.createElement('img');
        img.src = 'icons/../icon.png?path=a/../b#part/../end';
        img.src = img.src;
        document.body.appendChild(img);
        document.title = img.src;
    )JS"});
    CHECK(roundtrip.title=="https://example.org/story/icon.png?path=a/../b#part/../end");
    CHECK(roundtrip.html.find("src=\"https://example.org/story/icon.png?path=a/../b#part/../end\"")!=roundtrip.html.npos);

    sbl::Script based;
    auto relative = based.start("https://example.org/story/page", "",
        R"([[1,0,"html",{},""],[2,1,"head",{},""],[3,2,"base",{"href":"/assets/"},""],[4,1,"body",{},""],[5,4,"img",{"src":"icon.png"},""]])",
        {"document.title=document.querySelector('img').src"});
    CHECK(relative.title=="https://example.org/assets/icon.png");

    sbl::Script hashes;
    auto jumped = hashes.start("https://example.org/story?q=1#old", "", nodes, {R"JS(
        window.onpopstate = () => document.title += 'pop';
        window.onhashchange = e => document.title += e.oldURL + '>' + e.newURL + ';';
        location.hash = 'new';
        location.hash = '#new';
        document.getElementById('go').onclick = () => { location.hash = ''; };
    )JS"});
    CHECK(jumped.title=="https://example.org/story?q=1#old>https://example.org/story?q=1#new;");
    CHECK(hashes.event(3,"click").title==jumped.title+"https://example.org/story?q=1#new>https://example.org/story?q=1;");

    sbl::Script state_links;
    auto stayed = state_links.start("https://example.org/a", "start", nodes, {R"JS(
        window.onhashchange = window.onpopstate = () => document.title = 'unexpected event';
        history.pushState({page:1}, '', '#one');
        history.replaceState({page:2}, '', '#two');
        try { history.pushState(null, '', 'https://other.test/path'); } catch (e) {}
        document.title += ':' + location.href + ':' + history.state.page + ':' + history.length;
    )JS"});
    CHECK(stayed.title=="start:https://example.org/a#two:2:2");

    sbl::Script filenames;
    auto files = filenames.start("https://example.org/old/page", "", nodes, {R"JS(
        fetch('data.json');
        fetch('data:text/plain,test').catch(() => document.title = 'scheme rejected');
    )JS"});
    CHECK(files.fetches.size()==1 && files.fetches[0].url=="data.json" && files.title=="scheme rejected");

    sbl::Script fields;
    auto attributes = fields.start("https://example.org/", "", nodes, {R"JS(
        const btn = document.getElementById('go');
        btn.setAttribute('name','send');
        btn.setAttribute('disabled','disabled');
        document.title = btn.name + ':' + btn.disabled;
        btn.name = 'changed';
        btn.disabled = false;
        document.title += ':' + btn.getAttribute('name') + ':' + btn.hasAttribute('disabled');
        btn.disabled = true;
        document.title += ':' + btn.hasAttribute('disabled');
    )JS"});
    CHECK(attributes.title=="send:true:changed:false:true");

    sbl::Script busy;
    auto before=std::chrono::steady_clock::now();
    CHECK(busy.start("https://test/", "",nodes,{"while(true){}"}).interrupted);
    CHECK(std::chrono::steady_clock::now()-before < std::chrono::seconds(2));
    // After an interrupt every update stays empty instead of touching a freed runtime.
    CHECK(busy.event(3,"click").html.empty() && busy.tick().html.empty());
}
