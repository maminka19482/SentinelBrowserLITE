R"JS(
/* Same-document view transitions. Only active transitions retain a scene. */
(function(g,B,doc,priority,matchParts,walk) {
  'use strict';
  const token = {};
  let current = null;
  function deferred() {
    let resolve, reject;
    const promise = new Promise((a,b) => { resolve = a; reject = b; });
    promise.catch(() => {});
    return {promise,resolve,reject};
  }
  function typeList(transition) {
    let names = ' ';
    for (const name of transition.types)
      if (name && !/\s|\0/.test(name) && !/^(?:none$|-ua-)/i.test(name)) names += name + ' ';
    return names;
  }
  class ViewTransitionTypeSet extends Set {
    constructor(key,types) {
      if (key !== token) throw new TypeError('Illegal constructor');
      super();
      if (types != null) for (const type of types) this.add(type);
    }
    _changed() { if (this === current?.types) B.viewTransition(typeList(current)); }
    add(name) { super.add(String(name)); this._changed(); return this; }
    delete(name) { if (!super.delete(String(name))) return false; this._changed(); return true; }
    clear() { super.clear(); this._changed(); }
  }
  class ViewTransition {
    constructor(key,types) {
      if (key !== token) throw new TypeError('Illegal constructor');
      this._types = new ViewTransitionTypeSet(token,types);
      this._ready = deferred(); this._updated = deferred(); this._finished = deferred();
    }
    get types() { return this._types; }
    get ready() { return this._ready.promise; }
    get finished() { return this._finished.promise; }
    get updateCallbackDone() { return this._updated.promise; }
    skipTransition() { skip(this,new DOMException('Transition skipped','AbortError')); }
  }
  function finish(t) {
    if (t !== current) return;
    if (t._frame) g.cancelAnimationFrame(t._frame);
    current = null;
    t._scene = null;
    B.viewTransition('');
    t._finished.resolve(t.updateCallbackDone);
  }
  function skip(t,error) {
    if (t !== current) return;
    t._ready.reject(error);
    finish(t);
  }
  function capture() {
    const scene = new Map();
    const root = doc.documentElement;
    if (!root) return scene;
    const rules = B.viewNameRules();
    const inlineName = /view-transition-name\s*:/i;
    let rootNamed = false;
    function add(el) {
      const inline = el._attrs?.style;
      if (!(inline && inlineName.test(inline))) {
        let i = 0;
        for (; i < rules.length; ++i) {
          const parts = rules[i].parts;
          if (matchParts(el,parts,parts.length-1)) break;
        }
        if (i === rules.length) return;
      }
      const props = B.cascadedStyle(el);
      const value = prop => (props[prop] || '').replace(priority,'').trim();
      let name = value('view-transition-name');
      if (el === root && name) rootNamed = true;
      if (!name || name === 'none' || value('display') === 'none') return;
      if (name === 'match-element' || name === 'auto') name = name === 'auto' && el.id || '-ua-' + el._id;
      if (scene.has(name) || scene.size >= 128) throw new DOMException('Invalid transition names','InvalidStateError');
      const classes = value('view-transition-class');
      scene.set(name, {el,classes:!classes || classes === 'none' ? [] : classes.split(/\s+/),
        group:value('view-transition-group'),box:el === root ? null : el.getBoundingClientRect()});
    }
    const named = rules.length || B.inlineViewNames;
    if (named) add(root);
    if (!rootNamed) scene.set('root',{el:root,classes:[],box:null});
    if (named) walk(root,add);
    return scene;
  }
  function duration(name, kind, fallback) {
    if (!B.viewPseudoRules()) return fallback;
    const pseudo = '::view-transition' + (kind ? '-' + kind + '(' + name + ')' : '');
    const get = prop => B.baseSheetValue(doc.documentElement,prop,pseudo);
    if (get('animation-name') === 'none') return 0;
    const time = get('animation-duration').split(',')[0].trim();
    return /s$/i.test(time) ? parseFloat(time)*(/ms$/i.test(time) ? 1 : 1000) : fallback;
  }
  function animate(t,old) {
    const scene = t._scene = capture();
    for (const [name,entry] of old) if (!scene.has(name)) scene.set(name,entry);
    const base = duration('', '', 250), root = doc.documentElement;
    let end = 0;
    const ancestors = new Map();
    for (const [name,entry] of scene) ancestors.set(entry.el,name);
    for (const [name,entry] of scene) {
      let inherited = base;
      if (entry.group && entry.group !== 'normal') {
        for (let p = entry.el._parent; p; p = p._parent) {
          const parent = ancestors.get(p);
          if (parent && (entry.group === 'nearest' || parent === entry.group || scene.get(parent).group === 'contain')) {
            inherited = duration(parent,'group-children',scene.get(parent).duration ?? base);
            break;
          }
        }
      }
      const group = duration(name,'group',inherited), pair = duration(name,'image-pair',group);
      entry.duration = Math.max(duration(name,'old',pair),duration(name,'new',pair));
      end = Math.max(end,entry.duration);
    }
    const start = performance.now();
    function paint(now) {
      if (current !== t) return;
      const elapsed = now-start;
      if (elapsed >= end) { finish(t); return; }
      const regions = [];
      let fade = 0;
      for (const [name,entry] of scene) {
        let weight = entry.duration ? Math.max(0,1-elapsed/entry.duration) : 0;
        const old = B.animationValues(root,'::view-transition-old('+name+')',false)?.opacity;
        const next = B.animationValues(root,'::view-transition-new('+name+')',false)?.opacity;
        if (old != null) weight = Number(old);
        else if (next != null) weight = 1-Number(next);
        const b = entry.box;
        if (!b) fade = weight;
        else if (regions.length < 640) regions.push(b.left,b.top,b.right,b.bottom,weight);
      }
      if (!B.viewTransition(fade,...regions)) { finish(t); return; }
      try { t._frame = g.requestAnimationFrame(paint); }
      catch { finish(t); }
    }
    t._ready.resolve();
    paint(start);
  }
  function start(options) {
    const update = typeof options === 'function' ? options : options?.update;
    if (update != null && typeof update !== 'function') throw new TypeError('Expected update callback');
    const t = new ViewTransition(token,options?.types);
    current?.skipTransition();
    current = t;
    if (doc.hidden) t.skipTransition();
    let old;
    Promise.resolve().then(() => {
      if (t === current) {
        try {
          if (!B.viewTransition(typeList(t),true)) t.skipTransition();
          else old = capture();
        } catch (e) { skip(t,e); }
      }
      if (update) return update();
    }).then(() => {
      t._updated.resolve();
      if (t === current) try { animate(t,old); } catch (e) { skip(t,e); }
    }, error => { t._updated.reject(error); skip(t,error); });
    return t;
  }
  return {ViewTransition,ViewTransitionTypeSet,start,get current() { return current; }};
})
)JS"
