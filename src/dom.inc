R"JS(
/* SentinelBrowserLITE page DOM.
   The host installs a native bridge on globalThis.__sbl before this file runs and
   then calls __sbl.build/html/dispatch/fire/report from C++. */
(function () {
'use strict';
var g = globalThis, B = g.__sbl;
if (!B) return;

var SBL = 'data-sbl', EMPTY_SELECT = 'data-sbl-empty';
var VOID = { area: 1, base: 1, br: 1, col: 1, embed: 1, hr: 1, img: 1, input: 1, link: 1, meta: 1, param: 1, source: 1, track: 1, wbr: 1 };
var RAWTEXT = { style: 1 };
var HANDLERS = ['click', 'dblclick', 'mousedown', 'mouseup', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave',
  'mousemove', 'input', 'change', 'submit', 'reset', 'focus', 'blur', 'keydown', 'keyup', 'keypress', 'load',
  'error', 'resize', 'scroll', 'wheel', 'touchstart', 'touchend', 'pointerdown', 'pointerup', 'pointermove',
  'contextmenu', 'animationend', 'transitionend', 'play', 'pause', 'ended', 'select', 'invalid', 'drop',
  'dragover', 'dragstart', 'beforeinput', 'copy', 'paste', 'cut', 'hashchange', 'popstate'];

var doc = null, nextId = 1, dirty = true, titleText = '', readyState = 'loading';
var visibility = 'visible', reporting = false, reportCount = 0, activeEl = null;
var viewWidth, viewHeight, viewDpi;
var state = splitUrl('about:blank'), imageBase = null;

/* ---------- text and urls ---------- */
function escText(s) {
  return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}
function escAttr(s) {
  return escText(s).replace(/"/g, '&quot;');
}
function decodeText(s) {
  return String(s).replace(/&(#x[0-9a-fA-F]+|#\d+|amp|lt|gt|quot|apos|nbsp);/g, function (m, e) {
    if (e === 'amp') return '&';
    if (e === 'lt') return '<';
    if (e === 'gt') return '>';
    if (e === 'quot') return '"';
    if (e === 'apos') return "'";
    if (e === 'nbsp') return '\u00a0';
    var n = e.charAt(1) === 'x' ? parseInt(e.slice(2), 16) : parseInt(e.slice(1), 10);
    return isFinite(n) && n > 0 && n < 1114112 ? String.fromCodePoint(n) : m;
  });
}
function splitUrl(u) {
  var out = { href: 'about:blank', protocol: 'about:', hostname: '', port: '', host: '', origin: 'null',
    pathname: 'blank', search: '', hash: '' };
  var rest = String(u == null ? '' : u).trim();
  if (!rest) rest = 'about:blank';
  out.href = rest;
  var m = /^([a-zA-Z][a-zA-Z0-9+.\-]*):/.exec(rest);
  if (m) { out.protocol = m[1].toLowerCase() + ':'; rest = rest.slice(m[0].length); }
  if (rest.slice(0, 2) === '//') {
    rest = rest.slice(2);
    var end = rest.search(/[\/?#]/);
    if (end < 0) end = rest.length;
    var auth = rest.slice(0, end);
    rest = rest.slice(end);
    var at = auth.lastIndexOf('@');
    if (at >= 0) auth = auth.slice(at + 1);
    var colon = auth.lastIndexOf(':');
    if (colon >= 0) { out.port = auth.slice(colon + 1); auth = auth.slice(0, colon); }
    out.hostname = auth.toLowerCase();
    out.host = out.port ? out.hostname + ':' + out.port : out.hostname;
    out.origin = out.protocol + '//' + out.host;
  }
  var h = rest.indexOf('#');
  if (h >= 0) { out.hash = h + 1 < rest.length ? rest.slice(h) : ''; rest = rest.slice(0, h); }
  var q = rest.indexOf('?');
  if (q >= 0) { out.search = rest.slice(q); rest = rest.slice(0, q); }
  out.pathname = rest || '/';
  if (!out.hostname && out.protocol !== 'about:') out.origin = out.protocol + '//';
  return out;
}
function resolve(u, from) {
  from = from || state;
  var rel = String(u == null ? '' : u);
  if (/^[a-zA-Z][a-zA-Z0-9+.\-]*:/.test(rel)) return rel;
  if (!from.hostname) return rel;
  var base = from.origin;
  if (rel.slice(0, 2) === '//') return from.protocol + rel;
  if (rel.charAt(0) === '#') return base + from.pathname + from.search + rel;
  if (rel.charAt(0) === '?') return base + from.pathname + rel;
  var path = from.pathname;
  if (rel.charAt(0) !== '/') {
    var slash = path.lastIndexOf('/');
    path = slash >= 0 ? path.slice(0, slash + 1) : '/';
  } else {
    path = '';
  }
  var end = rel.search(/[?#]/);
  if (end < 0) end = rel.length;
  var parts = (path + rel.slice(0, end)).split('/'), out = [];
  for (var i = 0; i < parts.length; i++) {
    var s = parts[i];
    if (s === '..') { if (out.length > 1) out.pop(); }
    else if (s !== '.') out.push(s);
  }
  var p = out.join('/');
  if (p.charAt(0) !== '/') p = '/' + p;
  return base + p + rel.slice(end);
}

/* ---------- nodes ---------- */
var imageSource = {
  configurable: true, enumerable: true,
  get: function () { var src = this.getAttribute('src'); return src ? resolve(src.trim(), imageBase) : ''; },
  set: function (value) { this.setAttribute('src', value); }
};
function N(id, tag, attrs) {
  this._id = id;
  this._tag = tag;
  this._attrs = attrs || {};
  this._parent = null;
  this._kids = [];
  this._text = '';
  this._listeners = null;
  this._inline = null;
  this._classList = null;
  this._style = null;
  if (tag === 'img' || tag === 'input') Object.defineProperty(this, 'src', imageSource);
  if (id >= nextId) nextId = id + 1;
}

function makeText(v) {
  var n = new N(nextId++, '#text', {});
  n._text = String(v == null ? '' : v);
  return n;
}
function makeElement(tag) {
  tag = String(tag == null ? '' : tag).toLowerCase();
  if (!/^[a-z][a-z0-9._:\-]*$/.test(tag)) throw new Error('createElement: invalid tag name "' + tag + '"');
  return new N(nextId++, tag, {});
}
function isElement(n) { return !!n && n._tag !== '#text' && n._tag !== '#document'; }
function unlink(node) {
  var p = node._parent;
  if (!p) return;
  var i = p._kids.indexOf(node);
  if (i >= 0) p._kids.splice(i, 1);
  node._parent = null;
}
function adopt(parent, node, before) {
  if (!node || typeof node._tag !== 'string') throw new TypeError('appendChild: argument is not a node');
  if (node === parent) throw new Error('appendChild: cannot append a node to itself');
  for (var a = parent; a; a = a._parent) if (a === node) throw new Error('appendChild: cannot create a cycle');
  var at = -1;
  if (before !== undefined && before !== null) {
    at = parent._kids.indexOf(before);
    if (at < 0) throw new Error('insertBefore: reference node is not a child');
  }
  unlink(node);
  node._parent = parent;
  if (at < 0) parent._kids.push(node);
  else parent._kids.splice(at, 0, node);
  mark();
  return node;
}
function walk(n, fn) {
  for (var i = 0; i < n._kids.length; i++) {
    var c = n._kids[i];
    if (fn(c) === false) return false;
    if (walk(c, fn) === false) return false;
  }
  return true;
}
function containsNode(root, node) {
  var found = false;
  if (root === node) return true;
  walk(root, function (c) { if (c === node) { found = true; return false; } });
  return found;
}

function firstSelected(select, options) {
  var index = options.findIndex(function (o) { return o.selected; });
  if (index >= 0 || select._selectionCleared || select.hasAttribute('multiple') || Number(select._attrs.size) > 1) return index;
  return options.findIndex(function (o) {
    return !o.hasAttribute('disabled') && !(o._parent._tag === 'optgroup' && o._parent.hasAttribute('disabled'));
  });
}
function setSelection(select, indices) {
  select._selectionCleared = true;
  select.options.forEach(function (o, i) {
    if (indices.has(i)) { o._attrs.selected = ''; select._selectionCleared = false; }
    else delete o._attrs.selected;
  });
}
function controlAttribute(node, name) {
  if (node._tag === 'option' && name === 'selected') {
    var select = node.closest('select');
    if (select) select._selectionCleared = !select.options.some(function (o) { return o.selected; });
    B.controlWrite();
  } else if ((node._tag === 'input' && (name === 'value' || name === 'checked')) ||
             (node._tag === 'option' && name === 'value') ||
             ((name === 'disabled' || name === 'name') && /^(input|button|select|textarea|option|optgroup|fieldset)$/.test(node._tag))) B.controlWrite();
}
function setChecked(node, on) {
  if (on && String(node._attrs.type).toLowerCase() === 'radio') {
    var form = node.closest('form');
    (form || doc).getElementsByTagName('input').forEach(function (other) {
      if (other !== node && String(other._attrs.type).toLowerCase() === 'radio' &&
          (other._attrs.name || '') === (node._attrs.name || '') && other.closest('form') === form)
        delete other._attrs.checked;
    });
  }
  if (on) node._attrs.checked = '';
  else delete node._attrs.checked;
}

Object.defineProperties(N.prototype, {
  clientWidth: { get: function () { return this === doc.documentElement ? viewWidth : 0; } },
  clientHeight: { get: function () { return this === doc.documentElement ? viewHeight : 0; } },
  nodeType: { get: function () { return this._tag === '#text' ? 3 : this._tag === '#document' ? 9 : 1; } },
  nodeName: { get: function () { return this._tag === '#text' ? '#text' : this._tag.toUpperCase(); } },
  tagName: { get: function () { return this._tag === '#text' ? '#text' : this._tag.toUpperCase(); } },
  nodeValue: {
    get: function () { return this._tag === '#text' ? this._text : null; },
    set: function (v) { if (this._tag === '#text') { this._text = v == null ? '' : String(v); mark(); } }
  },
  ownerDocument: { get: function () { return doc; } },
  parentNode: { get: function () { return this._parent; } },
  parentElement: { get: function () { return isElement(this._parent) ? this._parent : null; } },
  childNodes: { get: function () { return this._kids.slice(); } },
  children: {
    get: function () {
      return this._kids.filter(function (c) { return c._tag !== '#text'; });
    }
  },
  firstChild: { get: function () { return this._kids.length ? this._kids[0] : null; } },
  lastChild: { get: function () { return this._kids.length ? this._kids[this._kids.length - 1] : null; } },
  firstElementChild: {
    get: function () {
      for (var i = 0; i < this._kids.length; i++) if (this._kids[i]._tag !== '#text') return this._kids[i];
      return null;
    }
  },
  lastElementChild: {
    get: function () {
      for (var i = this._kids.length - 1; i >= 0; i--) if (this._kids[i]._tag !== '#text') return this._kids[i];
      return null;
    }
  },
  nextSibling: {
    get: function () {
      var p = this._parent;
      if (!p) return null;
      var i = p._kids.indexOf(this);
      return i >= 0 && i + 1 < p._kids.length ? p._kids[i + 1] : null;
    }
  },
  previousSibling: {
    get: function () {
      var p = this._parent;
      if (!p) return null;
      var i = p._kids.indexOf(this);
      return i > 0 ? p._kids[i - 1] : null;
    }
  },
  isConnected: {
    get: function () {
      var n = this;
      while (n._parent) n = n._parent;
      return n === doc;
    }
  },
  id: {
    get: function () { var v = this._attrs.id; return v == null ? '' : String(v); },
    set: function (v) { this.setAttribute('id', v); }
  },
  name: {
    get: function () { return this.getAttribute('name') || ''; },
    set: function (v) { this.setAttribute('name', String(v)); }
  },
  disabled: {
    get: function () { return this.hasAttribute('disabled'); },
    set: function (v) { this.toggleAttribute('disabled', !!v); }
  },
  className: {
    get: function () { var v = this._attrs['class']; return v == null ? '' : String(v); },
    set: function (v) { this.setAttribute('class', v); }
  },
  textContent: {
    get: function () {
      if (this._tag === '#text') return this._text;
      var out = '';
      walk(this, function (c) { if (c._tag === '#text') out += c._text; });
      return out;
    },
    set: function (v) {
      var s = v == null ? '' : String(v);
      if (this._tag === 'textarea') B.controlWrite();
      if (this._tag === '#text') { this._text = s; mark(); return; }
      while (this._kids.length) unlink(this._kids[0]);
      if (s) adopt(this, makeText(s));
      mark();
    }
  },
  innerText: {
    get: function () { return this.textContent; },
    set: function (v) { this.textContent = v; }
  },
  outerText: {
    get: function () { return this.textContent; },
    set: function (v) { this.textContent = v; }
  },
  innerHTML: {
    get: function () {
      var out = [];
      for (var i = 0; i < this._kids.length; i++) emit(this._kids[i], out, false);
      return out.join('');
    },
    set: function (v) {
      while (this._kids.length) unlink(this._kids[0]);
      var parts = parseFragment(v == null ? '' : String(v));
      for (var i = 0; i < parts.length; i++) adopt(this, parts[i]);
      mark();
    }
  },
  outerHTML: {
    get: function () { var out = []; emit(this, out, false); return out.join(''); },
    set: function (v) {
      var p = this._parent;
      if (!p) return;
      var parts = parseFragment(v == null ? '' : String(v));
      var at = p._kids.indexOf(this);
      for (var i = 0; i < parts.length; i++) { var n = parts[i]; unlink(n); n._parent = p; p._kids.splice(at + i, 0, n); }
      unlink(this);
      mark();
    }
  },
  value: {
    get: function () {
      if (this._tag === 'select') {
        var options = this.options, selected = options[firstSelected(this, options)];
        return selected ? selected.value : '';
      }
      var v = this._attrs.value;
      if (this._tag === 'textarea' || (this._tag === 'option' && v == null)) return this.textContent;
      if (v == null && /^(checkbox|radio)$/i.test(this._attrs.type)) return 'on';
      return v == null ? '' : String(v);
    },
    set: function (v) {
      if (this._tag === 'select') {
        this.selectedIndex = this.options.findIndex(function (o) { return o.value === String(v); });
        return;
      }
      if (this._tag === 'textarea') { this.textContent = v == null ? '' : String(v); return; }
      this.setAttribute('value', v == null ? '' : v);
    }
  },
  options: { get: function () { return this.getElementsByTagName('option'); } },
  selectedIndex: {
    get: function () { return firstSelected(this, this.options); },
    set: function (v) { setSelection(this, new Set([Number(v)])); B.controlWrite(); mark(); }
  },
  checked: {
    get: function () { return this.hasAttribute('checked'); },
    set: function (v) { setChecked(this, !!v); B.controlWrite(); mark(); }
  },
  selected: {
    get: function () { return this.hasAttribute('selected'); },
    set: function (v) {
      var select = this.closest('select');
      if (v && select && !select.hasAttribute('multiple')) select.selectedIndex = select.options.indexOf(this);
      else if (v) this.setAttribute('selected', '');
      else this.removeAttribute('selected');
    }
  },
  hidden: {
    get: function () { return Object.prototype.hasOwnProperty.call(this._attrs, 'hidden'); },
    set: function (v) { if (v) this.setAttribute('hidden', ''); else this.removeAttribute('hidden'); }
  },
  dataset: {
    get: function () {
      var attrs = this._attrs, el = this;
      return new Proxy({}, {
        get: function (t, k) {
          if (typeof k !== 'string') return undefined;
          var v = attrs['data-' + k.replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); })];
          return v == null ? undefined : String(v);
        },
        set: function (t, k, v) {
          if (typeof k === 'string') el.setAttribute('data-' + k.replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); }), v);
          return true;
        }
      });
    }
  },
  classList: {
    get: function () {
      if (!this._classList) this._classList = makeClassList(this);
      return this._classList;
    }
  },
  style: { get: function () { return styleOf(this); } }
});

function classesOf(el) {
  var v = el._attrs['class'];
  return v == null ? [] : String(v).split(/\s+/).filter(Boolean);
}
function setClasses(el, list) {
  var seen = {}, out = [];
  for (var i = 0; i < list.length; i++) if (list[i] && !seen[list[i]]) { seen[list[i]] = 1; out.push(list[i]); }
  if (out.length) el._attrs['class'] = out.join(' ');
  else delete el._attrs['class'];
  mark();
}
function makeClassList(el) {
  return {
    get length() { return classesOf(el).length; },
    get value() { return el.className; },
    item: function (i) { return classesOf(el)[i] || null; },
    contains: function (c) { return classesOf(el).indexOf(String(c)) >= 0; },
    add: function () {
      var list = classesOf(el);
      for (var i = 0; i < arguments.length; i++) if (list.indexOf(String(arguments[i])) < 0) list.push(String(arguments[i]));
      setClasses(el, list);
    },
    remove: function () {
      var drop = Array.prototype.map.call(arguments, String), list = classesOf(el).filter(function (c) { return drop.indexOf(c) < 0; });
      setClasses(el, list);
    },
    toggle: function (c, force) {
      c = String(c);
      var has = classesOf(el).indexOf(c) >= 0;
      if (force === true || (!has && force !== false)) { this.add(c); return true; }
      if (has) this.remove(c);
      return false;
    },
    replace: function (a, b) {
      var list = classesOf(el), i = list.indexOf(String(a));
      if (i < 0) return false;
      list[i] = String(b);
      setClasses(el, list);
      return true;
    },
    forEach: function (fn, self) { classesOf(el).forEach(fn, self); },
    toString: function () { return el.className; }
  };
}

/* ---------- style attribute ---------- */
function parseStyle(text) {
  var map = {};
  String(text == null ? '' : text).split(';').forEach(function (part) {
    var i = part.indexOf(':');
    if (i > 0) {
      var k = part.slice(0, i).trim().toLowerCase();
      if (k) map[k] = part.slice(i + 1).trim();
    }
  });
  return map;
}
function kebabCase(k) { return String(k).replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); }); }
function writeStyle(el, map) {
  var parts = [];
  for (var k in map) if (Object.prototype.hasOwnProperty.call(map, k) && map[k] !== '') parts.push(k + ': ' + map[k]);
  if (parts.length) el._attrs.style = parts.join('; ');
  else delete el._attrs.style;
  mark();
}
function plainStyle(el) {
  return {
    getPropertyValue: function (k) { return parseStyle(el._attrs.style)[String(k).toLowerCase()] || ''; },
    setProperty: function (k, v) { var m = parseStyle(el._attrs.style); m[String(k).toLowerCase()] = String(v); writeStyle(el, m); },
    removeProperty: function (k) { var m = parseStyle(el._attrs.style); delete m[String(k).toLowerCase()]; writeStyle(el, m); },
    cssText: el._attrs.style || ''
  };
}
function styleOf(el) {
  if (!el._style) {
    var base = plainStyle(el);
    el._style = new Proxy(base, {
      get: function (t, k) {
        if (typeof k !== 'string') return undefined;
        if (k === 'cssText') return el._attrs.style || '';
        if (typeof t[k] === 'function') return t[k];
        if (k in t) return t[k];
        return t.getPropertyValue(kebabCase(k));
      },
      set: function (t, k, v) {
        if (typeof k !== 'string') return true;
        if (k === 'cssText') { writeStyle(el, parseStyle(v)); return true; }
        var m = parseStyle(el._attrs.style);
        var p = kebabCase(k);
        if (v == null || v === '') delete m[p];
        else m[p] = String(v);
        writeStyle(el, m);
        return true;
      }
    });
  }
  return el._style;
}

