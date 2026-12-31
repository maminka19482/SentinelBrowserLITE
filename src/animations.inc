R"JS(
/* Web Animations. The underlying style is never modified by a sample. */
(function (g,B,doc,Element,Document,Event,EventTarget,dispatch,walk,parseStyle,writeStyle,styleText,
           kebabCase,priority,canonicalPseudo,pseudoTypes,layoutBox,asBox,viewport,SBL,isDirty,requestSnapshot,
           auth,transitions,AnimationEvent,TransitionEvent) {
  'use strict';
  const active = new Set(), byElement = new WeakMap(), pendingPaint = new Set(), pendingPseudos = new Map();
  let timer = 0, documentTimeline, pseudoRules = '', samplingTime, pendingPseudoCount = 0;
  function finite(value) {
    value = +value;
    if (!Number.isFinite(value)) throw new TypeError('Expected a finite number');
    return value;
  }
  function choice(value, choices) {
    value = String(value);
    if (!choices.includes(value)) throw new TypeError('Invalid animation option');
    return value;
  }
  function easing(text, p) {
    if (text === 'linear') return p;
    const n = B.easing(text, p);
    if (!Number.isFinite(n)) throw new TypeError('Invalid easing');
    return n;
  }
  function timing(old, options) {
    const t = {...old};
    if (options == null) return t;
    if (typeof options === 'number') options = {duration: options};
    for (const k of ['delay','endDelay','iterationStart']) if (options[k] !== undefined) t[k] = finite(options[k]);
    if (options.duration !== undefined) t.duration = options.duration === 'auto' ? 'auto' : +options.duration;
    if (options.iterations !== undefined) t.iterations = +options.iterations;
    if (t.iterationStart < 0 || !(t.iterations >= 0) || !(t.duration === 'auto' || t.duration >= 0))
      throw new TypeError('Invalid animation duration or iteration count');
    if (options.direction !== undefined) t.direction = choice(options.direction, ['normal','reverse','alternate','alternate-reverse']);
    if (options.fill !== undefined) t.fill = choice(options.fill, ['none','forwards','backwards','both','auto']);
    if (options.easing !== undefined) {
      t.easing = String(options.easing).trim();
      easing(t.easing, 0);
    }
    return t;
  }
  const defaults = {delay:0, endDelay:0, fill:'auto', iterationStart:0, iterations:1,
    duration:'auto', direction:'normal', easing:'linear'};
  function effectEnd(effect) {
    const t = effect._timing, d = effect._duration();
    return Math.max(0, t.delay + t.endDelay + (d && t.iterations ? d * t.iterations : 0));
  }
  function owner(effect) {
    while (effect?.parent) effect = effect.parent;
    return effect?._animation;
  }
  class AnimationEffect {
    constructor(options) {
      if (new.target === AnimationEffect) throw new TypeError('Illegal constructor');
      this._timing = timing(defaults, options);
      this._animation = null;
      this._container = null;
    }
    get parent() { return this._container; }
    get previousSibling() { const a = this.parent?._children; return a?.[a.indexOf(this)-1] ?? null; }
    get nextSibling() { const a = this.parent?._children; return a?.[a.indexOf(this)+1] ?? null; }
    before(...items) { this.parent?._insert(items, this); }
    after(...items) { this.parent?._insert(items, this.nextSibling); }
    replace(...items) { if (this.parent) { this.before(...items); if (!items.includes(this)) this.remove(); } }
    remove() {
      const p = this.parent;
      if (p) {
        p._children.splice(p._children.indexOf(this), 1);
        this._container = null;
        owner(p)?._change();
      } else if (this._animation) this._animation.effect = null;
    }
    getTiming() { return {...this._timing}; }
    updateTiming(options = {}) { this._timing = timing(this._timing, options); owner(this)?._change(); }
    _duration() {
      const t = this._timing;
      if (t.duration !== 'auto') return t.duration;
      if (this._children) return this._span();
      return this._animation?.timeline instanceof ScrollTimeline && t.iterations ? 100 / t.iterations : 0;
    }
    _localTime() {
      if (!this.parent) return this._animation?._time() ?? null;
      const p = this.parent, progress = p.getComputedTiming().progress;
      return progress === null ? null : progress * p._span() - p._offset(this);
    }
    getComputedTiming() {
      const t = this.getTiming(), d = t.duration = this._duration();
      if (t.fill === 'auto') t.fill = this._children ? 'both' : 'none';
      const length = t.activeDuration = d && t.iterations ? d * t.iterations : 0;
      const end = t.endTime = Math.max(0, t.delay + length + t.endDelay);
      const current = t.localTime = this._localTime();
      t.progress = t.currentIteration = null;
      if (current === null) return t;
      const backwards = owner(this)?.playbackRate < 0;
      const start = Math.max(0, Math.min(end, t.delay)), stop = Math.max(0, Math.min(end, t.delay + length));
      const before = current < start || current === start && backwards;
      const after = current > stop || current === stop && !backwards;
      if ((before && t.fill !== 'backwards' && t.fill !== 'both') ||
          (after && t.fill !== 'forwards' && t.fill !== 'both')) return t;
      const elapsed = Math.min(length, Math.max(0, current - t.delay));
      const overall = t.iterationStart + (d ? elapsed/d : before ? 0 : t.iterations);
      let progress = Number.isFinite(overall) ? overall % 1 : t.iterationStart % 1;
      if (!progress && elapsed === length && t.iterations && !before) progress = 1;
      const i = t.currentIteration = Math.max(0, Math.floor(overall) - (progress === 1 ? 1 : 0));
      if (t.direction === 'reverse' || (t.direction === 'alternate' && i % 2 === 1) ||
          (t.direction === 'alternate-reverse' && i % 2 === 0)) progress = 1 - progress;
      t.progress = easing(t.easing, progress);
      return t;
    }
  }
  const compositeModes = ['replace','add','accumulate'];
  const fields = ['offset','computedOffset','easing','composite'];
  function cssKey(k) {
    if (k === 'cssOffset') return 'offset';
    return k.startsWith('--') ? k : kebabCase(k);
  }
  function keyframes(input) {
    let frames = [];
    if (input == null) return frames;
    if (typeof input !== 'object') throw new TypeError('Expected keyframes');
    if (typeof input[Symbol.iterator] === 'function') {
      for (const frame of input) {
        if (frames.length >= 1024) throw new RangeError('Too many keyframes');
        if (frame != null && typeof frame !== 'object') throw new TypeError('Expected keyframe dictionary');
        frames.push(frame || {});
      }
    } else {
      const indexed = new Map();
      for (const k of Object.keys(input)) {
        if (fields.includes(k)) continue;
        const list = Array.isArray(input[k]) ? input[k] : [input[k]];
        if (list.length > 1024) throw new RangeError('Too many keyframes');
        for (let i = 0; i < list.length; i++) {
          const offset = list.length > 1 ? i/(list.length-1) : 1;
          if (!indexed.has(offset)) indexed.set(offset, Object.create(null));
          indexed.get(offset)[k] = list[i];
        }
      }
      if (indexed.size > 1024) throw new RangeError('Too many keyframes');
      frames = [...indexed.keys()].sort((a,b) => a-b).map(key => indexed.get(key));
      for (const k of ['offset','easing','composite']) if (input[k] !== undefined) {
        const values = Array.isArray(input[k]) ? input[k] : [input[k]];
        if (values.length) for (let i = 0; i < frames.length; i++)
          frames[i][k] = values[k === 'offset' ? i : i % values.length];
      }
    }
    let last = 0;
    frames = frames.map(f => {
      const offset = f.offset == null ? null : finite(f.offset);
      if (offset !== null && (offset < last || offset > 1)) throw new TypeError('Invalid keyframe offsets');
      if (offset !== null) last = offset;
      const result = {offset, computedOffset:offset, easing:String(f.easing ?? 'linear').trim(),
        composite:choice(f.composite ?? 'auto', [...compositeModes,'auto'])};
      easing(result.easing, 0);
      for (const k of Object.keys(f)) {
        if (fields.includes(k)) continue;
        const key = cssKey(k), value = String(f[k]).trim();
        if (!/^(?:animation|transition)(?:-|$)/.test(key) && value && value.length <= 1024 &&
            !priority.test(value) && B.css(key, value)) result[k] = value;
      }
      return result;
    });
    const n = frames.length;
    if (n && frames[n-1].computedOffset === null) frames[n-1].computedOffset = 1;
    if (n > 1 && frames[0].computedOffset === null) frames[0].computedOffset = 0;
    for (let i = 0, a = 0; i < n; i++) if (frames[i].computedOffset !== null) {
      for (let j = a + 1; j < i; j++) frames[j].computedOffset = frames[a].computedOffset +
        (frames[i].computedOffset - frames[a].computedOffset) * (j-a)/(i-a);
      a = i;
    }
    return frames;
  }
  class KeyframeEffect extends AnimationEffect {
    constructor(target, input, options = {}) {
      const copy = target instanceof KeyframeEffect ? target : null;
      super(copy ? copy.getTiming() : options);
      this.target = copy ? copy.target : target;
      this.pseudoElement = (copy || options)?.pseudoElement ?? null;
      this.composite = (copy || options)?.composite ?? 'replace';
      this.iterationComposite = (copy || options)?.iterationComposite ?? 'replace';
      this.setKeyframes(copy ? copy.getKeyframes() : input);
    }
    get target() { return this._target; }
    set target(el) {
      if (el != null && !(el instanceof Element)) throw new TypeError('Expected an element');
      this._target = el ?? null;
      owner(this)?._change();
    }
    get pseudoElement() { return this._pseudo; }
    set pseudoElement(value) {
      const pseudo = value == null ? null : canonicalPseudo(value);
      if (value != null && !pseudo) throw new SyntaxError('Invalid pseudo-element');
      this._pseudo = pseudo;
      owner(this)?._change();
    }
    get composite() { return this._composite; }
    set composite(value) { this._composite = choice(value, compositeModes); owner(this)?._change(); }
    get iterationComposite() { return this._iterationComposite; }
    set iterationComposite(value) { this._iterationComposite = choice(value, ['replace','accumulate']); owner(this)?._change(); }
    clone() { return new KeyframeEffect(this); }
    getKeyframes() { return this._frames.map(f => ({...f})); }
    setKeyframes(input) {
      this._frames = keyframes(input);
      this._tracks = new Map();
      for (const f of this._frames) for (const k of Object.keys(f)) if (!fields.includes(k)) {
        const key = cssKey(k);
        if (!this._tracks.has(key)) this._tracks.set(key, []);
        this._tracks.get(key).push({at:f.computedOffset, value:f[k], easing:f.easing, composite:f.composite});
      }
      owner(this)?._change();
    }
  }
)JS"
R"JS(
  class AnimationNodeList {
    constructor() { throw new TypeError('Illegal constructor'); }
    get length() { return this._group._children.length; }
    item(i) { return this._group._children[i >>> 0] ?? null; }
    [Symbol.iterator]() { return this._group._children.values(); }
  }
  class GroupEffect extends AnimationEffect {
    constructor(input = [], options = {}) {
      const variadic = input instanceof AnimationEffect;
      super(variadic ? {} : options);
      this._children = [];
      this.append(...(variadic ? arguments : input));
    }
    get children() {
      return this._nodes ||= new Proxy(Object.assign(Object.create(AnimationNodeList.prototype), {_group:this}), {
        get(t, key) { return typeof key === 'string' && /^\d+$/.test(key) ? t._group._children[key] : t[key]; },
        set() { return false; }
      });
    }
    get firstChild() { return this._children[0] ?? null; }
    get lastChild() { return this._children[this._children.length-1] ?? null; }
    clone() { return new this.constructor(this._children.map(e => e.clone()), this.getTiming()); }
    append(...items) { this._insert(items, null); }
    prepend(...items) { this._insert(items, this.firstChild); }
    _insert(items, ref) {
      if (new Set(items).size !== items.length) throw new TypeError('Duplicate effect');
      for (const e of items) {
        if (!(e instanceof AnimationEffect)) throw new TypeError('Expected an animation effect');
        for (let p = this; p; p = p.parent) if (e === p) throw new TypeError('Cyclic effect group');
      }
      while (ref && items.includes(ref)) ref = ref.nextSibling;
      for (const e of items) e.remove();
      const at = ref ? this._children.indexOf(ref) : this._children.length;
      this._children.splice(at, 0, ...items);
      for (const e of items) e._container = this;
      owner(this)?._change();
    }
    _offset() { return 0; }
    _span() { return this._children.reduce((n, e) => Math.max(n, effectEnd(e)), 0); }
  }
  class SequenceEffect extends GroupEffect {
    _offset(until) {
      let n = 0;
      for (const effect of this._children) {
        if (effect === until) break;
        n += effectEnd(effect);
      }
      return n;
    }
    _span() { return this._offset(null); }
  }

  class AnimationTimeline {
    constructor() { if (new.target === AnimationTimeline) throw new TypeError('Illegal constructor'); }
    get duration() { return null; }
    get currentTime() { return null; }
    play(effect) { const a = new Animation(effect, this); a.play(); return a; }
  }
  class DocumentTimeline extends AnimationTimeline {
    constructor(options = {}) { super(); this._origin = finite(options?.originTime ?? 0); }
    get currentTime() { return (samplingTime ?? performance.now()) - this._origin; }
  }
  function timeline() { return documentTimeline ||= new DocumentTimeline(); }
  class ScrollTimeline extends AnimationTimeline {
    constructor(options = {}) {
      super();
      const source = options?.source === undefined ? doc.scrollingElement : options.source;
      if (source !== null && !(source instanceof Element)) throw new TypeError('Expected a scroll source');
      this._source = source;
      this._axis = choice(options?.axis ?? 'block', ['x','y','block','inline']);
    }
    get duration() { return g.CSS.percent(100); }
    get source() { return this._source; }
    get axis() { return this._axis; }
    _vertical() { return this.axis === 'y' || this.axis === 'block'; }
    _range() {
      const el = this.source, v = this._vertical();
      if (!el?.isConnected) return null;
      const length = v ? el.scrollHeight - el.clientHeight : el.scrollWidth - el.clientWidth;
      return length > 0 ? [0, length, v ? el.scrollTop : el.scrollLeft] : null;
    }
    get currentTime() {
      const r = this._range();
      return r && r[0] !== r[1] ? g.CSS.percent((r[2]-r[0])*100/(r[1]-r[0])) : null;
    }
  }
  function inset(v) {
    if (v === 'auto') return null;
    if (String(v) === '0') return g.CSS.px(0);
    const value = g.CSSNumericValue.parse(String(v));
    if (value.unit === 'percent') return value;
    return value.to('px');
  }
  class ViewTimeline extends ScrollTimeline {
    constructor(options = {}) {
      super({axis:options?.axis});
      this._subject = options?.subject ?? null;
      if (this._subject !== null && !(this._subject instanceof Element)) throw new TypeError('Expected a subject');
      let values = options?.inset ?? 'auto';
      if (!Array.isArray(values)) values = String(values).trim().split(/\s+/);
      if (!values.length || values.length > 2) throw new TypeError('Invalid inset');
      this._inset = values.map(inset);
    }
    get subject() { return this._subject; }
    get source() {
      if (!this.subject?.isConnected) return null;
      for (let p = this.subject.parentElement; p; p = p.parentElement) {
        if (p === doc.scrollingElement || (this._vertical() ? p.scrollHeight > p.clientHeight : p.scrollWidth > p.clientWidth)) return p;
      }
      return null;
    }
    _range() {
      const el = this.source, v = this._vertical();
      if (!el) return null;
      const b = layoutBox(this.subject), p = layoutBox(el);
      if (!b || !p) return null;
      const port = el === doc.scrollingElement ? viewport() : asBox(p,p,'padding');
      const offset = v ? el.scrollTop : el.scrollLeft, length = v ? port.height : port.width;
      const start = (v ? b.y - port.y : b.x - port.x) + offset, size = v ? b.height : b.width;
      const px = x => x === null ? 0 : x.unit === 'percent' ? x.value*length/100 : x.value;
      return [start-length+px(this._inset.at(-1)), start+size-px(this._inset[0]), offset, size];
    }
    get startOffset() { const r = this._range(); return r ? g.CSS.px(r[0]) : null; }
    get endOffset() { const r = this._range(); return r ? g.CSS.px(r[1]) : null; }
  }
  const ranges = ['cover','contain','entry','exit','entry-crossing','exit-crossing'];
  function boundary(value, end) {
    if (value === 'normal') return value;
    let name, offset;
    if (typeof value === 'string') {
      const input = value.trim().split(/\s+/);
      if (ranges.includes(input[0])) name = input.shift();
      if (input.length > 1 || !input.length && !name) throw new TypeError('Invalid animation range');
      offset = input[0];
    } else if (value && typeof value === 'object') {
      name = value.rangeName;
      offset = value.offset ?? (value.unit ? value : undefined);
      if (name && name !== 'normal') choice(name, ranges);
    } else throw new TypeError('Expected an animation range');
    const unit = offset === undefined ? g.CSS.percent(end ? 100 : 0) : inset(offset);
    if (!unit) throw new TypeError('Invalid animation range offset');
    return {rangeName:name || 'normal', offset:unit};
  }
  function boundaryPosition(value, end, r) {
    if (value === 'normal') return r[end ? 1 : 0];
    let start = r[0], stop = r[1];
    if (r.length === 4) {
      // For a subject larger than its scrollport the two containment edges swap.
      const leading = start+r[3], trailing = stop-r[3];
      const low = Math.min(leading,trailing), high = Math.max(leading,trailing);
      switch (value.rangeName) {
        case 'entry': stop = low; break;
        case 'exit': start = high; break;
        case 'contain': start = low; stop = high; break;
        case 'entry-crossing': stop = leading; break;
        case 'exit-crossing': start = trailing; break;
      }
    }
    return start + (value.offset.unit === 'percent' ? value.offset.value*(stop-start)/100 : value.offset.value);
  }

  const dimension = /^([+-]?(?:\d*\.\d+|\d+)(?:[eE][+-]?\d+)?)([a-z%]*)$/i;
  const format = n => String(Math.round(n * 1e6) / 1e6);
  function mixColor(a, b, p) {
    const x = B.cssColor(a), y = B.cssColor(b);
    if (x === undefined || y === undefined) return null;
    const left = (x & 255) * (1-p), right = (y & 255) * p, alpha = left + right;
    const rgb = [24,16,8].map(i => alpha > 0 ? Math.min(255,Math.max(0,
      Math.round((((x >>> i)&255)*left + ((y >>> i)&255)*right)/alpha))) : 0);
    return 'rgba(' + rgb.join(', ') + ', ' + format(Math.min(1, Math.max(0, alpha/255))) + ')';
  }
  function dimensions(a,b) {
    const x = dimension.exec(a), y = dimension.exec(b);
    if (!x || !y) return null;
    if (x[2] === y[2] || !x[2] && +x[1] === 0 || !y[2] && +y[1] === 0)
      return [+x[1], +y[1], x[2] || y[2]];
    try { return [+x[1], g.CSSNumericValue.parse(b).to(x[2]).value, x[2]]; } catch { return null; }
  }
  function add(key, base, value, count = 1) {
    if (!base || base === 'none') return value;
    if (key === 'transform' && count === 1) return value === 'none' ? base : base + ' ' + value;
    const d = dimensions(base, value);
    return d ? format(d[0] + count*d[1]) + d[2] : value;
  }
  function interpolate(key, a, b, p) {
    if (a === b || p === 0) return a;
    if (p === 1) return b;
    if (/color$|^(?:background|fill|stroke)$/.test(key)) {
      const value = mixColor(a,b,p);
      if (value) return value;
    }
    const d = dimensions(a,b);
    if (d) {
      let value = d[0] + (d[1]-d[0])*p;
      if (/^(?:z-index|order|column-count|font-weight)$/.test(key)) value = Math.round(value);
      return format(value) + d[2];
    }
    if (/^(?:transform|translate|rotate|scale|filter|margin|padding|border-radius|background-position|background-size)$/.test(key)) {
      const token = /[+-]?(?:\d*\.\d+|\d+)(?:[eE][+-]?\d+)?[a-z%]*/gi;
      const left = a.match(token), right = b.match(token);
      if (left && right && left.length === right.length && a.replace(token,'#') === b.replace(token,'#') &&
          !/url\s*\(/i.test(a)) {
        let i = 0, valid = true;
        const text = a.replace(token, str => {
          const pair = dimensions(str, right[i++]);
          if (!pair) { valid = false; return ''; }
          return format(pair[0] + (pair[1] - pair[0]) * p) + pair[2];
        });
        if (valid) return text;
)JS"
R"JS(      }
      if (key === 'transform') {
        try {
          const x = new g.DOMMatrix(a === 'none' ? undefined : a), y = new g.DOMMatrix(b === 'none' ? undefined : b);
          const m = x.toFloat64Array(), n = y.toFloat64Array();
          return new g.DOMMatrix(m.map((v,i) => v + p*(n[i]-v))).toString();
        } catch {}
      }
    }
    return p < .5 ? a : b;
  }
  function underlying(el, key, pseudo) {
    const value = B.baseComputedValue(el,key,pseudo);
    if (value) return value;
    if (key === 'opacity') return '1';
    if (key === 'transform') return 'none';
    if (key === 'color') return 'black';
    if (key === 'background-color') return 'transparent';
    if (/^(?:width|height|left|top)$/.test(key)) {
      const rect = layoutBox(el);
      if (rect) return (rect[key] ?? (key === 'left' ? rect.x : rect.y)) + 'px';
    }
    return '0';
  }
  function sampleKeys(effect, output) {
    const t = effect.getComputedTiming(), p = t.progress;
    if (p === null) return;
    for (const [key, track] of effect._tracks) {
      let i = 0;
      while (i < track.length && track[i].at <= p) i++;
      if (i === 0 && track[0].at === 0) i++;
      if (i === track.length && track[i-1].at === 1 && i > 1) i--;
      const a = track[i-1], b = track[i];
      let base;
      const getBase = () => base ??= output[key] ?? underlying(effect.target,key,effect.pseudoElement);
      function value(frame) {
        if (!frame) return getBase();
        const mode = frame.composite === 'auto' ? effect.composite : frame.composite;
        let v = mode === 'replace' ? frame.value : add(key,getBase(),frame.value);
        if (effect.iterationComposite === 'accumulate' && t.currentIteration)
          v = add(key, v, track[track.length-1].value, t.currentIteration);
        return v;
      }
      const from = a?.at ?? 0, to = b?.at ?? 1;
      const f = easing(a?.easing ?? 'linear', to === from ? (p >= to ? 1 : 0) : (p-from)/(to-from));
      output[key] = interpolate(key, value(a), value(b), f);
    }
  }
)JS"
R"JS(
  class AnimationPlaybackEvent extends Event {
    constructor(type, init = {}) {
      super(type, init);
      Object.defineProperties(this, {currentTime:{value:init?.currentTime ?? null}, timelineTime:{value:init?.timelineTime ?? null}});
    }
  }
  function visit(effect, callback) {
    if (effect instanceof KeyframeEffect) { if (effect.target) callback(effect); }
    else if (effect) for (const e of effect._children) visit(e, callback);
  }
  function refresh(a) {
    let redraw = false;
    for (const el of a._targets) {
      byElement.get(el)?.delete(a);
      if (el.isConnected) redraw = true;
    }
    a._targets.clear();
    if (a._state !== 'idle' && a.replaceState !== 'removed') visit(a.effect, effect => {
      const el = effect.target;
      if (!byElement.has(el)) byElement.set(el, new Set());
      byElement.get(el).add(a);
      a._targets.add(el);
      if (el.isConnected) redraw = true;
    });
    if (redraw) requestSnapshot();
    const runs = a._state === 'running' && a.timeline && a.playbackRate;
    if (runs) active.add(a); else active.delete(a);
    schedule();
  }
  function schedule() {
    for (const a of active) if (!(a.timeline instanceof ScrollTimeline)) {
      if (!timer) timer = g.requestAnimationFrame(step);
      return;
    }
    if (timer) { g.cancelAnimationFrame(timer); timer = 0; }
  }
  function step(now) {
    timer = 0;
    samplingTime = now;
    try {
      for (const a of [...active]) if (!(a.timeline instanceof ScrollTimeline)) a._advance();
    } finally { samplingTime = undefined; schedule(); }
  }
  B.sampleScrollAnimations = function() {
    if (active.size) for (const a of active) if (a.timeline instanceof ScrollTimeline) a._advance();
  };
  function abortError() {
    const e = new Error('Animation was cancelled');
    e.name = 'AbortError';
    return e;
  }
  function invalidState() {
    const e = new Error('Animation has no finite boundary in the playback direction');
    e.name = 'InvalidStateError';
    return e;
  }
  let animationIndex = 0;
  class Animation extends EventTarget {
    // A polyfill may shadow document.timeline without changing the document's clock.
    constructor(effect = null, clock = timeline()) {
      super();
      this._order = ++animationIndex;
      this._targets = new Set();
      this._id = '';
      this._state = 'idle';
      this._replace = 'active';
      this._rangeStart = this._rangeEnd = 'normal';
      this._rate = 1;
      this._start = this._hold = this._effect = this._timeline = null;
      this._pending = false;
      this.timeline = clock;
      this.effect = effect;
    }
    get id() { return this._id; }
    set id(value) { this._id = String(value); }
    get effect() { return this._effect; }
    set effect(value) {
      if (value === this._effect) return;
      if (value !== null && !(value instanceof AnimationEffect)) throw new TypeError('Expected an AnimationEffect');
      if (value) value.remove();
      if (this._effect) this._effect._animation = null;
      this._effect = value;
      if (value) value._animation = this;
      this._change();
    }
    get timeline() { return this._timeline; }
    set timeline(value) {
      if (value === this._timeline) return;
      if (value !== null && !(value instanceof AnimationTimeline)) throw new TypeError('Expected an AnimationTimeline');
      const current = this._time();
      this._timeline = value;
      if (current !== null) this._sync(current);
      this._change();
    }
    _end() { return this.effect ? effectEnd(this.effect) : 0; }
    _scroll() { return this.timeline instanceof ScrollTimeline; }
    get rangeStart() { return this._rangeStart; }
    set rangeStart(v) { this._rangeStart = boundary(v,false); this._change(); }
    get rangeEnd() { return this._rangeEnd; }
    set rangeEnd(v) { this._rangeEnd = boundary(v,true); this._change(); }
    _clock() {
      if (!this._scroll()) return this.timeline?.currentTime ?? null;
      const r = this.timeline._range();
      if (!r) return null;
      const start = boundaryPosition(this._rangeStart,false,r), stop = boundaryPosition(this._rangeEnd,true,r);
      return (stop === start ? Number(r[2] >= stop) : (r[2]-start)/(stop-start))*this._end();
    }
    _convert(t) {
      if (this._scroll()) {
        if (t?.unit !== 'percent') throw new TypeError('Expected a percentage');
        return finite(t.value) * this._end()/100;
      }
      return finite(typeof t?.to === 'function' ? t.to('ms').value : t);
    }
    _external(t) { return t !== null && this._scroll() ? g.CSS.percent(this._end() ? t*100/this._end() : 0) : t; }
    _time() {
      if (this._hold !== null) return this._hold;
      if (this._start === null) return null;
      const now = this._clock();
      if (now === null) return null;
      const t = (now-this._start)*this._rate;
      if (this._scroll()) return t;
      return this._rate < 0 ? Math.max(0,t) : Math.min(t,this._end());
    }
    _sync(t) {
      const now = this._clock();
      if (this._state === 'running' && this._rate && now !== null) {
        this._start = now-t/this._rate;
        this._hold = null;
      } else { this._start = null; this._hold = t; }
    }
    get startTime() { return this._external(this._start); }
    set startTime(v) {
      if (v == null) {
        this._hold = this._time(); this._start = null;
        this._state = this._hold === null ? 'idle' : 'paused';
      } else {
        this._start = this._convert(v);
        this._hold = null;
        this._running();
      }
      this._change();
    }
    get currentTime() { return this._external(this._time()); }
    set currentTime(v) {
      if (v == null) { if (this._time() !== null) throw new TypeError('Cannot unset current time'); return; }
      const t = this._convert(v);
      if (this._state === 'idle') this._state = 'paused';
      if (this._state === 'finished' && !this._atEnd(t)) this._running();
      this._sync(t);
      this._change();
    }
    get playbackRate() { return this._rate; }
    set playbackRate(rate) { this._rate = finite(rate); this._change(); }
    updatePlaybackRate(rate) {
      const t = this._time();
      this._rate = finite(rate);
      if (t !== null) this._sync(t);
      this._change();
    }
    _atEnd(t) { return t !== null && (this._rate > 0 ? t >= this._end() : this._rate < 0 && t <= 0); }
    get playState() { return this._state === 'running' && this._atEnd(this._time()) ? 'finished' : this._state; }
    get replaceState() { return this._replace; }
    get pending() { return this._pending; }
    get ready() { return this._ready ||= Promise.resolve(this); }
    get finished() {
      if (!this._finished) this._finished = this._state === 'finished' ? Promise.resolve(this) :
        new Promise((resolve, reject) => { this._resolve = resolve; this._reject = reject; });
      return this._finished;
    }
    _queueReady() {
      if (this._pending) return;
      this._pending = true;
      this._ready = Promise.resolve().then(() => { this._pending = false; return this; });
    }
    _running() {
      if (this._state === 'finished') this._finished = null;
      this._state = 'running';
      if (this._replace === 'removed') this._replace = 'active';
    }
    _change() { if (this._state !== 'idle' || this._targets.size) refresh(this); }
    _event(type) {
      const event = new AnimationPlaybackEvent(type, {currentTime:this.currentTime, timelineTime:this.timeline?.currentTime ?? null});
      g.queueMicrotask(() => dispatch(this, event));
    }
    _advance() {
      const t = this._time();
      if (this._state !== 'running' || t === null) return;
      if (!this._scroll() && this._atEnd(t)) { this.finish(); return; }
      if (!isDirty()) for (const el of this._targets) if (el.isConnected) {
        const effect = this.effect, pseudo = effect?.pseudoElement;
        if (effect instanceof KeyframeEffect && (pseudo === '::before' || pseudo === '::after') &&
            effect._tracks.has('opacity') && effect._tracks.has('transform') &&
            [...effect._tracks.keys()].every(key => key === 'opacity' || key === 'transform') &&
            (pendingPseudos.get(el)?.has(pseudo) || pendingPseudoCount < 128)) {
          let types = pendingPseudos.get(el);
          if (!types) pendingPseudos.set(el, types = new Set());
          if (!types.has(pseudo)) { types.add(pseudo); ++pendingPseudoCount; }
          continue;
        }
        if (!(this.effect instanceof KeyframeEffect) || this.effect.pseudoElement ||
            this.effect._tracks.size !== 1 || !this.effect._tracks.has('opacity') || pendingPaint.size >= 128) {
          requestSnapshot();
          break;
        }
        pendingPaint.add(el);
      }
      this._sampled?.(t,this.playState);
    }
    play() {
      const end = this._end();
      let t = this._time();
      if (this._rate < 0 && (t === null || t <= 0 || t > end)) {
        if (!Number.isFinite(end)) throw invalidState();
        t = end;
      } else if (t === null || this._rate > 0 && (t < 0 || t >= end)) t = 0;
      const fresh = this._state === 'idle';
      this._running();
      if (this._scroll() && fresh) { this._start = 0; this._hold = null; }
      else this._sync(t);
      this._queueReady();
      this._change();
    }
    pause() {
      if (this._state === 'paused') return;
      const t = this._time() ?? (this._rate < 0 ? this._end() : 0);
      if (!Number.isFinite(t)) throw invalidState();
      if (this._state === 'finished') this._finished = null;
      this._state = 'paused'; this._sync(t);
      this._queueReady(); this._change();
    }
    reverse() {
      if (!this.timeline) throw invalidState();
      const prev = this._rate;
      this.updatePlaybackRate(-this._rate || -1);
      try { this.play(); } catch (e) { this.updatePlaybackRate(prev); throw e; }
    }
    finish() {
      const t = this._rate < 0 ? 0 : this._end();
      if (!this._rate || !Number.isFinite(t)) throw invalidState();
)JS"
R"JS(      if (this._state === 'finished' && this._time() === t) return;
      this._state = 'finished'; this._hold = t; this._pending = false;
      this._resolve?.(this); this._resolve = this._reject = null;
      this._change();
      this._sampled?.(t,'finished');
      this._event('finish');
      // A newer filling effect can completely replace older, finished effects.
      if (this.effect instanceof KeyframeEffect && this.effect.getComputedTiming().progress !== null &&
          this.effect.composite === 'replace') {
        for (const other of byElement.get(this.effect.target) || []) {
          if (other._order >= this._order || other._state !== 'finished' || other.replaceState !== 'active' ||
              !(other.effect instanceof KeyframeEffect) || other.effect.pseudoElement !== this.effect.pseudoElement) continue;
          if ([...other.effect._tracks.keys()].every(k => this.effect._tracks.has(k))) {
            other._replace = 'removed'; other._change(); other._event('remove');
          }
        }
      }
    }
    cancel() {
      if (this._state === 'idle') return;
      this._state = 'idle'; this._pending = false; this._start = this._hold = null;
      this._reject?.(abortError()); this._resolve = this._reject = this._finished = null;
      this._change();
      this._sampled?.(null,'idle');
      this._event('cancel');
    }
    persist() { this._replace = 'persisted'; this._change(); }
    commitStyles() {
      visit(this.effect, effect => {
        if (effect.pseudoElement) throw new TypeError('A pseudo-element has no inline style');
        const values = Object.create(null);
        sampleKeys(effect, values);
        const map = parseStyle(effect.target._attrs.style);
        writeStyle(effect.target, Object.assign(map, values));
      });
    }
  }
  for (const type of ['finish','cancel','remove']) Object.defineProperty(Animation.prototype, 'on'+type, {
    get() { return this._inline?.[type] || null; },
    set(fn) { (this._inline ||= {})[type] = typeof fn === 'function' ? fn : null; }
  });
)JS"
R"JS(
  function animationValues(el, pseudo) {
    const list = byElement.get(el);
    if (!list?.size) return;
    let values;
    for (const a of [...list].sort((x,y) => x._order-y._order)) visit(a.effect, effect => {
      if (effect.target === el && effect.pseudoElement === (pseudo || null))
        sampleKeys(effect, values ||= Object.create(null));
    });
    return values;
  }
  // A change to layout, the DOM, or a different animated property still
  // needs a full snapshot. Batch paint-only samples once per frame.
  B.flushAnimationPaint = function() {
    if (!pendingPaint.size && !pendingPseudos.size) return;
    try {
      if (isDirty()) return;
      const samples = [];
      for (const el of pendingPaint) {
        const value = animationValues(el,'')?.opacity;
        if (value == null || !Number.isFinite(+value) || priority.test(parseStyle(el._attrs.style).opacity)) {
          requestSnapshot();
          return;
        }
        samples.push(el._id, Math.min(1,Math.max(0,+value)));
      }
      if (samples.length && !isDirty() && !B.paintOpacity(...samples)) requestSnapshot();
      const pseudos = [];
      for (const [el, types] of pendingPseudos) for (const pseudo of types) {
        const values = animationValues(el,pseudo);
        if (values?.opacity == null || !Number.isFinite(+values.opacity) || values.transform == null) {
          requestSnapshot();
          return;
        }
        pseudos.push(el._id, pseudo === '::before' ? 1 : 2, Math.min(1,Math.max(0,+values.opacity)), values.transform);
      }
      if (pseudos.length && !isDirty() && !B.paintPseudo(...pseudos)) requestSnapshot();
    } finally { pendingPaint.clear(); pendingPseudos.clear(); pendingPseudoCount = 0; }
  };
  function animatedStyle(el) {
    if (!byElement.get(el)?.size) return;
    const sampled = animationValues(el,'');
    for (const pseudo of pseudoTypes) {
      const values = animationValues(el,pseudo);
      if (values) pseudoRules += '['+SBL+'="'+el._id+'"]'+pseudo+'{'+styleText(values).replace(/</g, '\\3c ')+'}';
    }
    if (!sampled) return;
    const map = parseStyle(el._attrs.style);
    for (const key in sampled) if (!priority.test(map[key])) map[key] = sampled[key];
    return styleText(map);
  }
  B.emitPseudoAnimations = function(write) {
    if (pseudoRules) { write('<style>' + pseudoRules + '</style>'); pseudoRules = ''; }
  };
  function animations(el, options) {
    const result = new Set();
    function collect(target) {
      B.syncCSSAnimations?.(target);
      for (const a of byElement.get(target) || []) {
        if (a._state !== 'finished' || a.effect?.getComputedTiming().progress !== null) result.add(a);
      }
    }
    if (el instanceof Element) collect(el);
    if (el instanceof Document || options?.subtree) walk(el, collect);
    return [...result].sort((a,b) => a._order-b._order);
  }
  function animate(target,input,options) {
    const effect = new KeyframeEffect(target,input,options);
    const a = new Animation(effect, options?.timeline);
    if (options?.id !== undefined) a.id = options.id;
    if (options?.rangeStart !== undefined) a.rangeStart = options.rangeStart;
    if (options?.rangeEnd !== undefined) a.rangeEnd = options.rangeEnd;
    a.play();
    return a;
  }
)JS"
R"JS(
  // CSS effects inherit the original Animation even if page code has replaced a global.
  function event(a,type,elapsed) {
    if (!a._element) return;
    const options = {bubbles:true, elapsedTime:Math.max(0,elapsed)/1000, pseudoElement:a._pseudo || ''};
    const e = a instanceof CSSAnimation ? new AnimationEvent('animation'+type, {...options,animationName:a.animationName}) :
      new TransitionEvent('transition'+type, {...options,propertyName:a.transitionProperty});
    g.queueMicrotask(() => dispatch(a._element,e));
  }
  function sample(a,t,state) {
    const timing = a.effect?.getComputedTiming();
    if (!timing) return;
    const {delay,duration,activeDuration} = timing;
    if (state === 'idle') {
      if (!a._ended) event(a,'cancel',a._elapsed || 0);
      a._started = a._ended = false;
      return;
    }
    a._elapsed = Math.max(0,Math.min(t-delay,activeDuration));
    if (t < delay) return;
    if (!a._started) {
      a._started = true;
      a._iteration = Math.floor(a._elapsed / duration) || 0;
      event(a,'start',Math.min(-delay,activeDuration));
    } else if (duration && a instanceof CSSAnimation && a._elapsed < activeDuration) {
      const i = Math.floor(a._elapsed / duration);
      if (i !== a._iteration) event(a,'iteration',i*duration);
      a._iteration = i;
    }
    if (!a._ended && (state === 'finished' || a._elapsed >= activeDuration)) {
      a._ended = true;
      event(a,'end',activeDuration);
    }
  }
  class CSSAnimation extends Animation {
    constructor(token, effect, clock, name) {
      if (token !== auth) throw new TypeError('Illegal constructor');
      super(effect,clock);
      this._element = effect.target;
      this._pseudo = effect.pseudoElement;
      this._name = name;
    }
    get animationName() { return this._name; }
    _sampled(t,state) { sample(this,t,state); }
  }
  class CSSTransition extends Animation {
    constructor(token,effect,key) {
      if (token !== auth) throw new TypeError('Illegal constructor');
      super(effect);
      this._element = effect.target;
      this._key = key;
    }
    get transitionProperty() { return this._key; }
    _sampled(t,state) {
      sample(this,t,state);
      if (state === 'idle' || state === 'finished') {
        const map = transitions.get(this._element);
        if (map?.get(this._key) === this) {
          map.delete(this._key);
          if (!map.size) transitions.delete(this._element);
        }
      }
    }
  }
  return {Animation, AnimationEffect, KeyframeEffect, AnimationPlaybackEvent, AnimationTimeline,
    DocumentTimeline, ScrollTimeline, ViewTimeline, AnimationNodeList, GroupEffect, SequenceEffect,
    CSSAnimation, CSSTransition, animate, animations, animationValues, animatedStyle, timeline, event};
})
)JS"
