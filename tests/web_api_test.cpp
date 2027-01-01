#include "check.h"
#include "document.h"
#include "script.h"
#include "navigation.h"
#include <chrono>
#include <thread>

namespace {
const std::string nodes = R"([[1,0,"html",{},""],[2,1,"body",{},""],[3,2,"button",{"id":"go"},""],[4,3,"#text",{},"hello"],[5,2,"p",{},""]])";
const char url[] = "https://example.org/app/index.html";

sbl::ScriptUpdate run(sbl::Script& page, std::string script) {
    auto u = page.start(url, "", nodes, {R"JS(
        function check(condition, message) { if (!condition) throw Error(message); }
        const button = document.getElementById('go');
        window.onerror = message => document.title = 'error ' + message;
    )JS", std::move(script)}, {}, {}, {}, {}, {}, true);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted);
    if (u.title.starts_with("error ")) std::fprintf(stderr, "%s\n", u.title.c_str());
    return u;
}

void character_data() {
    sbl::Script page;
    auto u = run(page,R"JS(
        check(document.name === undefined && new Text('x').name === undefined &&
          new DocumentFragment().name === undefined && !Object.hasOwn(Node.prototype,'name'),'element name placement');
        button.name = 'submit';
        check(button.name === 'submit' && button.getAttribute('name') === 'submit','element name reflection');
        const t = button.firstChild, tail = t.splitText(2);
        check(t instanceof Text && t instanceof CharacterData && t.data === 'he' && tail.data === 'llo' &&
            t.wholeText === 'hello' && tail.wholeText === 'hello' && tail.previousSibling === t,'split');
        tail.insertData(1,'w'); tail.deleteData(2,1); tail.replaceData(0,2,'ll'); tail.appendData('!');
        check(tail.substringData(1,100) === 'lo!' && tail.length === 4, 'character edits');
        let err;
        try { tail.splitText(6); } catch (e) { err = e.name; }
        check(err === 'IndexSizeError','split bounds');
        const c = document.createComment('not in text');
        t.after(c); tail.before('');
        check(c instanceof Comment && c.nodeType === 8 && c.nodeName === '#comment' && c.nodeValue === 'not in text' &&
            button.children.length === 0 && button.textContent === 'hello!' && t.wholeText === 'he','comment');
        check(button.innerHTML === 'he<!--not in text-->llo!' && !button.outerHTML.includes('data-sbl'),'html');
        button.normalize();
        check(button.childNodes.length === 3 && c.nextSibling === tail,'empty text');
        const r = document.createRange(); r.selectNodeContents(button);
        check(r.toString() === 'hello!','range');
        check(c.getRootNode() === document && c.isSameNode(button.childNodes[1]) &&
            c.compareDocumentPosition(t) === Node.DOCUMENT_POSITION_PRECEDING &&
            button.compareDocumentPosition(tail) === (Node.DOCUMENT_POSITION_FOLLOWING|Node.DOCUMENT_POSITION_CONTAINED_BY) &&
            (c.compareDocumentPosition(new Comment()) & Node.DOCUMENT_POSITION_DISCONNECTED),'position');
        c.remove(); button.normalize();
        check(button.firstChild === t && t.data === 'hello!' && !tail.parentNode && button.lastChild === t,'normalization');
        button.append(c);
        document.title = 'text';
    )JS");
    CHECK(u.title == "text" && u.html.find("hello!") != u.html.npos && u.html.find("not in text") == u.html.npos);
    u = run(page,R"JS(
        const pi = document.createProcessingInstruction('test-target','private');
        const copy = document.importNode(pi);
        check(pi instanceof ProcessingInstruction && pi instanceof CharacterData && !(pi instanceof Text) &&
          pi.nodeType === Node.PROCESSING_INSTRUCTION_NODE && pi.target === pi.nodeName &&
          copy.target === 'test-target' && copy.data === 'private' && copy.ownerDocument === document,'PI');
        pi.appendData(' data');
        button.prepend(pi);
        check(button.textContent === 'hello' && button.innerHTML === '<?test-target private data>hello' &&
          document.createTreeWalker(button,NodeFilter.SHOW_PROCESSING_INSTRUCTION).nextNode() === pi,'PI tree');
        let invalid = 0;
        for (const args of [['bad name','abc'],['x','bad?>']]) {
          try { document.createProcessingInstruction(...args); } catch(e) { if (e.name === 'InvalidCharacterError') ++invalid; }
        }
        check(invalid === 2 && CDATASection.prototype instanceof Text && Node.CDATA_SECTION_NODE === 4,'PI target');
        try { document.createCDATASection('text'); } catch(e) { document.title = e.name; }
    )JS");
    CHECK(u.title == "NotSupportedError" && u.html.find("private") == u.html.npos);
}

void navigation_timing() {
    using namespace std::chrono;
    sbl::Document doc;
    doc.navigation_start = steady_clock::now() - milliseconds(500);
    doc.response_start = doc.navigation_start + milliseconds(100);
    doc.response_end = doc.response_start + milliseconds(200);
    sbl::Script page;
    auto u = page.start(url,"",nodes,{R"JS(
        const t = performance.timing;
        if (t !== performance.timing || t.domInteractive || t.loadEventEnd || performance.now() < 499 ||
            t.navigationStart !== Math.floor(performance.timeOrigin) || t.responseStart - t.navigationStart !== 100 ||
            t.responseEnd - t.responseStart !== 200 || t.domLoading < t.responseEnd ||
            Math.abs(Date.now() - (performance.now() + performance.timeOrigin)) > 100) throw Error('page timing');
        document.addEventListener('DOMContentLoaded',() => {
          if (t.domInteractive >= t.domLoading && t.domContentLoadedEventStart >= t.domInteractive &&
              !t.domContentLoadedEventEnd && !t.domComplete) document.title = 'dom';
        });
        window.onload = () => {
          if (t.domContentLoadedEventEnd >= t.domContentLoadedEventStart && t.domComplete >= t.domContentLoadedEventEnd &&
              t.loadEventStart >= t.domComplete && !t.loadEventEnd) document.title += 'load';
          queueMicrotask(() => { if (t.toJSON().loadEventEnd >= t.loadEventStart) document.title += 'end'; });
        };
    )JS"},{},{},{},{},{},true,&doc);
    while (page.starting()) u = page.tick();
    CHECK(u.title == "domloadend");
}

void compact_children() {
    sbl::Script page;
    auto u = run(page,R"JS(
        button.innerHTML = '<span><b>text</b></span>';
        const span = button.firstChild, b = span.firstElementChild, t = b.firstChild;
        check(button.childElementCount === 1 && span.lastChild === b && span.children[0] === b &&
            button.lastElementChild === span && !span.nextSibling && !b.previousElementSibling &&
            !t.nextElementSibling && t.wholeText === 'text' && t.parentNode === b,'single');
        check(button.matches(':has(> span > b:only-child)') && b.matches(':nth-last-child(1):first-of-type') &&
            !b.matches('i ~ b') && !span.matches(':empty') && !b.matches(':empty'),'selector');
        const r = document.createRange(); r.selectNode(b);
        check(r.toString() === 'text' && r.startOffset === 0 && r.endOffset === 1,'range');
        const clone = button.cloneNode(true);
        check(clone.innerHTML === '<span><b>text</b></span>' && clone.firstChild !== span &&
            clone.firstChild.firstChild.firstChild !== t,'clone');
        const changes = new MutationObserver(() => {});
        changes.observe(span,{childList:true,subtree:true,attributes:true});
        b.remove(); b.id = 'moved';
        check(!span.hasChildNodes() && !b.parentNode && span.matches(':empty'),'removed');
        const frag = document.createDocumentFragment(); frag.append(b); span.appendChild(frag);
        const [removed,attr,added] = changes.takeRecords();
        check(removed.removedNodes[0] === b && !removed.previousSibling && !removed.nextSibling &&
            attr.target === b && added.addedNodes[0] === b && !added.nextSibling && !frag.firstChild,'observer');
        changes.disconnect();
        const i = document.createElement('i'); span.insertBefore(i,b);
        check(i.nextElementSibling === b && b.previousSibling === i && i.parentElement === span &&
            span.childNodes.length === 2 && span.querySelector('i + b') === b,'siblings');
        b.append(' tail'); button.normalize();
        check(t.data === 'text tail' && b.childNodes.length === 1,'nested normalize');
        const c = new Comment('invisible'); span.replaceChildren(c);
        check(!span.textContent && !span.firstElementChild && span.matches(':empty') &&
            span.innerHTML === '<!--invisible-->' && !b.parentNode,'comment');
        span.replaceChildren(new Text()); button.normalize();
        check(!span.hasChildNodes() && !c.parentNode,'empty');
        span.append(b); document.title = 'compact';
    )JS");
    CHECK(u.title == "compact" && u.html.find("text tail</b></span>") != u.html.npos);
}

void repeated_dom_strings() {
    const std::string value = std::string(600,'a') + "&amp;&#x2764;";
    std::string html = "<!DOCTYPE html><main>";
    for (int i = 0; i < 1300; ++i)
        html += "<b data-n='" + std::to_string(i) + "' data-value='" + value + "'>" + value + "</b>";
    auto doc = sbl::parse_document(html + "</main><script>0</script>");
    sbl::Script page;
    auto u = page.start(url,"",std::move(doc.nodes),{R"JS(
        const rows = document.querySelectorAll('main > b');
        const value = 'a'.repeat(600) + '&\u2764';
        if (rows.length !== 1300) throw Error('rows');
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            if (row.getAttribute('data-n') !== ''+i || row.textContent !== value ||
                row.getAttribute('data-value') !== value) throw Error('corrupt row '+i);
        }
        rows[0].firstChild.data = 'one'; rows[0].setAttribute('data-value','different');
        rows[1].removeAttribute('data-value');
        if (rows[1].textContent === value && rows[1299].getAttribute('data-value') === value &&
            rows[0].firstChild !== rows[1].firstChild) document.title = 'independent';
    )JS"}, {}, {}, {}, {}, {}, true, &doc);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "independent" && u.html.find(">one</b>") != u.html.npos);
}

void shared_attributes() {
    const std::string button = "<button class='a' data-k='v&amp;x' style='color:red' onclick='this.dataset.hit=1'></button>";
    std::string html = "<main>" + button;
    for (int i = 0; i < 150; ++i) html += "<i></i>";
    auto doc = sbl::parse_document(html + button + button + button +
        "<b title='same' data-v='1'></b><b title='same' data-v='1'></b>"
        "<b data-v='1' title='same'></b></main>");
    CHECK(doc.nodes.find("onclick") != doc.nodes.npos && doc.nodes.find("onclick") == doc.nodes.rfind("onclick"));
    sbl::Script page;
    auto u = page.start(url,"",std::move(doc.nodes),{R"JS(
        const [a,b,c,d] = document.querySelectorAll('button'), clone = d.cloneNode(true);
        const [e,f,g] = document.querySelectorAll('b');
        const obs = new MutationObserver(()=>{});
        obs.observe(a,{attributes:true,attributeOldValue:true});
        a.className = 'changed'; b.removeAttribute('class'); c.style.color='blue';
        clone.removeAttribute('style'); delete clone.dataset.k;
        a.removeAttribute('onclick'); a.click(); d.click();
        e.className = 'added'; f.removeAttribute('title');
        const records = obs.takeRecords();
        if (a.className === 'changed' && a.dataset.k === 'v&x' && !a.dataset.hit &&
            !b.hasAttribute('class') && b.dataset.k === 'v&x' && c.style.color === 'blue' &&
            d.style.color === 'red' && d.className === 'a' && d.dataset.hit === '1' &&
            d.dataset.k === 'v&x' && !clone.dataset.k && clone.className === 'a' &&
            records.length === 2 && records[0].oldValue === 'a' && records[1].attributeName === 'onclick' &&
            e.getAttributeNames().join() === 'title,data-v,class' && f.getAttributeNames().join() === 'data-v' &&
            g.getAttributeNames().join() === 'data-v,title') document.title='independent';
    )JS"}, {}, {}, {}, {}, {}, true, &doc);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.title == "independent" && u.html.find("data-hit=\"1\"") != u.html.npos);
}

void live_collections() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const all = document.all;
        check(!all && typeof all === 'undefined' && all == null && all == undefined && all !== undefined &&
            all !== null && document.all === all && all instanceof HTMLAllCollection && !(all instanceof Function), 'HTMLDDA');
        check(all.item() === null && all() === null && all(undefined) === null && all(2) === button &&
            all.go === button && all.item('go') === button && all('go') === button && all[99] === undefined &&
            all.item(99) === null && all.length === 4 && [...all].length === 4, 'document.all lookup');
        button.innerHTML = '<span name="go"></span><img name="go"><input name="go">';
        const group = all.namedItem('go');
        check(group instanceof HTMLCollection && group.length === 3 && group[0] === button && group[1].localName === 'img' &&
            all.length === 7 && Object.keys(all).join() === '0,1,2,3,4,5,6', 'document.all named elements');
        button.textContent = 'hello';
        check(group.length === 1 && all.go === button && all.length === 4, 'document.all live updates');
        const nodes = button.childNodes, elements = button.children, first = nodes.item(0);
        check(nodes instanceof NodeList && nodes === button.childNodes && !Array.isArray(nodes) &&
            first === button.firstChild && nodes.item(1) === null && nodes[1] === undefined &&
            elements instanceof HTMLCollection && elements === button.children && !elements.length,'identity');
        const tags = button.getElementsByTagName('B'), classes = button.getElementsByClassName('a b');
        const names = document.getElementsByName('first'), links = document.links, images = document.images;
        button.innerHTML = 'text<b name="first" id="lead" class="a b">1</b><!--c--><b id="tail">2</b>';
        const lead = elements.lead, tail = elements.namedItem('tail'), snapshot = button.querySelectorAll('b');
        check(nodes.length === 4 && nodes[1] === lead && nodes[2] instanceof Comment && !first.parentNode &&
            elements.first === lead && elements.item(1) === tail && elements[2] === undefined &&
            Object.keys(elements).join() === '0,1' && 'tail' in elements && !(2 in elements),'lookup');
        check(!Reflect.set(elements,0,tail) && !Reflect.deleteProperty(nodes,0) && !Reflect.set(nodes,1,tail) &&
            nodes[1] === lead && !Reflect.defineProperty(elements,'9',{value:lead}),'indexed read only');
        check(names instanceof NodeList && names.length === 1 && names[0] === lead &&
            tags instanceof HTMLCollection && tags.length === 2 && classes[0] === lead &&
            snapshot instanceof NodeList && snapshot.item(1) === tail && !Array.isArray(snapshot),'types');
        check([...nodes.keys()].join() === '0,1,2,3' && [...nodes.entries()][3][1] === tail &&
            [...nodes.values()][0] === button.firstChild && [...nodes].length === 4,'iterate');
        nodes.forEach(function (n,i,self) { check(this === button && self === nodes && nodes[i] === n,'forEach'); },button);
        const cursor = elements[Symbol.iterator](); check(cursor.next().value === lead,'start');
        button.prepend(tail); check(cursor.next().value === lead && cursor.next().done,'live cursor');
        tail.className = 'b a'; lead.classList.remove('a'); lead.id = 'other'; lead.removeAttribute('name');
        check(!elements.lead && !elements.first && !names.length && elements.other === lead &&
            classes.length === 1 && classes[0] === tail && tags[0] === tail && snapshot[0] === lead,'updates');
        const obs = new MutationObserver(() => {}); obs.observe(button,{childList:true});
        button.textContent = 'after'; const after = nodes[0]; button.replaceChildren();
        const [one,two] = obs.takeRecords(); obs.disconnect();
        check(one.removedNodes instanceof NodeList && Object.isFrozen(one.removedNodes) &&
            one.removedNodes.length === 4 && one.removedNodes.item(0) === tail && one.addedNodes[0] === after &&
            two.removedNodes.item(0) === after && !nodes.length && !elements.length && !classes.length &&
            !tags.length && snapshot.map(n => n.textContent).join() === '1,2','static snapshots');
        const fragment = document.createDocumentFragment(), live = fragment.childNodes, kids = fragment.children;
        fragment.append(lead,tail); check(live.length === 2 && kids.length === 2,'fragment');
        button.append(fragment); check(!live.length && !kids.length && tags[1] === tail,'transfer');
        const foreign = button.getElementsByTagNameNS('urn:test','thing');
        const thing = document.createElementNS('urn:test','p:thing'); thing.setAttribute('name','bad');
        button.append(thing); check(foreign.item(0) === thing && !elements.bad,'namespace');
        button.innerHTML = '<a name="old"></a><img id="image"><form></form><embed>';
        const a = button.firstChild; check(!links.length && document.anchors.old === a,'anchors');
        a.setAttribute('href','/'); check(document.links === links && links[0] === a && images.image === elements[1] &&
            document.forms.length === 1 && document.embeds === document.plugins && document.scripts === document.scripts,'document');
        const select = document.createElement('select'), options = select.options;
        select.innerHTML = '<option>a</option><option selected>b</option>';
        check(select.options === options && options.length === 2 && select.selectedIndex === 1 && select.value === 'b','options');
        document.title = 'live';
    )JS");
    CHECK(u.title == "live");
}