/* ---------- attributes ---------- */
N.prototype.getAttribute = function (name) {
  var k = String(name).toLowerCase();
  if (k === SBL) return null;
  var v = this._attrs[k];
  if (v == null) return null;
  return v === true ? '' : String(v);
};
N.prototype.hasAttribute = function (name) { return this.getAttribute(name) !== null; };
N.prototype.getAttributeNames = function () {
  var out = [];
  for (var k in this._attrs) if (Object.prototype.hasOwnProperty.call(this._attrs, k) && k !== SBL) out.push(k);
  return out;
};
N.prototype.setAttribute = function (name, value) {
  var k = String(name == null ? '' : name).toLowerCase();
  if (!k || k === SBL) return;
  this._attrs[k] = value == null ? '' : String(value);
  controlAttribute(this, k);
  if (k.length > 2 && k.slice(0, 2) === 'on') compileInline(this, k);
  mark();
};
N.prototype.removeAttribute = function (name) {
  var k = String(name).toLowerCase();
  if (k === SBL) return;
  if (Object.prototype.hasOwnProperty.call(this._attrs, k)) {
    delete this._attrs[k];
    controlAttribute(this, k);
    if (k.length > 2 && k.slice(0, 2) === 'on' && this._inline) this._inline[k.slice(2)] = null;
    mark();
  }
};
N.prototype.toggleAttribute = function (name, force) {
  var has = this.hasAttribute(name);
  if (force === true || (!has && force !== false)) { this.setAttribute(name, ''); return true; }
  if (has) this.removeAttribute(name);
  return false;
};

