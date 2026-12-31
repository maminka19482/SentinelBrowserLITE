R"JS(
/* ---------- CSS rules with their own declaration grammars ---------- */
class CSSFontFaceRule extends CSSRule { get style() { return ruleStyleHost(this)._style; } }
class CSSPageRule extends CSSGroupingRule {
  get style() { return ruleStyleHost(this)._style; }
  get selectorText() { return this._prelude; }
  set selectorText(s) { replacePrelude(this, s); }
}
class CSSMarginRule extends CSSRule {
  get name() { return this._prelude; }
  get selectorText() { return '@' + this.name; }
  get style() { return ruleStyleHost(this)._style; }
}
class CSSNamespaceRule extends CSSRule {
  get prefix() { return this._meta[0]; }
  get namespaceURI() { return this._meta[1]; }
}
class CSSContainerRule extends CSSConditionRule {
  get containerName() { return this._meta[0]; }
  get containerQuery() { return this._meta[1]; }
}
class CSSScopeRule extends CSSGroupingRule {
  get start() { return this._meta[0] || null; }
  get end() { return this._meta[1] || null; }
}
class CSSStartingStyleRule extends CSSGroupingRule {
  addRule(selector, style, index) {
    return this.insertRule(String(selector) + ' { ' + String(style || '') + ' }', index ?? this.cssRules.length);
  }
}
class CSSWhenRule extends CSSConditionRule {}
class CSSElseRule extends CSSConditionRule {}
class CSSPositionTryRule extends CSSRule {
  get name() { return this._prelude; }
  get style() { return ruleStyleHost(this)._style; }
}
class CSSViewTransitionRule extends CSSRule {
  get navigation() { return this._data.navigation || 'auto'; }
  get types() { var v = this._data.types; return !v || v === 'none' ? [] : v.split(/\s+/); }
}
class CSSPropertyRule extends CSSRule {
  get name() { return this._meta[0]; }
  get syntax() { return this._meta[1]; }
  get inherits() { return this._meta[2]; }
  get initialValue() { return this._meta[3]; }
}
class CSSCounterStyleRule extends CSSRule {
  get name() { return this._prelude; }
  set name(v) { replacePrelude(this, v); }
}
for (let key of ['system', 'symbols', 'additiveSymbols', 'negative', 'prefix', 'suffix', 'range', 'pad', 'speakAs', 'fallback']) {
  let name = kebabCase(key);
  Object.defineProperty(CSSCounterStyleRule.prototype, key, {
    get() { return this._data[name] || ''; },
    set(v) {
      v = String(v).trim();
      if (!B.css(name, v, this._kind)) return;
      var data = Object.assign(Object.create(null), this._data);
      data[name] = v;
      replaceField(this, 'styleText', styleText(data));
    }
  });
}
class CSSFontPaletteValuesRule extends CSSRule {
  get name() { return this._prelude; }
  get fontFamily() { return this._data['font-family'] || ''; }
  get basePalette() { return this._data['base-palette'] || ''; }
  get overrideColors() { return this._data['override-colors'] || ''; }
}
class CSSFontFeatureValuesRule extends CSSRule {
  get fontFamily() { return this._prelude; }
  set fontFamily(v) { replacePrelude(this, v); }
  get fontDisplay() { return this._data['font-display'] || ''; }
}
// Keep map views live across edits without allocating a Map for each unused feature type.
class CSSFontFeatureValuesMap {
  constructor(rule, kind) { this._rule = rule; this._kind = kind; }
  _map() {
    var m = new Map();
    for (var r of this._rule._rules) if (r._prelude === this._kind)
      for (var k in r._data) m.set(k, r._data[k].split(/\s+/).map(Number));
    return m;
  }
  get size() { return this._map().size; }
  get(k) { return this._map().get(String(k)); }
  has(k) { return this._map().has(String(k)); }
  keys() { return this._map().keys(); }
  values() { return this._map().values(); }
  entries() { return this._map().entries(); }
  [Symbol.iterator]() { return this.entries(); }
  forEach(fn, self) { this._map().forEach((v, k) => fn.call(self, v, k, this)); }
  _write(m) {
    var rule = this._rule, kind = this._kind;
    applyChange(rule._rootSheet, function (list) {
      var d = atPath(list, getPath(rule._rootSheet._rules, rule));
      d.children = d.children.filter(r => r.head !== kind);
      if (m.size) {
        var data = Object.create(null);
        m.forEach((v, k) => { data[k] = v.join(' '); });
        d.children.push({_kind:'feature', head:kind, styleText:styleText(data)});
      }
      return true;
    });
  }
  set(k, v) {
    k = String(k);
    v = typeof v === 'number' ? [v] : Array.from(v, Number);
    if (!B.css(k, v.join(' '), this._kind)) throw new TypeError('Invalid font feature');
    this._write(this._map().set(k, v));
    return this;
  }
  clear() { if (this.size) this._write(new Map()); }
  delete(k) { var m = this._map(); if (!m.delete(String(k))) return false; this._write(m); return true; }
}
for (let key of ['annotation', 'ornaments', 'stylistic', 'swash', 'characterVariant', 'styleset']) {
  Object.defineProperty(CSSFontFeatureValuesRule.prototype, key, {
    get() { return this['_' + key] ||= new CSSFontFeatureValuesMap(this, kebabCase(key)); }
  });
}
function keyList(text) {
  return text.toLowerCase().split(',').map(function (s) {
    s = s.trim().replace(/\s+/g, ' ');
    if (s === 'from') return '0%';
    if (s === 'to') return '100%';
    return s.replace(/[-+]?(?:\d*\.)?\d+(?=%$)/, n => Number(n));
  }).join(', ');
}
class CSSKeyframeRule extends CSSRule {
  get style() { return ruleStyleHost(this)._style; }
  get keyText() { return keyList(this._prelude); }
  set keyText(v) { replacePrelude(this, v); }
}
class CSSKeyframesRule extends CSSRule {
  get name() { return this._meta[0]; }
  set name(v) { replacePrelude(this, v); }
  get cssRules() { return this._list ||= makeRuleList(() => this._rules); }
  get length() { return this._rules.length; }
  appendRule(text) {
    text = String(text);
    var frames = descriptorFromText(text, false, 3);
    if (frames && frames.length === 1 && representable(text, frames)) insertInto(this, text, this.length);
  }
  findRule(key) {
    key = keyList(String(key));
    for (var i = this.length - 1; i >= 0; --i) if (this._rules[i].keyText === key) return this._rules[i];
    return null;
  }
  deleteRule(key) { var rule = this.findRule(key); if (rule) deleteFrom(this, this._rules.indexOf(rule)); }
}
function replacePrelude(rule, value) {
  var text = String(value).trim();
  if (/[{};]/.test(text)) throw new Error('CSSOM: invalid prelude');
  replaceField(rule, 'head', text);
}
Object.assign(g, { CSSFontFaceRule, CSSPageRule, CSSMarginRule, CSSNamespaceRule, CSSContainerRule,
  CSSScopeRule, CSSStartingStyleRule, CSSViewTransitionRule, CSSPropertyRule, CSSCounterStyleRule,
  CSSFontPaletteValuesRule, CSSFontFeatureValuesRule, CSSFontFeatureValuesMap, CSSKeyframesRule,
  CSSKeyframeRule, CSSPositionTryRule, CSSWhenRule, CSSElseRule });