void traversal() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const F = NodeFilter, E = F.SHOW_ELEMENT;
        const fails = (fn,name) => {
          try { fn(); } catch(e) { if (e.name === name) return; }
          throw Error('expected ' + name);
        };
        check(F.SHOW_ALL === 0xffffffff && F.SHOW_NOTATION === 2048 && !Reflect.set(F,'SHOW_TEXT',0),'constants');
        fails(() => new NodeIterator(),'TypeError'); fails(() => new TreeWalker(),'TypeError');
        fails(() => document.createNodeIterator(null),'TypeError');
        fails(() => document.createTreeWalker(button,E,'bad'),'TypeError');
        const root = document.createElement('div');
        root.innerHTML = '<span><i>A</i><b>B</b></span><s><small>C</small></s><!--note--><u>D</u>';
        const [span,s,u] = root.children, [i,b] = span.children;
        const visit = {acceptNode(n) {
          check(this === visit && n.nodeType === 1,'object filter and mask');
          return n === span ? F.FILTER_SKIP : n === s ? F.FILTER_REJECT : F.FILTER_ACCEPT;
        }};
        const w = document.createTreeWalker(root,E,visit);
        check(w instanceof TreeWalker && w.root === root && w.currentNode === root && w.whatToShow === E &&
          w.filter === visit && !w.previousNode() && !w.parentNode() && !w.nextSibling(),'walker');
        check(w.firstChild() === i && w.nextSibling() === b && w.nextSibling() === u && !w.nextSibling() &&
          w.currentNode === u && w.previousSibling() === b && w.previousSibling() === i && !w.previousSibling() &&
          w.parentNode() === root && w.lastChild() === u && w.previousNode() === b,'relatives');
        w.currentNode = root;
        fails(() => w.currentNode = null,'TypeError');
        check(w.nextNode() === i && w.nextNode() === b && w.nextNode() === u && w.nextNode() === null &&
          w.previousNode() === b && w.previousNode() === i && w.previousNode() === root,'walker order');
        const it = document.createNodeIterator(root,E,visit);
        check(it instanceof NodeIterator && it.root === root && it.referenceNode === root && it.pointerBeforeReferenceNode &&
          it.whatToShow === E && it.filter === visit && !it.previousNode(),'iterator');
        it.detach();
        check(it.nextNode() === root && !it.pointerBeforeReferenceNode && it.previousNode() === root &&
          it.pointerBeforeReferenceNode && it.nextNode() === root,'reverse direction');
        const order = [];
        for (let n; n = it.nextNode();) order.push(n.localName);
        check(order.join() === 'i,b,small,u' && it.referenceNode === u && it.previousNode() === u &&
          it.previousNode() === s.firstChild,'iterator order');
        const leaves = document.createTreeWalker(root,F.SHOW_TEXT|F.SHOW_COMMENT);
        check(leaves.firstChild() === i.firstChild && leaves.nextSibling() === b.firstChild &&
          leaves.nextNode().data === 'C' && leaves.nextNode().data === 'note' && leaves.nextNode().data === 'D' &&
          !leaves.parentNode() && !leaves.nextNode(),'text');
        const all = document.createNodeIterator(document);
        check(all.whatToShow === F.SHOW_ALL && all.filter === null && all.nextNode() === document &&
          all.nextNode() === document.documentElement,'defaults');
        check(!document.createNodeIterator(root,0).nextNode(),'empty mask');
        let once = true;
        const guarded = document.createTreeWalker(root,E,() => {
          if (once) { once = false; guarded.nextNode(); }
          return 65537;
        });
        fails(() => guarded.nextNode(),'InvalidStateError');
        check(guarded.currentNode === root && guarded.nextNode() === span,'recovery');
        const mut = document.createNodeIterator(root,E,n => {
          if (n === root) { fails(() => mut.nextNode(),'InvalidStateError'); return 3; }
          if (n === i) { span.remove(); return 1; }
          return n === span ? 3 : 1;
        });
        check(mut.nextNode() === i && mut.referenceNode === root && !mut.pointerBeforeReferenceNode &&
          mut.nextNode() === s,'filter removes candidate');
        check(it.previousNode() === root && it.nextNode() === root && it.nextNode() === s.firstChild,'adjusted reference');
        it.previousNode(); s.remove();
        check(it.referenceNode.nodeType === 8 && it.pointerBeforeReferenceNode && it.nextNode() === u,'before removal');
        const left = document.createNodeIterator(root,E);
        left.nextNode(); left.nextNode(); left.previousNode();
        u.remove();
        check(!left.pointerBeforeReferenceNode && left.referenceNode.nodeType === 8 && left.previousNode() === root,'last removal');
        root.append(span,s,u);
        const nested = document.createNodeIterator(span);
        nested.nextNode(); nested.nextNode(); nested.nextNode();
        const bulk = document.createNodeIterator(root,E); bulk.nextNode(); bulk.nextNode(); bulk.nextNode(); bulk.previousNode();
        span.textContent = 'new';
        check(bulk.referenceNode === s && bulk.pointerBeforeReferenceNode && nested.referenceNode === span &&
          !nested.pointerBeforeReferenceNode && nested.nextNode().data === 'new','bulk clear');
        const frag = new DocumentFragment(); frag.append(span,s);
        const transfer = document.createNodeIterator(frag,E); transfer.nextNode(); transfer.nextNode();
        root.append(frag);
        check(transfer.referenceNode === frag && !transfer.pointerBeforeReferenceNode && !transfer.nextNode() &&
          nested.referenceNode === span.firstChild,'fragment transfer');
        const wide = new DocumentFragment();
        for (let j = 0; j < 400; ++j) wide.append(document.createElement('em'),'skip');
        const walk = document.createTreeWalker(wide,E);
        const first = walk.nextNode(); wide.prepend(new Text('inserted'));
        check(walk.nextNode() === first.nextElementSibling,'stale sibling hint');
        let count = 2; while (walk.nextNode()) ++count;
        check(count === 400 && walk.currentNode === wide.lastElementChild,'wide traversal');
        document.title = 'traversal';
    )JS");
    CHECK(u.title == "traversal");
}

void dataset() {
    sbl::Script page;
    auto u = run(page,R"JS(
        button.setAttribute('data-empty',''); button.setAttribute('data-row-name','x');
        button.setAttribute('data-multi--dash','y'); button.setAttribute('data-9.x','nine');
        const values = button.dataset;
        check(values === button.dataset && values instanceof DOMStringMap &&
            Object.prototype.toString.call(values) === '[object DOMStringMap]', 'identity');
        check(values.empty === '' && 'empty' in values && values.missing === undefined &&
            !('missing' in values) && !('sbl' in values) && values.rowName === 'x' &&
            values['multi-Dash'] === 'y' && values['9.x'] === 'nine' && !('row-name' in values),'names');
        check(Object.keys(values).join() === 'empty,rowName,multi-Dash,9.x', 'enumeration');
        const record = Object.getOwnPropertyDescriptor(values,'empty');
        check(record.enumerable && record.configurable && record.writable && record.value === '', 'descriptor');
        const changes = new MutationObserver(() => {});
        changes.observe(button,{attributes:true,attributeOldValue:true});
        values.rowName = 42; delete values.empty; delete values.empty;
        const records = changes.takeRecords(); changes.disconnect();
        check(records.length === 2 && records[0].attributeName === 'data-row-name' && records[0].oldValue === 'x' &&
            records[1].oldValue === '' && !button.hasAttribute('data-empty') && button.getAttribute('data-row-name') === '42','mutations');
        button.setAttribute('data-row-name','new'); values.toString = null; values.__proto__ = 'safe';
        check(values.rowName === 'new' && values.toString === 'null' && values.__proto__ === 'safe' &&
            Object.getPrototypeOf(values) === DOMStringMap.prototype,'live');
        delete values.toString; check(typeof values.toString === 'function' && !Object.hasOwn(values,'toString'),'inherited');
        const sym = Symbol(); values[sym] = button; check(values[sym] === button,'symbol'); delete values[sym];
        Object.defineProperty(values,'testValue',{value:23,configurable:true});
        const copy = button.cloneNode(); delete copy.dataset.testValue;
        check(!('testValue' in copy.dataset) && values.testValue === '23' && copy.dataset !== values,'clone');
        for (const [key,expected] of [['bad-key','SyntaxError'],['has space','InvalidCharacterError']]) {
            let name; try { values[key] = 'bad'; } catch (e) { name = e.name; }
            check(name === expected,key);
        }
        document.title = 'dataset';
    )JS");
    CHECK(u.title == "dataset");
}

void namespaces() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const svg = 'http://www.w3.org/2000/svg', xlink = 'http://www.w3.org/1999/xlink';
        const root = document.createElementNS(svg,'svg');
        root.setAttribute('viewBox','0 0 10 10');
        root.innerHTML = '<linearGradient id="grad"/><use xlink:href="#a" xml:lang="de"/>';
        const use = root.lastElementChild;
        check(root instanceof SVGSVGElement && use instanceof SVGElement && use.ownerSVGElement === root &&
            root.getAttribute('viewBox') === '0 0 10 10' && !root.hasAttribute('viewbox') &&
            root.firstElementChild.localName === 'linearGradient' && root.getElementsByTagNameNS(svg,'*').length === 2,'SVG');
        check(use.getAttributeNS(xlink,'href') === '#a' && use.getAttribute('xlink:href') === '#a' &&
            use.getAttributeNS('http://www.w3.org/XML/1998/namespace','lang') === 'de','parsed attributes '+root.outerHTML);
        const m = new MutationObserver(()=>{}), filter = new MutationObserver(()=>{});
        m.observe(use,{attributeOldValue:true}); filter.observe(use,{attributeFilter:['href']});
        use.setAttributeNS(xlink,'xlink:href','#b'); use.setAttributeNS(null,'href','plain');
        const copy = use.cloneNode(); use.removeAttributeNS(xlink,'href');
        check(!use.hasAttributeNS(xlink,'href') && use.getAttribute('href') === 'plain' &&
            copy.getAttributeNS(xlink,'href') === '#b' && copy.outerHTML.includes('xlink:href="#b"'),'independent clone');
        const records = m.takeRecords();
        check(records.length === 3 && records[0].attributeNamespace === xlink && records[0].attributeName === 'href' &&
            records[0].oldValue === '#a' && records[2].oldValue === '#b' && filter.takeRecords().length === 1,'NS records');
        const custom = document.createElementNS('urn:test','t:Widget');
        check(custom.prefix === 't' && custom.localName === 'Widget' && custom.nodeName === 't:Widget','qualified');
        try { custom.setAttributeNS(null,'x:name','a'); } catch(e) { check(e.name === 'NamespaceError','prefix'); }
        document.body.append(root);
        document.title = 'namespaces';
    )JS");
    CHECK(u.title == "namespaces" && u.html.find("linearGradient") == u.html.npos);
}