/* ---------- tree and selectors ---------- */
N.prototype.appendChild = function (node) { return adopt(this, node, null); };
N.prototype.insertBefore = function (node, ref) { return adopt(this, node, ref === undefined ? null : ref); };
N.prototype.removeChild = function (node) {
  if (!node || node._parent !== this) throw new Error('removeChild: node is not a child');
  unlink(node);
  mark();
  return node;
};
N.prototype.replaceChild = function (node, old) { adopt(this, node, old); unlink(old); mark(); return old; };
N.prototype.append = function () {
  for (var i = 0; i < arguments.length; i++) {
    var a = arguments[i];
    adopt(this, typeof a === 'string' || typeof a === 'number' ? makeText(a) : a, null);
  }
};
N.prototype.prepend = function () {
  var first = this._kids.length ? this._kids[0] : null;
  for (var i = arguments.length - 1; i >= 0; i--) {
    var a = arguments[i];
    adopt(this, typeof a === 'string' || typeof a === 'number' ? makeText(a) : a, first);
  }
};
N.prototype.remove = function () { if (this._parent) { unlink(this); mark(); } };
N.prototype.replaceWith = function () {
  var p = this._parent;
  if (!p) return;
  var at = p._kids.indexOf(this), ref = this;
  for (var i = 0; i < arguments.length; i++) {
    var a = arguments[i];
    var n = typeof a === 'string' || typeof a === 'number' ? makeText(a) : a;
    adopt(p, n, ref);
  }
  unlink(this);
  mark();
};
N.prototype.contains = function (node) { return !!node && containsNode(this, node); };
N.prototype.cloneNode = function (deep) {
  var copy = this._tag === '#text' ? makeText(this._text) : new N(nextId++, this._tag, copyAttrs(this._attrs));
  if (deep && this._tag !== '#text') {
    for (var i = 0; i < this._kids.length; i++) {
      var c = this._kids[i].cloneNode(true);
      c._parent = copy;
      copy._kids.push(c);
    }
  }
  return copy;
};
function copyAttrs(attrs) {
  var out = {};
  for (var k in attrs) if (Object.prototype.hasOwnProperty.call(attrs, k) && k !== SBL) out[k] = attrs[k];
  return out;
}
N.prototype.matches = function (sel) { return matchAny(this, sel); };
N.prototype.closest = function (sel) {
  var n = this;
  while (n) { if (isElement(n) && matchAny(n, sel)) return n; n = n._parent; }
  return null;
};
N.prototype.querySelector = function (sel) {
  var hit = null;
  walk(this, function (c) {
    if (isElement(c) && matchAny(c, sel)) { hit = c; return false; }
  });
  return hit;
};
N.prototype.querySelectorAll = function (sel) { return selectAll(this, sel, false); };
N.prototype.getElementsByTagName = function (tag) {
  var t = String(tag).toLowerCase(), out = [];
  walk(this, function (c) { if (isElement(c) && (t === '*' || c._tag === t)) out.push(c); });
  return out;
};
N.prototype.getElementsByClassName = function (name) {
  var out = [];
  walk(this, function (c) { if (isElement(c) && classesOf(c).indexOf(String(name)) >= 0) out.push(c); });
  return out;
};
N.prototype.insertAdjacentHTML = function (where, html) {
  var parts = parseFragment(String(html == null ? '' : html));
  var i, p = this._parent;
  if (where === 'beforebegin' && p) { for (i = 0; i < parts.length; i++) adopt(p, parts[i], this); return; }
  if (where === 'afterbegin') { var first = this._kids.length ? this._kids[0] : null; for (i = 0; i < parts.length; i++) adopt(this, parts[i], first); return; }
  for (i = 0; i < parts.length; i++) adopt(this, parts[i], null);
};

