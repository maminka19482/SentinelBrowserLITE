R"JS(
(function (B, cssName, parseStyle, computedValue, styleOf, DOMRect, relativeUnits) {
  'use strict';
  var U = Object.create(null);
  function add(unit, type, factor) { U[unit] = { type: type, factor: factor }; }
  add('number', 'number', 1);
  add('percent', 'percent', 1);
  relativeUnits.forEach(function (u) { add(u, 'length', null); });
  add('px', 'length', 1);
  add('cm', 'length', 96 / 2.54);
  add('mm', 'length', 96 / 25.4);
  add('Q', 'length', 96 / 101.6);
  add('in', 'length', 96);
  add('pt', 'length', 96 / 72);
  add('pc', 'length', 16);
  add('deg', 'angle', 1);
  add('grad', 'angle', 0.9);
  add('rad', 'angle', 180 / Math.PI);
  add('turn', 'angle', 360);
  add('s', 'time', 1);
  add('ms', 'time', 0.001);
  add('hz', 'frequency', 1);
  add('kHz', 'frequency', 1000);
  add('dppx', 'resolution', 1);
  add('dpi', 'resolution', 1 / 96);
  add('dpcm', 'resolution', 2.54 / 96);
  add('fr', 'flex', 1);
  function canonUnit(u) {
    var s = String(u == null ? '' : u).toLowerCase();
    if (s === 'q') return 'Q';
    if (s === 'khz') return 'kHz';
    return U[s] ? s : null;
  }
  function unitCss(u) { return u === 'hz' ? 'Hz' : u; }

  class CSSStyleValue {
    constructor() { if (new.target === CSSStyleValue) throw new TypeError('Illegal constructor'); }
    static parseAll(property, text) {
      var k = cssName(String(property)), s = String(text == null ? '' : text).trim();
      if (!s || s.length > 1024 || !B.css(k, s)) throw new TypeError('CSSStyleValue: invalid value');
      return typedValuesFromText(s, k);
    }
    static parse(property, text) {
      var all = CSSStyleValue.parseAll(property, text);
      return all.length ? all[0] : undefined;
    }
    toString() { return ''; }
  }
  // Use dimensional exponents for type checks. Unit conversion is separate so
  // deferred expressions such as em + px remain usable in a declaration.
  const canonical = {length: 'px', angle: 'deg', time: 's', frequency: 'hz',
                     resolution: 'dppx', flex: 'fr', percent: 'percent', number: 'number'};
  function numeric(x) {
    if (x instanceof CSSNumericValue) return x;
    if (typeof x === 'number') return new CSSUnitValue(x, 'number');
    throw new TypeError('Expected a CSS numeric value');
  }
  function power(map, key, exp) {
    if (key === 'number') return;
    const n = (map[key] || 0) + exp;
    if (n) map[key] = n;
    else delete map[key];
  }
  function samePowers(a, b) {
    return Object.keys(a).length === Object.keys(b).length && Object.keys(a).every(k => a[k] === b[k]);
  }
  function withHint(type, hint) {
    if (!hint) return type;
    if (type.percentHint && type.percentHint !== hint) throw new TypeError('Conflicting percentage hints');
    if (type.percent) {
      power(type, hint, type.percent);
      delete type.percent;
    }
    type.percentHint = hint;
    return type;
  }
  function combine(a, b, product) {
    const hint = a.percentHint || b.percentHint;
    withHint(a, hint);
    withHint(b, hint);
    if (product) {
      for (const k in b) if (k !== 'percentHint') power(a, k, b[k]);
    } else if (!samePowers(a, b)) {
      if (!hint && (a.percent || b.percent)) {
        for (const k in canonical) {
          if (k === 'percent' || k === 'number') continue;
          const t = withHint({...a}, k);
          if (samePowers(t, withHint({...b}, k))) return t;
        }
      }
      throw new TypeError('Incompatible CSS dimensions');
    }
    return a;
  }
  function combineLikeTerms(terms) {
    const out = [];
    for (const t of terms) {
      const like = out.find(u => samePowers(u.units, t.units));
      if (like) like.value += t.value;
      else out.push(t);
    }
    return out;
  }
  function unitTerm(term) {
    const keys = Object.keys(term.units);
    if (keys.length && (keys.length !== 1 || term.units[keys[0]] !== 1))
      throw new TypeError('Compound dimension');
    return new CSSUnitValue(term.value, keys[0] || 'number');
  }
  function asSum(x) {
    if (x instanceof CSSUnitValue) {
      const u = U[x.unit], units = {};
      power(units, u.factor === null ? x.unit : canonical[u.type], 1);
      return [{value: x.value * (u.factor ?? 1), units}];
    }
    const children = x._args.map(asSum);
    if (x.operator === 'sum') return combineLikeTerms(children.flat());
    if (x.operator === 'negate') return children[0].map(t => ({value: -t.value, units: t.units}));
    if (x.operator === 'invert') {
      const [t] = children[0];
      if (children[0].length !== 1 || !t.value) throw new RangeError('Cannot invert CSS expression');
      for (const k in t.units) t.units[k] *= -1;
      t.value = 1 / t.value;
      return [t];
    }
    if (x.operator === 'product') {
      return children.reduce((a, b) => {
        // Bound distribution independently of the parser's node limit.
        if (a.length * b.length > 256) throw new RangeError('CSS expression too large');
        const terms = [];
        for (const l of a) for (const r of b) {
          const units = {...l.units};
          for (const k in r.units) power(units, k, r.units[k]);
          terms.push({units, value: l.value * r.value});
        }
        return combineLikeTerms(terms);
      });
    }
    const units = children[0][0].units;
    if (!children.every(c => c.length === 1 && samePowers(c[0].units, units)))
      throw new TypeError('Cannot compare context-dependent CSS values');
    const values = children.map(c => c[0].value);
    const value = x.operator === 'clamp' ? Math.max(values[0], Math.min(values[1], values[2])) :
      x.operator === 'min' ? Math.min(...values) : Math.max(...values);
    return [{value, units}];
  }
  function groupValues(items, op) {
    if (items.length === 1) return items[0];
    if (items.every(v => v instanceof CSSUnitValue)) {
      const units = items.filter(v => v.unit !== 'number');
      if (op === 'product' && units.length <= 1)
        return new CSSUnitValue(items.reduce((acc, v) => acc * v.value, 1), units[0]?.unit || 'number');
      if (op !== 'product' && items.every(v => v.unit === items[0].unit)) {
        const values = items.map(v => v.value);
        const value = op === 'sum' ? values.reduce((a, b) => a + b) :
          op === 'min' ? Math.min(...values) : Math.max(...values);
        return new CSSUnitValue(value, items[0].unit);
      }
    }
    const ctor = {sum: CSSMathSum, product: CSSMathProduct, min: CSSMathMin, max: CSSMathMax}[op];
    return new ctor(...items);
  }
  class CSSNumericValue extends CSSStyleValue {
    constructor() { super(); if (new.target === CSSNumericValue) throw new TypeError('Illegal constructor'); }
    static parse(text) { return parseNumeric(String(text)); }
    type() { return {...this._type}; }
    add(...values) { return groupValues([this, ...values.map(numeric)], 'sum'); }
    sub(...values) {
      return groupValues([this, ...values.map(numeric).map(x => x instanceof CSSUnitValue ?
        new CSSUnitValue(-x.value, x.unit) : new CSSMathNegate(x))], 'sum');
    }
    mul(...values) { return groupValues([this, ...values.map(numeric)], 'product'); }
    div(...values) {
      return groupValues([this, ...values.map(numeric).map(x => {
        if (x instanceof CSSUnitValue && x.unit === 'number') {
          if (!x.value) throw new RangeError('Division by zero');
          return new CSSUnitValue(1 / x.value, 'number');
        }
        return new CSSMathInvert(x);
      })], 'product');
    }
    min(...values) { return groupValues([this, ...values.map(numeric)], 'min'); }
    max(...values) { return groupValues([this, ...values.map(numeric)], 'max'); }
    equals(...values) {
      return values.map(numeric).every(v => this instanceof CSSUnitValue ?
        v instanceof CSSUnitValue && this.unit === v.unit && this.value === v.value :
        this.operator === v.operator && this._args.length === v._args.length &&
        this._args.every((x, i) => x.equals(v._args[i])));
    }
    to(unit) {
      const sum = asSum(this);
      if (sum.length !== 1) throw new TypeError('Cannot reduce to one CSS unit');
      return unitTerm(sum[0]).to(unit);
    }
    toSum(...units) {
      const terms = asSum(this).map(unitTerm);
      if (!units.length) return new CSSMathSum(...terms.sort((a, b) => a.unit.localeCompare(b.unit)));
      const values = units.map(u => new CSSUnitValue(0, u));
      for (const t of terms) {
        const target = values.find(v => v.unit === t.unit || (U[v.unit].type === U[t.unit].type &&
            U[v.unit].factor !== null && U[t.unit].factor !== null));
        if (!target) throw new TypeError('No compatible CSS unit');
        target.value += t.to(target.unit).value;
      }
      return new CSSMathSum(...values);
    }
  }
  class CSSUnitValue extends CSSNumericValue {
    constructor(value, unit) {
      super();
      var n = Number(value), u = canonUnit(unit);
      if (!isFinite(n)) throw new TypeError('CSSUnitValue: invalid value');
      if (!u) throw new TypeError('CSSUnitValue: invalid unit');
      this._value = n;
      this._unit = u;
    }
    get value() { return this._value; }
    set value(v) {
      var n = Number(v);
      if (!isFinite(n)) throw new TypeError('CSSUnitValue: invalid value');
      this._value = n;
    }
    get unit() { return this._unit; }
    type() { const t = U[this.unit].type; return t === 'number' ? {} : {[t]: 1}; }
    to(unit) {
      var u = canonUnit(unit), mine = U[this._unit], target = U[u];
      if (!target) throw new TypeError('CSSUnitValue: invalid unit');
      if (u === this._unit) return new CSSUnitValue(this._value, u);
      if (!mine || mine.type !== target.type || mine.factor === null || target.factor === null)
        throw new TypeError('CSSUnitValue: incompatible units');
      return new CSSUnitValue(this._value * mine.factor / target.factor, u);
    }
    toString() {
      if (this._unit === 'number') return String(this._value);
      if (this._unit === 'percent') return String(this._value) + '%';
      return String(this._value) + unitCss(this._unit);
    }
  }
  class CSSNumericArray {
    constructor() { throw new TypeError('Illegal constructor'); }
    [Symbol.iterator]() { return Array.prototype.values.call(this); }
  }
  class CSSMathValue extends CSSNumericValue {
    constructor(op, args) {
      super();
      if (new.target === CSSMathValue) throw new TypeError('Illegal constructor');
      const values = args.map(numeric);
      if (!values.length) throw new SyntaxError('Expected one or more CSS values');
      const cost = values.reduce((n, v) => n + (v._cost || 1), 1);
      const depth = 1 + Math.max(...values.map(v => v._depth || 0));
      if (cost > 256 || depth > 32) throw new RangeError('CSS expression too large');
      const type = values.map(v => v.type()).reduce((a, b) => combine(a, b, op === 'product'));
      if (op === 'invert') for (const k in type) if (k !== 'percentHint') type[k] *= -1;
      Object.defineProperties(this, {
        operator: {value: op}, _type: {value: Object.freeze(type)}, _args: {value: Object.freeze(values)},
        _cost: {value: cost}, _depth: {value: depth}
      });
    }
    toString() {
      const op = this.operator, a = this._args;
      if (op === 'min' || op === 'max' || op === 'clamp') return op + '(' + a.join(', ') + ')';
      if (op === 'negate') return 'calc(-1 * ' + a[0] + ')';
      if (op === 'invert') return 'calc(1 / ' + a[0] + ')';
      const invert = op === 'sum' ? 'negate' : 'invert';
      return 'calc(' + a.map((x, i) => {
        if (!i) return String(x);
        if (x.operator === invert) return (op === 'sum' ? ' - ' : ' / ') + x.value;
        return (op === 'sum' ? ' + ' : ' * ') + x;
      }).join('') + ')';
    }
  }
  class NumericList extends CSSMathValue {
    constructor(op, args) {
      super(op, args);
      const values = Object.assign(Object.create(CSSNumericArray.prototype), this._args);
      Object.defineProperty(values, 'length', {value: this._args.length});
)JS"
R"JS(      Object.defineProperty(this, 'values', {value: Object.freeze(values)});
    }
  }
  class CSSMathSum extends NumericList { constructor(...xs) { super('sum', xs); } }
  class CSSMathProduct extends NumericList { constructor(...xs) { super('product', xs); } }
  class CSSMathMin extends NumericList { constructor(...xs) { super('min', xs); } }
  class CSSMathMax extends NumericList { constructor(...xs) { super('max', xs); } }
  class CSSMathNegate extends CSSMathValue {
    constructor(x) { super('negate', [x]); }
    get value() { return this._args[0]; }
  }
  class CSSMathInvert extends CSSMathValue {
    constructor(x) { super('invert', [x]); }
    get value() { return this._args[0]; }
  }
  class CSSMathClamp extends CSSMathValue {
    constructor(lower, value, upper) { super('clamp', [lower, value, upper]); }
    get lower() { return this._args[0]; }
    get value() { return this._args[1]; }
    get upper() { return this._args[2]; }
  }

  // Reify arithmetic into manipulable objects. Declarations still go through
  // the renderer parser before assignment. No script text is evaluated.
  function parseNumeric(s) {
    let i = 0, budget = 256;
    function fail() { throw new SyntaxError('Invalid CSS numeric expression'); }
    if (s.length > 1024) fail();
    function spaces() { while (i < s.length && /\s/.test(s[i])) ++i; }
    function atom(depth) {
      if (depth > 16 || --budget < 0) fail();
      spaces();
      const n = /^[+-]?(?:\d*\.\d+|\d+)(?:[eE][+-]?\d+)?(%|[a-zA-Z]+)?/.exec(s.slice(i));
      if (n) {
        i += n[0].length;
        const unit = n[1] || '';
        if (/^(number|percent)$/i.test(unit)) fail();
        return new CSSUnitValue(parseFloat(n[0]), unit === '%' ? 'percent' : unit || 'number');
      }
      const fn = /^(calc|min|max|clamp)?\(/i.exec(s.slice(i));
      if (!fn || (!depth && !fn[1])) fail();
      i += fn[0].length;
      const name = (fn[1] || '').toLowerCase();
      const args = [];
      for (;;) {
        args.push(sum(depth + 1));
        spaces();
        if (s[i] !== ',') break;
        ++i;
      }
      if (s[i++] !== ')') fail();
      if (name === 'max') return new CSSMathMax(...args);
      if (name === 'min') return new CSSMathMin(...args);
      if (name === 'clamp' && args.length === 3) return new CSSMathClamp(...args);
      if (name === 'clamp' || args.length !== 1) fail();
      return name && args[0] instanceof CSSUnitValue ? new CSSMathSum(...args) : args[0];
    }
    function product(depth) {
      const terms = [atom(depth)];
      for (;;) {
        spaces();
        if (s[i] !== '*' && s[i] !== '/') break;
        const divide = s[i++] === '/', term = atom(depth);
        terms.push(divide ? new CSSMathInvert(term) : term);
      }
      return terms.length === 1 ? terms[0] : new CSSMathProduct(...terms);
    }
    function sum(depth) {
      const terms = [product(depth)];
      while (s[i] === '+' || s[i] === '-') {
        if (!/\s/.test(s[i - 1]) || !/\s/.test(s[i + 1])) fail();
        const subtract = s[i++] === '-', term = product(depth);
        terms.push(subtract ? new CSSMathNegate(term) : term);
      }
      return terms.length === 1 ? terms[0] : new CSSMathSum(...terms);
    }
    const value = atom(0);
    spaces();
    if (i !== s.length) fail();
    return value;
  }
  class CSSKeywordValue extends CSSStyleValue {
    constructor(value) {
      super();
      if (typeof value !== 'string') throw new TypeError('CSSKeywordValue: keyword must be a string');
      var v = value.trim();
      if (!/^-?[A-Za-z_][A-Za-z0-9_\-]*$/.test(v)) throw new TypeError('CSSKeywordValue: invalid keyword');
      this._value = v.toLowerCase();
    }
    get value() { return this._value; }
    set value(v) {
      if (typeof v !== 'string' || !/^-?[A-Za-z_][A-Za-z0-9_\-]*$/.test(v.trim()))
        throw new TypeError('CSSKeywordValue: invalid keyword');
      this._value = v.trim().toLowerCase();
    }
    toString() { return this._value; }
  }
  class CSSUnparsedValue extends CSSStyleValue {
    constructor(tokens) {
      super();
      if (!Array.isArray(tokens) || tokens.length > 1024 ||
          !tokens.every(t => typeof t === 'string' || t instanceof CSSVariableReferenceValue))
        throw new TypeError('Expected CSS strings or variable references');
      this._tokens = Object.freeze(tokens.slice());
      Object.defineProperty(this, 'length', { value: this._tokens.length, enumerable: true });
      for (var i = 0; i < this._tokens.length; ++i)
        Object.defineProperty(this, i, {
          get: (function (n) { return function () { return this._tokens[n]; }; })(i), enumerable: true
        });
    }
    item(i) { return this._tokens[i >>> 0]; }
    *entries() { for (var i = 0; i < this._tokens.length; ++i) yield [i, this._tokens[i]]; }
    *keys() { for (var i = 0; i < this._tokens.length; ++i) yield i; }
    *values() { for (var i = 0; i < this._tokens.length; ++i) yield this._tokens[i]; }
    [Symbol.iterator]() { return this.values(); }
    forEach(fn, self) {
      var list = this;
      this._tokens.forEach(function (v, i) { fn.call(self, v, i, list); });
    }
    toString() { return this._tokens.join(''); }
  }
  class CSSVariableReferenceValue {
    constructor(name, fallback = null) {
      this.variable = name;
      if (fallback !== null && !(fallback instanceof CSSUnparsedValue)) throw new TypeError('Invalid CSS fallback');
      Object.defineProperty(this, 'fallback', {value: fallback});
    }
    get variable() { return this._name; }
    set variable(name) {
      const s = String(name);
      if (!/^--[\w-]+$/.test(s)) throw new TypeError('Invalid custom property name');
      this._name = s;
    }
    toString() { return 'var(' + this.variable + (this.fallback ? ', ' + this.fallback : '') + ')'; }
  }
  // Scan only top-level separators. Quoted commas and nested functions
  // belong to the current value, including a variable's fallback list.
  function splitList(s, separator) {
    let quote = '', depth = 0, start = 0;
    const parts = [];
    for (let i = 0; i < s.length; ++i) {
      const c = s[i];
      if (c === '\\') { ++i; continue; }
      if (quote) { if (c === quote) quote = ''; continue; }
      if (c === '"' || c === "'") quote = c;
      else if (c === '(') ++depth;
      else if (c === ')') --depth;
      else if (!depth && separator.test(c)) {
        if (i > start) parts.push(s.slice(start, i).trim());
        start = i + 1;
      }
    }
    if (start < s.length) parts.push(s.slice(start).trim());
    return parts;
  }
  function unparsed(s, depth = 0) {
    if (depth > 16) throw new RangeError('Variable nesting limit');
    const parts = [];
    let start = 0, quote = '';
    for (let i = 0; i < s.length; ++i) {
      const c = s[i];
      if (c === '\\') { ++i; continue; }
      if (quote) { if (c === quote) quote = ''; continue; }
      if (c === '"' || c === "'") { quote = c; continue; }
      if (s.slice(i, i + 4).toLowerCase() !== 'var(' || (i && /[\w-]/.test(s[i - 1]))) continue;
      let j = i + 4, level = 1, comma = -1;
      for (; j < s.length; ++j) {
        const ch = s[j];
        if (ch === '\\') { ++j; continue; }
        if (quote) { if (ch === quote) quote = ''; continue; }
        if (ch === '"' || ch === "'") quote = ch;
        else if (ch === '(') ++level;
        else if (ch === ')' && --level === 0) break;
        else if (ch === ',' && level === 1 && comma < 0) comma = j;
      }
      const name = s.slice(i + 4, comma < 0 ? j : comma).trim();
      if (level || !/^--[\w-]+$/.test(name)) continue;
      if (i > start) parts.push(s.slice(start, i));
      parts.push(new CSSVariableReferenceValue(name, comma < 0 ? null : unparsed(s.slice(comma + 1, j).trim(), depth + 1)));
      start = j + 1;
      i = j;
    }
    if (start < s.length) parts.push(s.slice(start));
    return new CSSUnparsedValue(parts);
  }
  class CSSImageValue extends CSSStyleValue {
    constructor() { throw new TypeError('Illegal constructor'); }
    toString() { return this._text; }
  }

  // Validate assignments and constructor arguments the same way. Numeric
  // expressions retain their original units until a concrete value is needed.
  function attributes(ctor, fields) {
    for (const [key, convert] of Object.entries(fields)) {
      Object.defineProperty(ctor.prototype, key, {
        enumerable: true, configurable: true,
        get() { return this['_value_' + key]; },
        set(value) { this['_value_' + key] = convert(value); }
      });
    }
  }
  function dimension(x, ...types) {
    const v = numeric(x), t = v.type();
    if (types.some(type => type === 'number' ? !Object.keys(t).length :
        t[type] === 1 && Object.keys(t).length === (t.percentHint ? 2 : 1))) return v;
    throw new TypeError('Incompatible CSS unit');
  }
  function colorChannel(convert) {
    return v => {
      if (v instanceof CSSKeywordValue || typeof v === 'string') {
        if (String(v).toLowerCase() !== 'none') throw new TypeError('Invalid color keyword');
        return v instanceof CSSKeywordValue ? v : new CSSKeywordValue('none');
      }
      if (v instanceof CSSMathValue && v.type().percentHint)
        throw new TypeError('A color channel cannot mix percentages with dimensions');
      return convert(v);
    };
  }
  // A bare JS fraction can initialize CSSColorPercent. A typed argument
  // must already have percentage dimensions. Hue values follow the same
  // rule for angles, with plain numbers expressed in degrees.
  const colorNumber = colorChannel(v => dimension(v, 'number', 'percent'));
  const colorPercent = colorChannel(v => typeof v === 'number' ?
    new CSSUnitValue(v * 100, 'percent') : dimension(v, 'percent'));
  const colorHue = colorChannel(v => typeof v === 'number' ?
    new CSSUnitValue(v, 'deg') : dimension(v, 'angle'));
  function colorComponent(value) {
    // Color channels have no layout-dependent units. Reduce math only at
    // serialization so edits to the original expression remain visible.
    if (!(value instanceof CSSMathValue)) return value;
    const type = value.type();
    return value.to(type.angle ? 'deg' : type.percent ? 'percent' : 'number');
  }
  class CSSColorValue extends CSSStyleValue {
    constructor(alpha = 1) {
      super();
      if (new.target === CSSColorValue) throw new TypeError('Illegal constructor');
      this.alpha = alpha;
    }
    static parse(text) {
      const s = String(text).trim();
      if (!s || s.length > 1024 || !B.css('color', s)) throw new SyntaxError('Invalid CSS color');
      const color = parseColor(s);
      if (!color) throw new SyntaxError('Expected a CSS color');
      return color;
    }
    _serialize(name, values) {
      const alpha = colorComponent(this.alpha);
      return name + '(' + values.map(colorComponent).join(' ') +
        (alpha.unit === 'percent' && alpha.value === 100 ? '' : ' / ' + alpha) + ')';
    }
  }
  attributes(CSSColorValue, {alpha: colorPercent});
  class CSSRGB extends CSSColorValue {
    constructor(r, g, b, alpha) { super(alpha); this.r = r; this.g = g; this.b = b; }
    toString() { return this._serialize('rgb', [this.r, this.g, this.b]); }
  }
  attributes(CSSRGB, {r: colorNumber, g: colorNumber, b: colorNumber});
  class CSSHSL extends CSSColorValue {
    constructor(h, s, l, alpha) { super(alpha); this.h = h; this.s = s; this.l = l; }
    toString() { return this._serialize('hsl', [this.h, this.s, this.l]); }
  }
  attributes(CSSHSL, {h: colorHue, s: colorPercent, l: colorPercent});
  class CSSHWB extends CSSColorValue {
    constructor(h, w, b, alpha) { super(alpha); this.h = h; this.w = w; this.b = b; }
    toString() { return this._serialize('hwb', [this.h, this.w, this.b]); }
  }
  attributes(CSSHWB, {h: colorHue, w: colorPercent, b: colorPercent});
  class CSSLab extends CSSColorValue {
    constructor(l, a, b, alpha) { super(alpha); this.l = l; this.a = a; this.b = b; }
)JS"
R"JS(    toString() { return this._serialize('lab', [this.l, this.a, this.b]); }
  }
  class CSSOKLab extends CSSColorValue {
    constructor(l, a, b, alpha) { super(alpha); this.l = l; this.a = a; this.b = b; }
    toString() { return this._serialize('oklab', [this.l, this.a, this.b]); }
  }
  for (const ctor of [CSSLab, CSSOKLab]) attributes(ctor, {l: colorPercent, a: colorNumber, b: colorNumber});
  class CSSLCH extends CSSColorValue {
    constructor(l, c, h, alpha) { super(alpha); this.l = l; this.c = c; this.h = h; }
    toString() { return this._serialize('lch', [this.l, this.c, this.h]); }
  }
  class CSSOKLCH extends CSSColorValue {
    constructor(l, c, h, alpha) { super(alpha); this.l = l; this.c = c; this.h = h; }
    toString() { return this._serialize('oklch', [this.l, this.c, this.h]); }
  }
  for (const ctor of [CSSLCH, CSSOKLCH]) attributes(ctor, {l: colorPercent, c: colorNumber, h: colorHue});
  class CSSColor extends CSSColorValue {
    constructor(space, channels, alpha) {
      super(alpha);
      this.colorSpace = space;
      if (!Array.isArray(channels) || channels.length !== 3) throw new TypeError('Expected three color channels');
      const values = [];
      for (let i = 0; i < 3; i++) {
        let n = colorPercent(channels[i]);
        Object.defineProperty(values, i, {get() { return n; }, set(v) { n = colorPercent(v); }, enumerable: true});
      }
      Object.defineProperty(this, 'channels', {value: Object.freeze(values)});
    }
    toString() { return this._serialize('color', [this.colorSpace, ...this.channels]); }
  }
  attributes(CSSColor, {colorSpace(v) {
    const space = v instanceof CSSKeywordValue ? v : new CSSKeywordValue(v);
    if (!B.css('color', 'color(' + space + ' 0 0 0)')) throw new TypeError('Invalid color space');
    return space;
  }});
  function parseColor(s) {
    s = s.toLowerCase();
    // The renderer has already validated the declaration. Keep tokens on
    // either side of a comment separate when reading individual channels.
    if (s.includes('/*')) s = s.replace(/\/\*[\s\S]*?\*\//g, ' ').trim();
    if (/^(?:currentcolor|(?:canvas|field|highlight|mark|selecteditem|accentcolor)(?:text)?|(?:link|visited|active|gray)text|button(?:face|text|border))$/.test(s))
      return new CSSKeywordValue(s);
    const fn = /^(rgba?|hsla?|hwb|(?:ok)?l(?:ab|ch)|color)\(([\s\S]*)\)$/.exec(s);
    if (fn && !/^\s*from\s/.test(fn[2])) {
      const name = fn[1], args = splitList(fn[2], /[\s,\/]/);
      const space = name === 'color' ? args.shift() : undefined;
      if (args.length !== 3 && args.length !== 4) return;
      const values = args.map(x => {
        if (x === 'none') return x;
        const n = parseNumeric(x);
        return n.unit === 'number' ? n.value : n;
      });
      if (space) return new CSSColor(space, values.slice(0, 3), values[3]);
      const ctor = {rgb: CSSRGB, rgba: CSSRGB, hsl: CSSHSL, hsla: CSSHSL, hwb: CSSHWB,
                    lab: CSSLab, oklab: CSSOKLab, lch: CSSLCH, oklch: CSSOKLCH}[name];
      // A unitless lightness of 50 in Lab is the same as 50%, but in OKLab
      // the equivalent unitless value is 0.5. HSL/HWB also use 0..100.
      const percentIndices = name === 'lab' || name === 'lch' ? [0] : name.startsWith('h') ? [1, 2] : [];
      for (const i of percentIndices) if (typeof values[i] === 'number') values[i] = new CSSUnitValue(values[i], 'percent');
      return new ctor(...values);
    }
    const rgba = B.cssColor(s);
    if (rgba !== undefined) return new CSSRGB(rgba >>> 24, (rgba >>> 16) & 255, (rgba >>> 8) & 255, (rgba & 255) / 255);
  }
)JS"
#include "geometry.inc"
#include "typed_transform.inc"
R"JS(
  const listProperty = /^(?:background(?:-image|-position|-position-[xy]|-size|-repeat|-clip|-origin|-attachment)?|box-shadow|text-shadow|mask(?:-image|-position|-size|-repeat|-origin|-clip)?|font-family|animation(?:-[\w-]+)?|transition(?:-[\w-]+)?)$/;
  function typedValuesFromText(text, property) {
    var s = String(text == null ? '' : text).trim();
    if (!s) return [];
    if (String(property).startsWith('--') || /var\(/i.test(s)) return [unparsed(s)];
    const values = listProperty.test(property) ? splitList(s, /,/) : [s];
    return values.map(value => typedValue(value, property));
  }
  function typedValue(s, property) {
    if (property === 'transform' && s.includes('(')) {
      try { return parseTransform(s); } catch (_) { /* Preserve unsupported transform syntax. */ }
    }
    if (/(?:^|-)color$/.test(property)) {
      // A standalone native conversion would choose the light branch and
      // discard the other one when the value is copied to a new element.
      if (/\blight-dark\(/i.test(s)) return new CSSUnparsedValue([s]);
      try { const color = parseColor(s); if (color) return color; }
      catch (_) { /* Keep unsupported color expressions as written. */ }
    }
    if (/^(?:[+\-.\d]|(?:calc|min|max|clamp)\()/i.test(s)) {
      try { return parseNumeric(s); } catch (_) { /* Preserve other CSS syntax verbatim. */ }
    }
    if (/^(?:background-image|list-style-image|mask-image|border-image-source)$/.test(property) &&
        /^(?:url|image-set|(?:repeating-)?(?:linear|radial|conic)-gradient)\(/i.test(s)) {
      const image = Object.create(CSSImageValue.prototype);
      Object.defineProperty(image, '_text', {value: s});
      return image;
    }
    if (/^-?[A-Za-z_][A-Za-z0-9_\-]*$/.test(s)) return new CSSKeywordValue(s);
    return new CSSUnparsedValue([s]);
  }

  class StylePropertyMapReadOnly {
    constructor() { if (new.target === StylePropertyMapReadOnly) throw new TypeError('Illegal constructor'); }
    _properties() {
      var el = this._element;
      if (!el) return [];
      if (!this._computed) return Object.keys(parseStyle(el._attrs.style, true));
      var keys = Object.create(null);
      var budget = 256;
      for (var n = el; n && budget-- > 0; n = n._parent) {
        var m = parseStyle(n._attrs.style, true);
        for (var k in m) if (n === el || k.startsWith('--')) keys[k] = 1;
      }
      return Object.keys(keys).filter(function (k) { return computedValue(el, k) !== ''; });
    }
    _valuesFor(k) {
      var el = this._element;
      if (!el) return [];
      var text = this._computed ? computedValue(el, k) :
        styleOf(el, false).getPropertyValue(k);
      return typedValuesFromText(text, k);
    }
    get(property) {
      var list = this._valuesFor(cssName(String(property)));
      return list.length ? list[0] : undefined;
    }
    getAll(property) { return this._valuesFor(cssName(String(property))).slice(); }
    has(property) { return this._valuesFor(cssName(String(property))).length > 0; }
    get size() { return this._properties().length; }
    *entries() {
      var props = this._properties();
      for (var i = 0; i < props.length; ++i) yield [props[i], this.getAll(props[i])];
    }
    *keys() {
      var props = this._properties();
      for (var i = 0; i < props.length; ++i) yield props[i];
    }
    *values() {
      var props = this._properties();
      for (var i = 0; i < props.length; ++i) yield this.getAll(props[i]);
    }
    [Symbol.iterator]() { return this.entries(); }
    forEach(fn, self) {
      var props = this._properties(), map = this;
      for (var i = 0; i < props.length; ++i) fn.call(self, map.getAll(props[i]), props[i], map);
    }
  }
  class StylePropertyMap extends StylePropertyMapReadOnly {
    constructor() { throw new TypeError('Illegal constructor'); }
    _write(property, values, append) {
      if (this._computed) throw new TypeError('Computed style map is read-only');
      const k = cssName(String(property));
      if (!values.length || values.length > 128 || ((append || values.length > 1) && !listProperty.test(k)) ||
          values.some(v => typeof v !== 'string' && !(v instanceof CSSStyleValue)))
        throw new TypeError('StylePropertyMap: invalid values');
      const style = styleOf(this._element, false);
      let text = append ? style.getPropertyValue(k) : '';
      for (const value of values) {
        const piece = String(value);
        if (!piece || piece.length > 1024 || !B.css(k, piece)) throw new TypeError('StylePropertyMap: invalid declaration');
        text += (text ? ', ' : '') + piece;
        if (text.length > 1024) throw new RangeError('Declaration too long');
      }
      if (text.length > 1024 || !B.css(k, text)) throw new TypeError('StylePropertyMap: invalid declaration');
      style.setProperty(k, text);
    }
    set(property, ...values) { this._write(property, values, false); }
    append(property, ...values) { this._write(property, values, true); }
    delete(property) {
      if (this._computed) throw new TypeError('Computed style map is read-only');
      styleOf(this._element, false).removeProperty(cssName(String(property)));
    }
    clear() {
      if (this._computed) throw new TypeError('Computed style map is read-only');
      styleOf(this._element, false).cssText = '';
    }
  }

  return { CSSStyleValue, CSSUnitValue, CSSKeywordValue, CSSUnparsedValue, CSSVariableReferenceValue,
    CSSColorValue, CSSRGB, CSSHSL, CSSHWB, CSSLab, CSSLCH, CSSOKLab, CSSOKLCH, CSSColor,
    DOMMatrixReadOnly, DOMMatrix, DOMPointReadOnly, DOMPoint, DOMQuad,
    CSSTransformComponent, CSSTransformValue, CSSTranslate, CSSScale, CSSRotate, CSSSkew, CSSSkewX, CSSSkewY,
    CSSPerspective, CSSMatrixComponent,
    CSSImageValue, CSSNumericValue, CSSNumericArray, CSSMathValue, CSSMathSum, CSSMathProduct, CSSMathNegate,
    CSSMathInvert, CSSMathMin, CSSMathMax, CSSMathClamp, StylePropertyMapReadOnly, StylePropertyMap };
})
)JS"