void inserted_inline_scripts() {
    sbl::Script page;
    auto d = sbl::parse_document(R"HTML(<head><base href="/assets/"><script id="parser">0</script></head><body></body>)HTML");
    auto u = page.start(url,"",std::move(d.nodes),{R"JS(
        function check(ok,label) { if (!ok) throw Error(label); }
        window.onerror = msg => document.title = 'error '+msg;
        const parser = document.currentScript, log = [];
        const make = text => { const el = document.createElement('script'); el.text = text; return el; };
        check(parser.id === 'parser' && !parser.async && HTMLScriptElement.supports('classic') &&
            HTMLScriptElement.supports('module') && HTMLScriptElement.supports('importmap') &&
            !HTMLScriptElement.supports('ImportMap'),'properties');
        const a = make("var first = document.currentScript; log.push('a'); document.body.append(b); "+
            "log.push(document.currentScript === first); Promise.resolve().then(() => log.push(document.currentScript === null))");
        const b = make("log.push(document.currentScript === b); b.remove(); document.head.append(b)");
        check(a.async && !a.hasAttribute('async'),'implicit async');
        a.setAttribute('async',''); a.removeAttribute('async'); a.defer = true;
        check(!a.async && a.hasAttribute('defer'),'explicit async');
        const holder = document.createElement('div'); holder.appendChild(a);
        check(!log.length,'detached');
        document.body.appendChild(holder);
        check(first === a && document.currentScript === parser && log.join() === 'a,true,true','nested currentScript '+log);
        document.head.append(a,a.cloneNode(true),parser.cloneNode(true));
        a.text = 'log.push(99)'; a.src = '/ignored.js';
        const copy = make('log.push(1)'); document.body.append(copy.cloneNode(true),copy);
        const empty = make(''); document.body.append(empty); empty.text = 'log.push(2)';
        const late = make(''); document.body.appendChild(late); late.append('log.', 'push(3)');
        const char = make(''); char.appendChild(new Text('')); document.body.appendChild(char);
        char.firstChild.appendData('log.push(4)');
        const legacy = make('log.push(99)'); legacy.noModule = true;
        const data = make('log.push(99)'); data.type = 'application/json';
        const inert = document.createElement('div');
        inert.innerHTML = '<script>log.push(99)</script><script src="/ignored.js"></script>';
        inert.insertAdjacentHTML('beforeend','<script>log.push(99)</script>');
        const detached = new DOMParser().parseFromString('<body><script>log.push(99)</script>','text/html');
        document.body.append(legacy,data,inert,inert.cloneNode(true),detached.body.firstChild);
        data.type = 'text/javascript'; data.text = 'log.push(5)';
        const f = document.createDocumentFragment(), second = make('log.push(6)');
        f.append(make("if (second.isConnected && !f.firstChild) log.push('all'); second.remove()"),second);
        document.body.appendChild(f);
        check(log.join() === 'a,true,true,1,1,2,3,4,5,all','atomic '+log);
        holder.replaceChildren(second);
        const range = document.createRange(); range.selectNodeContents(holder);
        holder.append(range.createContextualFragment('<div><script>log.push(7)</script></div>'));
        const other = document.implementation.createHTMLDocument();
        const adopted = other.createElement('script'); adopted.text = 'log.push(8)'; other.body.append(adopted);
        check(!log.includes(8),'inactive document');
        holder.replaceWith(adopted);
        const outer = make(''), child = make('log.push(10)');
        document.body.append(outer); outer.append('log.push(',child,'9)');
        check(outer.text === 'log.push(9)' && log.join() === 'a,true,true,1,1,2,3,4,5,all,6,7,8,9,10','tree '+log);
        const dynamic = make("import('./child.js').then(m => document.title += ':' + m.default)");
        document.head.insertBefore(dynamic,parser);
        window.onload = () => { if (!document.title) document.title = String(log.at(-1)) + ':' + document.readyState; };
    )JS"},{},{},{},{},{},true,&d);
    while (page.starting()) u = page.tick();
    if (u.title != "true:complete") std::fprintf(stderr,"inserted: %s\n",u.title.c_str());
    CHECK(!u.interrupted && u.title == "true:complete" && u.scripts.empty() && u.modules.size() == 1);
    CHECK(u.modules.front().target.url == "https://example.org/assets/child.js" && u.html.find("<script") == u.html.npos);
    u = page.module_response({u.modules.front().target.url,"export default 42"},sbl::ModuleImports{});
    CHECK(u.title == "true:complete:42");
}

void inserted_external_scripts() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const events = [], body = document.body;
        function add(id,ordered) {
            const script = document.createElement('script'); script.id = id;
            if (ordered) script.async = false;
            script.onload = e => events.push(e.target === script && !e.bubbles && !document.currentScript ? id : 'wrong');
            script.onerror = e => events.push(e.target === script && !e.cancelable ? '!' + id : 'wrong');
            body.appendChild(script); script.src = id + '.js';
            return script;
        }
        const a = add('a',true), b = add('b',true), c = add('c'), bad = add('bad'), empty = add('empty');
        const moved = add('moved');
        a.remove(); b.src = 'again.js'; body.append(b.cloneNode(true));
        document.implementation.createHTMLDocument().adoptNode(moved);
        document.addEventListener('DOMContentLoaded',() => document.title = document.readyState);
        window.onload = () => document.title = events.join(',') + ':' + document.readyState;
    )JS");
    CHECK(u.title == "interactive" && u.scripts.size() == 6 && u.next_ms < 0 && u.fetches.empty() && u.html.empty());
    const auto requests = std::move(u.scripts);
    CHECK(requests[0].url == "https://example.org/app/a.js" && requests[1].url == "https://example.org/app/b.js");
    const auto reply = [&](std::size_t i,std::string code,bool ok = true) {
        auto r = page.script_response(requests[i].id,requests[i].url,std::move(code),ok);
        CHECK(!r.interrupted);
        return r;
    };
    u = reply(1,"events.push('B' + answer)");
    CHECK(u.title == "interactive" && u.next_ms < 0);
    reply(1,"events.push('duplicate')");
    reply(2,"events.push(document.currentScript === c ? 'C' : 'wrong')");
    reply(3,"events.push('bad')",false);
    reply(4,"");
    reply(5,"events.push('adopted')");
    u = page.script_response(requests[0].id,"https://example.org/chunk/start.js",R"JS(
        check(document.currentScript === a && !a.isConnected,'detached load');
        var answer = 42; events.push('A'); queueMicrotask(() => events.push('micro'));
        import('./dep.js').then(m => document.title += ':' + m.default);
    )JS",true);
    CHECK(!u.interrupted && u.modules.size() == 1 && u.modules[0].target.url == "https://example.org/chunk/dep.js");
    if (u.next_ms == 0) u = page.tick();
    CHECK(u.title == "C,c,!bad,empty,A,micro,a,B42,b:complete");
    u = page.module_response({"https://example.org/chunk/dep.js","export default 'dep'"},sbl::ModuleImports{});
    CHECK(u.title.ends_with(":dep"));
    u = run(page,R"JS(
        let err = 0;
        for (const src of ['', 'javascript:ignored', 'http://example.org/downgrade.js','a'.repeat(8193)]) {
            const s = document.createElement('script'); s.src = src; s.onerror = () => ++err; document.body.append(s);
        }
        window.onload = () => document.title = 'errors ' + err;
    )JS");
    CHECK(u.title.empty() && u.scripts.empty() && u.next_ms == 0);
    CHECK(page.tick().title == "errors 4");
}

void script_snapshots() {
    sbl::Script page;
    auto d = sbl::parse_document("<body><div id=box><script id=empty></script></div>"
                                 "<script id=later></script><script id=parser>0</script>");
    CHECK(d.resources.size() == 1);
    auto u = page.start(url,"",std::move(d.nodes),{R"JS(
        const body = document.body, box = document.getElementById('box'), scripts = document.scripts;
        const later = document.getElementById('later'), empty = document.getElementById('empty');
        if (document.currentScript.id !== 'parser' || scripts.length !== 3) throw Error('parser order');
        const log = [];
        new MutationObserver(records => log.push(records.length)).observe(body,{subtree:true,childList:true});
        empty.text = "log.push(document.currentScript.id)";
        empty.text = "log.push('twice')";
        const s = document.createElement('script'); s.id = 'dynamic'; s.type = 'application/json';
        body.append(s); s.append('data'); s.firstChild.data = 'updated';
        if (document.getElementById('dynamic') !== s || scripts.length !== 4) throw Error('connected');
        s.remove();
        if (document.getElementById('dynamic') || scripts.length !== 3) throw Error('removed');
        later.src = 'later.js';
        document.addEventListener('DOMContentLoaded',() => document.title = log.join(','));
    )JS"},{},{},{},{},{},true,&d);
    while (page.starting()) u = page.tick();
    CHECK(!u.interrupted && u.html.empty() && u.title == "empty,5" && u.scripts.size() == 1);
    u = page.script_response(u.scripts[0].id,u.scripts[0].url,R"JS(
        if (document.currentScript === later) box.append('visible');
        later.append(box);
        setTimeout(() => body.append(box),0);
    )JS",true);
    CHECK(!u.interrupted && !u.html.empty() && u.html.find("visible") == u.html.npos && u.html.find("<div") == u.html.npos);
    u = page.tick();
    CHECK(!u.interrupted && u.html.find("visible") != u.html.npos);
    u = run(page,R"JS(
        const holder = document.createElement('div'), wrapper = document.createElement('span');
        const s = document.createElement('script'); s.text = "document.title += 'x'";
        holder.append(s); wrapper.append(holder);
        document.body.append(wrapper.cloneNode(true),wrapper);
        const other = document.createElement('script'); other.text = "document.title += 'y'";
        wrapper.remove(); holder.append(other); document.body.append(wrapper);
    )JS");
    CHECK(u.title == "xxy" && u.html.find("<span") != u.html.npos);
}

void inserted_modules() {
    std::size_t slots = 6;
    sbl::Script page(std::make_shared<sbl::SiteData>(),{},nullptr,&slots);
    auto u = run(page,R"JS(
        const results = [];
        function add(src,mod = true) {
            const s = document.createElement('script'); s.async = false;
            if (mod) s.type = 'module';
            if (src) s.src = src;
            else s.text = "import { v } from './shared.js'; results.push(v + ':' + import.meta.url.endsWith('/index.html'))";
            s.onload = () => results.push('load ' + src);
            s.onerror = () => results.push('error ' + src);
            document.body.appendChild(s);
        }
        add('first.js',false); add('shared.js'); add('shared.js#again'); add(''); add('last.js',false);
        add('https://other.test/cross.js'); add('missing.js'); add('over-budget.js');
        window.onload = () => document.title = results.join(',');
    )JS");
    CHECK(u.scripts.size() == 2 && u.modules.size() == 4 && u.title.empty() && u.next_ms < 0 && slots == 0);
    const auto scripts = std::move(u.scripts);
    auto modules = std::move(u.modules);
    const std::string shared = "https://example.org/app/shared.js";
    CHECK(modules[0].target.url == shared && modules[1].target.url == url && modules[1].inline_id &&
          modules[2].target.url == "https://other.test/cross.js" && modules[3].target.url.ends_with("missing.js"));
    auto imports = sbl::module_imports(modules[1].code,sbl::wide(url),sbl::wide(url));
    CHECK(imports && imports->size() == 1 && imports->at(0).url == shared);
    u = page.module_response({sbl::inserted_module_name(modules[1].inline_id),std::move(modules[1].code),url},std::move(imports));
    CHECK(!u.interrupted && u.modules.empty() && u.title.empty());
    u = page.module_response({modules[2].target.url,{}},std::nullopt);
    CHECK(u.title.empty() && !u.interrupted);
    u = page.module_response({modules[3].target.url,{}},std::nullopt);
    CHECK(u.title.empty() && !u.interrupted);
    u = page.module_response({shared,"results.push('module ' + (document.currentScript === null)); export const v = 42;"},
                             sbl::ModuleImports{});
    CHECK(u.title.empty() && !u.interrupted && u.next_ms < 0);
    u = page.script_response(scripts.back().id,scripts.back().url,"results.push('last')",true);
    CHECK(u.title.empty() && !u.interrupted);
    u = page.script_response(scripts.front().id,scripts.front().url,"results.push('first')",true);
    for (int i = 0; i < 10 && u.next_ms == 0; ++i) u = page.tick();
    if (!u.title.starts_with("first,load first.js,module true")) std::fprintf(stderr,"module scripts: %s\n",u.title.c_str());
    CHECK(!u.interrupted && u.title == "first,load first.js,module true,load shared.js,load shared.js#again,42:true,last,load last.js,"
                                       "error https://other.test/cross.js,error missing.js,error over-budget.js");
    // A script element and import() waiting for the same graph must each be
    // notified exactly once, even if the module appends another script.
    slots = 3;
    u = run(page,R"JS(
        function add(src) {
            const el = document.createElement('script'); el.type = 'module'; el.src = src;
            el.onload = () => document.title += 'L'; document.body.append(el);
        }
        add('shared.js'); import('./shared.js').then(m => document.title += m.v);
        window.onload = () => document.title += 'D';
    )JS");
    CHECK(u.modules.size() == 1 && slots == 2);
    u = page.module_response({shared,"document.title += 'M'; add('nested.js'); export const v = 42;"},sbl::ModuleImports{});
    CHECK(!u.interrupted && u.title == "M42L" && u.modules.size() == 1 && slots == 1);
    u = page.module_response({u.modules[0].target.url,"document.title += 'N';"},sbl::ModuleImports{});
    CHECK(!u.interrupted && u.title == "M42LNLD");
}

void ordered_script_downloads() {
    std::size_t slots = 13;
    sbl::Script page(std::make_shared<sbl::SiteData>(),{},nullptr,&slots);
    auto u = run(page,R"JS(
        const log = [];
        for (let i = 0; i < 12; ++i) {
            const s = document.createElement('script'); s.async = false; s.src = i + '.js';
            s.onerror = () => log.push('e'+i); document.body.append(s);
        }
        const fast = document.createElement('script'); fast.src = 'fast.js'; document.body.append(fast);
        window.onload = () => document.title = log.join(',');
        // Inline evaluations are synchronous and do not need a network slot.
        let calls = 0;
        for (let i = 0; i < 160; ++i) {
            const s = document.createElement('script'); s.text = '++calls'; document.body.append(s); s.remove();
        }
        check(calls === 160,'inline budget'); log.push(calls);
    )JS");
    CHECK(slots == 0 && u.title.empty() && u.scripts.size() == sbl::requests_per_page + 1);
    auto batch = std::move(u.scripts);
    CHECK(batch.back().url.ends_with("/fast.js"));
    u = page.script_response(batch.back().id,batch.back().url,"log.push('fast')",true);
    CHECK(!u.interrupted && u.title.empty() && u.next_ms < 0 && u.scripts.empty());
    batch.pop_back();
    for (int first = 0; first < 12; first += 4) {
        CHECK(batch.size() == 4);
        std::vector<sbl::ScriptRequest> next;
        // Deliver later bodies first. Only releasing the head can open the
        // next window, including when the head request itself failed.
        for (int j = 3; j >= 0; --j) {
            const auto& request = batch[j];
            const auto index = std::to_string(first+j);
            CHECK(request.url == "https://example.org/app/" + index + ".js");
            u = page.script_response(request.id,request.url,"log.push(" + index + ")",first+j != 4);
            if (j != 0) CHECK(u.scripts.empty() && u.title.empty() && u.next_ms < 0);
            for (int tick = 0; ; ++tick) {
                CHECK(!u.interrupted && tick < 16);
                for (auto& script : u.scripts) next.push_back(std::move(script));
                if (u.next_ms != 0) break;
                u = page.tick();
            }
        }
        batch = std::move(next);
    }
    CHECK(batch.empty() && u.title == "160,fast,0,1,2,3,e4,5,6,7,8,9,10,11" && slots == 0);
}

void inserted_script_turns() {
    sbl::Script page(std::make_shared<sbl::SiteData>(), {}, nullptr, nullptr, sbl::Script::Scheduling::Interactive);
    const auto load = [&] {
        auto u = run(page,R"JS(
            const s=document.createElement('script'); s.src='app.js'; document.body.append(s);
            s.onload=()=>document.title+='/script';
            window.onload=()=>document.title+='/page';
        )JS");
        CHECK(u.scripts.size() == 1);
        return u.scripts.front();
    };
    auto request = load();
    auto u = page.script_response(request.id,request.url,std::string(300000,' ') + R"JS(
        document.title='partial';
        fetch('/one');
        let end=Date.now()+80;
        do { button.textContent = String(Date.now()); } while (Date.now()<end);
        document.title = document.currentScript === s ? 'complete' : 'wrong';
        Promise.resolve().then(() => document.title+='/job');
    )JS",true);
    CHECK(page.starting());
    while (page.starting()) {
        CHECK(!u.interrupted && u.next_ms == 0 && u.title.empty() && u.html.empty() && u.fetches.empty());
        u = page.tick();
    }
    CHECK(!u.interrupted && u.title == "complete/job/script/page" && u.fetches.size() == 1);
    CHECK(!u.html.empty() && page.heap_sample());

    request = load();
    u = page.script_response(request.id,request.url,std::string(300000,' ') + "for(;;){}",true);
    CHECK(page.starting());
    while (page.starting()) u = page.tick();
    CHECK(u.interrupted && u.stop == sbl::ScriptUpdate::Stop::Time && !page.heap_sample());

    request = load();
    u = page.script_response(request.id,request.url,"for(;;){}",true);
    CHECK(page.starting());
    CHECK(run(page,"document.title='navigated'").title == "navigated");
}

void callback_turns() {
    sbl::Script page(std::make_shared<sbl::SiteData>(), {}, nullptr, nullptr, sbl::Script::Scheduling::Interactive);
    auto u = run(page,R"JS(
        setTimeout(() => {
            document.title = 'partial';
            fetch('/one').then(() => {
                const end = Date.now() + 60;
                do { button.textContent = String(Date.now()); } while (Date.now() < end);
                document.title += '/response';
            });
            const end = Date.now() + 220;
            do { button.textContent = String(Date.now()); } while (Date.now() < end);
            document.title = 'timer';
            queueMicrotask(() => document.title += '/job');
        },0);
        setTimeout(() => document.title += '/next',0);
    )JS");
    auto resume = [&] {
        CHECK(page.starting() && !page.heap_sample());
        do {
            CHECK(!u.interrupted && !u.next_ms && u.title.empty() && u.html.empty() && u.fetches.empty());
            u = page.tick();
        } while (page.starting());
        CHECK(!u.interrupted && !u.html.empty() && page.heap_sample());
    };
    u = page.tick();
    resume();
    CHECK(u.title == "timer/job/next" && u.fetches.size() == 1);
    u = page.response(u.fetches.front().id,200,"ok");
    resume();
    CHECK(u.title == "timer/job/next/response" && u.fetches.empty());
    run(page,"setTimeout(() => {for (;;) {}},0)");
    u = page.tick();
    CHECK(page.starting());
    while (page.starting()) u = page.tick();
    CHECK(u.interrupted && u.stop == sbl::ScriptUpdate::Stop::Time);
    run(page,"setTimeout(() => {for (;;) {}},0)");
    page.tick();
    CHECK(page.starting() && run(page,"document.title='next page'").title == "next page");
}

void inserted_script_limits() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const s = document.createElement('script'); s.src = 'slow.js'; document.body.append(s);
        const t = document.createElement('script'); t.type = 'module'; t.src = 'slow-module.js'; document.body.append(t);
    )JS");
    CHECK(u.scripts.size() == 1 && u.modules.size() == 1);
    const unsigned stale = u.scripts[0].id;
    u = run(page,R"JS(
        let errors = 0;
        const s = document.createElement('script'); s.text = '/*' + 'x'.repeat(1024*1024) + '*/ document.title="wrong"';
        s.onerror = () => ++errors; document.body.append(s);
        for (const src of ['huge.js','redirect.js']) {
            const el = document.createElement('script'); el.src = src; el.onerror = () => ++errors; document.body.append(el);
        }
        window.onload = () => document.title = 'errors ' + errors;
    )JS");
    CHECK(u.scripts.size() == 2 && u.next_ms == 0);
    CHECK(page.script_response(stale,url,"document.title='wrong'",true).next_ms == 0);
    auto r = page.script_response(u.scripts[0].id,url,std::string(sbl::script_source_limit+1,' '),true);
    CHECK(!r.interrupted && r.title.empty());
    r = page.script_response(u.scripts[1].id,"http://example.org/redirect.js","document.title='wrong'",true);
    CHECK(!r.interrupted && r.title == "errors 3");
    u = run(page,"const s=document.createElement('script');s.src='loop.js';document.body.append(s)");
    CHECK(u.scripts.size() == 1);
    r = page.script_response(u.scripts[0].id,url,"for (;;) {}",true);
    CHECK(r.interrupted && r.stop == sbl::ScriptUpdate::Stop::Time && !page.heap_sample());
    u = page.start(url,"",nodes,{"const s=document.createElement('script');s.text='for (;;) {}';document.body.append(s)"});
    while (page.starting()) u = page.tick();
    CHECK(u.interrupted && u.stop == sbl::ScriptUpdate::Stop::Time && !page.heap_sample());
    CHECK(run(page,"document.title='recovered'").title == "recovered");
}

