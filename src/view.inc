R"JS(
/* ---------- CSSOM View ---------- */
function layoutBox(el) {
  const host = el instanceof CSSPseudoElement ? el.element : el;
  if (!(host instanceof Element) || !host.isConnected) return null;
  const v = readBox(host, 1, host === el ? 0 : pseudoTypes.indexOf(el.type) + 1);
  if (!v) return null;
  return {x: v[0], y: v[1], width: v[2] - v[0], height: v[3] - v[1],
    border: v.slice(4,8), padding: v.slice(8,12), margin: v.slice(12,16),
    offsetParent: v[16], inline: !!v[17], visible: !!v[18], transparent: !!v[19], fixed: !!v[20],
    scrollLeft: v[21], scrollTop: v[22], scrollWidth: v[23], scrollHeight: v[24],
    layout: {x:v[25], y:v[26], width:v[27]-v[25], height:v[28]-v[26]}, matrix:v.slice(29)};
}
function shrinkBox(box, edges, sign = 1) {
  return new DOMRect(box.x + sign*edges[0], box.y + sign*edges[1],
    box.width - sign*(edges[0] + edges[2]), box.height - sign*(edges[1] + edges[3]));
}
function asBox(box, metrics, type) {
  if (!type || type === 'border') return DOMRect.fromRect(box);
  if (type === 'margin') return shrinkBox(box, metrics.margin, -1);
  const padding = shrinkBox(box, metrics.border);
  if (type === 'padding') return padding;
  if (type === 'content') return shrinkBox(padding, metrics.padding);
  throw new TypeError('Unknown CSS box type');
}
class DOMRectList {
  constructor() { throw new TypeError('Illegal constructor'); }
  item(i) { return this[i >>> 0] ?? null; }
  [Symbol.iterator]() { return Array.prototype.values.call(this); }
}
function rectList(rects) {
  const list = Object.assign(Object.create(DOMRectList.prototype), rects);
  Object.defineProperty(list, 'length', {value: rects.length});
  return Object.freeze(list);
}
function elementRects(el, untransformed = false) {
  const host = el instanceof CSSPseudoElement ? el.element : el;
  const data = host.isConnected && readBox(host, untransformed ? 4 : 2, host === el ? 0 : pseudoTypes.indexOf(el.type) + 1), boxes = [];
  if (data) for (let i = 0; i < data.length; i += 4)
    boxes.push(new DOMRect(data[i], data[i+1], data[i+2] - data[i], data[i+3] - data[i+1]));
  return boxes;
}
function offsetPosition(el, axis) {
  const b = layoutBox(el);
  if (!b || el._tag === 'body') return 0;
  const parent = b.offsetParent && nodeFromId(b.offsetParent);
  const parentBox = parent && layoutBox(parent);
  const key = axis ? 'y' : 'x';
  let pos = b.layout[key];
  if (parentBox && (parent._tag !== 'body' || parentBox.offsetParent)) pos -= parentBox.layout[key] + parentBox.border[axis];
  else if (axis && !b.fixed) pos += win.scrollY;
  for (let ancestor = el.parentElement; parentBox && ancestor; ancestor = ancestor.parentElement) {
    const box = ancestor === parent ? parentBox : layoutBox(ancestor);
    if (box) pos += axis ? box.scrollTop : box.scrollLeft;
    if (ancestor === parent) break;
  }
  return Math.round(pos);
}
function clientMetric(el, axis, size) {
  if (el === doc.documentElement) return size ? (axis ? viewHeight : viewWidth) : 0;
  const box = layoutBox(el);
  if (!box || box.inline) return 0;
  if (!size) return Math.round(box.border[axis]);
  const r = asBox(box.layout, box, 'padding');
  return Math.max(0, Math.round(axis ? r.height : r.width));
}
Object.defineProperties(HTMLElement.prototype, {
  offsetParent: {get() { const id = layoutBox(this)?.offsetParent; return id ? nodeFromId(id) : null; }},
  offsetLeft: {get() { return offsetPosition(this, 0); }},
  offsetTop: {get() { return offsetPosition(this, 1); }}
});
Object.defineProperties(Element.prototype, {
  getClientRects: {value() { return rectList(elementRects(this)); }},
  checkVisibility: {value(options = {}) {
    const box = layoutBox(this);
    return !!box && (!(options?.visibilityProperty || options?.checkVisibilityCSS) || box.visible) &&
      (!(options?.opacityProperty || options?.checkOpacity) || !box.transparent);
  }},
  clientLeft: {get() { return clientMetric(this, 0, false); }},
  clientTop: {get() { return clientMetric(this, 1, false); }},
  clientWidth: {get() { return clientMetric(this, 0, true); }},
  clientHeight: {get() { return clientMetric(this, 1, true); }},
  scrollWidth: {get() { return this === doc.documentElement ? viewWidth : Math.round(layoutBox(this)?.scrollWidth || 0); }},
  scrollHeight: {get() { return this === doc.documentElement ? Math.max(viewHeight, B.rect(0)?.[1] || 0) : Math.round(layoutBox(this)?.scrollHeight || 0); }}
});
function elementsAt(x, y, first) {
  x = +x; y = +y;
  if (!(x >= 0 && x < viewWidth && y >= 0 && y < viewHeight)) return [];
  const hit = (B.elementsAt(x, y, first) || []).map(nodeFromId).filter(Boolean);
  const root = doc.documentElement;
  if (root && !hit.includes(root) && (!first || !hit.length)) hit.push(root);
  return hit;
}
Object.defineProperties(Document.prototype, {
  scrollingElement: {get() { return this.documentElement; }},
  elementFromPoint: {value(x, y) { return elementsAt(x, y, true)[0] || null; }},
  elementsFromPoint: {value(x, y) { return elementsAt(x, y, false); }}
});

