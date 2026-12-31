R"JS(
/* ---------- Text geometry ---------- */
function textRuns(node, from = 0, to = node.length, untransformed = false) {
  const parent = node.parentElement;
  if (!parent || !node.isConnected) return [];
  let base = 0;
  for (const child of objectChildren(parent)) {
    if (child === node) break;
    if (isText(child)) base += child.length;
  }
  const data = B.textRects(parent._id, base + from, base + to, untransformed) || [], runs = [];
  for (let i = 0; i < data.length; i += 6) {
    const rect = new DOMRect(data[i], data[i+1], data[i+2] - data[i], data[i+3] - data[i+1]);
    runs.push({rect, from:data[i+4] - base, to:data[i+5] - base});
  }
  return runs;
}
function textRects(node, from, to, untransformed) {
  const boxes = [];
  for (const {rect} of textRuns(node, from, to, untransformed)) {
    const prev = boxes[boxes.length - 1];
    if (prev && prev.y === rect.y && prev.height === rect.height && Math.abs(rect.x - prev.right) < 0.01)
      prev.width = rect.right - prev.left;
    else boxes.push(rect);
  }
  return boxes;
}
function commonAncestor(a, b) {
  const ancestors = new Set();
  for (let n = a; n; n = n._parent) ancestors.add(n);
  for (let n = b; n; n = n._parent) if (ancestors.has(n)) return n;
  return null;
}
function nodeLength(node) {
  if (node instanceof CharacterData) return node.length;
  return childCount(node);
}
function validateBoundary(node, offset) {
  if (!(node instanceof Node)) throw new TypeError('Expected a Node');
  if (!Number.isInteger(offset) || offset < 0 || offset > nodeLength(node)) throw new RangeError('Offset out of range');
}
function compareBoundary(a, ai, b, bi) {
  if (a === b) return ai - bi;
  const root = commonAncestor(a, b);
  if (!root) return NaN;
  while (a !== root && a._parent !== root) a = a._parent;
  while (b !== root && b._parent !== root) b = b._parent;
  if (a === root) return ai <= childIndex(b) ? -1 : 1;
  if (b === root) return bi <= childIndex(a) ? 1 : -1;
  return childIndex(a) - childIndex(b);
}
class Range {
  constructor() { this._start = this._end = doc; this._first = this._last = 0; }
  get startContainer() { return this._start; } get endContainer() { return this._end; }
  get startOffset() { return this._first; } get endOffset() { return this._last; }
  get commonAncestorContainer() { return commonAncestor(this._start, this._end); }
  get collapsed() { return this._start === this._end && this._first === this._last; }
  setStart(node, offset) {
    validateBoundary(node, offset);
    this._start = node; this._first = offset;
    if (!(compareBoundary(node, offset, this._end, this._last) <= 0)) this.collapse(true);
  }
  setEnd(node, offset) {
    validateBoundary(node, offset);
    this._end = node; this._last = offset;
    if (!(compareBoundary(this._start, this._first, node, offset) <= 0)) this.collapse(false);
  }
  setStartBefore(node) { this.setStart(node._parent, childIndex(node)); }
  setStartAfter(node) { this.setStart(node._parent, childIndex(node) + 1); }
  setEndBefore(node) { this.setEnd(node._parent, childIndex(node)); }
  setEndAfter(node) { this.setEnd(node._parent, childIndex(node) + 1); }
  selectNode(node) { this.setStartBefore(node); this.setEndAfter(node); }
  selectNodeContents(node) { this.setStart(node, 0); this.setEnd(node, nodeLength(node)); }
  createContextualFragment(text) {
    let context = isElement(this._start) ? this._start : this._start.parentElement;
    if (context?._tag === 'html') context = null;
    const fragment = (this._start.ownerDocument || this._start).createDocumentFragment();
    for (const child of parseFragment(text,context,false,true)) {
      child._parent = fragment;
      appendRaw(fragment,child);
    }
    return fragment;
  }
  collapse(start = false) {
    if (start) { this._end = this._start; this._last = this._first; }
    else { this._start = this._end; this._first = this._last; }
  }
  cloneRange() { return Object.assign(new Range(), this); }
  _visit(callback, includeElements) {
    const a = this._start, b = this._end, start = this._first, end = this._last;
    const root = this.commonAncestorContainer;
    if (!root) return;
    let count = 0;
    function visit(node, whole, parentSelected) {
      if (++count > 4096) throw new RangeError('Range too large');
      if (node instanceof Comment) return;
      if (node instanceof Text) {
        callback(node, node === a ? start : 0, node === b ? end : node.length);
        return;
      }
      if (includeElements && whole && !parentSelected && node instanceof Element) callback(node);
      if (node === a && node === b && start === end) return;
      for (let i = node === a ? start : 0, n = node === b ? end : childCount(node); i < n; ++i) {
        if (!whole && node !== a && compareBoundary(node, i+1, a, start) <= 0) continue;
        if (!whole && node !== b && compareBoundary(node, i, b, end) >= 0) break;
        const child = childAt(node,i);
        if (!child) break;
        visit(child, whole || (!containsNode(child, a) && !containsNode(child, b)), whole);
      }
    }
    visit(root, false, false);
  }
  toString() {
    let s = '';
    this._visit((node, start, end) => s += node.data.slice(start, end), false);
    return s;
  }
  getClientRects() {
    const boxes = [];
    this._visit((node, start, end) => {
      const rects = node instanceof Text ? textRects(node, start, end) : elementRects(node);
      if (boxes.length + rects.length > 1024) throw new RangeError('Too many range fragments');
      boxes.push(...rects);
    }, true);
    return rectList(boxes);
  }
  getBoundingClientRect() {
    const rects = this.getClientRects();
    let bounds;
    for (const r of rects) {
      if (!r.width || !r.height) continue;
      if (!bounds) bounds = r;
      else {
        const x = Math.min(bounds.x, r.x), y = Math.min(bounds.y, r.y);
        bounds = new DOMRect(x, y, Math.max(bounds.right, r.right) - x, Math.max(bounds.bottom, r.bottom) - y);
      }
    }
    return bounds || rects[0] || new DOMRect();
  }
}
class CaretPosition {
  constructor() { throw new TypeError('Illegal constructor'); }
  getClientRect() {
    if (this.offsetNode instanceof Text) return textRects(this.offsetNode, this.offset, this.offset)[0] || null;
    const r = this.offsetNode.getBoundingClientRect();
    return new DOMRect(r.left, r.top, 0, r.height);
  }
}
Document.prototype.createRange = function() {
  const range = new Range();
  range._start = range._end = this;
  return range;
};
Document.prototype.caretPositionFromPoint = function(x, y) {
  x = +x; y = +y;
  const el = this.elementFromPoint(x, y);
  if (!el) return null;
  let distance = Infinity, offsetNode = el, offset = 0, best;
  for (let i = 0, n = childCount(el); i < n; ++i) {
    const text = childAt(el,i);
    if (!(text instanceof Text)) continue;
    for (const run of textRuns(text)) {
      const r = run.rect;
      const d = Math.hypot(Math.max(0, x - r.right, r.left - x), Math.max(0, y - r.bottom, r.top - y));
      if (d < distance) { best = run; distance = d; offsetNode = text; }
    }
  }
  if (best) {
    let lo = best.from, hi = best.to;
    const edge = i => i <= best.from ? best.rect.left : i >= best.to ? best.rect.right :
      (textRects(offsetNode, i, i)[0]?.x ?? best.rect.left);
    while (hi - lo > 1) {
      const mid = (lo + hi) >>> 1;
      if (x < edge(mid)) hi = mid;
      else lo = mid;
    }
    offset = x < (edge(lo) + edge(hi)) / 2 ? lo : hi;
    if (offset && /^[\uDC00-\uDFFF]$/.test(offsetNode.data[offset]) &&
        /^[\uD800-\uDBFF]$/.test(offsetNode.data[offset-1])) --offset;
  }
  return Object.freeze(Object.assign(Object.create(CaretPosition.prototype), {offsetNode, offset}));
};
Object.assign(g, {Range, CaretPosition});
)JS"