void html_parsing() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const table = document.createElement('table');
        table.innerHTML = '<tr><td>a<td>b';
        const body = table.firstElementChild;
        check(body.localName === 'tbody' && body.firstChild.children.length === 2,'table context');
        body.firstChild.outerHTML = '<tr><td>one';
        body.insertAdjacentHTML('beforeend','<tr><td>two');
        const range = document.createRange(); range.selectNodeContents(body);
        body.append(range.createContextualFragment('<tr><td>three'));
        check(body.children.length === 3 && body.textContent === 'onetwothree','adjacent context');
        const div = document.createElement('div');
        div.innerHTML = '<p><div></div></p>';
        check(div.innerHTML === '<p></p><div></div><p></p>','paragraph closure '+div.innerHTML);
        div.innerHTML = '&copy; &#x1f642; &notin;';
        check(div.textContent === '\u00a9 \u{1f642} \u2209','entities');
        div.innerHTML = '<b a="1>2">before<!--x-->after</b>'.repeat(140);
        check(div.children.length === 140 && div.lastChild.getAttribute('a') === '1>2' &&
            div.lastChild.childNodes[1] instanceof Comment && div.lastChild.textContent === 'beforeafter','batch');
        const el = document.createElement('script');
        el.innerHTML = '2 < 3 && "&lt;"';
        check(el.textContent === el.innerHTML && el.childNodes.length === 1,'raw script');
        const other = new DOMParser().parseFromString('<!doctype html><title>A &amp; B</title><body onload="document.title=1">'+
            '<script>document.title=2</script><p>test<img src="/unused"></p>','text/html');
        check(other instanceof Document && !other.defaultView && other.title === 'A & B' &&
            other.body.firstChild.textContent === 'document.title=2' && other.createRange().startContainer === other,'inert');
        const p = other.querySelector('p'), clone = document.importNode(p,true);
        check(p.ownerDocument === other && clone.ownerDocument === document && clone.firstChild.ownerDocument === document &&
            clone !== p && clone.innerHTML === p.innerHTML,'import');
        check(document.adoptNode(p) === p && !p.parentNode && p.firstChild.ownerDocument === document,'adopt');
        document.title = 'parsed';
    )JS");
    CHECK(u.title == "parsed" && u.fetches.empty() && u.html.empty());
}