function boxProjection(b) {
  if (!b) return new DOMMatrix();
  // Embed the renderer's row-major planar projection in a column-major DOMMatrix.
  const [a,c,e,b1,d,f,g,h,i] = b.matrix;
  if (!g && !h && i === 1) return new DOMMatrix([a,b1,c,d,e,f]);
  return new DOMMatrix([a,b1,0,g, c,d,0,h, 0,0,1,0, e,f,0,i]);
}
function nodeProjection(node, type) {
  if (node === doc) return new DOMMatrix();
  const text = node instanceof Text;
  if (!text && !(node instanceof Element || node instanceof CSSPseudoElement)) throw new TypeError('Expected a geometry node');
  const b = layoutBox(text ? node.parentElement : node);
  if (!b) return new DOMMatrix();
  const origin = text ? textRects(node, 0, node.length, true)[0] : asBox(b.layout, b, type);
  return boxProjection(b).translateSelf(origin?.x, origin?.y);
}
function projectPoint(p, matrix) {
  const q = matrix.transformPoint(p);
  if (q.w !== 1) { q.x /= q.w; q.y /= q.w; q.z /= q.w; q.w = 1; }
  return q;
}
function projectQuad(q, matrix) {
  return new DOMQuad(...[q.p1, q.p2, q.p3, q.p4].map(p => projectPoint(p, matrix)));
}
function conversionMatrix(from, to, options) {
  return nodeProjection(to, options?.toBox).invertSelf().multiplySelf(nodeProjection(from, options?.fromBox));
}
const geometryMethods = {
  getBoxQuads(options = {}) {
    let boxes, metrics;
    if (this === doc) boxes = [new DOMRect(0, 0, viewWidth, viewHeight)];
    else if (this instanceof Text) {
      metrics = layoutBox(this.parentElement);
      boxes = textRects(this, 0, this.length, true);
    } else {
      metrics = layoutBox(this);
      if (!metrics) return [];
      boxes = elementRects(this, true).map(b => asBox(b, metrics, options?.box));
    }
    const m = nodeProjection(options?.relativeTo || doc).invertSelf().multiplySelf(boxProjection(metrics));
    return boxes.map(r => projectQuad(DOMQuad.fromRect(r), m));
  },
  convertPointFromNode(p, node, options = {}) {
    return projectPoint(p, conversionMatrix(node, this, options));
  },
  convertQuadFromNode(q, node, options = {}) {
    return projectQuad(DOMQuad.fromQuad(q), conversionMatrix(node, this, options));
  },
  convertRectFromNode(r, node, options = {}) {
    return projectQuad(DOMQuad.fromRect(r), conversionMatrix(node, this, options));
  }
};
for (const ctor of [Document, Element, Text]) Object.assign(ctor.prototype, geometryMethods);

