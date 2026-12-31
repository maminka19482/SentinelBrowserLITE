R"JS(
/* Fonts are document-scoped. Local sources use exactly the same CSS grammar
   and installed-face lookup as the native reader. */
(function (B,Event,EventTarget,dispatch,mark,parseStyle,walk,inspectableStyle,currentDocument,adoptedSheets,sheets) {
  'use strict';
  const faces = new WeakMap(), sets = new WeakMap();
  const fields = {
    family:['font-family',''], style:['font-style','normal'], weight:['font-weight','normal'],
    stretch:['font-stretch','normal'], unicodeRange:['unicode-range','U+0-10FFFF'], variant:['font-variant','normal'],
    featureSettings:['font-feature-settings','normal'], variationSettings:['font-variation-settings','normal'],
    display:['font-display','auto'], ascentOverride:['ascent-override','normal'],
    descentOverride:['descent-override','normal'], lineGapOverride:['line-gap-override','normal'],
    sizeAdjust:['size-adjust','100%']
  };
  let documentSet;
  const syntax = () => new DOMException('Invalid font descriptor', 'SyntaxError');
  function deferred() {
    const d = {};
    d.promise = new Promise((resolve,reject) => { d.resolve = resolve; d.reject = reject; });
    return d;
  }
  function updateField(face, key, value) {
    const state = faces.get(face), name = fields[key][0];
    const text = String(value).trim();
    if (!B.css(name,text,'font-face')) throw syntax();
    if (state.values[key] === text) return;
    if (state.rule) state.rule.style.setProperty(name,text);
    state.values[key] = text;
    if (key === 'family') state.family = B.fontData(name,text)[0].toLowerCase();
    if (key === 'unicodeRange') state.ranges = null;
    if (documentSet && state.sets.has(documentSet)) mark();
  }
  const internal = {}, featureSets = new WeakMap();
  class FontFaceFeatures {
    constructor(token,tags) {
      if (token !== internal) throw new TypeError('Illegal constructor');
      featureSets.set(this,new Set(tags));
    }
    get size() { return featureSets.get(this).size; }
    has(tag) { return featureSets.get(this).has(String(tag)); }
    keys() { return featureSets.get(this).keys(); }
    values() { return this.keys(); }
    entries() { return featureSets.get(this).entries(); }
    [Symbol.iterator]() { return this.keys(); }
    forEach(callback,target) { for (const tag of this) callback.call(target,tag,tag,this); }
  }
  const metadata = new WeakMap();
  class FontFaceVariationAxis {
    constructor(token,data,i) {
      if (token !== internal) throw new TypeError('Illegal constructor');
      metadata.set(this,{axisTag:data[i],name:data[i+1] || null,min:+data[i+2],normal:+data[i+3],max:+data[i+4]});
    }
    get axisTag() { return metadata.get(this).axisTag; }
    get name() { return metadata.get(this).name; }
    get minimumValue() { return metadata.get(this).min; }
    get defaultValue() { return metadata.get(this).normal; }
    get maximumValue() { return metadata.get(this).max; }
  }
  function indexed(object,value) {
    const index = k => typeof k === 'string' && String(k >>> 0) === k && +k < value.length;
    const proxy = new Proxy(object,{
      get(o,k,r) { return index(k) ? r.item(+k) : Reflect.get(o,k,r); },
      has(o,k) { return index(k) || Reflect.has(o,k); },
      getOwnPropertyDescriptor(o,k) {
        if (index(k)) return {value:proxy.item(+k),enumerable:true,configurable:true};
        return Reflect.getOwnPropertyDescriptor(o,k);
      },
      set(o,k,v,r) { return !index(k) && Reflect.set(o,k,v,r); }
    });
    metadata.set(proxy,value);
    return proxy;
  }
  class FontFacePalette {
    constructor(token,data,i) {
      if (token !== internal) throw new TypeError('Illegal constructor');
      return indexed(this,{length:+data[1],colors:data[0],offset:+data[i],name:data[i+1] || null,flags:+data[i+2]});
    }
    get length() { return metadata.get(this).length; }
    get name() { return metadata.get(this).name; }
    get usableWithLightBackground() { return !!(metadata.get(this).flags & 1); }
    get usableWithDarkBackground() { return !!(metadata.get(this).flags & 2); }
    item(index) {
      const p = metadata.get(this);
      index >>>= 0;
      if (index >= p.length) return null;
      const start = (p.offset+index)*8;
      return '#' + p.colors.slice(start,start+8);
    }
    *[Symbol.iterator]() { for (let i=0;i<this.length;i++) yield this.item(i); }
  }
  class FontFacePalettes {
    constructor(token,data) {
      if (token !== internal) throw new TypeError('Illegal constructor');
      const palettes = [];
      for (let i=2;i<data.length;i+=3) palettes.push(new FontFacePalette(internal,data,i));
      return indexed(this,palettes);
    }
    get length() { return metadata.get(this).length; }
    item(index) { return metadata.get(this)[index >>> 0] || null; }
    [Symbol.iterator]() { return metadata.get(this).values(); }
  }
  function fontInfo(face,kind) {
    const state = faces.get(face);
    if (state[kind]) return state[kind];
    const data = state.actual && B.fontData(kind,state.actual) || [];
    if (kind === 'features') return state.features = new FontFaceFeatures(internal,data);
    if (kind === 'palettes') return state.palettes = new FontFacePalettes(internal,data);
    const result = [];
    for (let i=0;i<data.length;i+=5) result.push(new FontFaceVariationAxis(internal,data,i));
    return state.variations = Object.freeze(result);
  }
  class FontFace {
    constructor(family, source, descriptors = {}) {
      if (arguments.length < 2) throw new TypeError('Expected family and source');
      const d = deferred();
      const state = {values:{}, status:'unloaded', sets:new Set(), source:'', loaded:d};
      faces.set(this,state);
      try {
        updateField(this,'family',family);
        for (const key in fields) if (key !== 'family') {
          const value = descriptors?.[key];
          if (value === undefined) state.values[key] = fields[key][1];
          else updateField(this,key,value);
        }
        if (source instanceof ArrayBuffer || ArrayBuffer.isView(source)) {
          // The host has no downloadable-font sanitizer. Never pass these bytes to GDI.
          state.status = 'loading';
          queueMicrotask(() => finish(this,null));
        } else {
          state.source = String(source).trim();
          if (!B.css('src',state.source,'font-face')) throw syntax();
        }
      } catch (e) {
        if (e.name !== 'SyntaxError') throw e;
        state.status = 'error';
        d.reject(e);
      }
    }
    get status() { return faces.get(this).status; }
    get loaded() { return faces.get(this).loaded.promise; }
    get features() { return fontInfo(this,'features'); }
    get variations() { return fontInfo(this,'variations'); }
    get palettes() { return fontInfo(this,'palettes'); }
    load() {
      const state = faces.get(this);
      if (state.status === 'unloaded') {
        state.status = 'loading';
        for (const set of state.sets) begin(set,this);
        queueMicrotask(() => finish(this,B.fontData('src',state.source)?.[0]));
      }
      return state.loaded.promise;
    }
  }
  for (const key in fields) Object.defineProperty(FontFace.prototype,key,{
    configurable:true, enumerable:true,
    get() { return faces.get(this).values[key]; },
    set(v) { updateField(this,key,v); }
  });
  for (const [alias,key] of [['ascenderOverride','ascentOverride'],['descenderOverride','descentOverride']])
    Object.defineProperty(FontFace.prototype,alias,Object.getOwnPropertyDescriptor(FontFace.prototype,key));

  class FontFaceSetLoadEvent extends Event {
    constructor(type, init) {
      if (!arguments.length) throw new TypeError('Expected event type');
      super(type,init);
      const list = Array.from(init?.fontfaces || []);
      if (list.some(f => !faces.has(f))) throw new TypeError('Expected font faces');
      Object.defineProperty(this,'fontfaces',{value:Object.freeze(list),enumerable:true});
    }
  }
  function begin(set,face) {
    const s = sets.get(set);
    if (!s.loading.size) {
      s.ready = deferred();
      queueMicrotask(() => dispatch(set,new FontFaceSetLoadEvent('loading')));
    }
    s.loading.add(face);
  }
  function done(set,face,result) {
    const s = sets.get(set);
    if (!s.loading.delete(face)) return;
    if (result) s[result].push(face);
    if (s.loading.size) return;
    const loaded = s.loaded, failed = s.error;
    s.loaded = []; s.error = [];
    s.ready.resolve(set);
    queueMicrotask(() => {
      dispatch(set,new FontFaceSetLoadEvent('loadingdone',{fontfaces:loaded}));
      if (failed.length) dispatch(set,new FontFaceSetLoadEvent('loadingerror',{fontfaces:failed}));
    });
  }
  function finish(face, actual) {
    const state = faces.get(face);
    state.actual = actual;
    state.features = state.variations = state.palettes = null;
    state.status = actual ? 'loaded' : 'error';
    if (actual) state.loaded.resolve(face);
    else state.loaded.reject(new DOMException('No supported font source was available','NetworkError'));
    for (const set of state.sets) {
      if (set === documentSet && actual && !state.rule) mark();
      done(set,face,state.status);
    }
  }
  function containsText(face,text) {
    const state = faces.get(face);
    const ranges = state.ranges ||= state.values.unicodeRange.split(',').map(part => {
      const [a,b] = part.trim().slice(2).split('-');
      return [parseInt(a.replace(/\?/g,'0'),16), parseInt(b || a.replace(/\?/g,'f'),16)];
    });
    for (const ch of text) {
      const cp = ch.codePointAt(0);
      if (ranges.some(([lo,hi]) => lo <= cp && cp <= hi)) return true;
    }
    return false;
  }
  function matching(set, font, text) {
    const query = B.fontData('font',String(font));
    if (!query) throw new DOMException('Expected a CSS font shorthand','SyntaxError');
    const all = items(set), result = new Set(), weight = +query[0];
    for (const name of query.slice(2)) {
      const candidates = [];
      let best = Infinity;
      for (const face of all) {
        const f = faces.get(face);
        if (f.family !== name.toLowerCase() || !containsText(face,text)) continue;
        const [a,b=a] = f.values.weight.toLowerCase().split(/\s+/).map(w => w === 'bold' ? 700 : +w || 400);
        const slanted = !/^(normal|auto)$/i.test(f.values.style);
        const selected = Math.max(Math.min(a,b),Math.min(Math.max(a,b),weight));
        const group = weight < 400 ? +(selected > weight) : weight > 500 ? +(selected < weight) :
          selected > 500 ? 2 : +(selected < weight);
        const distance = group*1000 + Math.abs(selected-weight) +
          (slanted === (query[1] === 'italic') ? 0 : 3000);
        if (distance < best) { candidates.length = 0; best = distance; }
        if (distance === best) candidates.push(face);
      }
      for (const face of candidates) result.add(face);
    }
    return Array.from(result);
  }
  function addFace(set,face) {
    const state = faces.get(face);
    if (!state) throw new TypeError('Expected a FontFace');
    if (state.sets.has(set)) return;
    sets.get(set).items.add(face);
    state.sets.add(set);
    if (state.status === 'loading') begin(set,face);
    if (set === documentSet && !state.rule) mark();
  }
  function removeFace(set,face) {
    const state = faces.get(face);
    if (!state || !state.sets.delete(set)) return false;
    sets.get(set).items.delete(face);
    if (state.status === 'loading') done(set,face);
    if (set === documentSet && !state.rule) mark();
    return true;
  }
  function items(set) {
    if (set === documentSet && sheets.changed) syncFontRules(set);
    return sets.get(set).items;
  }
  class FontFaceSet extends EventTarget {
    constructor(initial) {
      super();
      if (!arguments.length) throw new TypeError('Expected a sequence of fonts');
      this._inline = Object.create(null);
      sets.set(this,{items:new Set(), loading:new Set(), loaded:[], error:[], ready:{promise:Promise.resolve(this)}});
      for (const face of initial) this.add(face);
    }
    add(face) {
      if (faces.get(face)?.rule && !items(this).has(face)) throw new DOMException('CSS-connected face','InvalidModificationError');
      addFace(this,face); return this;
    }
    delete(face) { return !faces.get(face)?.rule && removeFace(this,face); }
    clear() { for (const face of items(this)) this.delete(face); }
    has(face) { return items(this).has(face); }
    get size() { return items(this).size; }
    keys() { return items(this).keys(); }
    values() { return items(this).values(); }
    entries() { return items(this).entries(); }
    [Symbol.iterator]() { return this.values(); }
    forEach(fn, target) { for (const f of items(this)) fn.call(target,f,f,this); }
    get ready() { return sets.get(this).ready.promise; }
    get status() { return sets.get(this).loading.size ? 'loading' : 'loaded'; }
    check(font,text=' ') { return matching(this,font,String(text)).every(face => face.status === 'loaded'); }
    load(font,text=' ') {
      try { return Promise.all(matching(this,font,String(text)).map(face => face.load())); }
      catch (e) { return Promise.reject(e); }
    }
  }
  for (const type of ['loading','loadingdone','loadingerror']) Object.defineProperty(FontFaceSet.prototype,'on'+type,{
    configurable:true, enumerable:true,
    get() { return this._inline[type] || null; },
    set(fn) { this._inline[type] = typeof fn === 'function' ? fn : null; }
  });

  // CSS-connected faces participate in the same set but remain owned by
  // their stylesheets. Inspect rules lazily and preserve identity on edits.
  const linked = new WeakMap();
  function syncFontRules(set) {
    sheets.changed = false;
    const found = new Set();
    function visit(rules) {
      for (const rule of rules) {
        if (rule._kind === 'font-face') {
          const map = parseStyle(rule._styleText,false), src = map.src;
          if (!map['font-family'] || !src) continue;
          let face = linked.get(rule);
          const values = {};
          for (const k in fields) values[k] = map[fields[k][0]] || fields[k][1];
          if (!face || faces.get(face).source !== src) {
            face = new FontFace(values.family,src,values);
            linked.set(rule,face);
          }
          const data = faces.get(face);
          data.values = values; data.rule = rule; data.ranges = null;
          data.family = B.fontData('font-family',values.family)[0].toLowerCase();
          found.add(face);
        } else if (rule._kind === 'layer' || (rule._kind === 'media' || rule._kind === 'supports') && rule.matches)
          visit(rule.cssRules);
      }
    }
    function collect(sheet) {
      if (sheet && !sheet.disabled && (!sheet.media.length || matchMedia(sheet.media.mediaText).matches)) visit(sheet.cssRules);
    }
    if (sheets.hasRules) {
      walk(currentDocument(),node => { if (node._hasFont || (node._tag === 'style' && /@font-face\b/i.test(inspectableStyle(node)))) collect(node.sheet); });
      adoptedSheets()?.forEach(collect);
    }
    for (const face of sets.get(set).items) if (faces.get(face).rule && !found.has(face)) removeFace(set,face);
    for (const face of found) addFace(set,face);
  }
  B.emitFontFaces = function(emitSheet) {
    if (!documentSet) return;
    for (const face of sets.get(documentSet).items) {
      const data = faces.get(face);
      if (data.rule || data.status !== 'loaded') continue;
      let css = '@font-face{src:' + data.source + ';';
      for (const k in fields) if (data.values[k] !== fields[k][1]) css += fields[k][0] + ':' + data.values[k] + ';';
      emitSheet(css + '}');
    }
  };
  return {FontFace,FontFaceSet,FontFaceSetLoadEvent,FontFaceFeatures,FontFaceVariationAxis,
    FontFacePalettes,FontFacePalette,documentFonts() { return documentSet ||= new FontFaceSet([]); }};
})
)JS"