function selectAll(root, sel, includeRoot) {
  var out = [];
  var test = function (n) {
    if (!isElement(n)) return;
    if ((includeRoot || n !== root) && matchAny(n, sel)) out.push(n);
  };
  test(root);
  walk(root, function (c) { test(c); });
  return out;
}
var selCache = new Map();
function parseSelector(sel) {
  var key = String(sel == null ? '' : sel);
  if (selCache.has(key)) return selCache.get(key);
  var result = null;
  if (key.trim()) {
    var groups = [], ok = true;
    key.split(',').forEach(function (part) {
      var parts = [], buf = '', comb = ' ', i = 0;
      var flush = function () {
        if (!buf) return;
        var c = parseCompound(buf);
        buf = '';
        if (!c) { ok = false; return; }
        parts.push({ c: c, comb: comb });
        comb = ' ';
      };
      while (i < part.length && ok) {
        var ch = part.charAt(i);
        if (ch === '>' ) { flush(); comb = '>'; i++; }
        else if (/\s/.test(ch)) { flush(); i++; }
        else { buf += ch; i++; }
      }
      flush();
      if (ok && parts.length) groups.push(parts);
      else ok = false;
    });
    if (ok && groups.length) result = groups;
  }
  selCache.set(key, result);
  return result;
}
function parseCompound(s) {
  var c = { tag: null, id: null, cls: [], attrs: [] }, i = 0;
  if (s.charAt(0) === '*') { i = 1; }
  else {
    var m = /^[a-zA-Z][a-zA-Z0-9\-]*/.exec(s);
    if (m) { c.tag = m[0].toLowerCase(); i = m[0].length; }
  }
  while (i < s.length) {
    var ch = s.charAt(i);
    if (ch === '#') {
      var mi = /^#([\w\-]+)/.exec(s.slice(i));
      if (!mi) return null;
      c.id = mi[1];
      i += mi[0].length;
    } else if (ch === '.') {
      var mc = /^\.([\w\-]+)/.exec(s.slice(i));
      if (!mc) return null;
      c.cls.push(mc[1]);
      i += mc[0].length;
    } else if (ch === '[') {
      var end = s.indexOf(']', i);
      if (end < 0) return null;
      var ma = /^\s*([\w\-:]+)\s*(?:([~^$*|]?=)\s*("([^"]*)"|'([^']*)'|([^\]\s]*)))?\s*$/.exec(s.slice(i + 1, end));
      if (!ma) return null;
      c.attrs.push([ma[1].toLowerCase(), ma[2] || null, ma[3] == null ? null : (ma[4] != null ? ma[4] : (ma[5] != null ? ma[5] : ma[6]))]);
      i = end + 1;
    } else if (ch === '*' && !c.tag) {
      i++;
    } else {
      return null;
    }
  }
  return c;
}
function matchAny(node, sel) {
  var groups = parseSelector(sel);
  if (!groups || !isElement(node)) return false;
  for (var i = 0; i < groups.length; i++) if (matchParts(node, groups[i], groups[i].length - 1)) return true;
  return false;
}
function matchParts(node, parts, idx) {
  if (!matchCompound(node, parts[idx].c)) return false;
  if (idx === 0) return true;
  if (parts[idx].comb === '>') {
    var p = node._parent;
    return isElement(p) && matchParts(p, parts, idx - 1);
  }
  var a = node._parent;
  while (a) {
    if (isElement(a) && matchParts(a, parts, idx - 1)) return true;
    a = a._parent;
  }
  return false;
}
function matchCompound(node, c) {
  if (c.tag && node._tag !== c.tag) return false;
  if (c.id && String(node._attrs.id == null ? '' : node._attrs.id) !== c.id) return false;
  if (c.cls.length) {
    var have = classesOf(node);
    for (var i = 0; i < c.cls.length; i++) if (have.indexOf(c.cls[i]) < 0) return false;
  }
  for (var j = 0; j < c.attrs.length; j++) {
    var name = c.attrs[j][0], op = c.attrs[j][1], want = c.attrs[j][2];
    var v = node._attrs[name];
    if (v == null) return false;
    if (op == null) continue;
    v = String(v);
    if (op === '=') { if (v !== want) return false; }
    else if (op === '~=') { if (v.split(/\s+/).indexOf(want) < 0) return false; }
    else if (op === '^=') { if (!v.startsWith(want)) return false; }
    else if (op === '$=') { if (!v.endsWith(want)) return false; }
    else if (op === '*=') { if (v.indexOf(want) < 0) return false; }
    else if (op === '|=') { if (v !== want && !v.startsWith(want + '-')) return false; }
    else return false;
  }
  return true;
}