function mouseFields(s,init) {
  initModifiers(s,init);
  for (const key of ['screenX','screenY','clientX','clientY','movementX','movementY'])
    s[key] = Number(init?.[key]) || 0;
  s.button = init?.button << 16 >> 16; s.buttons = init?.buttons & 65535;
  s.which = s.button + 1; s.relatedTarget = init?.relatedTarget ?? null;
}
class MouseEvent extends UIEvent {
  constructor(...args) {
    super(...args);
    mouseFields(eventState.get(this),args[1]);
  }
  initMouseEvent(type,bubbles,cancelable,view,detail,screenX,screenY,clientX,clientY,
                 ctrlKey,altKey,shiftKey,metaKey,button,relatedTarget) {
    const s = eventState.get(this);
    if (s.path) return;
    this.initUIEvent(type,bubbles,cancelable,view,detail);
    s.modifiers = null;
    mouseFields(s,{screenX,screenY,clientX,clientY,ctrlKey,altKey,shiftKey,metaKey,button,relatedTarget});
  }
  get x() { return this.clientX; }
  get y() { return this.clientY; }
  get pageX() { return this.clientX + win.scrollX; }
  get pageY() { return this.clientY + win.scrollY; }
  get offsetX() { const b = layoutBox(this.target); return b ? this.clientX - b.x - b.border[0] : this.pageX; }
  get offsetY() { const b = layoutBox(this.target); return b ? this.clientY - b.y - b.border[1] : this.pageY; }
}
modifierFields(MouseEvent,'screenX screenY clientX clientY movementX movementY button buttons relatedTarget');
class WheelEvent extends MouseEvent {
  constructor(...args) {
    super(...args);
    const s = eventState.get(this), init = args[1];
    s.deltaMode = init?.deltaMode >>> 0;
    for (const key of ['deltaX','deltaY','deltaZ']) s[key] = Number(init?.[key]) || 0;
  }
}
eventFields(WheelEvent,'deltaX deltaY deltaZ deltaMode',{DOM_DELTA_PIXEL:0,DOM_DELTA_LINE:1,DOM_DELTA_PAGE:2});
class PointerEvent extends MouseEvent {
  constructor(...args) {
    super(...args);
    const s = eventState.get(this), init = args[1];
    s.pointerId = init?.pointerId | 0; s.pointerType = String(init?.pointerType ?? '');
    s.isPrimary = !!init?.isPrimary;
    s.width = Number(init?.width ?? 1); s.height = Number(init?.height ?? 1);
    for (const key of ['pressure','tangentialPressure','tiltX','tiltY','twist','azimuthAngle'])
      s[key] = Number(init?.[key]) || 0;
    s.altitudeAngle = Number(init?.altitudeAngle ?? Math.PI/2);
    if (init?.coalescedEvents) s.coalesced = Array.from(init.coalescedEvents);
    if (init?.predictedEvents) s.predicted = Array.from(init.predictedEvents);
  }
  getCoalescedEvents() { return eventState.get(this).coalesced?.slice() ?? []; }
  getPredictedEvents() { return eventState.get(this).predicted?.slice() ?? []; }
}
eventFields(PointerEvent,'pointerId pointerType isPrimary width height pressure tangentialPressure tiltX tiltY twist azimuthAngle altitudeAngle');
class DragEvent extends MouseEvent {
  constructor(...args) { super(...args); eventState.get(this).dataTransfer = args[1]?.dataTransfer ?? null; }
}
eventFields(DragEvent,'dataTransfer');
class Screen {
  constructor() { throw new TypeError('Illegal constructor'); }
  get width() { return B.screen()[4]; } get height() { return B.screen()[5]; }
  get availWidth() { return B.screen()[6]; } get availHeight() { return B.screen()[7]; }
  get colorDepth() { return B.screen()[8]; } get pixelDepth() { return this.colorDepth; }
}
const pseudoTypes = ['::before','::after','::selection','::first-line','::first-letter',
                     '::first-letter::prefix','::first-letter::suffix','::marker','::before::marker','::after::marker'];