void templates() {
    auto d = sbl::parse_document(R"HTML(<!doctype html><body><!--start--><template id="t"><p id="inner">A&amp;B</p><template><b>nested</b></template><script>document.title=1</script></template><script type="application/json" id="data">{"v":42}</script><script id="run">0</script></body>)HTML");
    sbl::Script page;
    auto u = page.start(url,"",std::move(d.nodes),{R"JS(
        function check(ok,key) { if (!ok) throw Error(key); }
        window.onerror = message => document.title = 'error '+message;
        const t = document.getElementById('t'), copy = t.cloneNode(true), data = document.getElementById('data');
        check(document.currentScript.id === 'run' && document.scripts.length === 2 && JSON.parse(data.text).v === 42 &&
            document.body.firstChild.data === 'start' && document.compatMode === 'CSS1Compat','initial rows');
        check(t instanceof HTMLTemplateElement && t.content instanceof DocumentFragment && t.content === t.content &&
            t.content.ownerDocument !== document && !t.firstChild && !t.textContent && !document.getElementById('inner'),'template');
        const first = t.content.firstChild, nested = t.content.querySelector('template');
        check(first.ownerDocument === t.content.ownerDocument && first.textContent === 'A&B' && nested.content.firstChild.textContent === 'nested' &&
            !t.content.querySelector('b') && t.innerHTML.includes('<template><b>nested</b></template>'),'nested content '+t.innerHTML);
        copy.content.firstChild.remove();
        const second = t.cloneNode(true);
        check(first === t.content.firstChild && first !== second.content.firstChild && second.innerHTML === t.innerHTML &&
            !t.cloneNode(false).innerHTML,'deep clone');
        document.body.append(document.importNode(t.content,true));
        check(document.getElementById('inner').ownerDocument === document,'activation');
        const fragment = t.content; t.innerHTML = '<tr><td>inert</td></tr>';
        check(t.content === fragment && fragment.firstChild.localName === 'tr' && !t.querySelector('td'),'replace');
        document.title = 'templates';
    )JS"},{},{},{},{},{},true,&d);
    while (page.starting()) u = page.tick();
    if (u.title != "templates") std::fprintf(stderr,"templates: %s\n",u.title.c_str());
    CHECK(!u.interrupted && u.title == "templates" && u.html.starts_with("<!doctype html>") &&
        u.html.find("A&amp;B") != u.html.npos && u.html.find("nested") == u.html.npos && u.html.find("<script") == u.html.npos);
}

void event_dispatch() {
    sbl::Script page;
    const auto u = run(page, R"JS(
        check([window, document, button, visualViewport, matchMedia('all'), document.fonts].every(
            t => t instanceof EventTarget), 'event targets');
        const log = [], value = {};
        const e = new CustomEvent('go',{bubbles:true,composed:true,cancelable:true,detail:value});
        function handler(x) {
            const path = x.composedPath();
            check(x instanceof Event && x.target === button && this === x.currentTarget && x.detail === value &&
                x.composed && !x.isTrusted && path[0] === button && path[4] === window, 'event context');
            log.push(path.indexOf(this) + ':' + x.eventPhase);
            path.length = 0;
        }
        for (const t of [button,document.body,document,window]) {
            t.addEventListener('go',handler);
            t.addEventListener('go',handler,{capture:true});
            t.addEventListener('go',handler,true);
        }
        document.removeEventListener('go',handler,{capture:false});
        button.addEventListener('go',ev => { ev.preventDefault(); check(!ev.defaultPrevented,'passive'); },{passive:true});
        button.addEventListener('go', {handleEvent(ev) {
            try { button.dispatchEvent(ev); } catch (err) { check(err.name === 'InvalidStateError','reentrant'); log.push('nested'); }
            button.remove(); ev.returnValue = false;
        }});
        check(!button.dispatchEvent(e) && e.defaultPrevented && e.target === button,'cancellation');
        check(e.currentTarget === null && e.eventPhase === Event.NONE && !e.composedPath().length,'dispatch cleanup');
        check(log.join() === '4:1,3:1,1:1,0:2,0:2,nested,1:3,4:3','order ' + log);
        let hits = 0;
        window.addEventListener('plain',() => ++hits,true);
        button.dispatchEvent(new Event('plain',{bubbles:true}));
        document.body.append(button);
        document.body.addEventListener('plain',() => ++hits);
        button.dispatchEvent(new Event('plain'));
        check(hits === 1,'non-bubbling and detached');
        const standalone = new EventTarget(), legacy = document.createEvent('CustomEvent');
        legacy.initCustomEvent('check',false,true,42);
        standalone.addEventListener('check',e => { e.stopImmediatePropagation(); hits += e.detail; }, {once:true});
        standalone.addEventListener('check',() => ++hits);
        standalone.dispatchEvent(legacy); standalone.dispatchEvent(legacy);
        check(hits === 44,'reuse');
        document.title = 'events';
    )JS");
    CHECK(u.title == "events");
}

void element_interfaces() {
    sbl::Script page;
    const auto u = run(page, R"JS(
        const el = document.createElement('div'), attrs = el.attributes;
        check(el instanceof HTMLDivElement && el instanceof HTMLElement && el instanceof Element &&
          attrs instanceof NamedNodeMap && !attrs.length && attrs === el.attributes,'element');
        for (const key of ['getAttributeNames','setAttribute','removeAttribute','matches','closest','hasAttributes'])
          check(Object.hasOwn(Element.prototype,key),'missing '+key);
        const a = document.createAttribute('DATA-Key'); a.nodeValue = 'a';
        check(!attrs.setNamedItem(a) && a instanceof Attr && a.ownerElement === el && a.name === 'data-key' &&
          el.getAttributeNode('DATA-KEY') === a && attrs[0] === a && attrs[a.name] === a && !attrs.item(1),'attach');
        el.setAttribute('data-key','b');
        check(a.value === 'b' && a.textContent === 'b' && attrs.length === 1 && [...attrs][0] === a,'live');
        const copy = a.cloneNode(); copy.value = 'c';
        check(el.setAttributeNode(copy) === a && !a.ownerElement && a.value === 'b' && el.dataset.key === 'c','replace');
        let error;
        try { button.setAttributeNode(copy); } catch (e) { error = e.name; }
        check(error === 'InUseAttributeError','in use');
        el.removeAttribute('DATA-KEY');
        check(!copy.ownerElement && copy.value === 'c' && !attrs[0] && !el.hasAttributes(),'detach');
        const ns = 'urn:example', x = document.createAttributeNS(ns,'t:count'); x.value = 5;
        attrs.setNamedItemNS(x); x.value = '6';
        check(x.localName === 'count' && x.prefix === 't' && attrs.getNamedItemNS(ns,'count') === x &&
          el.getAttributeNS(ns,'count') === '6' && el.getAttributeNode('t:count') === x,'namespace');
        check(attrs.removeNamedItemNS(ns,'count') === x && x.value === '6' && !x.ownerElement,'remove ns');
        const link = document.createElement('a'); link.href = '../search?q=test#old';
        check(link instanceof HTMLAnchorElement && link.protocol === 'https:' && link.host === 'example.org' &&
          link.pathname === '/search' && link.search === '?q=test' && link.hash === '#old','link');
        link.hash = 'next'; link.port = '8080'; link.pathname = '/two';
        check(String(link) === 'https://example.org:8080/two?q=test#next','link setter '+link);
        const video = document.createElement('video');
        check(video instanceof HTMLVideoElement && video instanceof HTMLMediaElement &&
          document.createElement('audio') instanceof HTMLMediaElement &&
          document.createElement('unknown') instanceof HTMLUnknownElement &&
          document.createElement('x-widget') instanceof HTMLElement,'interfaces');
        document.title = 'elements';
    )JS");
    CHECK(u.title == "elements");
}

void input_events() {
    sbl::Script page;
    auto u = run(page, R"JS(
        const k = new KeyboardEvent('keydown',{key:'B',code:'KeyB',shiftKey:true,modifierCapsLock:true,location:1});
        check(k instanceof UIEvent && k instanceof Event && k.key === 'B' && k.code === 'KeyB' &&
          k.getModifierState('CapsLock') && k.shiftKey && !k.getModifierState('Alt') &&
          k.location === KeyboardEvent.DOM_KEY_LOCATION_LEFT,'keyboard');
        const p = new PointerEvent('pointerup',{pointerId:4,clientX:23,pressure:.25,pointerType:'pen'});
        check(p instanceof MouseEvent && p instanceof UIEvent && p.pointerId === 4 && p.clientX === 23 &&
          p.pressure === .25 && p.pointerType === 'pen' && p.width === 1,'pointer');
        const w = new WheelEvent('wheel',{deltaMode:1,deltaY:-5,ctrlKey:true});
        check(w.getModifierState('Control') && w.deltaMode === w.DOM_DELTA_LINE && w.deltaY === -5 &&
          new TouchEvent('touchstart').touches.item(0) === null && new DragEvent('drop') instanceof MouseEvent,'wheel');
        const m = document.createEvent('MouseEvents');
        m.initMouseEvent('click',true,true,window,1,0,0,8,2,true,false,false,false,0,button);
        check(m.relatedTarget === button && m.detail === 1 && m.clientX === 8 && m.ctrlKey,'legacy');
        const field = document.createElement('input'); button.after(field);
        button.onfocus = e => { if (e instanceof FocusEvent && !e.bubbles) document.title += 'f'; };
        button.onblur = e => { if (e instanceof FocusEvent && e.relatedTarget === field) document.title += 'b'; };
        button.focus(); field.focus();
        button.onclick = e => { if (e instanceof MouseEvent && e.view === window) document.title += 'm'; };
        button.onkeydown = e => { if (e instanceof KeyboardEvent && e.key === 'Enter') document.title += 'k'; };
        field.oninput = e => { if (e instanceof InputEvent && e.data === 'hello') document.title += 'i'; };
    )JS");
    CHECK(u.title == "fb");
    CHECK(page.event(3,"click").title == "fbm");
    CHECK(page.event(3,"keydown","Enter").title == "fbmk");
    CHECK(page.event(6,"input","hello").title == "fbmki");
}

void rejection_events() {
    sbl::Script page;
    auto u = run(page, R"JS(
        const early = Promise.reject('early'), reason = {test:1}, later = Promise.reject(reason);
        queueMicrotask(() => early.catch(() => {}));
        Promise.reject('immediate').catch(() => {});
        window.onunhandledrejection = e => {
          check(e instanceof PromiseRejectionEvent && e.target === window && e.cancelable &&
            e.promise === later && e.reason === reason,'unhandled');
          e.preventDefault(); document.title += 'u'; later.catch(() => document.title += 'c');
        };
        addEventListener('rejectionhandled',e => {
          if (e.promise === later && e.reason === reason && !e.cancelable) document.title += 'h';
        });
    )JS");
    CHECK(u.title.empty() && u.next_ms == 0);
    u = page.tick();
    CHECK(u.title == "uc" && u.next_ms == 0);
    u = page.tick();
    CHECK(u.title == "uch" && u.next_ms == -1);
    u = run(page,R"JS(
        const a = Promise.reject(1), b = Promise.reject(2);
        onunhandledrejection = e => { document.title += e.reason; b.catch(() => {}); };
    )JS");
    CHECK(page.tick().title == "1");
}

void signals() {
    sbl::Script page;
    auto u = run(page, R"JS(
        const c = new AbortController(), other = new AbortController(), reason = {msg:'stop'};
        const combined = AbortSignal.any([other.signal,c.signal,c.signal]);
        let n = 0;
        combined.addEventListener('abort', e => e.stopImmediatePropagation());
        button.addEventListener('click',() => n++,{signal:combined});
        button.click();
        fetch('/unused',{signal:combined}).catch(e => { if (e === reason) document.title += 'a'; });
        c.abort(reason); c.abort(); other.abort();
        try { combined.throwIfAborted(); } catch (e) { if (e === reason) ++n; }
        button.addEventListener('click',() => n++,{signal:combined});
        button.click();
        const expired = AbortSignal.abort();
        check(expired.reason instanceof DOMException && expired.reason.name === 'AbortError' && expired.reason.code === 20,'reason');
        fetch('/already',{signal:expired}).catch(e => { if (e === expired.reason) document.title += 'b'; });
        check(n === 2 && combined.aborted && AbortSignal.any([combined]).reason === reason,'abort hooks');
        const active = new AbortController();
        fetch('/running',{signal:active.signal}).catch(e => document.title += e.name);
        setTimeout(() => active.abort(),0);
        AbortSignal.timeout(0).onabort = e => document.title += e.target.reason.name;
    )JS");
    CHECK(u.title == "ab" && u.fetches.size() == 1 && u.fetches[0].url == "https://example.org/running");
    CHECK(!u.fetches[0].cancel.stop_requested());
    const auto tick = page.tick();
    CHECK(tick.title == "abAbortErrorTimeoutError" && tick.next_ms == -1);
    CHECK(u.fetches[0].cancel.stop_requested());
    CHECK(page.response(u.fetches[0].id, 200, "late").title == tick.title);
    u = run(page, R"JS(
        let refused = 0;
        for (let i = 0; i < 20; ++i) {
            const c = new AbortController();
            fetch('/cancel',{signal:c.signal}).catch(e => { if (e.name !== 'AbortError') ++refused; });
            c.abort();
        }
        queueMicrotask(() => document.title = String(refused));
    )JS");
    CHECK(u.fetches.empty() && u.title == "4");
    u = run(page,R"JS(
        const source = new AbortController(), alt = new AbortController(), events = [];
        const base = new Request('/file',{signal:source.signal});
        let clone = base;
        for (let i=0;i<300;++i) clone = clone.clone();
        const dependent = clone.signal;
        const nested = AbortSignal.any([AbortSignal.any([dependent,alt.signal]),source.signal]);
        source.signal.onabort = () => {
          check(dependent.aborted && nested.reason === 42,'precommitted reasons');
          events.push('root'); alt.abort(0);
        };
        dependent.addEventListener('abort',()=>events.push('dependent'));
        nested.onabort = () => events.push('nested');
        for (let i=0;i<800;++i) AbortSignal.any([source.signal]);
        AbortSignal.any([source.signal]).onabort = () => events.push('listener');
        const other = new Request(base,{signal:null});
        source.abort(42);
        check(events.join() === 'root,dependent,nested,listener' && clone.signal === dependent &&
          dependent !== base.signal && base.signal.reason === 42 && !other.signal.aborted,'signal retention '+events);
        document.title = 'chained';
    )JS");
    CHECK(u.title == "chained");
}

void mutations() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const seen = [], root = document.body, text = button.firstChild;
        let batches = 0;
        const observer = new MutationObserver(function(records,self) {
            check(this === observer && self === this,'callback context');
            ++batches;
            seen.push(records.map(r => r.type).join('/'));
            if (batches === 1) {
                check(records.length === 6 && records.every(r => r instanceof MutationRecord),'records ' + seen);
                const [a,b,c,d,e,f] = records;
                check(a.target === button && a.attributeName === 'class' && a.attributeNamespace === null &&
                    a.oldValue === null && b.oldValue === 'hot' && c.oldValue === 'cold','old attribute');
                check(d.target === text && d.oldValue === 'hello' && d.attributeName === null,'character data');
                check(e.target === root && e.addedNodes.length === 0 && e.removedNodes.item(0) === button &&
                    e.previousSibling === null && e.nextSibling === root.firstChild,'removal');
                check(f.target === text && f.oldValue === 'world','detached mutation');
                text.data = 'after notification';
                root.className = 'notified';
            } else {
                check(batches === 2 && records.length === 1 && records[0].target === root,'next batch');
                self.disconnect();
                root.className = 'ignored';
                document.title += 'done';
            }
        });
        observer.observe(root,{childList:true,subtree:true,characterDataOldValue:true,attributeOldValue:true,
            attributeFilter:['class']});
        button.className = 'hot'; button.className = 'cold'; button.removeAttribute('class');
        button.dataset.skip = 'skip';
        text.nodeValue = 'world';
        button.remove();
        text.textContent = 'detached';
        check(!batches,'async delivery');
        Promise.resolve().then(() => document.title = String(batches));
    )JS");
    CHECK(u.title == "1done");
    u = run(page,R"JS(
        const o = new MutationObserver(() => {document.title = 'unexpected delivery';});
        for (const opts of [{}, {attributes:false,attributeFilter:[]}, {childList:true,characterData:false,characterDataOldValue:true}]) {
            let bad = false;
            try { o.observe(button,opts); } catch (e) { bad = e instanceof TypeError; }
            check(bad,'invalid observation');
        }
        const frag = document.createDocumentFragment();
        frag.append('A',document.createElement('em'),'C');
        o.observe(document.body,{childList:true,subtree:true,attributes:true});
        o.observe(button,{attributeOldValue:true,childList:true});
        o.observe(frag,{childList:true});
        button.appendChild(frag);
        button.style.color = 'red'; button.style.color = 'blue';
        const [a,b,c,d,...extra] = o.takeRecords();
        check(!extra.length && a.target === frag && a.removedNodes.length === 3 && a.removedNodes[1] === b.addedNodes[1] &&
            b.previousSibling === button.firstChild && !b.nextSibling && b.addedNodes[2].data === 'C','fragment move');
        check(c.attributeName === 'style' && d.oldValue.includes('red'), 'deduplicate oldValue');
        button.replaceChildren('a','b');
        button.append('c','d');
        const old = button.firstChild;
        button.replaceChild(document.createElement('i'),old);
        button.innerHTML = 'compact';
        button.textContent = 'new text';
        const r = o.takeRecords();
        check(r.length === 5 && r[0].removedNodes.length === 4 && r[0].addedNodes.length === 2 &&
            r[1].addedNodes.length === 2 && r[2].removedNodes[0] === old && r[2].nextSibling.data === 'b' &&
            r[3].addedNodes[0] === r[4].removedNodes[0] && r[4].addedNodes[0] === button.firstChild,'replacement records');
        check(o.takeRecords().length === 0,'empty');
        button.id = 'changed';
        o.disconnect();
        check(!o.takeRecords().length,'disconnect');
        document.title = 'mutations';
    )JS");
    CHECK(u.title == "mutations");
}