/* ---------- events ---------- */
function Ev(type, init) {
  this.type = String(type);
  this.bubbles = !init || init.bubbles !== false;
  this.cancelable = true;
  this.composed = false;
  this.defaultPrevented = false;
  this.target = null;
  this.currentTarget = null;
  this.timeStamp = 0;
  this._stopped = false;
  this._immediate = false;
  if (init) for (var k in init) if (k !== 'bubbles' && Object.prototype.hasOwnProperty.call(init, k)) this[k] = init[k];
}
Ev.prototype.preventDefault = function () { if (this.cancelable) this.defaultPrevented = true; };
Ev.prototype.stopPropagation = function () { this._stopped = true; };
Ev.prototype.stopImmediatePropagation = function () { this._stopped = true; this._immediate = true; };

// Page scripts own the global namespace, including names like _handlers and _inline.
var windowHandlers, windowInline;
function storage(obj, create) {
  if (obj === win) return windowHandlers;
  if (create && !obj._handlers) obj._handlers = Object.create(null);
  return obj._handlers;
}
function addListener(obj, type, fn, opts) {
  if (typeof fn !== 'function' && !(fn && typeof fn.handleEvent === 'function')) return;
  var map = storage(obj, true), t = String(type);
  var list = map[t] || (map[t] = []);
  for (var i = 0; i < list.length; i++) if (list[i].fn === fn) return;
  list.push({ fn: fn, once: !!opts && opts.once === true, removed: false });
}
function removeListener(obj, type, fn) {
  var map = storage(obj), t = String(type);
  if (!map || !map[t]) return;
  var list = map[t];
  for (var i = 0; i < list.length; i++) {
    if (list[i].fn !== fn) continue;
    list[i].removed = true;
    list.splice(i, 1);
    if (!list.length) delete map[t];
    return;
  }
}
function callHandler(obj, h, ev) {
  var fn = h.fn;
  try {
    if (typeof fn === 'function') fn.call(obj, ev);
    else fn.handleEvent(ev);
  } catch (e) { reportError(e); }
}
function invoke(obj, ev) {
  var handlers = storage(obj);
  if (handlers) {
    var list = handlers[ev.type];
    if (list && list.length) {
      var copy = list.slice();
      for (var i = 0; i < copy.length; i++) {
        var h = copy[i];
        if (h.removed) continue;
        if (h.once) removeListener(obj, ev.type, h.fn);
        callHandler(obj, h, ev);
        if (ev._immediate) return;
      }
    }
  }
  var inline = obj === win ? win['on' + ev.type] : obj._inline && obj._inline[ev.type];
  if (typeof inline === 'function' && !ev._skipInline) {
    try { if (inline.call(obj, ev) === false) ev.preventDefault(); } catch (e) { reportError(e); }
  }
}
function dispatch(target, ev) {
  if (!target) return ev;
  ev.target = target;
  ev.timeStamp = Date.now();
  var path = [], n = target;
  while (n && n !== win) { path.push(n); n = n._parent; }
  if (path[path.length - 1] !== win) path.push(win);
  var limit = ev.bubbles ? path.length : 1;
  for (var i = 0; i < limit; i++) {
    ev.currentTarget = path[i];
    invoke(path[i], ev);
    if (ev._stopped) break;
  }
  ev.currentTarget = null;
  return ev;
}
N.prototype.addEventListener = function (type, fn, opts) { addListener(this, type, fn, opts); };
N.prototype.removeEventListener = function (type, fn) { removeListener(this, type, fn); };
N.prototype.dispatchEvent = function (ev) { dispatch(this, ev); return !ev.defaultPrevented; };
N.prototype.click = function () { dispatch(this, new Ev('click')); };
N.prototype.focus = function () {
  if (isElement(this)) activeEl = this;
  dispatch(this, new Ev('focus', { bubbles: false }));
};
N.prototype.blur = function () {
  if (activeEl === this) activeEl = null;
  dispatch(this, new Ev('blur', { bubbles: false }));
};

HANDLERS.forEach(function (t) {
  Object.defineProperty(N.prototype, 'on' + t, {
    configurable: true,
    get: function () { return (this._inline && this._inline[t]) || null; },
    set: function (v) {
      if (!this._inline) this._inline = {};
      this._inline[t] = typeof v === 'function' ? v : null;
    }
  });
});

function compileInline(node, name) {
  var code = node._attrs[name];
  if (code == null) return;
  if (!node._inline) node._inline = {};
  try {
    node._inline[name.slice(2)] = new Function('event', String(code));
  } catch (e) {
    node._inline[name.slice(2)] = null;
    reportError(e);
  }
}
function inlineHandlers(node) {
  for (var k in node._attrs) {
    if (Object.prototype.hasOwnProperty.call(node._attrs, k) && k.length > 2 && k.slice(0, 2) === 'on') compileInline(node, k);
  }
}