const pseudoObjects = new WeakMap();
function canonicalPseudo(type) {
  const text = String(type).trim();
  const ordinary = text.toLowerCase().replace(/^:(before|after|first-line|first-letter)(?=$|::)/, '::$1');
  if (pseudoTypes.includes(ordinary)) return ordinary;
  if (!/^::view-transition(?:$|-)/i.test(text) || !B.css(null,'selector('+text+')')) return null;
  return text.replace(/^[^(]+/, name => name.toLowerCase());
}
function pseudoFor(type) {
  if (this instanceof CSSPseudoElement) {
    const suffix = String(type).trim().toLowerCase();
    if (!(this.type === '::first-letter' && /^::(?:prefix|suffix)$/.test(suffix)) &&
        !((this.type === '::before' || this.type === '::after') && suffix === '::marker')) return null;
    return this.element.pseudo(this.type + suffix);
  }
  type = canonicalPseudo(type);
  if (!type || !(this instanceof Element)) return null;
  let table = pseudoObjects.get(this);
  if (!table) pseudoObjects.set(this, table = Object.create(null));
  if (!table[type]) {
    const pseudo = Object.create(CSSPseudoElement.prototype);
)JS"
R"JS(    const nested = type.match(/^(::(?:first-letter|before|after))::/);
    const parent = nested ? this.pseudo(nested[1]) : this;
    Object.defineProperties(pseudo, {type:{value:type}, element:{value:this}, parent:{value:parent}});
    table[type] = pseudo;
  }
  return table[type];
}
class CSSPseudoElement extends EventTarget {
  constructor() { throw new TypeError('Illegal constructor'); }
}
Object.assign(CSSPseudoElement.prototype, geometryMethods, {pseudo:pseudoFor});
Object.defineProperty(Element.prototype, 'pseudo', {value:pseudoFor});
g.CSSPseudoElement = CSSPseudoElement;
class VisualViewport extends EventTarget {
  constructor() { throw new TypeError('Illegal constructor'); }
  get offsetLeft() { return 0; } get offsetTop() { return 0; }
  get pageLeft() { return win.scrollX; } get pageTop() { return win.scrollY; }
  get width() { return viewWidth; } get height() { return viewHeight; }
  get scale() { return 1; }
}
const viewport = Object.create(VisualViewport.prototype);
for (const type of ['resize', 'scroll', 'scrollend']) {
  Object.defineProperty(VisualViewport.prototype, 'on' + type, {
    get() { return this._inline?.[type] || null; },
    set(fn) { (this._inline ||= {})[type] = typeof fn === 'function' ? fn : null; }
  });
}
bind(g, 'screen', Object.create(Screen.prototype));
bind(g, 'visualViewport', viewport);
Object.defineProperties(win, {
  scrollX: {get() { return 0; }}, pageXOffset: {get() { return win.scrollX; }},
  scrollY: {get() { return B.rect(0)?.[0] || 0; }}, pageYOffset: {get() { return win.scrollY; }},
  screenX: {get() { return B.screen()[0]; }}, screenLeft: {get() { return win.screenX; }},
  screenY: {get() { return B.screen()[1]; }}, screenTop: {get() { return win.screenY; }},
  outerWidth: {get() { return B.screen()[2] || viewWidth; }},
  outerHeight: {get() { return B.screen()[3] || viewHeight; }}
});

const scrollEvents = new Map(), smoothScrolls = new WeakMap(), snapTargets = new WeakMap();
for (const [alias, name] of [['onsnapchanged','onscrollsnapchange'], ['onsnapchanging','onscrollsnapchanging']])
  Object.defineProperty(Element.prototype, alias, {get() { return this[name]; }, set(fn) { this[name] = fn; }});