void dynamic_imports() {
    std::size_t slots = 12;
    sbl::Script page(std::make_shared<sbl::SiteData>(),{},nullptr,&slots);
    const std::string root = "https://example.org/", main = root + "lib/main.js", shared = root + "shared.js";
    auto respond = [&](std::string name, std::string body, std::string base = {}) {
        auto deps = sbl::module_imports(body, sbl::wide(url), sbl::wide(base.empty() ? name : base));
        auto u = page.module_response({std::move(name),std::move(body),std::move(base)}, std::move(deps));
        CHECK(!u.interrupted);
        return u;
    };
    auto u = page.start(url,"",nodes,{R"JS(
        window.count = 0;
        const first = import('./main.js');
        const next = import('../lib/main.js#same');
        Promise.all([first,next]).then(([a,b]) => {
            if (a === b) document.title += ':' + a.answer + ':' + count;
            return a.lazy();
        }).then(m => document.title += ':' + m.info);
        import('/other.js').then(m => document.title += m.start);
    )JS"},{},{},{},{},{},true,{}, {root + "lib/classic.js"});
    CHECK(u.modules.size() == 2 && u.modules[0].target.url == main && u.modules[1].target.url == root + "other.js" && slots == 10);
    u = respond(main,R"JS(
        import {value} from './data.js'; import '../shared.js';
        window.count++;
        export const answer = await Promise.resolve(value);
        export function lazy() { return import('./chunk.js'); }
    )JS", root + "dist/main.js");
    CHECK(u.modules.size() == 1 && u.modules[0].target.url == root + "dist/data.js" && u.modules[0].next.url == shared && slots == 9);
    u = respond(root + "other.js", "export const start = 'independent';");
    CHECK(u.title == "independent" && u.modules.empty());
    u = respond(root + "dist/data.js", "import '/lib/main.js'; export const value = 42;");
    CHECK(u.title == "independent" && u.modules.empty());
    u = respond(shared,"window.count++;");
    CHECK(u.title == "independent:42:2" && u.modules.size() == 1 && u.modules.front().target.url == root + "dist/chunk.js");
    u = respond(root + "dist/chunk.js", R"JS(
        import '/shared.js'; export const info = import.meta.url;
        setTimeout(async () => { const a = await import('/lib/main.js'); document.title = a.answer + ':' + count; },0);
    )JS");
    CHECK(u.modules.empty() && u.title == "independent:42:2:" + root + "dist/chunk.js");
    u = page.tick();
    CHECK(u.modules.empty() && u.title == "42:2" && slots == 8);

    // Reuse a statically loaded module, even from an inline module or a timer.
    u = page.start(url,"",nodes,{}, {}, {}, {}, {
        {shared,"window.n=(window.n||0)+1; export const result = n;"},
        {"<inline-1>","import '../shared.js'; const a = await import('../shared.js'); document.title = String(a.result);",url}
    }, {shared,"<inline-1>"});
    CHECK(u.title == "1" && u.modules.empty() && slots == 8);
    u = run(page,R"JS(
        Promise.allSettled([import('package'),import('http://elsewhere.test/bad.js'),
            import('./bad.json',{with:{type:'css'}})]).then(results => {
            document.title = String(results.every(r => r.status === 'rejected' && r.reason instanceof TypeError));
        });
    )JS");
    CHECK(u.modules.empty() && u.title == "true");
    CHECK(!sbl::module_imports("import data from './bad.json' with {type:'css'};",sbl::wide(url),sbl::wide(url)));

    u = run(page,R"JS(
        import('/lib/main.js').catch(() => document.title += 'A');
        import('/shared.js').catch(() => document.title += 'B');
        import('/valid.js').then(() => document.title += 'C');
    )JS");
    CHECK(u.modules.size() == 3);
    u = respond(main,"import '/shared.js'; document.title = 'bad';");
    CHECK(u.modules.empty() && u.title.empty());
    u = page.module_response({shared, "document.title = 'bad';"},std::nullopt);
    CHECK(u.title == "AB");
    u = respond(root + "valid.js", "import('/shared.js').catch(() => document.title += 'D');");
    CHECK(u.modules.empty() && (u.title == "ABDC" || u.title == "ABCD"));
    u = run(page,"import('./a.js').catch(e => document.title = e.name)");
    CHECK(u.modules.size() == 1 && u.modules[0].target.url == root + "app/a.js");
    u = respond(root + "app/a.js", "document.title='bad'", "http://other.test/a.js");
    CHECK(u.title == "TypeError");

    slots = 2;
    u = run(page,"import('/lib/main.js').catch(e => document.title = e.name)");
    CHECK(u.modules.size() == 1);
    u = respond(main,"import './a.js'; import './b.js'; import './c.js';");
    CHECK(u.title == "TypeError" && u.modules.empty() && slots == 1);
    u = run(page,"import('/lib/main.js'); import('/lib/main.js');");
    CHECK(u.modules.size() == 1 && slots == 0);
    CHECK(page.start(url,"new page",nodes,{}).title == "new page");
    CHECK(respond(main,"document.title = 'stale';").title == "new page");
    u = run(page,"import('./no.js').catch(e => document.title = e.name)");
    CHECK(u.modules.empty() && u.title == "TypeError");
}

void json_modules() {
    using namespace sbl;
    const std::string data = "https://example.org/app/data", main = "https://example.org/app/main.js";
    const auto json = ModuleType::Json;
    std::size_t slots = 18;
    Script page(std::make_shared<SiteData>(),{},nullptr,&slots);
    auto u = page.start(url,"",nodes,{}, {}, {}, {}, {
        {data,R"({"x":40,"__proto__":{"own":true}})","https://example.org/redirect.json",false,json},
        {main,R"JS(
            import value from './data' with {type:'json'};
            import * as ns from './data' with {type:'json'};
            export {default as again} from './data' with {type:'json'};
            value.x++;
            const m = await import('./data', {with:{type:'json'}});
            if (ns === m && ns.default === value && Object.keys(m).join() === 'default' &&
                Object.hasOwn(value,'__proto__') && value.__proto__.own && value.own === undefined)
                document.title = 'static ' + ++m.default.x;
        )JS"},
        {"<inline-0>","import {again} from './main.js'; document.title += ':' + again.x;",url}
    }, {main,"<inline-0>"});
    CHECK(!u.interrupted && u.modules.empty() && u.title == "static 42:42" && slots == 18);

    u = run(page,R"JS(
        const opts = {with:{type:'json'}};
        const first = import('./data',opts);
        opts.with.type = 'other';
        const second = import('./data#same',{with:{type:'json'}});
        const third = import('./data',{with:{}});
        Promise.allSettled([first,second,third]).then(async ([a,b,c]) => {
            if (a.value === b.value && c.status === 'rejected') {
                ++a.value.default[1];
                const cached = await import('./data',{with:{type:'json'}});
                document.title = [cached === b.value, ...cached.default].join(':');
            }
        });
    )JS");
    CHECK(u.modules.size() == 2 && slots == 16);
    CHECK(u.modules[0].target.url == data && u.modules[0].target.type == json);
    CHECK(u.modules[1].target.url == data && u.modules[1].target.type == ModuleType::JavaScript);
    u = page.module_response({data,{}},std::nullopt);
    CHECK(!u.interrupted && u.title.empty());
    u = page.module_response({data,"\xef\xbb\xbf[true,41]",{},false,json},ModuleImports{});
    CHECK(!u.interrupted && u.modules.empty() && u.title == "true:true:42");

    u = run(page,R"JS(
        import('./main.js').then(m => document.title = m.default, e => document.title = e.name);
    )JS");
    const std::string code = "import d from './data' with {type:'json'}; import {n} from './data'; export default d+n;";
    u = page.module_response({main,code},module_imports(code,wide(url),wide(main)));
    CHECK(u.modules.size() == 1 && slots == 14);
    CHECK(u.modules[0].target.type == json && u.modules[0].target.url == data &&
          u.modules[0].next.type == ModuleType::JavaScript && u.modules[0].next.url == data);
    u = page.module_response({data,"export const n=2"},ModuleImports{});
    CHECK(!u.interrupted && u.title.empty());
    u = page.module_response({data,"40",{},false,json},ModuleImports{});
    CHECK(!u.interrupted && u.title == "42" && u.modules.empty());

    u = run(page,R"JS(
        Promise.allSettled([import('./data',{with:{type:'json',extra:'x'}}),
            import('./data',{with:{type:'json\0suffix'}}), import('./data\0suffix'),
            import('./data',{with:{type:42}}), import('./data',{with:{type:'JSON'}}),
            import('http://other.test/data',{with:{type:'json'}})])
            .then(a => document.title = String(a.every(x => x.status === 'rejected' && x.reason instanceof TypeError)));
    )JS");
    CHECK(u.modules.empty() && u.title == "true" && slots == 14);
    for (int test = 0; test < 4; ++test) {
        u = run(page,R"JS(
            const load = () => import('./data',{with:{type:'json'}});
            load().then(() => document.title = 'wrong', e => {
                document.title = e.name;
                load().catch(() => document.title += ':cached');
            });
        )JS");
        CHECK(u.modules.size() == 1 && u.modules[0].target.type == json);
        ModuleSource response{data,"null",{},false,json};
        if (test == 0) response.code = "document.title='executed'";
        if (test == 1) response.code = "{bad}";
        if (test == 2) response.code.assign(module_limit+1,' ');
        if (test == 3) response.base = "http://other.test/data";
        u = page.module_response(std::move(response),ModuleImports{});
        CHECK(!u.interrupted && u.modules.empty() && u.title == (test < 2 ? "SyntaxError:cached" : "TypeError:cached"));
    }
    u = page.start(url,"",nodes,{"window.onerror=()=>document.title+='missing';"}, {}, {}, {}, {
        {data,"null",{},false,json},
        {main,"import {x} from './data' with {type:'json'}; document.title = 'wrong';"},
        {"<inline-1>","import d from './data' with {type:'json'}; document.title += ':' + d;",url}
    }, {main,"<inline-1>"});
    CHECK(!u.interrupted && u.title == "missing:null");
    u = run(page,"import('./data',{with:{type:'json'}})");
    CHECK(u.modules.size() == 1);
    CHECK(page.start(url,"replaced",nodes,{}).title == "replaced");
    CHECK(page.module_response({data,"42",{},false,json},ModuleImports{}).title == "replaced");
}

void optional_apis() {
    sbl::Script page;
    auto u = run(page,R"JS(
        check(['fontsAPI','typedAPI','fetchAPI','formsAPI','xhrAPI','messagingAPI','animationsAPI','viewAPI',
               'datasetAPI','intersectionsAPI','traversalAPI','scriptAPI','insertScript','cloneClass','postTask'].every(k => !(k in __sbl)), 'private loaders');
        const marker = {};
        window.Headers = marker;
        window.CSSStyleValue = marker;
        const resp = new Response('a'), unit = CSS.px(3);
        check(Headers === marker && CSSStyleValue === marker && unit instanceof CSSUnitValue &&
          resp.headers.get('content-type').startsWith('text/plain'), 'global overrides');
        const style = document.createElement('style');
        style.textContent = '@font-face{font-family:Example;src:local(Arial)}';
        document.body.appendChild(style);
        check(document.fonts.size === 1 && document.fonts instanceof FontFaceSet,'deferred font rules');
        const f = document.fonts;
        style.remove();
        check(f === document.fonts && !f.size, 'font removal');
        document.title = 'lazy';
    )JS");
    CHECK(u.title == "lazy");
    u = run(page,R"JS(
        const marker = {};
        window.Animation = window.KeyframeEffect = window.ViewTransition = marker;
        check(typeof button.animate === 'function' && !document.getAnimations().length &&
            document.activeViewTransition === null, 'initial motion');
        const clock = document.timeline;
        Object.defineProperty(document, 'timeline', {value:marker});
        const style = getComputedStyle(button);
        check(style.position === 'static' && style.left === 'auto' && style.top === 'auto' &&
              style.maxHeight === 'none' && style.maxWidth === 'none' && !button.style.top, 'computed positioning');
        button.style.top = '5px';
        check(style.top === '5px' && style.right === 'auto', 'live computed positioning');
        const sheet = document.createElement('style');
        sheet.textContent = '@keyframes grow { from {width:12px} to {width:42px} } #go {animation:grow 1s both paused linear}';
        document.body.append(sheet);
        check(getComputedStyle(button).width === '12px','first read starts CSS animation');
        const effect = button.getAnimations()[0];
        check(effect instanceof CSSAnimation && effect.timeline === clock &&
            clock instanceof DocumentTimeline && document.timeline === marker, 'lazy CSS animation');
        sheet.remove();
        check(!button.getAnimations().length && effect.playState === 'idle', 'removed rules');
        const anim = button.animate({opacity:[0,1]},100);
        check(anim.timeline === clock, 'default timeline after polyfill');
        let invalid = false;
        try { button.animate([], {timeline:marker}); } catch (e) { invalid = e instanceof TypeError; }
        check(invalid, 'explicit timeline must be an AnimationTimeline');
        anim.pause(); anim.currentTime = 25;
        check(getComputedStyle(button).opacity === '0.25', 'preserved playback constructors');
        anim.cancel();
        const transition = document.startViewTransition();
        check(document.activeViewTransition === transition && transition.types instanceof ViewTransitionTypeSet,
            'first view transition');
        transition.skipTransition();
        check(document.activeViewTransition === null && Animation === marker && KeyframeEffect === marker &&
            ViewTransition === marker, 'motion overrides');
        document.title = 'motion';
    )JS");
    CHECK(u.title == "motion");
    u = run(page,R"JS(
        // Only bundled code loses its source in the build-time compiler.
        function outer(a) { return b => /* keep */ a + b; }
        class A { method() { return () => 'value'; } }
        check(String(outer) === 'function outer(a) { return b => /* keep */ a + b; }' &&
          String(outer(2)) === 'b => /* keep */ a + b' &&
          String(A) === "class A { method() { return () => 'value'; } }" &&
          String(new A().method()) === "() => 'value'",'authored source');
        document.title = 'source';
    )JS");
    CHECK(u.title == "source");
}

void messaging() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const buffer = new ArrayBuffer(10), bytes = new Uint8Array(buffer,2,4);
        bytes.set([3,4,5,6]);
        const data = {bytes,buffer,date:new Date(123),pattern:/xyz/gi,n:4n,map:new Map(),set:new Set(),
          err:new TypeError('no'),blob:new Blob(['abc']),array:[,1,,],box:new Number(3)};
        data.self = data;
        data.err.cause = data;
        data.map.set(data,bytes);
        data.set.add(data.map);
        Object.defineProperty(data,'__proto__',{value:42,enumerable:true});
        const a = structuredClone(data);
        check(a !== data && a.self === a && a.map.get(a) === a.bytes && a.set.has(a.map),'cycles');
        check(a.err instanceof TypeError && a.err.cause === a && a.err.message === 'no' && a.n === 4n &&
          a.box instanceof Number && +a.box === 3 && +a.date === 123 && String(a.pattern) === '/xyz/gi','builtins');
        check(a.__proto__ === 42 && Object.getPrototypeOf(a) === Object.prototype && a.array.length === 3 &&
          !(0 in a.array) && a.blob.size === 3 && a.blob !== data.blob,'sparse and blob');
        check(a.buffer !== buffer && a.buffer === a.bytes.buffer && a.bytes[0] === 3 && a.bytes.byteOffset === 2,'views');
        function bad(fn) {
          try { fn(); } catch (e) { return e.name === 'DataCloneError' && e.code === 25; }
          return false;
        }
        for (const x of [Symbol(),()=>{},document,button,new Promise(()=>{}),new WeakMap(),new Proxy({},{}),new MessageChannel().port1])
          check(bad(()=>structuredClone({x},{transfer:[buffer]})) && buffer.byteLength === 10,'reject ' + typeof x);
        check(bad(()=>structuredClone(1,{transfer:[buffer,buffer]})),'duplicate');
        try { structuredClone({get fail() { throw 42; }},{transfer:[buffer]}); } catch(e) { check(e === 42,'getter'); }
        check(buffer.byteLength === 10,'uncommitted');
        const b = structuredClone(data,{transfer:[buffer]});
        check(buffer.byteLength === 0 && bytes.length === 0 && b.bytes.buffer === b.buffer &&
          b.bytes[2] === 5 && b.map.get(b) === b.bytes && b.set.has(b.map),'transfer');
        check(bad(()=>structuredClone(buffer)),'detached');
        document.title = 'clone';
    )JS");
    CHECK(u.title == "clone");
    u = run(page,R"JS(
        const channel = new MessageChannel(), {port1,port2} = channel;
        check(port1 instanceof EventTarget && port1 instanceof MessagePort && port2 !== port1,'port');
        const d = {id:'A'};
        port2.postMessage(d); d.id = 'wrong';
        port1.addEventListener('message',e => {
          check(e instanceof MessageEvent && e.target === port1 && !e.bubbles && e.source === null,'event');
          document.title += e.data.id;
          queueMicrotask(()=>document.title += '+');
        });
        document.title = 'begin';
        button.onclick = () => { port1.start(); port2.postMessage({id:'B'}); };
    )JS");
    CHECK(u.title == "begin" && u.next_ms == -1);
    u = page.event(3,"click");
    CHECK(u.next_ms == 0 && u.title == "begin");
    CHECK(page.response(666,200,"stale").next_ms == 0);
    CHECK(page.module_response({"stale",{}},{}).next_ms == 0);
    u = page.tick();
    if (u.next_ms == 0) u = page.tick();
    CHECK(u.title == "beginA+B+" && u.next_ms == -1);
    u = run(page,R"JS(
        const channel = new MessageChannel(), {port1,port2} = channel;
        port1.onmessage = () => document.title = 'wrong';
        port2.postMessage(41);
        onmessage = e => {
          check(e.source === window && e.origin === location.origin && e.data.port === e.ports[0] &&
            e.data.port !== port1 && Object.isFrozen(e.ports),'port transfer');
          e.data.port.onmessage = m => { document.title += m.data + 1; m.target.close(); };
          document.title += 'received';
          port2.postMessage(100);
        };
        postMessage('wrong','https://elsewhere.test');
        postMessage({port:port1},{targetOrigin:'https://example.org',transfer:[port1]});
        queueMicrotask(()=>document.title = 'sent');
    )JS");
    CHECK(u.title == "sent" && u.next_ms == 0);
    for (int i=0; i<4 && u.next_ms == 0; ++i) u = page.tick();
    CHECK(u.title == "sentreceived42" && u.next_ms == -1);
    u = run(page,R"JS(
        const {port1,port2} = new MessageChannel();
        port1.onmessage = () => { document.title += 'x'; port2.postMessage(null); };
        port2.postMessage(null);
    )JS");
    CHECK(u.next_ms == 0 && u.title.empty());
    CHECK(page.tick().title == "x");
    CHECK(page.tick().title == "xx");
    CHECK(page.start(url,"gone",nodes,{}).next_ms == -1);
    u = run(page,R"JS(
        const {port1,port2} = new MessageChannel();
        const buffer = new ArrayBuffer(16);
        let received = 0, denied = 0;
        port1.onmessage = () => { document.title += 'p'; };
        onmessage = e => {
          if (++received === 1) port2.postMessage('replacement');
          if (received === 256) document.title += 'end';
        };
        for (let i=0;i<255;++i) postMessage(i);
        try { postMessage({get value() { postMessage(255); return buffer; }},'*',[buffer]); }
        catch (e) { if (e instanceof RangeError) ++denied; }
        try { port2.postMessage(buffer,[buffer]); } catch (e) { if (e instanceof RangeError) ++denied; }
        check(denied === 2 && !buffer.detached,'failed posts should preserve transfers');
        document.title = 'queued';
    )JS");
    CHECK(u.title == "queued" && u.next_ms == 0);
    for (int i=0; i<260 && u.next_ms == 0; ++i) u=page.tick();
    CHECK(u.title == "queuedendp" && u.next_ms == -1);
    u = run(page,R"JS(
        let delivered = 0;
        onmessage = () => ++delivered;
        for (let i = 0; i < 256; ++i) postMessage(i);
        const io = new IntersectionObserver(([entry],self) => {
          check(entry.target === button && !entry.isIntersecting,'observer under load');
          document.title += ' observed'; self.disconnect();
        });
        io.observe(button);
        document.addEventListener('count',() => document.title += ' ' + delivered);
        document.title = 'full';
    )JS");
    CHECK(u.title == "full" && u.next_ms == 0);
    u = page.tick();
    CHECK(u.title == "full observed" && !page.layout_changed());
    for (int i = 0; i < 256 && u.next_ms == 0; ++i) u = page.tick();
    CHECK(u.next_ms == -1 && page.event(0,"count").title == "full observed 256");
    u = run(page,R"JS(
        const io = new IntersectionObserver(() => { throw Error('canceled observer'); });
        io.observe(button); io.disconnect();
        document.title = 'idle';
    )JS");
    CHECK(u.title == "idle" && u.next_ms == -1 && !page.layout_changed());
}