/* ---------- serialization ---------- */
function emit(node, out, raw) {
  if (node._tag === '#text') {
    out.push(raw ? node._text : escText(node._text));
    return;
  }
  var tag = node._tag;
  out.push('<', tag, ' ', SBL, '="', String(node._id), '"');
  if (tag === 'select' && node._selectionCleared && node.selectedIndex < 0) out.push(' ', EMPTY_SELECT);
  for (var k in node._attrs) {
    if (!Object.prototype.hasOwnProperty.call(node._attrs, k)) continue;
    if (k === SBL || k === EMPTY_SELECT) continue;
    var v = node._attrs[k];
    if (v === true) { out.push(' ', k); continue; }
    out.push(' ', k, '="', escAttr(v), '"');
  }
  if (VOID[tag]) { out.push('>'); return; }
  out.push('>');
  var keepRaw = RAWTEXT[tag] === 1;
  for (var i = 0; i < node._kids.length; i++) emit(node._kids[i], out, keepRaw);
  out.push('</', tag, '>');
}

/* ---------- minimal fragment parser (innerHTML and friends) ---------- */
function parseFragment(src) {
  var text = String(src), out = [], stack = [], i = 0, buf = '';
  var top = function () { return stack.length ? stack[stack.length - 1] : null; };
  var attach = function (node) {
    var p = top();
    if (p) { node._parent = p; p._kids.push(node); }
    else out.push(node);
  };
  var flushText = function () {
    if (!buf) return;
    var t = makeText(decodeText(buf));
    buf = '';
    attach(t);
  };
  while (i < text.length) {
    var ch = text.charAt(i);
    if (ch !== '<') { buf += ch; i++; continue; }
    if (text.slice(i, i + 4) === '<!--') {
      var endc = text.indexOf('-->', i + 4);
      i = endc < 0 ? text.length : endc + 3;
      continue;
    }
    if (text.charAt(i + 1) === '/') {
      var close = /^<\/\s*([a-zA-Z][a-zA-Z0-9\-]*)\s*>/.exec(text.slice(i));
      if (!close) { buf += ch; i++; continue; }
      flushText();
      var want = close[1].toLowerCase();
      for (var s = stack.length - 1; s >= 0; s--) {
        if (stack[s]._tag === want) { stack.length = s; break; }
      }
      i += close[0].length;
      continue;
    }
    var open = /^<\s*([a-zA-Z][a-zA-Z0-9\-]*)/.exec(text.slice(i));
    if (!open) { buf += ch; i++; continue; }
    flushText();
    var tag = open[1].toLowerCase(), j = i + open[0].length, attrs = {}, selfClose = false, done = false;
    while (j < text.length && !done) {
      var c = text.charAt(j);
      if (c === '>') { done = true; j++; break; }
      if (c === '/' && text.charAt(j + 1) === '>') { selfClose = true; done = true; j += 2; break; }
      if (/\s/.test(c)) { j++; continue; }
      var an = /^[^\s=\/>]+/.exec(text.slice(j));
      if (!an) { j++; continue; }
      var name = an[0].toLowerCase();
      j += an[0].length;
      while (j < text.length && /\s/.test(text.charAt(j))) j++;
      if (text.charAt(j) === '=') {
        j++;
        while (j < text.length && /\s/.test(text.charAt(j))) j++;
        var q = text.charAt(j), val = '';
        if (q === '"' || q === "'") {
          var endq = text.indexOf(q, j + 1);
          if (endq < 0) endq = text.length;
          val = text.slice(j + 1, endq);
          j = endq + 1;
        } else {
          var av = /^[^\s>]*/.exec(text.slice(j));
          val = av ? av[0] : '';
          j += val.length;
        }
        if (name !== SBL) attrs[name] = decodeText(val);
      } else if (name !== SBL) {
        attrs[name] = '';
      }
    }
    i = j;
    var el = new N(nextId++, tag, attrs);
    inlineHandlers(el);
    attach(el);
    if (selfClose || VOID[tag]) continue;
    if (tag === 'script') {
      var endScript = text.toLowerCase().indexOf('</script', i);
      if (endScript < 0) endScript = text.length;
      var body = text.slice(i, endScript);
      if (body) { var st = makeText(decodeText(body)); st._parent = el; el._kids.push(st); }
      var gt = text.indexOf('>', endScript);
      i = gt < 0 ? text.length : gt + 1;
      continue;
    }
    if (RAWTEXT[tag]) {
      var endStyle = text.toLowerCase().indexOf('</' + tag, i);
      if (endStyle < 0) endStyle = text.length;
      var raw = text.slice(i, endStyle);
      if (raw) { var rt = makeText(raw); rt._parent = el; el._kids.push(rt); }
      var gts = text.indexOf('>', endStyle);
      i = gts < 0 ? text.length : gts + 1;
      continue;
    }
    stack.push(el);
  }
  flushText();
  return out;
}

/* ---------- window, document, location ---------- */
// A classic script's global variables, event target and window share one object.
var win = g;
win.open = function (url) {
  if (url != null) B.open(String(url));
  return null;
};
win.close = function () { B.close(); };

var location = {
  assign: function (u) { navigate(u); },
  replace: function (u) { navigate(u, 'replace'); },
  reload: function () { B.navigate(state.href, 'reload'); },
  toString: function () { return state.href; }
};
['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash'].forEach(function (k) {
  Object.defineProperty(location, k, {
    enumerable: true,
    get: function () { return state[k]; },
    set: function (v) {
      if (k === 'hash') {
        var hash = String(v);
        if (hash && hash.charAt(0) !== '#') hash = '#' + hash;
        var url = state.href.split('#', 1)[0] + hash;
        if (url !== state.href) navigate(url);
      } else if (k === 'href' || k === 'pathname' || k === 'search') navigate(v);
    }
  });
});
var historyPast = 0, historyFuture = 0, historyState = null;
function restoreLocation(url, past, future, saved) {
  state = splitUrl(url);
  historyPast = past;
  historyFuture = future;
  historyState = saved ? JSON.parse(saved) : null;
}
function hashChanged(before, after) {
  if (before.hash !== after.hash) {
    dispatch(win, new Ev('hashchange', { bubbles: false, cancelable: false, oldURL: before.href, newURL: after.href }));
  }
}
function navigate(u, mode, data) {
  var viaHistory = mode === 'pushState' || mode === 'replaceState';
  var saved = viaHistory && data != null ? JSON.stringify(data) : null;
  var url = B.navigate(viaHistory && u == null ? state.href : String(u), mode || 'assign', saved);
  if (!url) return;
  var before = state, push = mode !== 'replace' && mode !== 'replaceState';
  restoreLocation(url, push ? Math.min(100, historyPast + 1) : historyPast, push ? 0 : historyFuture, saved);
  if (!viaHistory) hashChanged(before, state);
}
var history = {
  get length() { return historyPast + 1 + historyFuture; },
  get state() { return historyState; },
  scrollRestoration: 'auto',
  pushState: function (s, title, url) { navigate(url, 'pushState', s); },
  replaceState: function (s, title, url) { navigate(url, 'replaceState', s); }
};
B.location = function (url, past, future, saved, traversal) {
  var before = state;
  restoreLocation(url, past, future, saved);
  var after = state;
  if (traversal) dispatch(win, new Ev('popstate', { bubbles: false, cancelable: false, state: historyState }));
  hashChanged(before, after);
};