Object.assign(ruleTypes, { 'font-face':5, page:6, keyframes:7, keyframe:8, margin:9, namespace:10,
  'counter-style':11, 'font-feature-values':14 });
Object.assign(ruleClasses, { 'font-face':CSSFontFaceRule, page:CSSPageRule, margin:CSSMarginRule,
  namespace:CSSNamespaceRule, container:CSSContainerRule, scope:CSSScopeRule, 'starting-style':CSSStartingStyleRule,
  'view-transition':CSSViewTransitionRule, property:CSSPropertyRule, 'counter-style':CSSCounterStyleRule,
  'font-palette-values':CSSFontPaletteValuesRule, 'font-feature-values':CSSFontFeatureValuesRule,
  feature:CSSRule, keyframes:CSSKeyframesRule, keyframe:CSSKeyframeRule, 'position-try':CSSPositionTryRule,
  when:CSSWhenRule, else:CSSElseRule });
var registeredProperties, constructedSheets, adopted, adoptedView, activeRegistrations;
function registerProperty(def) {
  if (!def || typeof def !== 'object' || def.name === undefined || def.inherits === undefined)
    throw new TypeError('Property name and inheritance required');
  var name = String(def.name), syntax = def.syntax === undefined ? '*' : String(def.syntax), inherits = !!def.inherits;
  var initialValue = def.initialValue === undefined ? null : String(def.initialValue).trim();
  if (registeredProperties && registeredProperties.has(name)) throw new Error('Property already registered');
  if (!/^--[\w\u0080-\uffff-]+$/.test(name) || name.length > 128 || /[\0\r\n\f]/.test(syntax) ||
      (initialValue !== null && !B.css(name, initialValue))) throw new SyntaxError('Invalid property definition');
  var text = '@property ' + name + ' { syntax: "' + syntax.replace(/["\\]/g, '\\$&') + '"; inherits: ' + inherits +
    (initialValue === null ? '' : '; initial-value: ' + initialValue) + ' }';
  var raw = B.cssList(text, true);
  if (!raw || raw[0] !== 'property') throw new SyntaxError('Invalid property definition');
  (registeredProperties ||= new Map()).set(name, { syntax, inherits, initialValue, text });
  mark();
}
function propertyRegistrations() {
  // A document mutation or viewport change can invalidate both rule order and media conditions.
  if (activeRegistrations) return activeRegistrations;
  var map = new Map();
  function visit(rules) {
    for (var r of rules) {
      if (r._kind === 'property') map.set(r.name, r);
      else if (r._kind === 'layer' || ((r._kind === 'media' || r._kind === 'supports') && r.matches)) visit(r.cssRules);
    }
  }
  function collect(sheet) {
    if (sheet && !sheet.disabled && (!sheet.media.length || matchMedia(sheet.media.mediaText).matches)) visit(sheet.cssRules);
  }
  if (doc) walk(doc, function (n) {
    if (n._hasProperty || (n._tag === 'style' && /@property\b/i.test(inspectableStyle(n)))) collect(n.sheet);
  });
  if (adopted) adopted.forEach(collect);
  // Script registrations have priority over all registrations from stylesheets.
  if (registeredProperties) registeredProperties.forEach((def, name) => map.set(name, def));
  return activeRegistrations = map;
}
function markAdopted(sheet) {
  if (adopted && adopted.includes(sheet)) { B.motionSheetChanged(sheet._text); mark(); }
}
function checkSheet(s) {
  if (!constructedSheets || !constructedSheets.has(s)) throw new TypeError('Expected a constructed stylesheet');
  return s;
}
function adoptedStyleSheets() {
  if (!adoptedView) {
    adopted = [];
    function validate(t, k, v) {
      if (k === 'length') {
        if (v > t.length) throw new RangeError('Invalid stylesheet index');
      } else if (typeof k === 'string' && /^(0|[1-9]\d*)$/.test(k)) {
        if (+k > t.length) throw new RangeError('Invalid stylesheet index');
        checkSheet(v);
      }
    }
    adoptedView = new Proxy(adopted, {
      get(t, k) {
        if (k === 'push' || k === 'unshift' || k === 'splice') return function (...args) {
          for (var i = k === 'splice' ? 2 : 0; i < args.length; i++) checkSheet(args[i]);
          var result = Array.prototype[k].apply(t, args);
          B.adoptedMotionChanged();
          mark();
          return result;
        };
        return t[k];
      },
      set(t, k, v) {
        validate(t, k, v);
        t[k] = v;
        B.adoptedMotionChanged();
        mark();
        return true;
      },
      defineProperty(t, k, desc) {
        if ('get' in desc || 'set' in desc || desc.writable === false || desc.configurable === false ||
            (!(k in t) && (!desc.writable || !desc.configurable))) return false;
        validate(t, k, 'value' in desc ? desc.value : t[k]);
        if (!Reflect.defineProperty(t, k, desc)) return false;
        B.adoptedMotionChanged();
        mark();
        return true;
      },
      deleteProperty(t, k) {
        if (typeof k === 'string' && /^(0|[1-9]\d*)$/.test(k) && +k < t.length) {
          if (+k !== t.length - 1) return false;
          t.pop();
        } else if (!Reflect.deleteProperty(t, k)) return false;
        B.adoptedMotionChanged();
        mark();
        return true;
      }
    });
  }
  return adoptedView;
}
function adoptStyleSheets(value) {
  var next = Array.from(value, checkSheet);
  adoptedStyleSheets();
  adopted.length = 0;
  for (var s of next) adopted.push(s);
  B.adoptedMotionChanged();
  mark();
}
function emitAdoptedStyles(write) {
  function emitSheet(text, media) {
    // CSS strings can contain literal end tags. Escape the less-than sign for
    // the HTML raw-text parser while keeping its value in the CSS tokenizer.
    write('<style' + (media ? ' media="' + escAttr(media) + '"' : '') + '>' +
          text.replace(/<(?=\/style\b)/ig, '\\3c ') + '</style>');
  }
  if (adopted) adopted.forEach(function (sheet) {
    if (!sheet.disabled && sheet._text && sheet._text.length <= 1024) emitSheet(sheet._text, sheet.media.mediaText);
  });
  if (registeredProperties) registeredProperties.forEach(def => emitSheet(def.text));
  B.emitFontFaces(emitSheet);
}

/* ---------- script-created CSS events ---------- */
function cssEventOptions(init) {
  return { bubbles:!!init?.bubbles, cancelable:!!init?.cancelable, composed:!!init?.composed };
}
function timedEvent(event, init) {
  var elapsed = Number(init?.elapsedTime ?? 0);
  if (!Number.isFinite(elapsed)) throw new TypeError('Expected a finite elapsed time');
  Object.defineProperties(event, {
    elapsedTime: { value:elapsed, enumerable:true },
    pseudoElement: { value:String(init?.pseudoElement ?? ''), enumerable:true }
  });
}
class AnimationEvent extends Ev {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type, cssEventOptions(init));
    timedEvent(this, init);
    Object.defineProperty(this, 'animationName', { value:String(init?.animationName ?? ''), enumerable:true });
  }
}
class TransitionEvent extends Ev {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type, cssEventOptions(init));
    timedEvent(this, init);
    Object.defineProperty(this, 'propertyName', { value:String(init?.propertyName ?? ''), enumerable:true });
  }
}
class ContentVisibilityAutoStateChangeEvent extends Ev {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type, cssEventOptions(init));
    Object.defineProperty(this, 'skipped', { value:!!init?.skipped, enumerable:true });
  }
}
class SnapEvent extends Ev {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type, cssEventOptions(init));
    for (var key of ['snapTargetBlock', 'snapTargetInline']) {
      var node = init?.[key] ?? null;
      if (node !== null && !(node instanceof Node)) throw new TypeError('Expected a node');
      Object.defineProperty(this, key, { value:node, enumerable:true });
    }
  }
}
Object.assign(g, { AnimationEvent, TransitionEvent, ContentVisibilityAutoStateChangeEvent, SnapEvent });
)JS"