void post_requests() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const request = new Request('/submit',{method:'POST',body:new Uint8Array([0,255,65]),
          headers:{'content-type':'application/octet-stream','x-app':'compat','authorization':'Bearer example','cookie':'spoof=1'}});
        fetch(request).then(r=>r.text()).then(text=>document.title += ':'+text);
        check(request.bodyUsed,'request consumed');
        fetch(request).catch(e=>{ if(e instanceof TypeError) document.title = 'reused'; });
        const xhr = new XMLHttpRequest(); xhr.open('POST','/form');
        xhr.onload = () => document.title += ':'+xhr.responseText;
        xhr.send(new URLSearchParams({q:'two words'}));
    )JS");
    CHECK(u.title == "reused" && u.fetches.size() == 2);
    auto first = std::move(u.fetches[0]), second = std::move(u.fetches[1]);
    CHECK(!first.head_only && first.url == "https://example.org/submit" && first.options.method == "POST");
    CHECK(first.options.body && *first.options.body == std::string("\0\xff" "A",3));
    CHECK(first.options.headers.find("x-app: compat\n") != first.options.headers.npos &&
          first.options.headers.find("authorization: Bearer example\n") != first.options.headers.npos &&
          first.options.headers.find("cookie:") == first.options.headers.npos);
    CHECK(second.options.method == "POST" && second.options.body && *second.options.body == "q=two+words" &&
          second.options.headers.find("application/x-www-form-urlencoded") != second.options.headers.npos);
    u = page.response(first.id,200,"saved");
    CHECK(u.title == "reused:saved");
    u = page.response(second.id,200,"submitted");
    for (int i=0; i<4 && u.next_ms == 0; ++i) u = page.tick();
    CHECK(!u.interrupted && u.title == "reused:saved:submitted");
}

void requests() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const c = new AbortController();
        const req = new Request('./next',{method:'head',signal:c.signal,headers:{accept:'text/plain'},
          credentials:'omit',redirect:'error',mode:'same-origin',cache:'no-cache',keepalive:true});
        const copy = req.clone();
        req.headers.set('accept','application/json');
        check(copy.headers.get('ACCEPT') === 'text/plain' && copy.signal !== req.signal && copy.method === 'HEAD' &&
          copy.url === 'https://example.org/app/next' && copy.credentials === 'omit' && copy.redirect === 'error' &&
          copy.mode === 'same-origin' && copy.cache === 'no-cache' && copy.keepalive && !copy.body,'inherit');
        const reason = {stop:true};
        fetch(copy).then(async r => document.title += [r.status,r.statusText,r.body === null,await r.text()].join('/'));
        const b = req.clone();
        check(!b.signal.aborted,'initial signal');
        button.onclick = () => { c.abort(reason); if (b.signal.reason === reason) document.title += 'ok'; };
        for (const args of [{method:'CONNECT'},{method:'bad verb'},{credentials:'bad'},{body:'wrong'},{signal:{}}]) {
          let threw = false;
          try { new Request('url',args); } catch (e) { threw = e instanceof TypeError; }
          check(threw,'invalid request');
        }
        fetch(new Request('other',{method:'PUT',body:'x'})).catch(e => document.title = e.name);
    )JS");
    CHECK(u.title == "TypeError" && u.fetches.size() == 1);
    const auto& f = u.fetches.front();
    CHECK(f.head_only && f.options.redirect == sbl::FetchOptions::Redirect::Error && f.options.omit_credentials &&
          f.options.headers == "accept: text/plain\n" && f.url == "https://example.org/app/next");
    CHECK(page.response(f.id,404,"ignored","text/plain",f.url,true,false,{"Not Found"}).title == "TypeError404/Not Found/true/");
    CHECK(page.event(3,"click").title == "TypeError404/Not Found/true/ok");
    u = run(page,R"JS(
        (async () => {
          const src = new Uint8Array([3,4,5]);
          const req = new Request('post',{method:'POST',body:src});
          const sib = req.clone(), copy = new Request(req);
          src.fill(0);
          check(req.bodyUsed && req.body.locked && !sib.bodyUsed && !copy.bodyUsed,'consume');
          const first = await copy.bytes();
          check(first.join() === '3,4,5','binary snapshot');
          first[1] = 0;
          check(new Uint8Array(await sib.arrayBuffer()).join() === '3,4,5','request sharing');
          try { copy.clone(); throw Error('reuse'); } catch(e) { check(e instanceof TypeError,'reuse prevented'); }
          const blob = new Blob(['01234']).slice(1,4), ref = URL.createObjectURL(blob);
          const res = await fetch(new Request(ref)), twin = res.clone();
          const bytes = new Uint8Array(await res.arrayBuffer());
          bytes[0] = 0;
          const reader = twin.body.getReader(), r = await reader.read();
          check(r.value.join() === '49,50,51' && (await reader.read()).done,'bytes in view');
          r.value.fill(0);
          check(await blob.text() === '123' && await (await fetch(ref)).text() === '123','immutable');
          URL.revokeObjectURL(ref);
          const [a,b] = new Response('shared').body.tee();
          (await new Response(a).bytes()).fill(0);
          check(await new Response(b).text() === 'shared','tee');
          document.title = 'isolated';
        })().catch(e => document.title = 'error ' + e);
    )JS");
    CHECK(u.title == "isolated" && u.fetches.empty());
}

void form_submission() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const form = document.createElement('form');
        form.id = 'a';
        form.innerHTML = '<input type=hidden name=q><input type=radio name=x value=A checked>'+
          '<input type=radio name=x value=B><button id=save name=go value=ok></button><input type=image name=pic>';
        document.body.append(form);
        const elements = document.forms[0].elements, group = elements.namedItem('x');
        check(elements === form.elements && elements instanceof HTMLFormControlsCollection &&
          elements instanceof HTMLCollection && form.length === 4 && elements.item(0) === elements.q &&
          elements.namedItem('save') === elements.go && !elements.pic && elements.namedItem('') === null,'collection');
        check(group instanceof RadioNodeList && group instanceof NodeList && group.length === 2 &&
          group.value === 'A' && group[0] === elements.x[0],'group');
        group.value = 'B';
        check(!group[0].checked && group[1].checked && group.value === 'B','checked');
        group[0].remove();
        check(group.length === 1 && group[0] === elements.x && elements.length === 3,'live radio');
        const external = document.createElement('input'); external.setAttribute('form','a');
        external.value = 'yes'; external.name = 'outside'; document.body.append(external);
        check(elements.outside === external && elements.length === 4,'external');
        external.name = 'new';
        check(!elements.outside && elements.new === external,'rename');
        const save = elements.save;
        save.formAction = '../result?old=1#view';
        check(save instanceof HTMLButtonElement && save.form === form && save.type === 'submit' &&
          save.formAction === 'https://example.org/result?old=1#view','submitter');
        let order = '';
        form.onsubmit = e => {
          order += e instanceof SubmitEvent && e.submitter === save && e.cancelable && e.bubbles ? 'S' : 'bad';
          form.requestSubmit();
          form.appendChild(Object.assign(document.createElement('input'),{name:'late',type:'hidden',value:'a&b'}));
        };
        form.onformdata = e => { order += 'F'; e.formData.append('end','x\ny'); form.submit(); };
        document.addEventListener('DOMContentLoaded',async () => {
          elements.namedItem('q').value = await Promise.resolve('one two');
          form.requestSubmit(save);
          document.title = order;
        },{once:true});
    )JS");
    CHECK(u.title == "SF" && u.form && !u.form->post && !u.form->blank &&
        u.form->url == L"https://example.org/result?q=one+two&x=B&go=ok&late=a%26b&new=yes&end=x%0D%0Ay#view");
    u = run(page,R"JS(
        const f = document.body.appendChild(document.createElement('form'));
        f.innerHTML = '<input name=q required><button name=s>OK</button>';
        let invalid = 0, submits = 0;
        f.elements.q.oninvalid = () => ++invalid;
        f.onsubmit = e => { ++submits; check(e.submitter === null,'default submitter'); return false; };
        f.requestSubmit();
        check(invalid === 1 && !submits && !f.checkValidity(),'validation');
        f.noValidate = true; f.requestSubmit();
        const errors = [];
        for (const x of [f.elements.q,button]) try { f.requestSubmit(x); } catch (e) { errors.push(e.name); }
        check(errors.join() === 'TypeError,NotFoundError' && submits === 1,'exception ' + errors);
        f.elements.s.disabled = true; f.elements.s.click();
        check(submits === 1,'disabled');
        f.onsubmit = () => f.remove(); f.requestSubmit(); f.submit();
        document.title = 'cancel';
    )JS");
    CHECK(u.title == "cancel" && !u.form && u.navigations.empty());
    u = run(page,R"JS(
        const f = document.body.appendChild(document.createElement('form'));
        f.innerHTML = '<input name=q required><button name=save value=1 formnovalidate>OK</button>';
        f.method = 'post'; f.action = './store?x=1';
        f.onsubmit = e => { document.title = e.submitter.name; };
        f.elements.save.click();
    )JS");
    CHECK(u.title == "save" && u.form && u.form->post == "q=&save=1" && u.form->url == L"https://example.org/app/store?x=1");
    u = run(page,R"JS(
        const f = document.body.appendChild(document.createElement('form'));
        f.innerHTML = '<input name=q required>';
        f.onsubmit = () => { document.title = 'unexpected'; return false; };
        f.target = '_blank'; f.submit();
    )JS");
    CHECK(u.title.empty() && u.form && u.form->blank && u.form->url == L"https://example.org/app/index.html?q=");
    u = run(page,R"JS(
        const f = document.body.appendChild(document.createElement('form'));
        f.method = 'post'; f.action = 'https://other.example/'; f.submit();
        f.action = 'javascript:alert(1)'; f.method = 'get'; f.submit();
        f.action = '/'; f.innerHTML = '<input name=x>'; f.elements.x.value = 'a'.repeat(8200); f.submit();
        document.title = 'limited';
    )JS");
    CHECK(u.title == "limited" && !u.form && u.navigations.empty() && u.fetches.empty());
}