function reportError(e) {
  if (reporting) return;
  var msg;
  try { msg = e && e.message ? String(e.message) : String(e); } catch (x) { msg = 'script error'; }
  B.report(msg);
}

function decorateDocument(node) {
  node.createElement = function (tag) {
    var el = makeElement(tag);
    inlineHandlers(el);
    return el;
  };
  node.createTextNode = function (v) { return makeText(v); };
  node.getElementById = function (id) {
    var want = String(id), hit = null;
    walk(node, function (c) {
      if (c._tag !== '#text' && String(c._attrs.id == null ? '' : c._attrs.id) === want) { hit = c; return false; }
    });
    return hit;
  };
  node.getElementsByTagName = function (tag) {
    var t = String(tag).toLowerCase(), out = [];
    walk(node, function (c) { if (c._tag !== '#text' && (t === '*' || c._tag === t)) out.push(c); });
    return out;
  };
  node.getElementsByClassName = function (name) {
    var out = [];
    walk(node, function (c) { if (c._tag !== '#text' && classesOf(c).indexOf(String(name)) >= 0) out.push(c); });
    return out;
  };
  node.querySelectorAll = function (sel) { return selectAll(node, sel, false); };
  node.querySelector = function (sel) {
    var hit = null;
    walk(node, function (c) { if (c._tag !== '#text' && matchAny(c, sel)) { hit = c; return false; } });
    return hit;
  };
  Object.defineProperties(node, {
    documentElement: {
      get: function () {
        for (var i = 0; i < node._kids.length; i++) if (node._kids[i]._tag === 'html') return node._kids[i];
        return null;
      }
    },
    head: {
      get: function () {
        var hit = null;
        walk(node, function (c) { if (c._tag === 'head') { hit = c; return false; } });
        return hit;
      }
    },
    body: {
      get: function () {
        var hit = null;
        walk(node, function (c) { if (c._tag === 'body') { hit = c; return false; } });
        return hit;
      }
    },
    title: {
      enumerable: true,
      get: function () { return titleText; },
      set: function (v) { titleText = String(v == null ? '' : v); B.title(titleText); }
    },
    readyState: { get: function () { return readyState; } },
    visibilityState: { get: function () { return visibility; } },
    hidden: { get: function () { return visibility !== 'visible'; } },
    location: { get: function () { return location; } },
    defaultView: { get: function () { return win; } },
    activeElement: { get: function () { return activeEl; } }
  });
}

Object.defineProperties(win, {
  document: { get: function () { return doc; } },
  location: { get: function () { return location; }, set: function (v) { navigate(v); } },
  history: { get: function () { return history; } },
  window: { get: function () { return win; } },
  self: { get: function () { return win; } },
  top: { get: function () { return win; } },
  parent: { get: function () { return win; } },
  frames: { get: function () { return win; } },
  closed: { get: function () { return false; } },
  innerWidth: { get: function () { return viewWidth; } },
  innerHeight: { get: function () { return viewHeight; } },
  devicePixelRatio: { get: function () { return viewDpi / 96; } }
});
HANDLERS.forEach(function (t) {
  Object.defineProperty(win, 'on' + t, {
    configurable: true,
    enumerable: false,
    get: function () { return windowInline[t] || null; },
    set: function (v) { windowInline[t] = typeof v === 'function' ? v : null; }
  });
});

/* ---------- document, window and global bindings ---------- */
function bind(target, name, value) {
  Object.defineProperty(target, name, { configurable: true, enumerable: false, get: function () { return value; } });
}
bind(g, 'navigator', { userAgent: 'SentinelBrowserLITE', appName: 'SentinelBrowserLITE', appVersion: '1.0',
  platform: 'Win32', language: 'en-US', languages: ['en-US'], cookieEnabled: false, onLine: true });

/* ---------- timers ---------- */
function wrapCallback(cb, args) {
  var fn = cb;
  if (typeof fn === 'string') {
    var src = fn;
    fn = function () { (0, eval)(src); };
  }
  if (typeof fn !== 'function') return null;
  return function () {
    try { fn.apply(g, args || []); } catch (e) { reportError(e); }
  };
}
g.setTimeout = function (cb, ms) {
  var fn = wrapCallback(cb, Array.prototype.slice.call(arguments, 2));
  if (!fn) return 0;
  var d = Number(ms);
  return B.timerAdd(isFinite(d) ? d : 0, false, fn);
};
g.setInterval = function (cb, ms) {
  var fn = wrapCallback(cb, Array.prototype.slice.call(arguments, 2));
  if (!fn) return 0;
  var d = Number(ms);
  return B.timerAdd(isFinite(d) ? d : 0, true, fn);
};
g.clearTimeout = function (id) { B.timerClear(Number(id) | 0); };
g.clearInterval = g.clearTimeout;
g.queueMicrotask = function (cb) {
  Promise.resolve().then(function () { try { cb(); } catch (e) { reportError(e); } });
};
g.requestAnimationFrame = function (cb) {
  return g.setTimeout(function () { try { cb(performance.now()); } catch (e) { reportError(e); } }, 16);
};
g.cancelAnimationFrame = function (id) { g.clearTimeout(id); };

/* ---------- console ---------- */
var con = {};
['log', 'info', 'warn', 'error', 'debug', 'trace', 'dir', 'dirxml', 'table', 'assert', 'count', 'time',
  'timeEnd', 'group', 'groupCollapsed', 'groupEnd'].forEach(function (k) {
  con[k] = function () {};
});

/* ---------- fetch ---------- */
B.__response = function (status, body) {
  var st = Number(status) || 0, text = body == null ? '' : String(body);
  var res = {
    ok: st >= 200 && st < 300,
    status: st,
    statusText: '',
    url: '',
    redirected: false,
    type: 'basic',
    bodyUsed: false,
    headers: { get: function () { return null; }, has: function () { return false; }, forEach: function () {} },
    text: function () { return Promise.resolve(text); },
    json: function () {
      return new Promise(function (resolve, reject) {
        try { resolve(JSON.parse(text)); } catch (e) { reject(e); }
      });
    },
    clone: function () { return B.__response(st, text); }
  };
  return res;
};
B.__error = function (msg) { return new Error(String(msg == null ? 'fetch failed' : msg)); };

g.fetch = function (input, init) {
  var method = init && init.method ? String(init.method).toUpperCase() : 'GET';
  var url;
  try { url = String(input); } catch (e) { return Promise.reject(new Error('fetch: invalid input')); }
  if (method !== 'GET' && method !== 'HEAD') return Promise.reject(new Error('fetch: only GET and HEAD are supported'));
  if (!url || /^\s*data:/i.test(url)) return Promise.reject(new Error('fetch: unsupported url'));
  try { return B.fetch(url, method === 'HEAD'); } catch (e) { return Promise.reject(e); }
};

