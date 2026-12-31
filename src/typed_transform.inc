R"JS(
  const numberValue = v => dimension(v, 'number');
  const angleValue = v => dimension(v, 'angle');
  const lengthValue = v => dimension(v, 'length');
  const positionValue = v => dimension(v, 'length', 'percent');
  const numberOf = v => v.to('number').value;
  const degreesOf = v => v.to('deg').value;
  const pixelsOf = v => v.to('px').value;
  class CSSTransformComponent {
    constructor(is2D) {
      if (new.target === CSSTransformComponent) throw new TypeError('Illegal constructor');
      this._is2D = is2D;
    }
    get is2D() { return this._is2D; }
    set is2D(v) { this._is2D = !!v; }
    toMatrix() { return this._matrix(); }
  }
  class CSSTranslate extends CSSTransformComponent {
    constructor(x, y, z) {
      super(z === undefined);
      this.x = x; this.y = y; this.z = this.is2D ? new CSSUnitValue(0, 'px') : z;
    }
    _matrix() { return new DOMMatrix().translateSelf(pixelsOf(this.x), pixelsOf(this.y), this.is2D ? 0 : pixelsOf(this.z)); }
    toString() { return this.is2D ? 'translate(' + [this.x, this.y].join(', ') + ')' :
                                   'translate3d(' + [this.x, this.y, this.z].join(', ') + ')'; }
  }
  attributes(CSSTranslate, {x: positionValue, y: positionValue, z: lengthValue});
  class CSSScale extends CSSTransformComponent {
    constructor(x, y, z) { super(z === undefined); this.x = x; this.y = y; this.z = this.is2D ? 1 : z; }
    _matrix() { return new DOMMatrix().scaleSelf(numberOf(this.x), numberOf(this.y), this.is2D ? 1 : numberOf(this.z)); }
    toString() { return this.is2D ? 'scale(' + [this.x, this.y].join(', ') + ')' :
                                   'scale3d(' + [this.x, this.y, this.z].join(', ') + ')'; }
  }
  attributes(CSSScale, {x: numberValue, y: numberValue, z: numberValue});
  class CSSRotate extends CSSTransformComponent {
    constructor(x, y, z, angle) {
      super(arguments.length === 1);
      if (this.is2D) { angle = x; x = 0; y = 0; z = 1; }
      this.x = x; this.y = y; this.z = z; this.angle = angle;
    }
    _matrix() {
      return this.is2D ? new DOMMatrix().rotateSelf(degreesOf(this.angle)) :
        new DOMMatrix().rotateAxisAngleSelf(numberOf(this.x), numberOf(this.y), numberOf(this.z), degreesOf(this.angle));
    }
    toString() { return this.is2D ? 'rotate(' + this.angle + ')' :
                                   'rotate3d(' + [this.x, this.y, this.z, this.angle].join(', ') + ')'; }
  }
  attributes(CSSRotate, {x: numberValue, y: numberValue, z: numberValue, angle: angleValue});
  class CSSSkew extends CSSTransformComponent {
    constructor(ax, ay = new CSSUnitValue(0, 'deg')) { super(true); this.ax = ax; this.ay = ay; }
    _matrix() { return new DOMMatrix([1, Math.tan(radians(degreesOf(this.ay))), Math.tan(radians(degreesOf(this.ax))), 1, 0, 0]); }
    toString() { return 'skew(' + this.ax + ', ' + this.ay + ')'; }
  }
  attributes(CSSSkew, {ax: angleValue, ay: angleValue});
  class CSSSkewX extends CSSTransformComponent {
    constructor(ax) { super(true); this.ax = ax; }
    _matrix() { return new DOMMatrix().skewXSelf(degreesOf(this.ax)); }
    toString() { return 'skewX(' + this.ax + ')'; }
  }
  attributes(CSSSkewX, {ax: angleValue});
  class CSSSkewY extends CSSTransformComponent {
    constructor(ay) { super(true); this.ay = ay; }
    _matrix() { return new DOMMatrix().skewYSelf(degreesOf(this.ay)); }
    toString() { return 'skewY(' + this.ay + ')'; }
  }
  attributes(CSSSkewY, {ay: angleValue});
  class CSSPerspective extends CSSTransformComponent {
    constructor(length) { super(false); this.length = length; }
    _matrix() {
      const m = new DOMMatrix();
      if (!(this.length instanceof CSSKeywordValue)) m.m34 = -1 / Math.max(1, pixelsOf(this.length));
      return m;
    }
    toString() { return 'perspective(' + this.length + ')'; }
  }
  attributes(CSSPerspective, {length(v) {
    if (v === 'none' || (v instanceof CSSKeywordValue && v.value === 'none')) return new CSSKeywordValue('none');
    return lengthValue(v);
  }});
  class CSSMatrixComponent extends CSSTransformComponent {
    constructor(matrix, options = {}) {
      if (!(matrix instanceof DOMMatrixReadOnly)) throw new TypeError('Expected a DOM matrix');
      super(options?.is2D === undefined ? matrix.is2D : !!options.is2D);
      this.matrix = DOMMatrix.fromMatrix(matrix);
    }
    _matrix() {
      const m = this.matrix;
      return this.is2D ? new DOMMatrix([m.a, m.b, m.c, m.d, m.e, m.f]) : new DOMMatrix(m.toFloat64Array());
    }
    toString() { return String(this.toMatrix()); }
  }
  attributes(CSSMatrixComponent, {matrix(v) {
    if (!(v instanceof DOMMatrix)) throw new TypeError('Expected a mutable DOM matrix');
    return v;
  }});
  class CSSTransformValue extends CSSStyleValue {
    constructor(transforms) {
      super();
      if (!Array.isArray(transforms) || !transforms.length || transforms.length > 128)
        throw new TypeError('Expected a nonempty transform list');
      Object.defineProperty(this, 'length', {value: transforms.length});
      for (let i = 0; i < transforms.length; ++i) {
        let value;
        Object.defineProperty(this, i, {enumerable: true, get() { return value; }, set(v) {
          if (!(v instanceof CSSTransformComponent)) throw new TypeError('Expected a transform component');
          value = v;
        }});
        this[i] = transforms[i];
      }
    }
    get is2D() { return Array.prototype.every.call(this, c => c.is2D); }
    toMatrix() {
      const m = new DOMMatrix();
      for (const c of this) multiplyInto(m, m, c.toMatrix());
      return m;
    }
    toString() { return Array.prototype.join.call(this, ' '); }
    entries() { return Array.prototype.entries.call(this); }
    keys() { return Array.prototype.keys.call(this); }
    values() { return Array.prototype.values.call(this); }
    [Symbol.iterator]() { return this.values(); }
    forEach(cb, receiver) { Array.prototype.forEach.call(this, cb, receiver); }
  }
  // Parse individual functions independently. This also handles nested calc()
  // arguments without splitting on their whitespace or commas.
  function parseTransform(text) {
    if (text.length > 1024) throw new RangeError('Transform list too large');
    const out = [];
    function fail() { throw new SyntaxError('Invalid transform'); }
    function component(name, args) {
      const a = args.map(v => v === 'none' ? v : parseNumeric(v));
      const [x, y, z, angle] = a;
      function count(min, max = min) { if (a.length < min || a.length > max) fail(); }
      const length = v => v === undefined || (v.unit === 'number' && !v.value) ? new CSSUnitValue(0, 'px') : v;
      const deg = v => v.unit === 'number' && !v.value ? new CSSUnitValue(0, 'deg') : v;
      const scale = v => v?.unit === 'percent' ? v.value / 100 : v;
      switch (name) {
        case 'translate': count(1,2); return new CSSTranslate(length(x), length(y));
        case 'translatex': count(1); return new CSSTranslate(length(x), length());
        case 'translatey': count(1); return new CSSTranslate(length(), length(x));
        case 'translatez': count(1); return new CSSTranslate(length(), length(), length(x));
        case 'translate3d': count(3); return new CSSTranslate(length(x), length(y), length(z));
        case 'scale': count(1,2); return new CSSScale(scale(x), scale(y ?? x));
        case 'scalex': count(1); return new CSSScale(scale(x), 1);
        case 'scaley': count(1); return new CSSScale(1, scale(x));
        case 'scalez': count(1); return new CSSScale(1, 1, scale(x));
        case 'scale3d': count(3); return new CSSScale(scale(x), scale(y), scale(z));
        case 'rotate': count(1); return new CSSRotate(deg(x));
        case 'rotatex': count(1); return new CSSRotate(1, 0, 0, deg(x));
        case 'rotatey': count(1); return new CSSRotate(0, 1, 0, deg(x));
        case 'rotatez': count(1); return new CSSRotate(0, 0, 1, deg(x));
        case 'rotate3d': count(4); return new CSSRotate(x, y, z, deg(angle));
        case 'skew': count(1,2); return new CSSSkew(deg(x), y && deg(y));
        case 'skewx': count(1); return new CSSSkewX(deg(x));
        case 'skewy': count(1); return new CSSSkewY(deg(x));
        case 'perspective': count(1); return new CSSPerspective(length(x));
        case 'matrix': case 'matrix3d':
          count(name === 'matrix' ? 6 : 16);
          return new CSSMatrixComponent(new DOMMatrix(a.map(numberOf)));
        default: fail();
      }
    }
    let i = 0;
    while (i < text.length) {
      const m = /^\s*([a-zA-Z0-9]+)\(/.exec(text.slice(i));
      if (!m || out.length >= 128) fail();
      i += m[0].length;
      let start = i, depth = 1;
      const args = [];
      for (; i < text.length; ++i) {
        if (text[i] === '(') ++depth;
        if (text[i] === ')') --depth;
        if (!depth || (depth === 1 && text[i] === ',')) {
          args.push(text.slice(start, i).trim());
          start = i + 1;
          if (!depth) break;
        }
      }
      if (depth) fail();
      out.push(component(m[1].toLowerCase(), args));
      ++i;
    }
    return new CSSTransformValue(out);
  }
)JS"