function notifyScroll(target, end, position) {
  B.sampleScrollAnimations?.();
  intersections?.request();
  const existing = scrollEvents.get(target);
  scrollEvents.set(target, {end,position});
  if (existing !== undefined) return;
  g.queueMicrotask(() => {
    const {end:final, position:pos} = scrollEvents.get(target);
    scrollEvents.delete(target);
    const old = snapTargets.get(target);
    const changed = pos && (old || pos[2] || pos[3]) && (pos[2] !== old?.[2] || pos[3] !== old?.[3]);
    function snapEvent(type) {
      dispatch(target, new SnapEvent(type, {bubbles:target === doc,
        snapTargetInline:pos[2] ? nodeFromId(pos[2]) : null, snapTargetBlock:pos[3] ? nodeFromId(pos[3]) : null}));
    }
    if (changed && (!old || old[0] !== pos[2] || old[1] !== pos[3])) {
      snapTargets.set(target,[pos[2],pos[3],old?.[2],old?.[3]]);
      snapEvent('scrollsnapchanging');
    }
    for (const type of final ? ['scroll','scrollend'] : ['scroll']) {
      if (changed && type === 'scrollend') {
        snapTargets.set(target, [pos[2],pos[3],pos[2],pos[3]]);
        snapEvent('scrollsnapchange');
      }
      dispatch(target, new Ev(type, {bubbles:target === doc, cancelable:false}));
      if (target === doc) dispatch(viewport, new Ev(type, {bubbles:false, cancelable:false}));
    }
  });
}
B.viewportScrolled = function() {
  smoothScrolls.delete(doc);
  notifyScroll(doc, true, B.scrollTo(0,0,win.scrollY,false,0,0,0));
};
function scrollPosition(el, axis) {
  if (el === doc || el === doc.documentElement) return axis ? win.scrollY : win.scrollX;
  const box = layoutBox(el);
  return box ? (axis ? box.scrollTop : box.scrollLeft) : 0;
}
function scrollOptions(x, y) {
  if (x == null || typeof x === 'object') {
    const behavior = String(x?.behavior ?? 'auto');
    if (!['auto', 'instant', 'smooth'].includes(behavior)) throw new TypeError('Invalid scroll behavior');
    return {left:x?.left, top:x?.top, behavior};
  }
  if (y === undefined) throw new TypeError('Expected x and y coordinates');
  return {left:x, top:y};
}
function scrollElement(el, opts, relative = false) {
  if (el === doc.documentElement) el = doc;
  const root = el === doc;
  const box = root ? null : layoutBox(el);
  if (!root && (!box || !el._id)) return;
  const left = root ? win.scrollX : box.scrollLeft, top = root ? win.scrollY : box.scrollTop;
  const coordinate = (v, old) => {
    if (v === undefined) return old;
    v = +v;
    return (relative ? old : 0) + (Number.isFinite(v) ? v : 0);
  };
  const id = root ? 0 : el._id;
  const pos = B.scrollTo(id, coordinate(opts.left,left), coordinate(opts.top,top), relative,
    opts.target || 0, opts.horizontal || 0, opts.vertical || 0);
  if (!pos) return;
  const [x,y] = pos;
  smoothScrolls.delete(el);
  const smooth = opts.behavior === 'smooth' || (opts.behavior !== 'instant' &&
    B.baseComputedValue(root ? doc.scrollingElement : el,'scroll-behavior') === 'smooth');
  if (!smooth) {
    if (B.scrollTo(id, x, y)) notifyScroll(el, true, pos);
    return;
  }
  const started = performance.now();
  let moved = false;
  function step(now) {
    if (smoothScrolls.get(el) !== step || (!root && !el.isConnected)) return;
    const t = Math.min(1, Math.max(0, (now - started) / 240));
    const p = t*t*(3 - 2*t);
    const changed = B.scrollTo(id, left + (x-left)*p, top + (y-top)*p);
    if (changed) { moved = true; notifyScroll(el, t === 1, pos); }
    if (t < 1) g.requestAnimationFrame(step);
    else {
      smoothScrolls.delete(el);
      if (moved && !changed) {
        notifyScroll(el, true, pos);
      }
    }
  }
  smoothScrolls.set(el, step);
  g.requestAnimationFrame(step);
}
function scrollIntoView(options = true) {
  const opts = typeof options === 'object' && options ? options : {block: options === false ? 'end' : 'start'};
  const block = opts.block ?? 'start', inline = opts.inline ?? 'nearest';
  const modes = ['nearest','start','center','end'];
  for (const align of [block, inline]) if (!modes.includes(align))
    throw new TypeError('Invalid scroll alignment');
  const behavior = scrollOptions(opts).behavior;
  const r = layoutBox(this);
  if (!r || r.fixed) return;
  for (let parent = this.parentElement; parent; parent = parent.parentElement) {
    const root = parent === doc.documentElement;
    const box = root ? null : layoutBox(parent);
    if (!root && !box) continue;
    const port = root ? new DOMRect(0,0,viewWidth,viewHeight) : asBox(box, box, 'padding');
    if (box && box.scrollWidth <= port.width && box.scrollHeight <= port.height) continue;
    scrollElement(parent, {target:this._id, horizontal:modes.indexOf(inline), vertical:modes.indexOf(block), behavior});
    if (root || opts.container === 'nearest') break;
  }
}
Object.defineProperties(Element.prototype, {
  scrollTop: {get() { return scrollPosition(this, 1); }, set(top) { scrollElement(this, {top}); }},
  scrollLeft: {get() { return scrollPosition(this, 0); }, set(left) { scrollElement(this, {left}); }},
  scrollIntoView: {value:scrollIntoView},
  scroll: {value(x,y) { scrollElement(this, scrollOptions(x,y)); }},
  scrollTo: {value(x,y) { scrollElement(this, scrollOptions(x,y)); }},
  scrollBy: {value(x,y) { scrollElement(this, scrollOptions(x,y), true); }}
});
win.scroll = win.scrollTo = (x,y) => scrollElement(doc, scrollOptions(x,y));
win.scrollBy = (x,y) => scrollElement(doc, scrollOptions(x,y), true);

)JS"
R"JS(
/* ---------- Spatial navigation ---------- */
class NavigationEvent extends Ev {
  constructor(type, init = {}) {
    if (!arguments.length) throw new TypeError('Expected an event type');
    super(type, {bubbles:!!init?.bubbles, cancelable:!!init?.cancelable, composed:!!init?.composed});
    const dir = init?.dir ?? 'down', related = init?.relatedTarget ?? null;
    if (related !== null && !(related instanceof Element)) throw new TypeError('Expected an element');
    this.dir = navigationDirection(dir);
    this.relatedTarget = related;
  }
}
function navigationDirection(dir) {
  dir = String(dir);
  if (!['up','down','left','right'].includes(dir)) throw new TypeError('Invalid navigation direction');
  return dir;
}
function canNavigate(el) {
  if (!(el instanceof Element) || !el.isConnected || el.hasAttribute('disabled') || el._attrs.type === 'hidden') return false;
  if (!/^(input|select|button|textarea|summary|video)$/.test(el._tag) &&
      !(el._tag === 'a' && el.hasAttribute('href')) && !el.hasAttribute('tabindex')) return false;
  if (el.hasAttribute('tabindex') && Number(el._attrs.tabindex) < 0) return false;
  for (let p = el; p; p = p.parentElement) if (p.hasAttribute('hidden') || p.hasAttribute('inert')) return false;
  const b = layoutBox(el);
  return b && b.visible && b.width > 0 && b.height > 0;
}
function navigationContainer() {
  for (let p = this.parentElement; p && p !== doc.documentElement; p = p.parentElement) {
    if (computedValue(p, 'spatial-navigation-contain') === 'contain') return p;
    const b = layoutBox(p);
    if (b && (b.scrollWidth > b.width || b.scrollHeight > b.height)) return p;
  }
  return doc.documentElement;
}
function focusableAreas(options = {}) {
  const areas = [], visible = options?.mode !== 'all';
  const clip = this === doc.documentElement ? new DOMRect(0,0,viewWidth,viewHeight) : this.getBoundingClientRect();
  walk(this, el => {
    if (!canNavigate(el)) return;
    const r = el.getBoundingClientRect();
    if (visible && (r.right <= Math.max(0,clip.left) || r.left >= Math.min(viewWidth,clip.right) ||
                    r.bottom <= Math.max(0,clip.top) || r.top >= Math.min(viewHeight,clip.bottom))) return;
    areas.push(el);
  });
  return areas;
}
function spatialSearch(dir, options = {}) {
  dir = navigationDirection(dir);
  const container = options?.container || this.getSpatialNavigationContainer();
  if (!(container instanceof Element)) throw new TypeError('Expected a container');
  const explicit = computedValue(this, 'nav-' + dir).match(/^#([^\s]+)(?:\s+(.*))?$/);
  if (explicit && (!explicit[2] || /^(current|root)$/i.test(explicit[2]) || explicit[2].slice(1,-1) === win.name)) {
    const to = doc.getElementById(explicit[1]);
    if (to !== this && canNavigate(to)) return to;
  }
  const first = options?.origin || this.getBoundingClientRect();
  const horizontal = dir === 'left' || dir === 'right', forward = dir === 'down' || dir === 'right';
  const grid = computedValue(container,'spatial-navigation-function') === 'grid';
  const edges = r => horizontal ? [r.left,r.right,r.top,r.bottom] : [r.top,r.bottom,r.left,r.right];
  const [a,b,c,d] = edges(first);
  let nearest = null, distance = Infinity;
  for (const el of (options?.candidates ?? container.focusableAreas())) {
    if (el === this || !containsNode(container,el) || !canNavigate(el)) continue;
    const [l,r,t,u] = edges(el.getBoundingClientRect());
    if (forward ? l+r <= a+b : l+r >= a+b) continue;
    const gap = Math.max(0, forward ? l-b : a-r), cross = Math.max(0,c-u,t-d);
    const alignment = Math.abs(t+u-c-d) / 2;
    const score = grid ? (cross > 0 ? 1e9 : 0) + gap + cross*2 + alignment*.01 :
      Math.hypot(gap,cross) + cross * (horizontal ? 2 : 4) + alignment*.1;
    if (score < distance) { distance = score; nearest = el; }
  }
  return nearest;
}
Object.assign(Element.prototype, {getSpatialNavigationContainer:navigationContainer, focusableAreas,
  spatialNavigationSearch:spatialSearch});
g.NavigationEvent = NavigationEvent;
win.navigate = function(dir) {
  dir = navigationDirection(dir);
  const current = activeEl?.isConnected ? activeEl : null;
  let source = current || doc.documentElement;
  while (source) {
    const container = source.getSpatialNavigationContainer();
    const action = computedValue(container,'spatial-navigation-action') || 'auto';
    if (action !== 'scroll') {
      let next;
      if (!current) {
        const areas = container.focusableAreas();
        next = dir === 'left' || dir === 'up' ? areas[areas.length-1] : areas[0];
      } else next = source.spatialNavigationSearch(dir,{container});
      if (next) {
        const ev = new NavigationEvent('navbeforefocus',{bubbles:true,cancelable:true,dir,relatedTarget:current});
        if (next.dispatchEvent(ev) && next.isConnected) {
          next.focus();
          next.scrollIntoView({block:'nearest',inline:'nearest'});
        }
        return;
      }
    }
    if (action !== 'focus') {
      const x = container.scrollLeft, y = container.scrollTop;
      container.scrollBy({left:dir === 'right' ? 40 : dir === 'left' ? -40 : 0,
                          top:dir === 'down' ? 40 : dir === 'up' ? -40 : 0, behavior:'instant'});
      if (container.scrollLeft !== x || container.scrollTop !== y) return;
    }
    const ev = new NavigationEvent('navnotarget',{bubbles:true,cancelable:true,dir,relatedTarget:current});
    if (!container.dispatchEvent(ev) || container === doc.documentElement) return;
    source = container;
  }
};

class MediaQueryListEvent extends Ev {
  constructor(type, init = {}) {
    super(type, {bubbles:!!init?.bubbles, cancelable:!!init?.cancelable, composed:!!init?.composed});
    this.media = String(init?.media ?? '');
    this.matches = !!init?.matches;
  }
}
// Non-observed queries never enter this set and can be collected immediately.
const mediaListeners = new Set();
function trackMedia(list) {
  if (list.onchange || listeners.get(list)?.change?.length) {
    if (!mediaListeners.has(list)) {
      list._previous = list.matches;
      mediaListeners.add(list);
    }
  } else mediaListeners.delete(list);
}
class MediaQueryList extends EventTarget {
  constructor() { throw new TypeError('Illegal constructor'); }
  get media() { return this._parts.join(', '); }
  get matches() { return !this._parts.length || this._parts.some(part => B.cssList(part) === true); }
  get onchange() { return this._inline?.change || null; }
  set onchange(fn) { this._inline = {change: typeof fn === 'function' ? fn : null}; trackMedia(this); }
  addListener(fn) { this.addEventListener('change', fn); }
  removeListener(fn) { this.removeEventListener('change', fn); }
  addEventListener(type, fn, opts) { super.addEventListener(type, fn, opts); trackMedia(this); }
}
g.matchMedia = function(query) {
  const list = Object.create(MediaQueryList.prototype);
  list._parts = mediaParts(query);
  return list;
};
function viewportChanged() {
  B.sampleScrollAnimations?.();
  dispatch(viewport, new Ev('resize', {bubbles:false, cancelable:false}));
  for (const list of [...mediaListeners]) {
    const matches = list.matches;
    if (matches !== list._previous) {
      list._previous = matches;
      dispatch(list, new MediaQueryListEvent('change', {matches, media:list.media}));
      trackMedia(list);
    }
  }
  requestObservations();
  intersections?.request();
}
Object.assign(g, {DOMRectList, MouseEvent, PointerEvent, WheelEvent, DragEvent, Screen, VisualViewport, MediaQueryList, MediaQueryListEvent});

/* ---------- Resize Observer ---------- */
class ResizeObserverSize { constructor() { throw new TypeError('Illegal constructor'); } }
class ResizeObserverEntry { constructor() { throw new TypeError('Illegal constructor'); } }
function observedSize(width, height) {
  const s = Object.create(ResizeObserverSize.prototype);
  return Object.freeze([Object.freeze(Object.assign(s, {inlineSize:width, blockSize:height}))]);
}
const observers = new Set(), observerData = new WeakMap();
let pendingObservation = false, observedCount = 0;
let intersections;
const {observation} = B, ObservationBuffer = Float64Array;
delete B.observation;
function watchLayout() { B.watchSize(!!observedCount || !!intersections?.active); }
lazyAPI('intersectionsAPI',load => intersections = load(B,doc,Element,Document,DOMRectReadOnly,
  viewport,liveEntry,containsNode,postTask,reportError,watchLayout,observation,new ObservationBuffer(9)),
  ['IntersectionObserver','IntersectionObserverEntry']);
// Keep a detached element observable when the page still owns it, without
// keeping its entire discarded subtree alive through this collection.
function forgetTarget(observer, targets, state) {
  if (targets.delete(state) && --observedCount === 0) watchLayout();
  if (!targets.size) observers.delete(observer);
}
function findTarget(observer, targets, target) {
  for (const state of targets) {
    const node = state.target.deref();
    if (!node) forgetTarget(observer, targets, state);
    else if (node === target) return state;
  }
}
function requestObservations() {
  if (pendingObservation || !observedCount) return;
  pendingObservation = true;
  g.queueMicrotask(() => {
    const batches = [];
    if (observedCount > 1) {
      const ids = [];
      for (const observer of observers) for (const state of observerData.get(observer).targets) {
        const target = state.target.deref();
        if (target && liveEntry(target)) ids.push(target._id);
      }
      if (ids.length) B.prepareObservations(...ids);
    }
    for (const observer of observers) {
      const entries = [];
      const {targets} = observerData.get(observer);
      for (const state of targets) {
        const target = state.target.deref();
        if (!target) { forgetTarget(observer, targets, state); continue; }
        const box = layoutBox(target);
        const rendered = box && !box.inline;
        const padding = rendered ? box.padding : [0, 0, 0, 0];
        const content = rendered ? asBox(box, box, 'content') : new DOMRect();
        const w = Math.max(0, content.width), h = Math.max(0, content.height);
        const bw = rendered ? box.width : 0, bh = rendered ? box.height : 0;
        const dw = Math.round(w * win.devicePixelRatio), dh = Math.round(h * win.devicePixelRatio);
        const width = state.box === 'border-box' ? bw : state.box === 'content-box' ? w : dw;
        const height = state.box === 'border-box' ? bh : state.box === 'content-box' ? h : dh;
        if (width === state.width && height === state.height) continue;
        state.width = width; state.height = height;
        const entry = Object.create(ResizeObserverEntry.prototype);
        entries.push(Object.freeze(Object.assign(entry, {target,
          contentRect: new DOMRectReadOnly(padding[0], padding[1], w, h),
          contentBoxSize: observedSize(w, h), borderBoxSize: observedSize(bw, bh),
          devicePixelContentBoxSize: observedSize(dw, dh)})));
      }
      if (entries.length) batches.push([observer, entries]);
    }
    pendingObservation = false;
    for (const [observer, entries] of batches) {
      try { observerData.get(observer).callback.call(observer, entries, observer); } catch (e) { reportError(e); }
    }
  });
}
B.observeLayout = function () { requestObservations(); intersections?.request(true); };
class ResizeObserver {
  constructor(callback) {
    if (typeof callback !== 'function') throw new TypeError('Expected a ResizeObserver callback');
    observerData.set(this, {callback, targets:new Set()});
  }
  observe(target, options = {}) {
    if (!(target instanceof Element)) throw new TypeError('Expected an Element');
    const box = options?.box ?? 'content-box';
    if (!['content-box', 'border-box', 'device-pixel-content-box'].includes(box)) throw new TypeError('Invalid box');
    const {targets} = observerData.get(this);
    const state = findTarget(this, targets, target);
    if (state?.box === box) return;
)JS"
R"JS(    if (state) Object.assign(state, {box, width:0, height:0});
    else {
      if (observedCount >= 256) throw new RangeError('Too many observed elements');
      targets.add({target:new WeakRef(target), box, width:0, height:0});
      if (++observedCount === 1) watchLayout();
    }
    observers.add(this);
    requestObservations();
  }
  unobserve(target) {
    if (!(target instanceof Element)) throw new TypeError('Expected an Element');
    const {targets} = observerData.get(this);
    forgetTarget(this, targets, findTarget(this, targets, target));
  }
  disconnect() {
    const {targets} = observerData.get(this);
    observedCount -= targets.size;
    targets.clear();
    if (!observedCount) watchLayout();
    observers.delete(this);
  }
}
Object.assign(g, {ResizeObserver, ResizeObserverEntry, ResizeObserverSize});
)JS"
