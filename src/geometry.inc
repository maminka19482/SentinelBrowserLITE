R"JS(
  // CSS and Geometry Interfaces use column-major matrices. The same transform
  // operations back DOMPoint, DOMMatrix and the CSS transform components.
  const points = new WeakMap(), matrices = new WeakMap();
  class DOMPointReadOnly {
    constructor(x = 0, y = 0, z = 0, w = 1) { points.set(this, {x: +x, y: +y, z: +z, w: +w}); }
    static fromPoint(p = {}) { return new this(p?.x, p?.y, p?.z, p?.w); }
    matrixTransform(m = {}) { return DOMMatrix.fromMatrix(m).transformPoint(this); }
    toJSON() { return {...points.get(this)}; }
  }
  class DOMPoint extends DOMPointReadOnly {}
  for (const key of ['x', 'y', 'z', 'w']) {
    const d = {enumerable: true, configurable: true, get() { return points.get(this)[key]; }};
    Object.defineProperty(DOMPointReadOnly.prototype, key, d);
    Object.defineProperty(DOMPoint.prototype, key, {...d, set(v) { points.get(this)[key] = +v; }});
  }
  class DOMQuad {
    constructor(p1, p2, p3, p4) {
      [p1, p2, p3, p4].forEach((p, i) => Object.defineProperty(this, 'p' + (i + 1), {value: DOMPoint.fromPoint(p)}));
    }
    static fromRect(r) {
      const {x, y, width, height} = DOMRect.fromRect(r);
      return new DOMQuad({x, y}, {x: x + width, y}, {x: x + width, y: y + height}, {x, y: y + height});
    }
    static fromQuad(q) { return new DOMQuad(q?.p1, q?.p2, q?.p3, q?.p4); }
    getBounds() {
      const ps = [this.p1, this.p2, this.p3, this.p4];
      const xs = ps.map(p => p.x), ys = ps.map(p => p.y), x = Math.min(...xs), y = Math.min(...ys);
      return new DOMRect(x, y, Math.max(...xs) - x, Math.max(...ys) - y);
    }
    toJSON() { return {p1: this.p1, p2: this.p2, p3: this.p3, p4: this.p4}; }
  }

  const identity = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  const planar = [0, 1, 4, 5, 12, 13];
  const matrixNames = identity.map((v, i) => 'm' + ((i >> 2) + 1) + (i % 4 + 1));
  function dot(a, b, row, col) {
    return a[row] * b[col] + a[row + 4] * b[col + 1] + a[row + 8] * b[col + 2] + a[row + 12] * b[col + 3];
  }
  function multiplyInto(target, l, r) {
    const a = matrices.get(l), b = matrices.get(r);
    const values = identity.map((_, i) => dot(a.values, b.values, i % 4, i & ~3));
    matrices.set(target, {values, is2D: a.is2D && b.is2D});
    return target;
  }
  const radians = deg => deg * Math.PI / 180;
  class DOMMatrixReadOnly {
    constructor(init) {
      let values = identity.slice(), is2D = true;
      if (typeof init === 'string') {
        const s = init.trim();
        if (s && s.toLowerCase() !== 'none') {
          const m = parseTransform(s).toMatrix();
          values = matrices.get(m).values;
          is2D = m.is2D;
        }
      } else if (init !== undefined) {
        if (!init || (init.length !== 6 && init.length !== 16)) throw new TypeError('Expected 6 or 16 matrix entries');
        is2D = init.length === 6;
        if (is2D) planar.forEach((k, i) => values[k] = +init[i]);
        else values = identity.map((_, i) => +init[i]);
      }
      matrices.set(this, {values, is2D});
    }
    static fromMatrix(m = {}) {
      const a = matrixNames.map((key, i) => {
        const k = planar.indexOf(i), alias = k < 0 ? undefined : m?.['abcdef'[k]], n = m?.[key];
        if (alias !== undefined && n !== undefined && +n !== +alias && !(Number.isNaN(+n) && Number.isNaN(+alias)))
          throw new TypeError('Conflicting matrix entries');
        return n !== undefined ? +n : alias !== undefined ? +alias : identity[i];
      });
      const flat = a.every((x, i) => planar.includes(i) || x === identity[i]);
      if (!flat && m?.is2D) throw new TypeError('Invalid planar matrix');
      return new this(flat && m?.is2D !== false ? planar.map(i => a[i]) : a);
    }
    static fromFloat32Array(v) { if (!(v instanceof Float32Array)) throw new TypeError(); return new this(v); }
    static fromFloat64Array(v) { if (!(v instanceof Float64Array)) throw new TypeError(); return new this(v); }
    get is2D() { return matrices.get(this).is2D; }
    get isIdentity() { return matrices.get(this).values.every((v, i) => v === identity[i]); }
    toFloat32Array() { return new Float32Array(matrices.get(this).values); }
    toFloat64Array() { return new Float64Array(matrices.get(this).values); }
    transformPoint(point = {}) {
      const {x, y, z, w} = DOMPoint.fromPoint(point), a = matrices.get(this).values, p = [x, y, z, w];
      return new DOMPoint(dot(a, p, 0, 0), dot(a, p, 1, 0), dot(a, p, 2, 0), dot(a, p, 3, 0));
    }
    multiply(other) { return multiplyInto(new DOMMatrix(), this, DOMMatrix.fromMatrix(other)); }
    translate(...v) { return DOMMatrix.fromMatrix(this).translateSelf(...v); }
    scale(...v) { return DOMMatrix.fromMatrix(this).scaleSelf(...v); }
    scale3d(...v) { return DOMMatrix.fromMatrix(this).scale3dSelf(...v); }
    scaleNonUniform(x = 1, y = 1) { return this.scale(x, y); }
    rotate(...v) { return DOMMatrix.fromMatrix(this).rotateSelf(...v); }
    rotateAxisAngle(...v) { return DOMMatrix.fromMatrix(this).rotateAxisAngleSelf(...v); }
    rotateFromVector(...v) { return DOMMatrix.fromMatrix(this).rotateFromVectorSelf(...v); }
    skewX(a) { return DOMMatrix.fromMatrix(this).skewXSelf(a); }
    skewY(a) { return DOMMatrix.fromMatrix(this).skewYSelf(a); }
    flipX() { return this.scale(-1, 1); }
    flipY() { return this.scale(1, -1); }
    inverse() { return DOMMatrix.fromMatrix(this).invertSelf(); }
    toString() {
      const v = matrices.get(this).values;
      if (!v.every(Number.isFinite)) throw new Error('Matrix contains nonfinite entries');
      return this.is2D ? 'matrix(' + planar.map(i => v[i]).join(', ') + ')' : 'matrix3d(' + v.join(', ') + ')';
    }
    toJSON() {
      const obj = {is2D: this.is2D, isIdentity: this.isIdentity};
      for (const key of matrixNames.concat([...'abcdef'])) obj[key] = this[key];
      return obj;
    }
  }
  class DOMMatrix extends DOMMatrixReadOnly {
    multiplySelf(other) { return multiplyInto(this, this, DOMMatrix.fromMatrix(other)); }
    preMultiplySelf(other) { return multiplyInto(this, DOMMatrix.fromMatrix(other), this); }
    translateSelf(x = 0, y = 0, z = 0) {
      const t = new DOMMatrix(); t.e = x; t.f = y; t.m43 = z;
      return multiplyInto(this, this, t);
    }
    scaleSelf(x = 1, y = x, z = 1, ox = 0, oy = 0, oz = 0) {
      const t = new DOMMatrix(); t.a = x; t.d = y; t.m33 = z;
      if (ox || oy || oz) this.translateSelf(ox, oy, oz);
      multiplyInto(this, this, t);
      return ox || oy || oz ? this.translateSelf(-ox, -oy, -oz) : this;
    }
    scale3dSelf(k = 1, x, y, z) { return this.scaleSelf(k, k, k, x, y, z); }
    rotateSelf(x = 0, y, z) {
      if (y === undefined && z === undefined) { z = x; x = 0; }
      if (z) this.rotateAxisAngleSelf(0, 0, 1, z);
      if (y) this.rotateAxisAngleSelf(0, 1, 0, y);
      if (x) this.rotateAxisAngleSelf(1, 0, 0, x);
      return this;
    }
    rotateAxisAngleSelf(x = 0, y = 0, z = 0, deg = 0) {
      const len = Math.hypot(x, y, z);
      if (!len) return this;
      x /= len; y /= len; z /= len;
      const a = radians(deg), c = Math.cos(a), s = Math.sin(a), d = 1 - c;
      const m = new DOMMatrix(!x && !y ? [c, z*s, -z*s, c, 0, 0] : [
        c+x*x*d, y*x*d+z*s, z*x*d-y*s, 0,
        x*y*d-z*s, c+y*y*d, z*y*d+x*s, 0,
        x*z*d+y*s, y*z*d-x*s, c+z*z*d, 0,
        0,0,0,1]);
      return multiplyInto(this, this, m);
    }
    rotateFromVectorSelf(x = 0, y = 0) { return this.rotateSelf(Math.atan2(y, x) * 180 / Math.PI); }
    skewXSelf(a = 0) { return multiplyInto(this, this, new DOMMatrix([1, 0, Math.tan(radians(a)), 1, 0, 0])); }
    skewYSelf(a = 0) { return multiplyInto(this, this, new DOMMatrix([1, Math.tan(radians(a)), 0, 1, 0, 0])); }
    setMatrixValue(text) { matrices.set(this, matrices.get(new DOMMatrix(String(text)))); return this; }
    invertSelf() {
      const m = matrices.get(this), a = m.values.slice(), inv = identity.slice();
      if (m.is2D) {
        // Keep an exact inverse for translations and avoid pivoting on a large
        // page offset when the two linear coordinates suffice.
        const det = a[0]*a[5] - a[1]*a[4];
        if (!det) { m.values.fill(NaN); m.is2D = false; return this; }
        inv[0] = a[5]/det; inv[1] = -a[1]/det;
        inv[4] = -a[4]/det; inv[5] = a[0]/det;
        inv[12] = (a[4]*a[13]-a[5]*a[12])/det;
        inv[13] = (a[1]*a[12]-a[0]*a[13])/det;
        m.values = inv;
        return this;
      }
      // Gauss-Jordan elimination with partial pivoting, operating by column.
      for (let i = 0; i < 4; ++i) {
        let p = i;
        for (let j = i + 1; j < 4; ++j) if (Math.abs(a[j*4+i]) > Math.abs(a[p*4+i])) p = j;
        const pivot = a[p*4+i];
        if (!pivot) { m.values.fill(NaN); m.is2D = false; return this; }
        for (const arr of [a, inv]) for (let k = 0; k < 4; ++k) {
          const temp = arr[i*4+k]; arr[i*4+k] = arr[p*4+k]; arr[p*4+k] = temp;
          arr[i*4+k] /= pivot;
        }
        for (let j = 0; j < 4; ++j) if (j !== i) {
          const f = a[j*4+i];
          for (const arr of [a, inv]) for (let k = 0; k < 4; ++k) arr[j*4+k] -= f * arr[i*4+k];
        }
      }
      m.values = inv;
      return this;
    }
  }
  function matrixAttribute(key, i) {
    const d = {enumerable: true, configurable: true, get() { return matrices.get(this).values[i]; }};
    Object.defineProperty(DOMMatrixReadOnly.prototype, key, d);
    Object.defineProperty(DOMMatrix.prototype, key, {...d, set(v) {
      const m = matrices.get(this);
      m.values[i] = +v;
      if (!planar.includes(i) && m.values[i] !== identity[i]) m.is2D = false;
    }});
  }
  matrixNames.forEach(matrixAttribute);
  planar.forEach((i, k) => matrixAttribute('abcdef'[k], i));
)JS"