/* ---------- host entry points ---------- */
B.resize = function (width, height, dpi) {
  if (viewWidth === width && viewHeight === height && viewDpi === dpi) return;
  viewWidth = width;
  viewHeight = height;
  viewDpi = dpi;
  if (doc) dispatch(win, new Ev('resize', { bubbles: false, cancelable: false }));
};
B.build = function (nodesJson, title, url, width, height, dpi, edits, past, future, saved) {
  B.resize(width, height, dpi);
  var list = JSON.parse(nodesJson);
  doc = new N(0, '#document', {});
  decorateDocument(doc);
  nextId = 1;
  var made = new Map(), i, r;
  for (i = 0; i < list.length; i++) {
    r = list[i];
    if (!r || r.length < 3) continue;
    var id = Number(r[0]) | 0, tag = String(r[2] == null ? '' : r[2]).toLowerCase();
    var node;
    if (tag === '#text') {
      node = new N(id, '#text', {});
      node._text = r[4] == null ? '' : String(r[4]);
    } else {
      node = new N(id, tag, copyAttrs(r[3] || {}));
      inlineHandlers(node);
    }
    made.set(id, node);
  }
  for (i = 0; i < list.length; i++) {
    r = list[i];
    if (!r || r.length < 2) continue;
    var child = made.get(Number(r[0]) | 0);
    var parent = made.get(Number(r[1]) | 0) || doc;
    if (!child || child === parent) continue;
    child._parent = parent;
    parent._kids.push(child);
  }
  /* Rows the host repeated or gave no parent drop out here; they keep id 0 so the
     reader never sees a marker that resolves to a node the page cannot reach. */
  for (i = 0; i < list.length; i++) {
    r = list[i];
    if (!r) continue;
    var node = made.get(Number(r[0]) | 0);
    if (!node || node._tag === '#text' || node._id <= 0) continue;
    if (!node._parent) node._id = 0;
    else if (node._id >= nextId) nextId = node._id + 1;
  }
  // The early layout accepted these edits before page scripts could listen for input.
  if (edits) Object.keys(edits).forEach(function (id) {
    var target = made.get(Number(id));
    if (target) nativeInput(target, edits[id]);
  });
  titleText = title == null ? '' : String(title);
  /* the host takes the title from the update, so this is stored only */
  restoreLocation(url, past, future, saved);
  var base = doc.querySelector('base[href]');
  imageBase = base ? splitUrl(resolve(base.getAttribute('href').trim())) : null;
  readyState = 'loading';
  dirty = true;
  windowHandlers = Object.create(null);
  windowInline = Object.create(null);
};
B.html = function () {
  if (!dirty) return '';
  dirty = false;
  if (!doc) return '';
  var out = [];
  for (var i = 0; i < doc._kids.length; i++) emit(doc._kids[i], out, false);
  return out.join('');
};
B.fire = function (kind) {
  var k = String(kind);
  if (k === 'load') {
    readyState = 'complete';
    dispatch(win, new Ev('load', { bubbles: false }));
    dispatch(doc, new Ev('load', { bubbles: false }));
    return;
  }
  readyState = 'interactive';
  dispatch(doc, new Ev('DOMContentLoaded', { bubbles: true }));
};
/* Marker to node for hosts that dispatch by id. Only nodes connected under the
   document exist here, so dropped subtrees stay collectible. Entries are dropped
   lazily: a mutation makes them candidates and the next lookup keeps the live ones. */
var lookup = new Map(), lookupStale = false;
function mark() { dirty = true; lookupStale = true; }
function liveEntry(node) {
  if (!node || node._id <= 0) return false;
  for (var n = node; n._parent; n = n._parent) { }
  return n === doc;
}
function nodeFromId(id) {
  if (id === 0) return doc;
  var node = lookup.get(id);
  if (node && (!lookupStale || liveEntry(node))) return node;
  if (lookupStale) {
    lookupStale = false;
    lookup.forEach(function (v, k) { if (!liveEntry(v)) lookup.delete(k); });
    node = lookup.get(id);
    if (node) return node;
  }
  var hit = null;
  walk(doc, function (c) {
    if (c._tag !== '#text' && c._id === id) { hit = c; return false; }
  });
  if (hit) lookup.set(id, hit);
  return hit;
}
function nativeInput(node, text) {
  if (node._tag === 'select') {
    setSelection(node, new Set(text ? text.split(',').map(Number) : []));
  } else if (node._tag === 'input' && /^(checkbox|radio)$/i.test(node._attrs.type)) {
    setChecked(node, text === '1');
  } else if (node._tag === 'textarea') {
    while (node._kids.length) unlink(node._kids[0]);
    if (text) {
      var line = makeText(text);
      line._parent = node;
      node._kids.push(line);
    }
  } else node._attrs.value = text;
}
B.dispatch = function (id, kind, value, submitter) {
  var node = nodeFromId(Number(id) | 0) || doc;
  var k = String(kind);
  if (k === 'hidden' || k === 'visible') {
    var next = k === 'visible' ? 'visible' : 'hidden';
    if (next === visibility) return false;
    visibility = next;
    dispatch(doc, new Ev('visibilitychange', { bubbles: true }));
    return false;
  }
  if (k === 'input' || k === 'change') {
    var text = value == null ? '' : String(value);
    // The native control already repainted. Only page code dirties the layout.
    if (node._tag !== '#text' && k === 'input') nativeInput(node, text);
    var evv = new Ev(k, { bubbles: true });
    evv.value = node.value;
    evv.data = node.value;
    dispatch(node, evv);
    return evv.defaultPrevented;
  }
  if (k === 'submit' || k === 'reset') {
    var fev = new Ev(k, { bubbles: true });
    if (k === 'submit') fev.submitter = submitter ? nodeFromId(submitter) : null;
    dispatch(node, fev);
    return fev.defaultPrevented;
  }
  var ev = new Ev(k, { bubbles: true });
  if (k === 'keydown' || k === 'keyup' || k === 'keypress') { ev.key = value; ev.code = value; }
  if (k === 'wheel' || k === 'scroll') { ev.deltaY = 0; }
  if (value != null) ev.value = value;
  dispatch(node, ev);
  return ev.defaultPrevented;
};
B.report = function (msg) {
  var text = String(msg == null ? 'script error' : msg);
  if (reporting || reportCount > 100) return;
  reporting = true;
  reportCount++;
  try {
    if (typeof win.onerror === 'function') win.onerror(text, '', 0, 0, { message: text });
    var ev = new Ev('error', { bubbles: false, message: text, _skipInline: true });
    dispatch(win, ev);
  } catch (e) {
    /* error reporting must never throw */
  }
  reporting = false;
};

/* window globals that must exist before page scripts run */
bind(g, 'console', con);
g.getComputedStyle = function (el) {
  if (!el || !el._attrs) return styleOf({ _attrs: {} });
  return styleOf(el);
};
bind(g, 'addEventListener', function (type, fn, opts) { addListener(win, type, fn, opts); });
bind(g, 'removeEventListener', function (type, fn) { removeListener(win, type, fn); });
bind(g, 'dispatchEvent', function (ev) { dispatch(win, ev); return !ev.defaultPrevented; });
})();
)JS"
