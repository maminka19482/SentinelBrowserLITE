R"JS(
(function (B,doc,Element,Document,Rect,viewport,connected,contains,postTask,reportError,watchLayout,observe,scratch) {
  'use strict';
  const active = new Set(), data = new WeakMap();
  const buffer = scratch.buffer;
  let count = 0, pending = false, changed = false;
  const units = {px:1, in:96, pt:96/72, pc:16, cm:96/2.54, mm:96/25.4, q:96/101.6, '%':1};
  function margin(text = '0px') {
    const parts = ('' + text).trim().split(/[\t\r\n\f ]+/);
    function invalid() { throw new DOMException('Expected one to four lengths or percentages','SyntaxError'); }
    if (parts.length > 4) invalid();
    if (!parts[0]) parts[0] = '0px';
    parts[1] ??= parts[0]; parts[2] ??= parts[0]; parts[3] ??= parts[1];
    let percent = 0;
    const values = parts.map((part,i) => {
      const m = /^([+-]?(?:\d*\.\d+|\d+)(?:e[+-]?\d+)?)(px|in|pt|pc|cm|mm|q|%)$/i.exec(part);
      if (!m) invalid();
      const value = +m[1] * units[m[2].toLowerCase()];
      if (!Number.isFinite(value)) invalid();
      if (m[2] === '%') percent |= 1 << i;
      return value;
    });
    return {percent,values,text:values.map((n,i) => n + (percent & (1<<i) ? '%' : 'px')).join(' ')};
  }
  const zero = margin();
  function thresholds(value = 0) {
    const list = Object(value) === value && value[Symbol.iterator] != null ? Array.from(value,n => +n) : [+value];
    for (const t of list) {
      if (!Number.isFinite(t)) throw new TypeError('Expected a finite threshold');
      if (t < 0 || t > 1) throw new RangeError('Threshold outside [0,1]');
    }
    if (!list.length) list.push(0);
    return Object.freeze(list.sort((a,b) => a-b));
  }
  const internal = Symbol();
  class IntersectionObserverEntry {
    #value;
    constructor(init) {
      if (arguments[1] === internal) { this.#value = init; return; }
      if (!(init?.target instanceof Element) || init.rootBounds === undefined ||
          init.boundingClientRect === undefined || init.intersectionRect === undefined ||
          init.isIntersecting === undefined || !Number.isFinite(+init.time) || !Number.isFinite(+init.intersectionRatio))
        throw new TypeError('Invalid IntersectionObserverEntry');
      this.#value = {target:init.target,time:+init.time,rootBounds:init.rootBounds === null ? null : Rect.fromRect(init.rootBounds),
        boundingClientRect:Rect.fromRect(init.boundingClientRect),intersectionRect:Rect.fromRect(init.intersectionRect),
        isIntersecting:!!init.isIntersecting,intersectionRatio:+init.intersectionRatio};
    }
    get [Symbol.toStringTag]() { return 'IntersectionObserverEntry'; }
    get target() { return this.#value.target; }
    get time() { return this.#value.time; }
    get rootBounds() { return this.#value.rootBounds; }
    get boundingClientRect() { return this.#value.boundingClientRect; }
    get intersectionRect() { return this.#value.intersectionRect; }
    get isIntersecting() { return this.#value.isIntersecting; }
    get intersectionRatio() { return this.#value.intersectionRatio; }
  }
  function rootBox(state) {
    const {root,margin,scroll} = state;
    let l = 0, t = 0, r = viewport.width, b = viewport.height, port = true;
    if (root && root !== doc) {
      if (!connected(root) || !observe(root._id,root._id,buffer)) return null;
      l = scratch[4]; t = scratch[5]; r = scratch[6]; b = scratch[7]; port = scratch[8];
    }
    const width = r-l;
    function side(m,i) { return m.values[i] * (m.percent & (1<<i) ? width/100 : 1); }
    function expand(i) { return side(margin,i) + (port ? side(scroll,i) : 0); }
    return [l-expand(3),t-expand(0),r+expand(1),b+expand(2)];
  }
  function rect(box) {
    return box ? new Rect(box[0],box[1],Math.max(0,box[2]-box[0]),Math.max(0,box[3]-box[1])) : new Rect();
  }
  function sample(state,time) {
    const {root,targets,scroll,thresholds} = state, bounds = rootBox(state);
    let rootBounds;
    for (const reg of targets) {
      const target = reg.target.deref();
      if (!target) { targets.delete(reg); --count; continue; }
      let box, l, t, r, b, hit = false, ratio = 0;
      if (bounds && connected(target) && (!root || root === doc || (root !== target && contains(root,target)))) {
        const id = root?._id || 0;
        const m = scroll.values;
        if (scroll === zero ? observe(target._id,id,buffer) :
            observe(target._id,id,scroll.percent,m[0],m[1],m[2],m[3],buffer)) {
          box = scratch;
          l = Math.max(bounds[0],box[4]); t = Math.max(bounds[1],box[5]);
          r = Math.min(bounds[2],box[6]); b = Math.min(bounds[3],box[7]);
          hit = l <= r && t <= b;
          if (hit) {
            const area = (box[2]-box[0]) * (box[3]-box[1]);
            ratio = area ? Math.min(1,(r-l)*(b-t)/area) : 1;
          }
        }
      }
      let low = 0, high = thresholds.length;
      while (low < high) {
        const mid = (low+high) >>> 1;
        if (thresholds[mid] <= ratio) low = mid+1;
        else high = mid;
      }
      if (reg.index === low && reg.hit === hit) continue;
      reg.index = low; reg.hit = hit;
      // Steady-state scrolling needs no entry objects or DOMRect wrappers.
      state.records.push(new IntersectionObserverEntry({time,target,rootBounds:rootBounds ||= rect(bounds),
        boundingClientRect:rect(box),intersectionRect:hit ? new Rect(l,t,r-l,b-t) : new Rect(),
        isIntersecting:hit,intersectionRatio:ratio},internal));
    }
  }
  function take(state) {
    const records = state.records;
    state.records = [];
    return records;
  }
  function prepare() {
    const ids = [];
    for (const observer of active) {
      const {root,targets} = data.get(observer);
      if (root && root !== doc) ids.push(root._id);
      for (const reg of targets) {
        const target = reg.target.deref();
        if (target) ids.push(target._id);
      }
    }
    if (ids.length) B.prepareObservations(...ids);
    changed = false;
  }
  function update() {
    pending = false;
    if (!count) return;
    // Marker identity survives scrolling. Resolve again only when a new
    // target is added or the renderer publishes a new layout.
    if (changed) prepare();
    const notify = [], time = B.frameTime();
    // Read every target before any callback can mutate geometry or drain a
    // different observer's records. Reentrant requests run in a later turn.
    for (const observer of active) {
      const state = data.get(observer);
      sample(state,time);
      if (!state.targets.size) active.delete(observer);
      if (state.records.length) notify.push(observer);
    }
    if (!count) watchLayout();
    for (const observer of notify) {
      const state = data.get(observer);
      if (!state.records.length) continue;
      try { state.callback.call(observer,take(state),observer); } catch (e) { reportError(e); }
    }
  }
  function request(refresh = false) {
    if (refresh) changed = true;
    if (pending || !count) return;
    postTask(update,true);
    pending = true;
  }
  function stop() {
    if (pending) { postTask(undefined,true); pending = false; }
    watchLayout();
  }
  class IntersectionObserver {
    constructor(callback,options = {}) {
      if (typeof callback !== 'function' || (options != null && Object(options) !== options)) throw new TypeError('Invalid observer');
      const root = options?.root ?? null;
      if (root !== null && !(root instanceof Document || root instanceof Element)) throw new TypeError('Invalid root');
      const rm = options?.rootMargin, sm = options?.scrollMargin;
      data.set(this,{callback,root,margin:rm === undefined ? zero : margin(rm),scroll:sm === undefined ? zero : margin(sm),
        thresholds:thresholds(options?.threshold),targets:new Set(),byTarget:new WeakMap(),records:[]});
    }
    get [Symbol.toStringTag]() { return 'IntersectionObserver'; }
    get root() { return data.get(this).root; }
    get rootMargin() { return data.get(this).margin.text; }
    get scrollMargin() { return data.get(this).scroll.text; }
    get thresholds() { return data.get(this).thresholds; }
    observe(target) {
      if (!(target instanceof Element)) throw new TypeError('Expected an Element');
      const state = data.get(this);
      if (state.byTarget.has(target)) return;
      if (count >= 1024) throw new RangeError('Too many intersection targets');
      const reg = {target:new WeakRef(target),index:-1,hit:false};
      state.byTarget.set(target,reg);
      state.targets.add(reg);
      active.add(this);
      if (++count === 1) watchLayout();
      request(true);
    }
    unobserve(target) {
      if (!(target instanceof Element)) throw new TypeError('Expected an Element');
      const {byTarget,targets} = data.get(this);
      if (!targets.delete(byTarget.get(target))) return;
      byTarget.delete(target);
      if (!targets.size) active.delete(this);
      if (!--count) stop();
    }
    disconnect() {
      const state = data.get(this);
      count -= state.targets.size;
      state.targets.clear();
      state.byTarget = new WeakMap();
      active.delete(this);
      if (!count) stop();
    }
    takeRecords() { return take(data.get(this)); }
  }
  return {IntersectionObserver,IntersectionObserverEntry,request,get active() { return count > 0; }};
})
)JS"