void forms() {
    sbl::Script page;
    const auto u = run(page,R"JS(
        const form = document.createElement('form');
        form.id = 'f';
        form.innerHTML = '<input name=x value=1><input type=checkbox name=c checked><input type=checkbox name=d>'+
          '<input type=hidden name=_charset_><input name=skip disabled><select multiple name=x>'+
          '<option selected>A</option><option disabled selected>B</option><option value=C selected>C</option></select>'+
          '<textarea name=multi>text</textarea><button name=save value=yes></button><button name=skip></button>';
        const external = document.createElement('input');
        external.name='outside'; external.value='2'; external.setAttribute('form','f');
        document.body.append(form,external);
        check(form instanceof HTMLFormElement && form.length === 10,'form ' + form.length);
        form.addEventListener('formdata',e => {
          check(e instanceof FormDataEvent && e.target === form,'form data event');
          e.formData.append('final','ok');
        });
        const data = new FormData(form,form.querySelector('button'));
        check(data.getAll('x').join() === '1,A,C' && !data.has('skip') && !data.has('d') && data.get('c') === 'on' &&
          data.get('save') === 'yes' && data.get('outside') === '2' && data.get('_charset_') === 'UTF-8' &&
          data.get('final') === 'ok','selection ' + new URLSearchParams(data));
        data.set('x','changed'); data.delete('multi');
        check(Array.from(data.keys()).join() === 'x,c,_charset_,save,outside,final','order ' + Array.from(data.keys()));
        const file = new File([new Uint8Array([255,0,10,13,4])],'hi.txt',{lastModified:111,type:'TEXT/PLAIN'});
        data.append('file',file,'uploaded.txt');
        data.append('uni','A\nB\u03b1');
        const clone = structuredClone(data.get('file'));
        check(clone instanceof File && clone.name === 'uploaded.txt' && clone.type === 'text/plain' &&
          clone.size === 5 && clone.lastModified === 111,'file metadata');
        (async () => {
          const request = new Request('send',{method:'POST',body:data});
          const decoded = await request.formData(), f = decoded.get('file');
          check(f.type === file.type && f.name === clone.name && (await f.bytes()).join() === '255,0,10,13,4' &&
            decoded.get('uni') === 'A\r\nB\u03b1' && decoded.get('x') === 'changed','round trip');
          const params = await new Response(new URLSearchParams('a=1&a=2&q=a+b')).formData();
          check(params.getAll('a').join() === '1,2' && params.get('q') === 'a b','urlencoded');
          const malformed = new Response('--x\r\n',{headers:{'Content-Type':'multipart/form-data; boundary=x'}});
          check(await malformed.formData().then(()=>false,e=>e instanceof TypeError),'reject missing delimiter');
          document.title = 'forms';
        })().catch(e => document.title = 'error ' + e);
    )JS");
    CHECK(u.title == "forms");
}

void xhr() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const x = new XMLHttpRequest(), log = [];
        check(x.readyState === XMLHttpRequest.UNSENT && x.status === 0 && x.response === '' &&
          x instanceof XMLHttpRequestEventTarget && x.upload instanceof XMLHttpRequestUpload,'initial');
        x.onreadystatechange = () => {
          log.push(x.readyState);
          if (x.readyState === x.HEADERS_RECEIVED) {
            check(x.status === 404 && x.statusText === 'Not Found' && x.responseURL === 'https://example.org/raw' &&
              x.getResponseHeader('Content-Type') === 'application/json' && x.getResponseHeader('unknown') === null &&
              x.getAllResponseHeaders() === 'content-type: application/json\r\n','headers');
          }
          if (x.readyState === 3) check(x.response === null,'json only after completion');
        };
        for (const k of ['loadstart','progress','load','error','loadend']) x.addEventListener(k,e => {
          check(e instanceof ProgressEvent && e.target === x,'progress event');
          log.push(e.type);
          if (k === 'loadend') document.title = log.join() + ':' + x.response.a + ':' + e.loaded;
        });
        x.open('get','./data');
        x.responseType = 'json'; x.timeout = 5000;
        x.setRequestHeader('Accept','application/json');
        x.send();
        for (const fn of [()=>x.send(),()=>x.setRequestHeader('a','b'),()=>x.responseText]) {
          try { fn(); throw Error('allowed'); } catch(e) { check(e.name === 'InvalidStateError','state'); }
        }
        document.title = log.join();
    )JS");
    CHECK(u.title == "1,loadstart" && u.fetches.size() == 1 && u.fetches[0].url == "https://example.org/app/data");
    CHECK(page.response(u.fetches[0].id,404,R"({"a":42})","application/json","https://example.org/raw#x",false,true,{"Not Found"}).next_ms == 0);
    u = page.tick();
    CHECK(u.title == "1,loadstart,2,3,progress,4,load,loadend:42:8" && u.next_ms == -1);
    u = run(page,R"JS(
        const x = new XMLHttpRequest();
        x.open('HEAD','/head'); x.send();
        x.onload = () => { document.title = x.status + '/' + x.responseText; };
    )JS");
    CHECK(u.fetches.size() == 1 && u.fetches[0].head_only);
    page.response(u.fetches[0].id,200,"ignored",{}, {},true);
    CHECK(page.tick().title == "200/");
    u = run(page,R"JS(
        const src = new Blob(['01234']).slice(1,4), ref = URL.createObjectURL(src);
        function load(type,url) {
          return new Promise((resolve,reject) => {
            const x = new XMLHttpRequest(); x.open('GET',url); x.responseType = type;
            x.onload = () => resolve(x.response);
            x.onerror = () => reject('bad ' + type);
            x.send();
          });
        }
        (async () => {
          const bytes = new Uint8Array(await load('arraybuffer',ref));
          check(bytes.join() === '49,50,51','bytes'); bytes.fill(0);
          const b = await load('blob',ref);
          check(b instanceof Blob && await b.text() === '123' && await load('text',ref) === '123','blob text');
          check(await load('json',URL.createObjectURL(new Blob(['{']))) === null,'bad json');
          document.title = 'types';
        })().catch(e => document.title = 'error ' + e);
    )JS");
    CHECK(u.fetches.empty() && u.title.empty());
    for (int i=0; i<6 && u.next_ms==0; ++i) u = page.tick();
    CHECK(u.title == "types" && u.next_ms == -1);
    u = run(page,R"JS(
        const x = new XMLHttpRequest();
        x.open('GET','/abort'); x.timeout = 5000;
        x.onabort = () => document.title += 'abort' + x.readyState;
        x.onloadend = () => document.title += 'end';
        x.onerror = () => document.title += 'error' + x.status;
        x.send();
        button.onclick = () => {
          x.abort(); document.title += x.readyState;
          x.open('GET','/error'); x.send();
        };
    )JS");
    CHECK(u.fetches.size() == 1);
    auto v = page.event(3,"click");
    CHECK(u.fetches[0].cancel.stop_requested() && v.title == "abort4end0" && v.fetches.size() == 1);
    CHECK(page.response(u.fetches[0].id,200,"late").title == v.title);
    page.response(v.fetches[0].id,0,"failed");
    u = page.tick();
    CHECK(u.title == "abort4end0error0end" && u.next_ms == -1);
    u = run(page,R"JS(
        const x = new XMLHttpRequest();
        x.open('GET','/old'); x.send();
        x.onreadystatechange = () => {
          if (x.readyState === 2 && x.status === 202) { x.open('GET','/new'); x.send(); }
        };
        x.onload = () => document.title += x.responseText;
        x.onloadend = () => document.title += '!';
    )JS");
    CHECK(u.fetches.size() == 1);
    page.response(u.fetches[0].id,202,"old");
    v = page.tick();
    CHECK(v.title.empty() && v.fetches.size() == 1 && v.fetches[0].url.ends_with("/new"));
    page.response(v.fetches[0].id,200,"new");
    CHECK(page.tick().title == "new!");
    u = run(page,R"JS(
        const x = new XMLHttpRequest();
        x.open('GET','/slow'); x.send(); x.timeout = 1;
        x.ontimeout = e => document.title = e.type + x.readyState;
        x.onloadend = () => document.title += 'end';
    )JS");
    CHECK(u.fetches.size() == 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    v = page.tick();
    CHECK(v.title == "timeout4end" && u.fetches[0].cancel.stop_requested() && v.next_ms == -1);
}

void selections() {
    sbl::Script page;
    auto u = run(page,R"JS(
        const s = document.getSelection();
        check(s === window.getSelection() && s instanceof Selection && s.rangeCount === 0 &&
              s.anchorNode === null && s.focusOffset === 0 && s.type === 'None','empty selection');
        const p = document.createElement('p');
        p.textContent = 'editor selection'; document.body.append(p);
        const text = p.firstChild, range = document.createRange();
        range.setStart(text,0); range.setEnd(text,6); s.addRange(range);
        check(s.getRangeAt(0) === range && String(s) === 'editor' && s.type === 'Range' &&
              s.direction === 'forward' && s.containsNode(text,true) && !s.containsNode(text),'range');
        range.setEnd(text,4);
        check(s.focusOffset === 4 && String(s) === 'edit','shared range');
        s.setBaseAndExtent(text,6,text,1);
        check(s.anchorOffset === 6 && s.focusOffset === 1 && s.direction === 'backward' && String(s) === 'ditor','backwards');
        s.extend(text,8);
        check(s.anchorOffset === 6 && s.focusOffset === 8 && String(s) === ' s','extend');
        s.collapseToEnd();
        check(s.isCollapsed && s.type === 'Caret' && s.anchorOffset === 8,'collapse');
        s.selectAllChildren(p);
        check(String(s) === 'editor selection' && s.containsNode(text),'all children');
        const detached = document.implementation.createHTMLDocument('other');
        check(detached.getSelection() === null,'detached document');
        s.removeRange(s.getRangeAt(0));
        let denied = 0;
        try { s.getRangeAt(0); } catch(e) { if (e.name === 'IndexSizeError') ++denied; }
        try { s.collapseToStart(); } catch(e) { if (e.name === 'InvalidStateError') ++denied; }
        try { new Selection(); } catch(e) { if (e.name === 'TypeError') ++denied; }
        check(denied === 3 && s.rangeCount === 0,'selection errors');
        let changes = 0; document.addEventListener('selectionchange',()=>++changes);
        setTimeout(()=>document.title = 'selection '+changes,0);
    )JS");
    CHECK(!u.interrupted);
    CHECK(page.tick().title == "selection 1");
}

void scheduling() {
    sbl::Script page;
    auto u = page.start(url,"",nodes, {R"JS(
        document.title = 'A';
        queueMicrotask(() => document.title += 'B');
        Promise.resolve().then(() => document.title += 'C');
        document.onreadystatechange = () => document.title += document.readyState;
        document.addEventListener('DOMContentLoaded', () => queueMicrotask(() => document.title += 'ready'));
        onload = () => document.title += 'load';
    )JS", R"JS(
        document.title += 'D';
        setTimeout(() => { document.title += '1'; queueMicrotask(() => document.title += '2'); },0);
        setTimeout(() => document.title += '3',0);
    )JS"});
    CHECK(u.title == "ABCDinteractivereadycompleteload");
    CHECK(page.tick().title == u.title + "123");
    u = run(page,R"JS(
        let stamp, canceled;
        requestAnimationFrame(t => {
            stamp = t; document.title = '1';
            queueMicrotask(() => { cancelAnimationFrame(canceled); document.title += '2'; });
            requestAnimationFrame(() => document.title += '4');
        });
        canceled = requestAnimationFrame(() => document.title += 'wrong');
        requestAnimationFrame(t => { if (stamp === t) document.title += '3'; });
    )JS");
    CHECK(u.next_ms >= 0 && u.next_ms <= 16);
    std::this_thread::sleep_for(std::chrono::milliseconds(24));
    CHECK(page.tick().title == "123");
    std::this_thread::sleep_for(std::chrono::milliseconds(24));
    u = page.tick();
    CHECK(u.title == "1234" && u.next_ms == -1);
}
}

int main() {
    character_data();
    navigation_timing();
    compact_children();
    repeated_dom_strings();
    shared_attributes();
    live_collections();
    traversal();
    dataset();
    namespaces();
    html_parsing();
    inserted_inline_scripts();
    inserted_external_scripts();
    script_snapshots();
    inserted_modules();
    ordered_script_downloads();
    inserted_script_turns();
    callback_turns();
    inserted_script_limits();
    templates();
    event_dispatch();
    element_interfaces();
    input_events();
    rejection_events();
    signals();
    mutations();
    dynamic_imports();
    json_modules();
    optional_apis();
    messaging();
    requests();
    post_requests();
    forms();
    form_submission();
    xhr();
    selections();
    scheduling();
}
