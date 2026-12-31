R"JS(
/* SentinelBrowserLITE page DOM.
   The host installs a native bridge on globalThis.__sbl before this file runs and
   then calls __sbl.build/html/dispatch/fire/report from C++. */
(function () {
'use strict';
var g = globalThis, B = g.__sbl;
if (!B) return;

// Keep the loaders private. Each returns a single build-time factory. Only
// materialize a binding on access, preserving page overrides of its siblings.
function lazyAPI(key, initialize, names) {
  const factory = B[key];
  delete B[key];
  let exports, loading = false;
  function load() {
    if (exports) return exports;
    if (loading) throw new TypeError('Recursive API initialization');
    loading = true;
    try { return exports = initialize(factory()); }
    finally { loading = false; }
  }
  for (const name of names) {
    function set(value) {
      Object.defineProperty(g,name,{value,writable:true,configurable:true,enumerable:false});
      return value;
    }
    Object.defineProperty(g,name,{configurable:true,get() { return set(load()[name]); },set});
  }
  return load;
}

var SBL = 'data-sbl', EMPTY_SELECT = 'data-sbl-empty', CONTROL_STATE = 'data-sbl-control';
var VOID = { area: 1, base: 1, br: 1, col: 1, embed: 1, hr: 1, img: 1, input: 1, link: 1, meta: 1, param: 1, source: 1, track: 1, wbr: 1 };
var RAWTEXT = { style: 1, script: 1, xmp: 1, iframe: 1, noembed: 1, noframes: 1, plaintext: 1 };
var HANDLERS = ['click', 'dblclick', 'mousedown', 'mouseup', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave',
  'mousemove', 'input', 'change', 'submit', 'formdata', 'reset', 'focus', 'blur', 'keydown', 'keyup', 'keypress', 'load',
  'error', 'resize', 'scroll', 'scrollend', 'wheel', 'touchstart', 'touchend', 'pointerdown', 'pointerup', 'pointermove',
  'contextmenu', 'animationstart', 'animationiteration', 'animationend', 'animationcancel',
  'transitionrun', 'transitionstart', 'transitionend', 'transitioncancel', 'contentvisibilityautostatechange',
  'scrollsnapchange', 'scrollsnapchanging', 'play', 'pause', 'ended', 'select', 'invalid', 'drop', 'toggle',
  'readystatechange', 'dragover', 'dragstart', 'beforeinput', 'copy', 'paste', 'cut', 'hashchange', 'popstate',
  'message', 'messageerror', 'focusin', 'focusout'];

var doc = null, nextId = 1, dirty = true, titleText = '', readyState = 'loading';
var visibility = 'visible', reporting = false, reportCount = 0, activeEl = null;
var viewWidth, viewHeight, viewDpi;
var documentType = '';
var classicScripts = [];
var state = splitUrl('about:blank'), imageBase = null;
)JS"
#include "timing.inc"
R"JS(

/* ---------- text and urls ---------- */
function escText(s) {
  // Most DOM strings have no markup. Avoid three replacement passes and
  // their temporary regular expressions on every leaf of a large tree.
  s = String(s);
  if (s.includes('&')) s = s.replace(/&/g, '&amp;');
  if (s.includes('<')) s = s.replace(/</g, '&lt;');
  if (s.includes('>')) s = s.replace(/>/g, '&gt;');
  return s;
}
function escAttr(s) {
  s = escText(s);
  return s.includes('"') ? s.replace(/"/g, '&quot;') : s;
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
    if (colon > auth.lastIndexOf(']')) { out.port = auth.slice(colon + 1); auth = auth.slice(0, colon); }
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

/* ---------- nodes and element geometry ---------- */
)JS"
#include "events.inc"
#include "abort.inc"
R"JS(
class Node extends EventTarget { constructor() { throw new TypeError('Illegal constructor'); } }
class Document extends Node {}
class DocumentFragment extends Node {
  constructor() { return N(nextId++, '#document-fragment'); }
  getElementById(value) {
    const id = String(value);
    let found = null;
    if (id) walk(this, el => {
      if (el._attrs.id === id) { found = el; return false; }
    });
    return found;
  }
}
for (const [key, value] of Object.entries({ELEMENT_NODE:1, ATTRIBUTE_NODE:2, TEXT_NODE:3, CDATA_SECTION_NODE:4,
  PROCESSING_INSTRUCTION_NODE:7, COMMENT_NODE:8,
  DOCUMENT_NODE:9, DOCUMENT_TYPE_NODE:10, DOCUMENT_FRAGMENT_NODE:11, DOCUMENT_POSITION_DISCONNECTED:1,
  DOCUMENT_POSITION_PRECEDING:2, DOCUMENT_POSITION_FOLLOWING:4, DOCUMENT_POSITION_CONTAINS:8,
  DOCUMENT_POSITION_CONTAINED_BY:16, DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC:32})) {
  Object.defineProperty(Node, key, {value, enumerable:true});
  Object.defineProperty(Node.prototype, key, {value, enumerable:true});
}
function textOffset(node, offset) {
  offset >>>= 0;
  if (offset > node.length) throw new DOMException('Offset exceeds data length','IndexSizeError');
  return offset;
}
class CharacterData extends Node {
  get data() { return this._text; }
  set data(v) { this.nodeValue = v; }
  get length() { return this._text.length; }
  substringData(offset,count) {
    offset = textOffset(this,offset);
    return this._text.slice(offset,offset+(count >>> 0));
  }
  appendData(data) { this.data = this._text + String(data); }
  insertData(offset,data) { this.replaceData(offset,0,data); }
  deleteData(offset,count) { this.replaceData(offset,count,''); }
  replaceData(offset,count,data) {
    offset = textOffset(this,offset);
    this.data = this._text.slice(0,offset) + String(data) + this._text.slice(offset+(count >>> 0));
  }
}
class Comment extends CharacterData {
  constructor(data = '') { return makeText(String(data),'#comment'); }
}
class ProcessingInstruction extends CharacterData {
  get target() { return this._target; }
  get nodeName() { return this._target; }
  get nodeType() { return 7; }
}
function isText(n) { return typeof n === 'string' || n?._tag === '#text'; }
function textValue(n) { return typeof n === 'string' ? n : n._text; }
class Text extends CharacterData {
  constructor(data = '') { return makeText(String(data)); }
  get wholeText() {
    if (!this._parent) return this._text;
    const list = this._parent._children;
    if (list === this) return this._text;
    let i = list.indexOf(this), text = '';
    while (i > 0 && isText(list[i-1])) --i;
    while (i < list.length && isText(list[i])) text += textValue(list[i++]);
    return text;
  }
  splitText(offset) {
    offset = textOffset(this,offset);
    const tail = this.ownerDocument.createTextNode(this._text.slice(offset));
    if (this._parent) adopt(this._parent,tail,this.nextSibling);
    this.data = this._text.slice(0,offset);
    return tail;
  }
}

// HTML documents cannot create CDATA nodes, but the interface is exposed
// on Window alongside the other CharacterData subclasses.
class CDATASection extends Text {
  constructor() { throw new TypeError('Illegal constructor'); }
}

const rectData = new WeakMap();
function rectFromDict(other, ctor) {
  if (other == null) return new ctor();
  if (Object(other) !== other) throw new TypeError('Expected a rectangle dictionary');
  function coord(value) { return value === undefined ? 0 : +value; }
  const height = coord(other.height), width = coord(other.width);
  return new ctor(coord(other.x), coord(other.y), width, height);
}

class DOMRectReadOnly {
  constructor(x = 0, y = 0, width = 0, height = 0) {
    rectData.set(this, { x: +x, y: +y, width: +width, height: +height });
  }
  static fromRect(other = {}) { return rectFromDict(other, DOMRectReadOnly); }
  get x() { return rectData.get(this).x; }
  get y() { return rectData.get(this).y; }
  get width() { return rectData.get(this).width; }
  get height() { return rectData.get(this).height; }
  get left() { const {x, width} = rectData.get(this); return Math.min(x, x + width); }
  get right() { const {x, width} = rectData.get(this); return Math.max(x, x + width); }
  get top() { const {y, height} = rectData.get(this); return Math.min(y, y + height); }
  get bottom() { const {y, height} = rectData.get(this); return Math.max(y, y + height); }
  toJSON() {
    return { x: this.x, y: this.y, width: this.width, height: this.height,
      left: this.left, top: this.top, right: this.right, bottom: this.bottom };
  }
}
class DOMRect extends DOMRectReadOnly {
  static fromRect(other = {}) { return rectFromDict(other, DOMRect); }
  get x() { return super.x; } set x(v) { rectData.get(this).x = +v; }
  get y() { return super.y; } set y(v) { rectData.get(this).y = +v; }
  get width() { return super.width; } set width(v) { rectData.get(this).width = +v; }
  get height() { return super.height; } set height(v) { rectData.get(this).height = +v; }
}

// A newly attached element can be measured before the next published snapshot.
// On large documents limit this to fixed boxes with their own viewport origin.
function readBox(el, mode, pseudo = 0) {
  if (dirty && writes && !pseudo && mode !== 4) {
    const style = el._attrs.style;
    const fixed = style && /position/i.test(style) && /^fixed$/i.test(parseStyle(style).position?.replace(priority, '').trim());
    if (fixed || nextId <= 512) return B.rect(el._id, mode, 0, writes, el, !!fixed);
  }
  return B.rect(el._id, mode, pseudo);
}
function elementBox(el, layout = false) {
  if (!el || !el.isConnected) return null;
  return readBox(el, layout ? 3 : 0) || null;
}
function elementRect(el) {
  var box = elementBox(el);
  if (!box) return new DOMRect(0, 0, 0, 0);
  return new DOMRect(box[0], box[1], box[2] - box[0], box[3] - box[1]);
}

const HTML_NS = 'http://www.w3.org/1999/xhtml', SVG_NS = 'http://www.w3.org/2000/svg',
  MATH_NS = 'http://www.w3.org/1998/Math/MathML', XML_NS = 'http://www.w3.org/XML/1998/namespace',
  XMLNS_NS = 'http://www.w3.org/2000/xmlns/', XLINK_NS = 'http://www.w3.org/1999/xlink';
function namespaceValue(value) { return value == null ? null : String(value) || null; }
function qualifiedName(ns,name) {
  const parts = name.split(':'), prefix = parts.length > 1 ? parts[0] : null;
  if (parts.length > 2 || parts.some(part => !/^[a-zA-Z_][a-zA-Z0-9._-]*$/.test(part)))
    throw new DOMException('Invalid qualified name','InvalidCharacterError');
  if ((prefix && !ns) || (prefix === 'xml' && ns !== XML_NS) ||
      ((prefix === 'xmlns' || name === 'xmlns') !== (ns === XMLNS_NS)))
    throw new DOMException('Invalid namespace','NamespaceError');
  return {prefix,local:parts[parts.length-1]};
}
function qualifiedTag(node) { return node._prefix ? node._prefix + ':' + node._tag : node._tag; }
class Element extends Node {
  get namespaceURI() { return this._ns === undefined ? HTML_NS : this._ns; }
  get prefix() { return this._prefix || null; }
  get localName() { return this._tag; }
  get tagName() { return this._ns === undefined ? qualifiedTag(this).toUpperCase() : qualifiedTag(this); }
  getBoundingClientRect() { return elementRect(this); }
  get slot() { return this.getAttribute('slot') || ''; }
  set slot(value) { this.setAttribute('slot', value); }
  get part() { return this._part ||= tokenList(this, 'part'); }
  set part(value) { this.part.value = value; }
}
class SVGElement extends Element {
  get ownerSVGElement() {
    for (let el = this._parent; el; el = el._parent) if (el instanceof SVGSVGElement) return el;
    return null;
  }
}
class SVGSVGElement extends SVGElement {}
class MathMLElement extends Element {}
class HTMLElement extends Element {
  constructor() { return constructHTML(new.target); }
  get offsetWidth() { const box = elementBox(this, true); return box ? Math.round(box[2] - box[0]) : 0; }
  get offsetHeight() { const box = elementBox(this, true); return box ? Math.round(box[3] - box[1]) : 0; }
}
class HTMLIFrameElement extends HTMLElement {
  get contentWindow() { return null; }
  get contentDocument() { return null; }
}
// Template contents live in a separate inert document. Leave the source of
// untouched parser templates in native UTF-8 storage, even across deep clones.
let templateOwner;
function templateDocument() {
  if (!templateOwner) {
    templateOwner = N(nextId++,'#document');
    decorateDocument(templateOwner);
  }
  return templateOwner;
}
class HTMLTemplateElement extends HTMLElement {
  get content() {
    if (this._content) return this._content;
    const fragment = templateDocument().createDocumentFragment();
    if (this._source) {
      const parts = parseFragment(B.styleSource(this._source),this);
      for (const child of parts) child._parent = fragment;
      fragment._children = parts.length > 1 ? parts : parts[0] ?? null;
      delete this._source;
    }
    return this._content = fragment;
  }
}
)JS"
#include "custom_elements.inc"
#include "collections.inc"
#include "mutations.inc"
#include "tables.inc"
R"JS(
class HTMLDetailsElement extends HTMLElement {
  get open() { return this.hasAttribute('open'); }
  set open(value) { this.toggleAttribute('open', !!value); }
}
class HTMLStyleElement extends HTMLElement {
  get media() { return this.getAttribute('media') || ''; }
  set media(v) { this.setAttribute('media', v); }
  get type() { return this.getAttribute('type') || ''; }
  set type(v) { this.setAttribute('type', v); }
  get disabled() { return !!this.sheet?.disabled; }
  set disabled(v) { if (this.sheet) this.sheet.disabled = !!v; }
}
class HTMLLinkElement extends HTMLElement {
  get href() {
    const ref = this.getAttribute('href');
    return ref === null ? '' : resolve(ref.trim(), imageBase);
  }
  set href(v) { this.setAttribute('href', v); }
  get rel() { return this.getAttribute('rel') || ''; }
  set rel(v) { this.setAttribute('rel', v); }
  get relList() { return this._relList ||= tokenList(this, 'rel'); }
  set relList(v) { this.rel = v; }
  get media() { return this.getAttribute('media') || ''; }
  set media(v) { this.setAttribute('media', v); }
  get type() { return this.getAttribute('type') || ''; }
  set type(v) { this.setAttribute('type', v); }
}
const formElementsKey = Symbol();
function formAction(value) { return value ? B.resolveURL(baseURL(),value) || value : state.href; }
function formMethod(value) { return /^(post|dialog)$/i.test(value) ? value.toLowerCase() : 'get'; }
class HTMLFormElement extends HTMLElement {
  get elements() {
    return this[formElementsKey] ||= formControls(() => {
      const fields = [];
      walk(this.getRootNode(),field => {
        if (field._ns === undefined && /^(input|select|button|textarea|fieldset|object|output)$/.test(field._tag) &&
            controlType(field) !== 'image' && formOwner(field) === this) fields.push(field);
      });
      return fields;
    });
  }
  get length() { return this.elements.length; }
  get action() { return formAction(this._attrs.action); }
  set action(v) { this.setAttribute('action',v); }
  get method() { return formMethod(this._attrs.method); }
  set method(v) { this.setAttribute('method',v); }
  get target() { return this._attrs.target || ''; }
  set target(v) { this.setAttribute('target',v); }
  get noValidate() { return this.hasAttribute('novalidate'); }
  set noValidate(v) { this.toggleAttribute('novalidate',!!v); }
  checkValidity() { return validateForm(this); }
  reportValidity() { return validateForm(this); }
  requestSubmit(submitter = null) { forms().submit(this,submitter,true); }
  submit() { forms().submit(this,null,false); }
}
class HTMLButtonElement extends HTMLElement {
  get type() { return controlType(this); }
  set type(v) { this.setAttribute('type',v); }
  get form() { return formOwner(this); }
}
class HTMLInputElement extends HTMLElement {
  get type() { return controlType(this); }
  set type(v) { this.setAttribute('type',v); }
  get min() { return this.getAttribute('min') || ''; }
  set min(v) { this.setAttribute('min',v); }
  get max() { return this.getAttribute('max') || ''; }
  set max(v) { this.setAttribute('max',v); }
  get step() { return this.getAttribute('step') || ''; }
  set step(v) { this.setAttribute('step',v); }
}
for (const cls of [HTMLButtonElement,HTMLInputElement]) {
  Object.defineProperties(cls.prototype,{
    formAction:{configurable:true,get() { return formAction(this._attrs.formaction); },set(v) { this.setAttribute('formaction',v); }},
    formMethod:{configurable:true,get() { return this.hasAttribute('formmethod') ? formMethod(this._attrs.formmethod) : ''; },
      set(v) { this.setAttribute('formmethod',v); }},
    formTarget:{configurable:true,get() { return this._attrs.formtarget || ''; },set(v) { this.setAttribute('formtarget',v); }},
    formNoValidate:{configurable:true,get() { return this.hasAttribute('formnovalidate'); },set(v) { this.toggleAttribute('formnovalidate',!!v); }}
  });
}
class HTMLTextAreaElement extends HTMLElement {
  get type() { return 'textarea'; }
}
class HTMLSelectElement extends HTMLElement {
  get type() { return this.multiple ? 'select-multiple' : 'select-one'; }
}
class ValidityState {
  constructor(field) { this._field = field; }
  get valid() { return !(controlIssues(this._field,controlType(this._field),{}) & 255); }
}
for (const [key,bit] of Object.entries({valueMissing:1,badInput:2,typeMismatch:4,tooShort:8,tooLong:16,
                                       rangeUnderflow:32,rangeOverflow:64,stepMismatch:128})) {
  Object.defineProperty(ValidityState.prototype,key,{configurable:true,enumerable:true,
    get() { return !!(controlIssues(this._field,controlType(this._field),{}) & bit); }});
}
for (const cls of [HTMLInputElement,HTMLSelectElement,HTMLTextAreaElement]) {
  Object.defineProperties(cls.prototype,{
    form:{configurable:true,get() { return formOwner(this); }},
    willValidate:{configurable:true,get() { return validationCandidate(this,controlType(this)); }},
    validity:{configurable:true,get() { return this._validity ||= new ValidityState(this); }},
    checkValidity:{configurable:true,writable:true,value:function checkValidity() {
      if (this.validity.valid) return true;
      dispatch(this,new Ev('invalid',{bubbles:false,cancelable:true}));
      return false;
    }}
  });
  if (cls !== HTMLSelectElement) for (const key of ['minLength','maxLength']) {
    const attr = key.toLowerCase();
    Object.defineProperty(cls.prototype,key,{configurable:true,
      get() {
        const value = this.getAttribute(attr);
        return value != null && /^\d+$/.test(value) && Number(value) <= 2147483647 ? Number(value) : -1;
      },
      set(v) {
        v |= 0;
        if (v < 0) throw new DOMException('Negative length','IndexSizeError');
        this.setAttribute(attr,v);
      }});
  }
}
class HTMLImageElement extends HTMLElement {
  get x() { const box = elementBox(this); return box ? Math.round(box[0]) : 0; }
  get y() { const box = elementBox(this); return box ? Math.round(box[1] + win.scrollY) : 0; }
}
class HTMLScriptElement extends HTMLElement {
  static supports(type) { type = String(type); return type === 'classic' || type === 'module' || type === 'importmap'; }
  get type() { return this.getAttribute('type') || ''; }
  set type(value) { this.setAttribute('type', value); }
  get async() { return scriptHooks ? scriptHooks.asyncValue(this) : this.hasAttribute('async'); }
  set async(value) { scriptHooks?.explicit(this); this.toggleAttribute('async',!!value); }
  get defer() { return this.hasAttribute('defer'); }
  set defer(value) { this.toggleAttribute('defer',!!value); }
  get noModule() { return this.hasAttribute('nomodule'); }
  set noModule(value) { this.toggleAttribute('nomodule',!!value); }
  get crossOrigin() {
    const value = this.getAttribute('crossorigin');
    return value === null ? null : value.toLowerCase() === 'use-credentials' ? 'use-credentials' : 'anonymous';
  }
  set crossOrigin(value) { value === null ? this.removeAttribute('crossorigin') : this.setAttribute('crossorigin',value); }
  get text() {
    const children = this._children;
    if (typeof children === 'number') return B.styleSource(children);
    if (!Array.isArray(children)) return isText(children) ? textValue(children) : '';
    let text = '';
    for (const child of children) if (isText(child)) text += textValue(child);
    return text;
  }
  set text(value) { this.textContent = value; }
}
let scriptHooks, treeScripts;
const insertScript = B.insertScript;
delete B.insertScript;
function queueScripts(list) {
  if (treeScripts === undefined) for (const el of list) scriptHooks.prepare(el);
  else if (!treeScripts) treeScripts = list;
  else for (const el of list) treeScripts.push(el);
}
B.scriptElement = function(el,ok) {
  if (ok === undefined) return el.ownerDocument === doc;
  dispatch(el,new Event(ok ? 'load' : 'error'));
};
const scriptElements = lazyAPI('scriptAPI', load => scriptHooks = load(insertScript,baseURL,liveEntry,walk,
  queueScripts,postTask,B.scriptElement),[]);
class Window extends EventTarget { constructor() { throw new TypeError('Illegal constructor'); } }
function Image(width, height) {
  if (!new.target) throw new TypeError('Image requires new');
  var img = makeElement('img');
  if (width !== undefined) img.setAttribute('width', width >>> 0);
  if (height !== undefined) img.setAttribute('height', height >>> 0);
  return img;
}
Image.prototype = HTMLImageElement.prototype;
N.prototype = Node.prototype;
Object.setPrototypeOf(g, Window.prototype);
Object.assign(g, { Node, Document, DocumentFragment, CharacterData, Text, Comment, CDATASection, ProcessingInstruction, Element, HTMLElement,
  SVGElement, SVGSVGElement, MathMLElement, HTMLIFrameElement, HTMLTemplateElement, HTMLImageElement, HTMLDetailsElement, HTMLLinkElement, HTMLStyleElement, Window, Image,
  HTMLFormElement, HTMLButtonElement, HTMLInputElement, HTMLTextAreaElement, HTMLSelectElement, HTMLScriptElement, ValidityState, DOMRect, DOMRectReadOnly });
var imageSource = {
  configurable: true, enumerable: true,
  get: function () { var src = this.getAttribute('src'); return src ? resolve(src.trim(), imageBase) : ''; },
  set: function (value) { this.setAttribute('src', value); }
};
Object.defineProperty(HTMLImageElement.prototype, 'src', imageSource);
Object.defineProperty(HTMLScriptElement.prototype, 'src', imageSource);
Object.defineProperty(HTMLIFrameElement.prototype, 'src', imageSource);
)JS"
#include "html_elements.inc"
R"JS(
// Shared attribute dictionaries are immutable. A write detaches just the
// affected element, including for dictionaries reused by the row decoder.
const emptyAttrs = Object.freeze(Object.create(null)), classAttrs = new Map(), tagNames = new Map();
function attrsForClass(value) {
  var attrs = classAttrs.get(value);
  if (attrs) return attrs;
  attrs = Object.create(null);
  attrs.class = value;
  if (value.length <= 128 && classAttrs.size < 256) classAttrs.set(value, Object.freeze(attrs));
  return attrs;
}
function parsedAttrs(source, share) {
  if (!source || typeof source !== 'object') return emptyAttrs;
  const keys = Object.keys(source);
  if (!keys.length) return emptyAttrs;
  if (keys.length === 1 && keys[0] === 'class') {
    const value = String(source.class);
    return attrsForClass(share && value.length > 128 ? share(value) : value);
  }
  // Construct with the final prototype so equal layouts share a QuickJS shape.
  const attrs = Object.create(null);
  for (const key of keys) if (key !== SBL) {
    const value = source[key];
    attrs[key] = share && typeof value === 'string' ? share(value) : value;
  }
  return attrs;
}
function writableAttrs(node) {
  var attrs = node._attrs;
  if (Object.isFrozen(attrs)) node._attrs = attrs = Object.assign(Object.create(null), attrs);
  return attrs;
}
function N(id, tag, attrs = emptyAttrs, ns = HTML_NS, prefix = null) {
  if (tag.length <= 32) {
    const known = tagNames.get(tag);
    if (known !== undefined) tag = known;
    else if (tagNames.size < 128) tagNames.set(tag, tag);
  }
  var proto = ns === SVG_NS ? (tag === 'svg' ? SVGSVGElement.prototype : SVGElement.prototype) :
              ns === MATH_NS ? MathMLElement.prototype : ns !== HTML_NS ? Element.prototype :
              tag === '#text' ? Text.prototype : tag === '#comment' ? Comment.prototype : tag === '#document' ? Document.prototype :
              tag === '#document-fragment' ? DocumentFragment.prototype : tag === '#pi' ? ProcessingInstruction.prototype :
              htmlPrototype(tag);
  var node = Object.create(proto);
  node._id = id;
  node._tag = tag;
  node._attrs = attrs;
  if (attrs.style) B.noteInlineViewName(attrs.style);
  node._parent = null;
  node._children = null;
  if (ns !== HTML_NS) node._ns = ns;
  if (prefix) node._prefix = prefix;
  if (ns === HTML_NS && tag === 'input') Object.defineProperty(node, 'src', imageSource);
  if (id >= nextId) nextId = id + 1;
  return node;
}

function makeText(v, tag = '#text') {
  var n = N(nextId++, tag);
  n._text = String(v == null ? '' : v);
  return n;
}
function makeElement(tag) {
  tag = String(tag == null ? '' : tag).toLowerCase();
  if (!/^[a-z_][a-z0-9._:\-]*$/.test(tag)) throw new Error('createElement: invalid tag name "' + tag + '"');
  return N(nextId++, tag);
}
function isElement(n) { return !!n && typeof n._tag === 'string' && n._tag[0] !== '#'; }
var idCache = new Map();
function invalidateTree(node) {
  if ((!idCache.size && tagBuckets === undefined) || !isElement(node) || !liveEntry(node)) return;
  tagBuckets = undefined;
  if (!idCache.size) return;
  function forget(n) { if (n._attrs.id) idCache.delete(n._attrs.id); }
  forget(node);
  walk(node, forget);
}
function unlink(node, moving = false, replacing = false) {
  var p = node._parent;
  if (!p) return;
  if (beforeRemoval) beforeRemoval(p,node);
  const owner = node.ownerDocument;
  const disconnect = !moving && definitions.size && liveEntry(node);
  if (owner !== doc) node._owner = owner;
  else if (node._owner) delete node._owner;
  if (node._tag === 'style' || node._tag === 'link' || p._tag === 'style') B.motionSheetChanged();
  B.detachMotion(node);
  invalidateTree(node);
  var i = childIndex(node);
  if (watchCount && i >= 0) {
    const removed = [node], matched = interested(p,replacing ? null : 'childList',null,removed);
    if (matched) changedChildren(p,matched,null,removed,i ? childAt(p,i-1) : null,childAt(p,i+1));
  }
  if (p._children === node) p._children = null;
  else if (i >= 0) p._children.splice(i, 1);
  liveLists = undefined;
  node._parent = null;
  if (disconnect) customTree(node, null, owner, true);
}
function checkInsertion(parent, node) {
  if (!(node instanceof Node)) throw new TypeError('appendChild: argument is not a node');
  if (node instanceof Document || node instanceof Attr || parent instanceof Attr ||
      parent instanceof CharacterData || containsNode(node, parent))
    throw new DOMException('Invalid node hierarchy', 'HierarchyRequestError');
}
function adopt(parent, node, before, batch) {
  checkInsertion(parent, node);
  var at = -1;
  if (before !== undefined && before !== null) {
    at = before instanceof Node && before._parent === parent ? childIndex(before) : -1;
    if (at < 0) throw new Error('insertBefore: reference node is not a child');
    if (node === before) return node;
    if (node._parent === parent && childIndex(node) < at) --at;
  }
  if (node._tag === '#document-fragment') {
    if ((definitions.size || scriptHooks) && treeScripts === undefined)
      return editTree(() => adopt(parent, node, before, batch));
    // Move the children in order. The fragment itself stays detached and
    // empty, and never becomes part of the serialized layout tree.
    if (beforeRemoval) beforeRemoval(node);
    const children = childSnapshot(node,!watchCount), owner = node.ownerDocument;
    const matched = watchCount && !batch && interested(parent,'childList');
    const added = matched ? [] : batch;
    if (watchCount && children.length) {
      const removed = interested(node,'childList',null,children);
      if (removed) changedChildren(node,removed,null,children);
    }
    node._children = null;
    liveLists = undefined;
    for (const child of children) {
      child._parent = null;
      if (owner !== doc) child._owner = owner;
      else if (child._owner) delete child._owner;
      adopt(parent, child, before, added);
    }
    if (matched) inserted(parent,added,matched);
    return node;
  }
  if (node._parent && !dirty) mark(node._parent,node);
  const previousOwner = definitions.size && node.ownerDocument;
  const disconnected = previousOwner && liveEntry(node);
  unlink(node, true);
  if (node._owner) delete node._owner;
  node._parent = parent;
  if (at < 0) appendRaw(parent,node);
  else childList(parent).splice(at, 0, node);
  if (batch) batch.push(node);
  else if (watchCount) {
    const matched = interested(parent,'childList');
    if (matched) {
      const index = at < 0 ? childCount(parent) - 1 : at;
      changedChildren(parent,matched,[node],null,index ? childAt(parent,index-1) : null,childAt(parent,index+1));
    }
  }
  if (node._tag === 'style') B.motionSheetChanged(inspectableStyle(node));
  if (node._tag === 'link') noteLink(node);
  if (parent._tag === 'style') B.motionSheetChanged(parent.textContent);
  invalidateTree(node);
  mark(parent,node);
  if (scriptHooks) scriptHooks.inserted(parent,node);
  if (previousOwner) customTree(node, null, previousOwner, disconnected);
  return node;
}
// A large query also makes measurable progress during startup. Keep the
// checkpoint sparse, particularly for small, frequently repeated lookups.
var visited = 0;
// Selectors and marker lookups never need to materialize text nodes.
function walk(n, fn) {
  var children = n._children;
  if (!Array.isArray(children)) {
    if (!isElement(children)) return true;
    if ((++visited & 1023) === 0) B.progress();
    return fn(children) !== false && walk(children,fn);
  }
  for (var i = 0; i < children.length; i++) {
    var c = children[i];
    if (typeof c === 'string' || c._tag[0] === '#') continue;
    if ((++visited & 1023) === 0) B.progress();
    if (fn(c) === false) return false;
    if (walk(c, fn) === false) return false;
  }
  return true;
}
function containsNode(root, node) {
  for (var n = node; n; n = n._parent) if (n === root) return true;
  return false;
}
function content(n) {
  if (typeof n === 'string') return n;
  if (n instanceof CharacterData) return n._text;
  var children = n._children;
  if (typeof children === 'number') return B.styleSource(children);
  if (typeof children === 'string') return children;
  if (children && !Array.isArray(children)) return children._tag === '#comment' || children._tag === '#pi' ? '' : content(children);
  var out = '';
  if (children) for (var i = 0; i < children.length; ++i) {
    const c = children[i];
    if (typeof c === 'string') out += c;
    else if (c._tag !== '#comment' && c._tag !== '#pi') out += content(c);
  }
  return out;
}
// Numeric leaves reference inline styles larger than the CSSOM inspection
// limit. Internal style probes must not force those strings into the JS heap.
function inspectableStyle(node) {
  return typeof node._children === 'number' ? '' : node.textContent;
}
function clearChildren(node) {
  if (beforeRemoval) beforeRemoval(node);
  var children = objectChildren(node);
  if (watchCount && children) interested(node,null,null,children);
  const owner = node instanceof Document ? node : node.ownerDocument;
  const disconnect = definitions.size && containsNode(doc, node);
  if (children) for (var i = 0; i < children.length; ++i) {
    if (typeof children[i] === 'string') continue;
    invalidateTree(children[i]);
    B.detachMotion(children[i]);
    if (owner !== doc) children[i]._owner = owner;
    else if (children[i]._owner) delete children[i]._owner;
    children[i]._parent = null;
  }
  node._children = null;
  liveLists = undefined;
  if (disconnect && children) for (const child of children)
    if (typeof child !== 'string') customTree(child, null, owner, true);
}

function firstSelected(select, options) {
  var index = options.findIndex(function (o) { return o._selected ?? o.defaultSelected; });
  if (index >= 0 || select._selectionCleared || select.hasAttribute('multiple') || Number(select._attrs.size) > 1) return index;
  return options.findIndex(function (o) {
    return !o.hasAttribute('disabled') && !(o._parent._tag === 'optgroup' && o._parent.hasAttribute('disabled'));
  });
}
function setSelection(select, indices) {
  select._selectionCleared = true;
  select.options.forEach(function (o, i) {
    o._selected = indices.has(i);
    if (o._selected) select._selectionCleared = false;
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
function formOwner(node) {
  if (node._attrs.form == null) return node.closest('form');
  if (!node._attrs.form) return null;
  const target = node.getRootNode().getElementById?.(node._attrs.form);
  return target?._tag === 'form' ? target : null;
}
function setChecked(node, on) {
  if (on && node.name && String(node._attrs.type).toLowerCase() === 'radio') {
    const form = formOwner(node);
    let root = node;
    while (root._parent) root = root._parent;
    walk(root, function (other) {
      if (other !== node && other._tag === 'input' && other.name === node.name &&
          String(other._attrs.type).toLowerCase() === 'radio' && formOwner(other) === form)
        other._checked = false;
    });
  }
  node._checked = on;
}

function controlType(node) {
  if (node._tag === 'button') return /^(button|reset)$/i.test(node._attrs.type) ? node._attrs.type.toLowerCase() : 'submit';
  if (node._tag !== 'input') return node._tag;
  const raw = node._attrs.type;
  if (!raw || raw.length > 14) return 'text';
  const type = raw.toLowerCase();
)JS"
R"JS(  return /^(hidden|text|search|tel|url|email|password|date|month|week|time|datetime-local|number|range|color|checkbox|radio|file|submit|image|reset|button)$/.test(type) ? type : 'text';
}
function disabledControl(node) {
  if (node.disabled) return true;
  if (node._tag === 'option') return node._parent?._tag === 'optgroup' && node._parent.disabled;
  if (node._tag === 'optgroup') return false;
  for (let n = node, p = node._parent; p; n = p, p = p._parent) {
    if (p._tag !== 'fieldset' || !p.disabled) continue;
    if (n._tag === 'legend' && objectChildren(p)?.find(c => c._tag === 'legend') === n) continue;
    return true;
  }
  return false;
}
// Form relationships last for one query. Rebuild on the next query after
// name, form, checkedness or tree order may have changed.
function formFields(node, query) {
  if (query.fields) return query.fields;
  const fields = query.fields = [], groups = new Map();
  let root = node;
  while (root._parent) root = root._parent;
  function add(field) {
    if (!/^(input|select|button|textarea)$/.test(field._tag)) return;
    const owner = formOwner(field), type = controlType(field);
    fields.push({field,owner,type});
    if (type !== 'radio' || !field.name) return;
    if (!groups.has(owner)) groups.set(owner,new Map());
    const radios = groups.get(owner);
    if (!radios.has(field.name)) radios.set(field.name,{checked:false,required:false});
    const group = radios.get(field.name);
    group.checked ||= field.checked;
    group.required ||= field.required;
  }
  add(root); walk(root, add);
  query.groups = groups;
  return fields;
}
function radioGroup(node, query) {
  if (!node.name) return node;
  formFields(node,query);
  return query.groups.get(formOwner(node))?.get(node.name) || node;
}
function missingOption(node) {
  const options = node.options, i = firstSelected(node, options);
  return i < 0 || (!i && !node.multiple && !(Number(node._attrs.size) > 1) &&
    options[0]._parent === node && options[0].value === '');
}
function validationCandidate(node, type) {
  if (!/^(input|select|textarea|button)$/.test(node._tag) || /^(hidden|button|reset)$/.test(type) ||
      disabledControl(node) || (node._tag !== 'select' && node._tag !== 'button' && node.readOnly)) return false;
  for (let p = node._parent; p; p = p._parent) if (p._tag === 'datalist') return false;
  return true;
}
function controlIssues(node, type, query) {
  if (!validationCandidate(node,type)) return null;
  if (type === 'select') return +(node.required && missingOption(node));
  if (type === 'checkbox') return +(node.required && !node.checked);
  if (type === 'radio') {
    const group = radioGroup(node,query);
    return +(group.required && !group.checked);
  }
  if (/^(submit|image|color)$/.test(type)) return 0;
  const a = node._attrs;
  return B.cssControl(type,node.value,a.min,a.max,a.step,a.value,a.minlength,a.maxlength,
                      node.required,node.multiple,node._edited);
}
function validateForm(form) {
  const query = {};
  const invalid = formFields(form,query).filter(({field,owner,type}) =>
    owner === form && (controlIssues(field,type,query) & 255));
  for (const {field} of invalid) dispatch(field,new Event('invalid',{cancelable:true}));
  return !invalid.length;
}
function matchControl(node, name, query) {
  const tag = node._tag, a = node._attrs;
  if (name === 'defined') return !!customState.get(node) || B.cssControl(tag);
  if (name.endsWith('-value')) return tag === 'meter' && B.cssControl(name,a.value,a.min,a.max,a.low,a.high,a.optimum);
  if (tag === 'progress') return name === 'indeterminate' && a.value == null;
  if (tag === 'form' || (tag === 'fieldset' && (name === 'valid' || name === 'invalid'))) {
    if (name !== 'valid' && name !== 'invalid') return false;
    const invalid = formFields(node,query).some(({field,owner,type}) =>
        (tag === 'form' ? owner === node : containsNode(node,field)) && (controlIssues(field,type,query) & 255));
    return invalid === (name === 'invalid');
  }
  if (!/^(input|select|textarea|option|optgroup|button|fieldset)$/.test(tag)) return false;
  if (name === 'disabled' || name === 'enabled') return disabledControl(node) === (name === 'disabled');
  if (tag === 'option') return name === 'default' ? node.defaultSelected : name === 'checked' && node.selected;
  if (tag === 'optgroup' || tag === 'fieldset') return false;
  const type = controlType(node), toggle = type === 'checkbox' || type === 'radio';
  if (name === 'checked') return toggle && node.checked;
  if (name === 'indeterminate') return type === 'checkbox' ? !node.hasAttribute('switch') && node.indeterminate :
    type === 'radio' && !radioGroup(node,query).checked;
  if (name === 'default') {
    if (toggle) return node.defaultChecked;
    const form = formOwner(node);
    return !!form && formFields(node,query).find(f => f.owner === form && /^(submit|image)$/.test(f.type))?.field === node;
  }
  if (name === 'required' || name === 'optional') return !/^(hidden|range|color|button|submit|reset|image)$/.test(type) &&
    node.required === (name === 'required');
  if (name === 'blank') return toggle ? !node.checked : !/^(hidden|range|color|button|submit|reset|image)$/.test(type) && node.value === '';
  if (name.startsWith('user-') && !node._committed) return false;
  const issues = controlIssues(node,type,query);
  if (issues === null) return false;
  // field_issue in css_controls.h stores range applicability separately from faults.
  if (name === 'in-range' || name === 'out-of-range') return !!(issues & 256) && !!(issues & 96) === (name === 'out-of-range');
  return !!(issues & 255) === (name === 'invalid' || name === 'user-invalid');
}
// Store a single child directly. A string is an unobserved text node, a
// number is a native source reference. Only siblings need a backing array.
function appendRaw(node, child) {
  const list = node._children;
  if (list === null) node._children = child;
  else if (Array.isArray(list)) list.push(child);
  else node._children = [typeof list === 'number' ? B.styleSource(list) : list,child];
}
function childCount(node) {
  const list = node._children;
  return list === null ? 0 : Array.isArray(list) ? list.length : 1;
}
function childIndex(node) {
  if (!node?._parent) throw new Error('Node has no parent');
  const list = node._parent._children;
  return list === node ? 0 : list.indexOf(node);
}
// For read-only traversals that can ignore a lone unobserved text leaf.
function objectChildren(node) {
  const list = node._children;
  return typeof list !== 'object' || !list ? null : Array.isArray(list) ? list : [list];
}
function childList(node) {
  const children = node._children;
  if (Array.isArray(children)) return children;
  return node._children = children === null ? [] : [typeof children === 'number' ? B.styleSource(children) : children];
}
function childAt(node, i) {
  const list = node._children;
  if (list === null) return null;
  const many = Array.isArray(list);
  if (i === -1) i = many ? list.length - 1 : 0;
  if (!many && i !== 0) return null;
  const value = many ? list[i] : list;
  if (typeof value !== 'string' && typeof value !== 'number') return value || null;
  const text = makeText(typeof value === 'number' ? B.styleSource(value) : value);
  text._parent = node;
  if (many) list[i] = text;
  else node._children = text;
  return text;
}
function nearbyElement(node, start, step) {
  const list = node?._children;
  if (!Array.isArray(list)) return start === 0 && isElement(list) ? list : null;
  for (let i = start; i >= 0 && i < list.length; i += step)
    if (isElement(list[i])) return list[i];
  return null;
}
Object.defineProperties(N.prototype, {
  nodeType: { get: function () { return this._tag === '#text' ? 3 : this._tag === '#comment' ? 8 : this._tag === '#document' ? 9 : this._tag === '#document-fragment' ? 11 : 1; } },
  nodeName: { get: function () { return isElement(this) ? this.tagName : this._tag; } },
  nodeValue: {
    get: function () { return this instanceof CharacterData ? this._text : null; },
    set: function (v) { if (this instanceof CharacterData) this.textContent = v; }
  },
  baseURI: { get: function () { return baseURL(); } },
  ownerDocument: { get: function () {
    if (this instanceof Document) return null;
    let root = this;
    while (root._parent) root = root._parent;
    return root instanceof Document ? root : root._owner || doc;
  } },
  parentNode: { get: function () { return this._parent; } },
  parentElement: { get: function () { return isElement(this._parent) ? this._parent : null; } },
  childNodes: { get: function () { return this[childNodesKey] ||= childNodes(this); } },
  children: {
    get: function () {
      return this[childrenKey] ||= collection(() => elementChildren(this));
    }
  },
  childElementCount: { get: function () {
    const list = this._children;
    if (!Array.isArray(list)) return +isElement(list);
    let count = 0;
    for (const child of list) if (isElement(child)) ++count;
    return count;
  } },
  firstChild: { get: function () { return childAt(this,0); } },
  lastChild: { get: function () { return childAt(this,-1); } },
  firstElementChild: { get: function () { return nearbyElement(this,0,1); } },
  lastElementChild: { get: function () { return nearbyElement(this,childCount(this) - 1,-1); } },
  nextElementSibling: { get: function () {
    return this._parent && nearbyElement(this._parent,childIndex(this) + 1,1);
  } },
  previousElementSibling: { get: function () {
    return this._parent && nearbyElement(this._parent,childIndex(this) - 1,-1);
  } },
  nextSibling: {
    get: function () {
      var p = this._parent;
      if (!p) return null;
      var i = childIndex(this);
      return i >= 0 ? childAt(p,i + 1) : null;
    }
  },
  previousSibling: {
    get: function () {
      var p = this._parent;
      if (!p) return null;
      var i = childIndex(this);
      return i > 0 ? childAt(p,i - 1) : null;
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
  title: {
    get: function () { return this.getAttribute('title') || ''; },
    set: function (v) { this.setAttribute('title', String(v)); }
  },
  disabled: {
    get: function () { return this.hasAttribute('disabled'); },
    set: function (v) { this.toggleAttribute('disabled', !!v); }
  },
  required: {
    get: function () { return this.hasAttribute('required'); },
    set: function (v) { this.toggleAttribute('required', !!v); }
  },
  readOnly: {
    get: function () { return this.hasAttribute('readonly'); },
    set: function (v) { this.toggleAttribute('readonly', !!v); }
  },
  multiple: {
    get: function () { return this.hasAttribute('multiple'); },
    set: function (v) { this.toggleAttribute('multiple', !!v); }
  },
  className: {
    get: function () { var v = this._attrs['class']; return v == null ? '' : String(v); },
    set: function (v) { this.setAttribute('class', v); }
  },
  textContent: {
    get: function () { return content(this); },
    set: function (v) {
      var s = v == null ? '' : String(v);
      if (this._tag === 'style' || this._parent?._tag === 'style') B.motionSheetChanged(s);
      if (this._tag === 'textarea') B.controlWrite();
      if (this instanceof CharacterData) {
        if (watchCount) changedValue(this,'characterData',null,this._text);
        this._text = s;
        if (this._tag === '#text') {
          mark(this);
          if (this._parent?._tag === 'script') scriptHooks?.prepare(this._parent);
        }
        return;
      }
      if (definitions.size) return editTree(() => replaceContent(this, s));
)JS"
R"JS(      replaceContent(this, s);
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
      if (this instanceof HTMLTemplateElement) return this.content.innerHTML;
      if (this._ns === undefined && RAWTEXT[this._tag] === 1) return this.textContent;
      if (typeof this._children === 'string') return escText(this._children);
      var out = [];
      const children = objectChildren(this);
      if (children) for (const child of children) emit(child, out, false);
      return out.join('');
    },
    set: function (v) {
      var text = v == null ? '' : String(v);
      if (this._tag === 'style' || /<style\b/i.test(text)) B.motionSheetChanged(text);
      const raw = this._ns === undefined && RAWTEXT[this._tag] === 1;
      const parts = raw || !/[<&\r\0]/.test(text) ? text : parseFragment(text,this);
      // Replacing an unread template does not need to parse the old source.
      if (this instanceof HTMLTemplateElement && this._source) delete this._source;
      const target = this instanceof HTMLTemplateElement ? this.content : this;
      editTree(() => replaceContent(target, parts));
    }
  },
  outerHTML: {
    get: function () { var out = []; emit(this, out, false); return out.join(''); },
    set: function (v) {
      var p = this._parent;
      if (!p) return;
      if (p instanceof Document) throw new DOMException('Invalid parent','NoModificationAllowedError');
      var parts = parseFragment(v == null ? '' : String(v),p);
      editTree(() => replaceNode(p,this,parts));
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
      if (this._edited) this._edited = false;
      if (this._tag === 'textarea') { this.textContent = v == null ? '' : String(v); return; }
      this.setAttribute('value', v == null ? '' : v);
    }
  },
  options: { get: function () { return this[optionsKey] ||= this.getElementsByTagName('option'); } },
  selectedIndex: {
    get: function () { return firstSelected(this, this.options); },
    set: function (v) { setSelection(this, new Set([Number(v)])); B.controlWrite(); mark(); }
  },
  checked: {
    get: function () { return this._checked ?? this.defaultChecked; },
    set: function (v) { setChecked(this, !!v); B.controlWrite(); mark(); }
  },
  defaultChecked: {
    get: function () { return this.hasAttribute('checked'); },
    set: function (v) { this.toggleAttribute('checked', !!v); }
  },
  indeterminate: {
    get: function () { return !!this._mixed; },
    set: function (v) { this._mixed = !!v; B.controlWrite(); mark(); }
  },
  defaultSelected: {
    get: function () { return this.hasAttribute('selected'); },
    set: function (v) { this.toggleAttribute('selected', !!v); }
  },
  selected: {
    get: function () {
      const select = this.closest('select');
      if (!select || select.hasAttribute('multiple')) return this._selected ?? this.defaultSelected;
      const options = select.options;
      return options[firstSelected(select,options)] === this;
    },
    set: function (v) {
      var select = this.closest('select');
      if (v && select && !select.hasAttribute('multiple')) select.selectedIndex = select.options.indexOf(this);
      else {
        this._selected = !!v;
        if (select) select._selectionCleared = !select.options.some(o => o._selected ?? o.defaultSelected);
        B.controlWrite(); mark();
      }
    }
  },
  hidden: {
    get: function () { return Object.prototype.hasOwnProperty.call(this._attrs, 'hidden'); },
    set: function (v) { if (v) this.setAttribute('hidden', ''); else this.removeAttribute('hidden'); }
  },
  classList: {
    get: function () { return this._classList ||= tokenList(this, 'class'); },
    set: function (value) { this.classList.value = value; }
  },
  style: {
    get: function () { return styleOf(this); },
    set: function (v) { writeStyle(this, parseStyle(v, true)); }
  },
  sheet: {
    get: function () {
      if (this._tag !== 'style' && this._tag !== 'link') return undefined;
      if (this._tag === 'link' && !stylesheetLink(this)) return null;
      if (!this.isConnected || (this.type && this.type.toLowerCase() !== 'text/css')) return null;
      if (!this._sheet) {
        var sheet = Object.create(CSSStyleSheet.prototype);
        sheet.ownerNode = this;
        sheet.parentStyleSheet = null;
        sheet.ownerRule = null;
        sheet.href = this._tag === 'link' && this.hasAttribute('href') ?
          resolve(this.getAttribute('href').trim(), imageBase) : null;
        sheet._constructed = false;
        sheet._text = null;
        sheet._writable = false;
        sheet._rules = [];
        var self = this;
        sheet._cssRules = makeRuleList(function () { syncSheet(sheet); return sheet._rules; });
        sheet._media = makeMediaList(this.getAttribute('media') || '', function (v) {
          if (v) self.setAttribute('media', v); else self.removeAttribute('media');
        });
        this._sheet = sheet;
      }
      return this._sheet;
    }
  }
});

function validToken(value) {
  value = String(value);
  if (!value || /[\t\n\f\r ]/.test(value)) throw new SyntaxError('Expected a single token');
  return value;
}
class DOMTokenList {
  constructor() { throw new TypeError('Illegal constructor'); }
  _list() { return [...new Set(this.value.split(/[\t\n\f\r ]+/).filter(Boolean))]; }
  _save(tokens) {
    if (tokens.length || this._el.hasAttribute(this._attr)) this.value = tokens.join(' ');
  }
  get length() { return this._list().length; }
  get value() { return this._el.getAttribute(this._attr) || ''; }
  set value(v) { this._el.setAttribute(this._attr, String(v)); }
  item(i) { return this._list()[i >>> 0] || null; }
  contains(token) { return this._list().includes(String(token)); }
  add(...tokens) { this._save([...new Set(this._list().concat(tokens.map(validToken)))]); }
  remove(...tokens) {
    var drop = new Set(tokens.map(validToken));
    this._save(this._list().filter(t => !drop.has(t)));
  }
  toggle(token, force) {
    token = validToken(token);
    var has = this.contains(token), next = force === undefined ? !has : !!force;
    if (has !== next) next ? this.add(token) : this.remove(token);
    return next;
  }
  replace(old, next) {
    old = validToken(old); next = validToken(next);
    var list = this._list(), i = list.indexOf(old);
    if (i < 0) return false;
    list[i] = next;
    this._save([...new Set(list)]);
    return true;
  }
  keys() { return this._list().keys(); }
  values() { return this._list().values(); }
  entries() { return this._list().entries(); }
  [Symbol.iterator]() { return this.values(); }
  forEach(fn, self) { this._list().forEach((v,i) => fn.call(self,v,i,this)); }
  toString() { return this.value; }
}
g.DOMTokenList = DOMTokenList;
function tokenList(el, attr) {
  var target = Object.create(DOMTokenList.prototype);
  target._el = el; target._attr = attr;
  return new Proxy(target, {
    get(t, k) { return typeof k === 'string' && /^\d+$/.test(k) ? t.item(k) ?? undefined : t[k]; },
    has(t, k) { return k in t || (typeof k === 'string' && /^\d+$/.test(k) && +k < t.length); }
  });
}

/* ---------- style attribute ---------- */
function cssName(k) {
  if (k.startsWith('--')) return k;
  k = k.toLowerCase();
  return k === '-webkit-background-clip' ? 'background-clip' : k;
}
function cssEscape(ident) {
  var s = String(ident), out = '';
  for (var i = 0; i < s.length; ) {
    var cp = s.codePointAt(i), ch = String.fromCodePoint(cp), hex = cp.toString(16);
    var next = i + ch.length;
    if (cp === 0) out += '\uFFFD';
    else if ((cp >= 1 && cp <= 0x1f) || cp === 0x7f) out += '\\' + hex + ' ';
    else if (i === 0 && cp >= 0x30 && cp <= 0x39) out += '\\' + hex + ' ';
    else if (i === 1 && s[0] === '-' && cp >= 0x30 && cp <= 0x39) out += '\\' + hex + ' ';
    else if (i === 0 && cp === 0x2d && s.length === 1) out += '\\-';
    else if ((cp >= 0x80 && (cp < 0xd800 || cp > 0xdfff)) || ch === '-' || ch === '_' ||
             (cp >= 0x30 && cp <= 0x39) || (cp >= 0x41 && cp <= 0x5a) || (cp >= 0x61 && cp <= 0x7a))
      out += ch;
    else out += '\\' + ch;
    i = next;
  }
  return out;
}
g.CSS = {
  escape: cssEscape,
  registerProperty: registerProperty,
  supports: function (property, value) {
    var text = String(property);
    if (arguments.length > 1) return B.css(cssName(text), String(value));
    return text.length <= 1024 && B.css(null, text);
  }
};
var priority = /!\s*important\s*$/i;
function parseStyle(text, validate, preserveCase) {
  var map = Object.create(null), start = 0, quote = '', depth = 0;
  text = String(text == null ? '' : text);
  for (var i = 0; i <= text.length; ++i) {
    var ch = text[i];
    if (ch === '\\') { ++i; continue; }
    if (quote) { if (ch === quote) quote = ''; continue; }
    if (ch === '"' || ch === "'") { quote = ch; continue; }
    if (ch === '(' || ch === '[' || ch === '{') ++depth;
    if ((ch === ')' || ch === ']' || ch === '}') && depth) --depth;
    if (i !== text.length && (depth || ch !== ';')) continue;
    var part = text.slice(start, i), colon = part.indexOf(':');
    start = i + 1;
    if (colon < 1) continue;
    var k = part.slice(0, colon).trim(), v = part.slice(colon + 1).trim();
    if (!preserveCase) k = cssName(k);
    if (k && v && (!validate || validDeclaration(k, v, validate)) &&
        (!priority.test(map[k]) || priority.test(v))) map[k] = v;
  }
  return map;
}
function validDeclaration(k, v, scope) {
  if (scope === true) return B.css(k, v.replace(priority, '').trim());
  if (scope === 'page' || scope === 'margin') v = v.replace(priority, '').trim();
  else if (priority.test(v)) return false;
  return B.css(k, v, scope);
}
function kebabCase(k) {
  if (k === 'cssFloat') return 'float';
  if (k.startsWith('webkit') && k[6] >= 'A' && k[6] <= 'Z') k = '-' + k;
  return k.replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); });
}
function styleText(map) {
  var parts = [];
  for (var k in map) if (Object.prototype.hasOwnProperty.call(map, k) && map[k] !== '') parts.push(k + ': ' + map[k]);
  return parts.join('; ');
}
function writeStyle(el, map, onWrite) {
  var text = styleText(map);
  const old = el._attrs.style ?? null;
  if (!onWrite && old === (text || null)) return;
  if (onWrite) onWrite(text);
  else B.beforeStyleChange?.(el,'style',text || null);
  if (text) writableAttrs(el).style = text;
  else if ('style' in el._attrs) {
    detachAttribute(el,null,'style',old);
    delete writableAttrs(el).style;
  }
  if (!onWrite && watchCount) changedValue(el,'attributes','style',old);
  if (!onWrite && map['view-transition-name']) B.inlineViewNames = true;
  mark(onWrite ? null : el);
  if (!onWrite) B.afterStyleChange?.(el);
  if (!onWrite && definitions.size) customAttribute(el, 'style', old, text || null);
}
function computedIdentifiers(node, value) {
  if (!value || !/(?:^|[^\w-])ident\(/i.test(value)) return value;
  let index = 1, count = 1;
  if (node._parent && /sibling-(?:count|index)\(/i.test(value)) {
    const siblings = node._parent.children;
    index = siblings.indexOf(node) + 1;
    count = siblings.length;
  }
  return B.cssIdent(value,index,count,node._attrs) ?? null;
}
)JS"
R"JS(// Author declarations available to the bounded CSSOM. The native layout
// remains the source of resolved geometry and interaction measurements.
const inheritedStyle = /^(?:color|cursor|direction|visibility|white-space|white-space-collapse|word-break|overflow-wrap|word-wrap|line-break|line-height|letter-spacing|word-spacing|tab-size|writing-mode|text-orientation|text-(?:align|align-last|indent|justify|transform|shadow|wrap|wrap-mode|wrap-style|rendering)|-webkit-text-fill-color|hyphens|hyphenate-character|font(?:-[\w-]+)?|list-style(?:-[\w-]+)?|border-collapse|border-spacing|caption-side|empty-cells|quotes|pointer-events|fill(?:-[\w-]+)?|stroke(?:-[\w-]+)?)$/;
// Resolve each inherited variable where it was declared. Memoize only for this
// read so a retained computed style sees subsequent edits and reparenting.
function computedValue(el, key, unanimated = false) {
  const property = cssName(String(key));
  if (el._pseudoHost) {
    const host = el._pseudoHost, pseudo = el._pseudoName;
    return B.animationValues(host, pseudo)?.[property] ?? B.baseComputedValue(host, property, pseudo);
  }
  var seen = new Map(), stack = [], budget = 256, registrations;
  function resolve(node, name, depth) {
    if (depth > 16) return null;
    var custom = name.startsWith('--');
    var def = custom && (registrations ||= propertyRegistrations()).get(name);
    var initial = def ? def.initialValue : name === 'background-clip' ? 'border-box' :
      name === 'hyphens' ? 'manual' : name === 'hyphenate-character' ? 'auto' : null;
    if (!custom) {
      if (name === 'top' || name === 'right' || name === 'bottom' || name === 'left' ||
          name === 'min-height' || name === 'min-width') initial = 'auto';
      else if (name === 'max-height' || name === 'max-width') initial = 'none';
      else if (name === 'position') initial = 'static';
    }
    for (; node && --budget >= 0; node = node._parent) {
      if (!seen.has(node)) {
        const values = node instanceof Element && node.isConnected ?
          B.cascadedStyle(node) : parseStyle(node._attrs.style, true);
        if (!unanimated && node instanceof Element) B.applyAnimationValues(node, values);
        seen.set(node, {values, cache: Object.create(null)});
      }
      var data = seen.get(node);
      if (name in data.cache) {
        var hit = data.cache[name];
        if (hit.active) {
          // A fallback can recover outside a cycle, but never inside it.
          for (var i = stack.indexOf(hit); i < stack.length; ++i) stack[i].cyclic = true;
          return null;
        }
        return hit.value;
      }
      var value = (B.motionLonghand(data.values,name) ?? data.values[name] ?? '').replace(priority, '').trim();
      if (!value && node instanceof Element && /^(?:field-sizing|overflow-anchor|scroll-(?:margin|padding|snap|initial-target|start-target)|overscroll-|pointer-events|user-select|caret|accent-color|nav-|spatial-navigation-|stroke|fill-|stop-|[cr]?[xy]$|[rd]$|overflow-clip-margin|view-transition-)/.test(name))
        value = B.interaction(node._id, name) || '';
      if (!custom) {
        if (name === 'field-sizing') initial = 'fixed';
        else if (name === 'overflow-anchor') initial = 'auto';
        else if (name === 'scroll-initial-target' || name === 'scroll-start-target') initial = 'none';
        else if (name.startsWith('view-transition-')) initial = name === 'view-transition-group' ? 'normal' :
          name === 'view-transition-name' && node === doc.documentElement ? 'root' : 'none';
        if (/(?:var|ident)\(/i.test(value)) {
          value = computedIdentifiers(node, expand(node, value, depth));
          if (value === null || !B.css(name,value)) value = name === 'animation-name' || name === 'view-transition-name' ? 'none' : '';
        }
      }
      if (/^inherit$/i.test(value) || (name === 'color' && /^currentcolor$/i.test(value))) continue;
      if (!value || /^(unset|revert|revert-layer)$/i.test(value)) {
        if (custom ? !def || def.inherits : inheritedStyle.test(name)) continue;
        return initial;
      }
      if (/^initial$/i.test(value)) return initial;
      if (!custom) return value;
      if (!/(?:var|ident)\(/i.test(value)) {
        if (!def || B.css(def.syntax, value, 'registered')) return value;
        if (def.inherits) continue;
        return initial;
      }
      var entry = data.cache[name] = { active: true };
      stack.push(entry);
      var result = computedIdentifiers(node, expand(node, value, depth));
      stack.pop();
      entry.active = false;
      entry.value = !entry.cyclic && result !== null && B.css(name, result) ? result : null;
      if (def && (entry.value === null || !B.css(def.syntax, entry.value, 'registered')))
        entry.value = def.inherits ? resolve(node._parent, name, depth + 1) : initial;
      return entry.value;
    }
    return initial;
  }
  function expand(node, text, depth) {
    if (depth > 16 || --budget < 0) return null;
    var result = '', start = 0, quote = '';
    for (var i = 0; i < text.length; ++i) {
      var ch = text[i];
      if (quote) { if (ch === quote) quote = ''; continue; }
      if (ch === '"' || ch === "'") { quote = ch; continue; }
      if (text.slice(i, i + 4).toLowerCase() !== 'var(' || (i && /[\w-]/.test(text[i - 1]))) continue;
      var arg = i + 4, comma = -1, level = 1;
      for (var j = arg; j < text.length; ++j) {
        ch = text[j];
        if (quote) { if (ch === quote) quote = ''; continue; }
        if (ch === '"' || ch === "'") quote = ch;
        else if (ch === '(') ++level;
        else if (ch === ')' && !--level) break;
        else if (ch === ',' && level === 1 && comma < 0) comma = j;
      }
      var name = text.slice(arg, comma < 0 ? j : comma).trim();
      if (/^ident\(/i.test(name)) name = computedIdentifiers(node,expand(node,name,depth+1));
      if (level || !/^--[\w-]+$/.test(name)) return null;
      var value = resolve(node, name, depth + 1);
      // Even an unused fallback contributes edges to the dependency graph.
      if (comma >= 0) {
        var fallback = expand(node, text.slice(comma + 1, j).trim(), depth + 1);
        if (value === null) value = fallback;
      }
      if (value === null) return null;
      // Keep substituted tokens separate when the renderer parses the value
      // again. A number followed by an identifier must not become a dimension.
      result += text.slice(start, i);
      if (result && !/[\s(,/]$/.test(result)) result += ' ';
      result += value;
      if (j + 1 < text.length && !/[\s),/]/.test(text[j + 1])) result += ' ';
      if (result.length > 1024) return null;
      start = j + 1;
      i = j;
    }
    return (result + text.slice(start)).trim();
  }
  var value = resolve(el, property, 0);
  if (property === '-webkit-text-fill-color' && (!value || /^currentcolor$/i.test(value)))
    value = resolve(el, 'color', 0) || 'black';
  return budget >= 0 && value !== null ? value : '';
}
class CSSStyleDeclaration { constructor() { throw new TypeError('Illegal constructor'); } }
g.CSSStyleDeclaration = CSSStyleDeclaration;
function ordinaryStyle(kind) { return kind === 'style' || kind === 'nested-declarations'; }
function plainStyle(el, computed, onWrite, parentRule) {
  var scope = parentRule && !ordinaryStyle(parentRule._kind) ? parentRule._kind : true;
  function declarations(text) { return parseStyle(text, scope); }
  function raw(k) {
    k = cssName(String(k));
    var map = declarations(el._attrs.style);
    return B.motionLonghand(map, k) ?? map[k] ?? '';
  }
  function set(k, v, flag) {
    if (computed) throw new TypeError('Computed style is read-only');
    k = cssName(String(k));
    v = v == null ? '' : String(v);
    flag = flag == null ? '' : String(flag).toLowerCase();
    if (v && ((flag && (flag !== 'important' || (scope !== true && scope !== 'page' && scope !== 'margin'))) ||
               priority.test(v) || !validDeclaration(k, v, scope))) return;
    var m = parseStyle(el._attrs.style);
    if (!v) delete m[k];
    else m[k] = v + (flag ? ' !important' : '');
    writeStyle(el, m, onWrite);
  }
  return {
    __proto__: CSSStyleDeclaration.prototype,
    getPropertyValue: function (k) { return computed ? computedValue(el, k) : raw(k).replace(priority, '').trim(); },
    getPropertyPriority: function (k) { return !computed && priority.test(raw(k)) ? 'important' : ''; },
    setProperty: set,
    removeProperty: function (k) { var old = this.getPropertyValue(k); set(k, ''); return old; },
    get length() { return Object.keys(declarations(el._attrs.style)).length; },
    item: function (i) { return Object.keys(declarations(el._attrs.style))[i >>> 0] || ''; },
    get cssText() { return computed ? '' : el._attrs.style || ''; },
    set cssText(v) { if (computed) throw new TypeError('Computed style is read-only'); writeStyle(el, declarations(v), onWrite); },
    get parentRule() { return parentRule || null; },
    get cssFloat() { return this.getPropertyValue('float'); },
    set cssFloat(v) { set('float', v); }
  };
}
function styleOf(el, computed, onWrite, parentRule) {
  var key = computed ? '_computed' : '_style';
  if (!el[key]) {
    var base = plainStyle(el, computed, onWrite, parentRule);
    el[key] = new Proxy(base, {
      has: function (t, k) { return k in t || (typeof k === 'string' && B.css(kebabCase(k))); },
      get: function (t, k) {
        if (typeof k !== 'string') return undefined;
        if (k in t) return t[k];
        if (/^\d+$/.test(k)) return t.item(k) || undefined;
        return t.getPropertyValue(kebabCase(k));
      },
      set: function (t, k, v) {
        if (computed) throw new TypeError('Computed style is read-only');
        if (typeof k !== 'string') return true;
        if (k === 'cssText') t.cssText = v;
        else t.setProperty(kebabCase(k), v);
        return true;
      }
    });
  }
  return el[key];
}

function compactCss(s) {
  var out = '', quote = '';
  for (var i = 0; i < s.length; ++i) {
    var c = s[i];
    if (c === '\\') { out += c + (s[++i] || ''); continue; }
    if (quote) { out += c; if (c === quote) quote = ''; continue; }
    if (c === '"' || c === "'") { quote = c; out += c; continue; }
    if (!/\s/.test(c)) out += c;
  }
  return out;
}
function validSelectorList(s, nested) {
  if (!s || s.length > 1024 || /[{};]/.test(s)) return false;
  var parsed = B.cssList(s + ' {}', !nested, nested);
  return parsed.length === 3 && parsed[0] === 'style' && compactCss(parsed[1]) === compactCss(s);
}
function validMedia(s) {
  if (!s || s.length > 1024 || /[{};@\\]/.test(s)) return false;
  var depth = 0, quote = '';
  for (var i = 0; i < s.length; ++i) {
    var c = s[i];
    if (quote) { if (c === quote) quote = ''; continue; }
    if (c === '"' || c === "'") { quote = c; continue; }
    if (c === '(') ++depth;
    else if (c === ')') { if (!depth) return false; --depth; }
  }
  return !depth && !quote && /^(not\s+|only\s+|all|screen|print|speech|emulated|\()/i.test(s);
}
function mediaQueries(text) {
  var parts = [], start = 0, depth = 0, quote = '';
  text = String(text == null ? '' : text);
  for (var i = 0; i <= text.length; ++i) {
    var c = text[i];
    if (i === text.length || (!quote && !depth && c === ',')) {
      var part = text.slice(start, i).trim();
      if (part) parts.push(validMedia(part) ? part : 'not all');
      start = i + 1;
    } else if (quote) { if (c === quote) quote = ''; }
    else if (c === '"' || c === "'") quote = c;
    else if (c === '(') ++depth;
    else if (c === ')' && depth) --depth;
  }
  return parts;
}
function singleMedia(text) {
  var s = String(text == null ? '' : text).trim();
  if (!s || s.length > 1024 || s.includes(',') || !validMedia(s)) return null;
  return s;
}
class MediaList {
  constructor(text, onChange) {
    this._onChange = onChange || null;
    this._queries = mediaQueries(text);
  }
  _commit(next) {
    var text = next.join(', ');
    if (text === this.mediaText) return;
)JS"
R"JS(    if (this._onChange) this._onChange(text);
    this._queries = next;
  }
  _sync(text) { this._queries = mediaQueries(text); }
  get length() { return this._queries.length; }
  item(i) { return this._queries[i >>> 0] || null; }
  get mediaText() { return this._queries.join(', '); }
  set mediaText(v) { this._commit(mediaQueries(v == null ? '' : String(v))); }
  appendMedium(medium) {
    var q = singleMedia(medium);
    if (q === null || this._queries.some(function (x) { return compactCss(x) === compactCss(q); })) return;
    this._commit(this._queries.concat(q));
  }
  deleteMedium(medium) {
    var q = singleMedia(medium);
    if (q === null) return;
    var next = this._queries.filter(function (x) { return compactCss(x) !== compactCss(q); });
    if (next.length !== this._queries.length) this._commit(next);
  }
  toString() { return this.mediaText; }
}
function makeMediaList(text, onChange) { return new MediaList(text, onChange); }
class CSSRuleList {}
function makeRuleList(getItems, prototype) {
  var target = Object.create(prototype || CSSRuleList.prototype);
  return new Proxy(target, {
    get: function (t, k) {
      if (k === 'length') return getItems().length;
      if (k === 'item') return function (i) { return getItems()[i >>> 0] || null; };
      if (typeof k === 'string' && /^\d+$/.test(k)) return getItems()[k >>> 0];
      if (k === Symbol.iterator) return getItems()[Symbol.iterator].bind(getItems());
      return t[k];
    },
    has: function (t, k) {
      return k === 'length' || k === 'item' ||
        (typeof k === 'string' && /^\d+$/.test(k) && (k >>> 0) < getItems().length);
    },
    ownKeys: function () {
      var out = ['length'];
      for (var i = 0, n = getItems().length; i < n; ++i) out.push(String(i));
      return out;
    },
    getOwnPropertyDescriptor: function (t, k) {
      if (k === 'length') return {value: getItems().length, writable: false, enumerable: true, configurable: true};
      if (typeof k === 'string' && /^\d+$/.test(k)) {
        var i = k >>> 0, items = getItems();
        if (i < items.length) return {value: items[i], writable: false, enumerable: true, configurable: true};
      }
      return undefined;
    }
  });
}
class StyleSheet {}
class CSSStyleSheet extends StyleSheet {
  constructor(options) {
    super();
    (constructedSheets ||= new WeakSet()).add(this);
    var o = options || {};
    this.ownerNode = null;
    this.parentStyleSheet = null;
    this.ownerRule = null;
    this.href = null;
    this._constructed = true;
    this._disabled = !!o.disabled;
    this._text = '';
    this._writable = true;
    this._rules = [];
    var self = this;
    this._cssRules = makeRuleList(function () { return self._rules; });
    this._media = makeMediaList(typeof o.media === 'string' ? o.media :
      (o.media && typeof o.media.mediaText === 'string' ? o.media.mediaText : ''), function () { markAdopted(self); });
  }
  get type() { return 'text/css'; }
  get media() { return this._media; }
  set media(v) { this._media.mediaText = v == null ? '' : (typeof v === 'string' ? v : v.mediaText); }
  get disabled() { return !!this._disabled; }
  set disabled(v) {
    this._disabled = !!v;
    if (this.ownerNode) { B.motionSheetChanged(); mark(); }
    else markAdopted(this);
  }
  get cssRules() { if (!this._constructed) syncSheet(this); return this._cssRules; }
  get rules() { return this.cssRules; }
  insertRule(rule, index) { return insertInto(this, rule, index); }
  deleteRule(index) { return deleteFrom(this, index); }
  addRule(selector, style, index) {
    return insertInto(this, String(selector == null ? 'undefined' : selector) + ' { ' +
      String(style == null ? 'undefined' : style) + ' }', index === undefined ? this.cssRules.length : index);
  }
  removeRule(index) { return deleteFrom(this, index); }
  replaceSync(text) {
    text = String(text == null ? '' : text);
    if (this._constructed) {
      var parsed = descriptorFromText(text, true) || [];
      if (parsed.some(rule => rule._kind === 'import')) {
        parsed = parsed.filter(rule => rule._kind !== 'import');
        text = serializeDescriptors(parsed);
      }
      this._text = text;
      this._writable = representable(text, parsed);
      this._rules = buildRules(parsed, this, null);
      markAdopted(this);
      return;
    }
    throw new Error('CSSOM: only constructed sheets can be replaced');
  }
  async replace(text) { this.replaceSync(text); return this; }
}
Object.defineProperty(CSSStyleSheet.prototype, 'title', {
  get: function () { return this.ownerNode ? this.ownerNode.getAttribute('title') : null; }
});
class StyleSheetList {}
Object.assign(g, { StyleSheet, CSSStyleSheet, StyleSheetList, MediaList, CSSRuleList });
class CSSRule { constructor() { throw new TypeError('Illegal constructor'); } }
class CSSGroupingRule extends CSSRule {}
class CSSStyleRule extends CSSGroupingRule {}
class CSSNestedDeclarations extends CSSRule { get style() { return ruleStyleHost(this)._style; } }
class CSSImportRule extends CSSRule {}
class CSSLayerStatementRule extends CSSRule {}
class CSSLayerBlockRule extends CSSGroupingRule {}
class CSSConditionRule extends CSSGroupingRule {}
class CSSMediaRule extends CSSConditionRule {}
class CSSSupportsRule extends CSSConditionRule {}
Object.assign(g, { CSSRule, CSSStyleRule, CSSNestedDeclarations, CSSImportRule, CSSLayerStatementRule,
                   CSSGroupingRule, CSSLayerBlockRule, CSSConditionRule, CSSMediaRule, CSSSupportsRule });
var ruleTypes = { style: 1, import: 3, media: 4, supports: 12 };
var ruleClasses = { style: CSSStyleRule, import: CSSImportRule, 'layer-statement': CSSLayerStatementRule,
                    'nested-declarations': CSSNestedDeclarations,
                    layer: CSSLayerBlockRule, media: CSSMediaRule, supports: CSSSupportsRule };
var ruleConstants = {
  STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4, FONT_FACE_RULE: 5,
  PAGE_RULE: 6, KEYFRAMES_RULE: 7, KEYFRAME_RULE: 8, MARGIN_RULE: 9, NAMESPACE_RULE: 10,
  COUNTER_STYLE_RULE: 11, SUPPORTS_RULE: 12, FONT_FEATURE_VALUES_RULE: 14
};
Object.assign(CSSRule.prototype, ruleConstants);
Object.assign(CSSRule, ruleConstants);
Object.defineProperties(CSSRule.prototype, {
  type: { get: function () { return ruleTypes[this._kind] || 0; } },
  cssText: {
    get: function () { return serializeDescriptor(descriptorOf(this)); },
    set: function (v) { replaceRuleText(this, v); }
  }
});
Object.defineProperties(CSSGroupingRule.prototype, {
  cssRules: {
    get: function () {
      if (!this._list) {
        var self = this;
        this._list = makeRuleList(function () { return self._rules || []; });
      }
      return this._list;
    }
  },
  insertRule: { value: function (rule, index) { return insertInto(this, rule, index); } },
  deleteRule: { value: function (index) { return deleteFrom(this, index); } }
});
Object.defineProperties(CSSStyleRule.prototype, {
  selectorText: {
    get: function () { return this._prelude; },
    set: function (v) {
      v = String(v == null ? '' : v).trim();
      if (!validSelectorList(v, childContext(this.parentRule) === 1)) throw new Error('CSSOM: invalid selector');
      replaceField(this, 'head', v);
    }
  },
  style: { get: function () { return ruleStyleHost(this)._style; } }
});
Object.defineProperties(CSSConditionRule.prototype, {
  conditionText: {
    get: function () { return this._prelude; },
    set: function (v) {
      v = String(v == null ? '' : v).trim();
      if (/[{};]/.test(v)) throw new Error('CSSOM: invalid condition');
      replaceField(this, 'head', v);
    }
  },
  matches: {
    get: function () {
      return this._kind === 'media' ? matchMedia(this._prelude).matches : !!CSS.supports(this._prelude);
    }
  }
});
Object.defineProperty(CSSMediaRule.prototype, 'media', {
  get: function () { return this._media; },
  set: function (v) { this._media.mediaText = v; }
});
Object.defineProperty(CSSLayerBlockRule.prototype, 'name', { get: function () { return this._prelude; } });
Object.defineProperty(CSSImportRule.prototype, 'href', { get: function () { return this._prelude; } });
Object.defineProperty(CSSLayerStatementRule.prototype, 'nameList', {
  get: function () { return this._prelude.split(/\s*,\s*/); }
});

)JS"
#include "css_rules.inc"
R"JS(
// Context values mirror RuleContext in css_support.h. Styles, page margins,
// keyframe selectors and font feature blocks each use a different grammar.
function ruleContext(kind, outer) {
  if (kind === 'style') return 1;
  if (kind === 'page') return 2;
  if (kind === 'keyframes') return 3;
  if (kind === 'font-feature-values') return 4;
  return outer || 0;
}
function childContext(parent) {
  for (; parent; parent = parent.parentRule) {
    var scope = ruleContext(parent._kind);
    if (scope) return scope;
  }
  return 0;
}
function serializeDescriptor(d) {
  var kind = d._kind, head = d.head;
  if (kind === 'nested-declarations') return d.styleText;
  if (kind === 'import') return '@import "' + head.replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '";';
  if (kind === 'layer-statement') return '@layer ' + head + ';';
  if (kind === 'namespace') return '@namespace ' + head + ';';
  if (kind === 'margin' || kind === 'feature') head = '@' + head;
  else if (kind !== 'style' && kind !== 'keyframe') head = '@' + kind + (head ? ' ' + head : '');
  var body = d.styleText || '';
  if (d.children && d.children.length) {
    if (body) body += body.endsWith(';') ? ' ' : '; ';
    body += serializeDescriptors(d.children);
  }
  return head + ' { ' + body + ' }';
}
function serializeDescriptors(list) {
  return list.map(function (d, i) {
    var text = serializeDescriptor(d);
    return d._kind === 'nested-declarations' && i + 1 < list.length && !text.endsWith(';') ? text + ';' : text;
  }).join(' ');
}
function descriptorFromText(text, topLevel, context, inspection) {
  if (!inspection && text.length > 1024) return null;
  var raw = B.cssList(text, topLevel, context, !!inspection), out = [];
  if (!raw) return null;
  for (var i = 0; i < raw.length; i += 3) {
    if (inspection && --inspection.left < 0) return null;
    var kind = raw[i], head = raw[i + 1], body = raw[i + 2];
    if (!ruleClasses[kind]) return null;
    var d = {_kind:kind, head:kind === 'import' ? head : head.trim()};
    if (raw[i + 3] === 'metadata') {
      i += 3;
      d.meta = [raw[i + 1], raw[i + 2]];
      if (raw[i + 3] === 'registration') {
        i += 3;
        d.meta.push(raw[i + 1] === 'true', raw[i + 2] || null);
      }
    }
    if (raw[i + 3] === 'children') {
      i += 3;
      d.styleText = body.trim();
      d._body = raw[i + 2];
    } else if (kind === 'keyframes' || (kind !== 'style' && ruleClasses[kind].prototype instanceof CSSGroupingRule)) {
      d._body = body;
    } else if (kind !== 'import' && kind !== 'namespace' && kind !== 'layer-statement') {
      d.styleText = body.trim();
    }
    if (d._body !== undefined) {
      d.children = descriptorFromText(d._body, false, ruleContext(kind, context), inspection);
      if (!d.children) return null;
    }
    out.push(d);
  }
  return out;
}
function descriptorOf(rule) {
  var d = {_kind:rule._kind, head:rule._prelude, original:rule};
  if (rule._styleText !== undefined) d.styleText = rule._styleText;
  else if (rule._kind === 'property') d.styleText = rule._source;
  else if (rule._data) d.styleText = styleText(rule._data);
  if (rule._rules) d.children = rule._rules.map(descriptorOf);
  return d;
}
// A stylesheet can have hundreds of rules. Inspection, serialization and
// animation matching only need the declarations, not a proxy per rule.
// Create one shared, live host on the first style or styleMap access.
function ruleStyleHost(rule) {
  if (!rule._styleHost) {
    const host = {_attrs:{style:rule._styleText}};
    styleOf(host, false, text => replaceField(rule, 'styleText', text), rule);
    rule._styleHost = host;
  }
  return rule._styleHost;
}
function buildRules(descriptors, sheet, parent, checked) {
  var out = [];
  for (var i = 0; i < descriptors.length; ++i) {
    var d = descriptors[i], kind = d._kind, parsed = checked ? checked[i] : d;
    let rule = d.original || Object.create(ruleClasses[kind].prototype);
    rule.parentStyleSheet = sheet;
    rule.parentRule = parent;
    rule._rootSheet = sheet;
    rule._kind = kind;
    rule._prelude = d.head;
    if (parsed.meta) rule._meta = parsed.meta;
    if (d.styleText !== undefined) {
      if ('style' in rule) {
        rule._styleText = styleText(parseStyle(d.styleText, ordinaryStyle(kind) ? false : kind));
        if (rule._styleHost) rule._styleHost._attrs.style = rule._styleText;
      } else if (kind === 'property') {
        rule._source = d.styleText;
      } else {
        var grammar = kind === 'feature' ? d.head : kind;
        rule._data = parseStyle(d.styleText, grammar, kind === 'feature');
      }
    }
    if (d.children || rule._rules) rule._rules = d.children ? buildRules(d.children, sheet, rule, parsed.children) : [];
    if (kind === 'media') {
      if (!rule._media) rule._media = makeMediaList(d.head, function (v) { rule.conditionText = v; });
      else rule._media._sync(d.head);
    }
    out.push(rule);
  }
  return out;
}
function representable(text, list) {
  if (text.length > 1024 || !list || compactCss(serializeDescriptors(list)) !== compactCss(text)) return false;
  return list.every(function (d) {
    if (d.children && !representable(d._body, d.children)) return false;
    if (d.styleText === undefined) return true;
    var grammar = d._kind === 'feature' ? d.head : ordinaryStyle(d._kind) || d._kind === 'property' ? false : d._kind;
    var normalized = styleText(parseStyle(d.styleText, grammar, d._kind === 'feature'));
    return compactCss(normalized) === compactCss(d.styleText).replace(/;$/, '');
  });
}
function stylesheetLink(node) {
  if ('disabled' in node._attrs || !node._attrs.rel || !node._attrs.href?.trim() ||
      (node._attrs.type && node._attrs.type.toLowerCase() !== 'text/css')) return false;
  const rel = node._attrs.rel.toLowerCase().split(/[ \t\r\n\f]+/);
  return rel.includes('stylesheet') && !rel.includes('alternate');
}
function noteLink(node) {
  if (!node.isConnected) return;
  const ref = node._attrs.href;
  const text = ref && stylesheetLink(node) ? B.sheetText(ref) : undefined;
  // Register possible animation/font rules without constructing a CSSOM for each link.
  node._opaque = text === null;
  node._hasFont = !!text && /@font-face\b/i.test(text);
  node._hasProperty = !!text && /@property\b/i.test(text);
  node._hasMotion = B.motionSheetChanged(text);
}
function sheetAttribute(node, key) {
  if (key === 'media') {
    node._sheet?._media._sync(node._attrs.media || '');
    B.motionSheetChanged();
    return;
  }
  if (node._tag === 'style') {
    if (key === 'type') {
      node._sheet = null;
      B.motionSheetChanged(inspectableStyle(node));
    }
    return;
  }
  if (!/^(href|rel|type|disabled)$/.test(key)) return;
  node._sheet = null;
  noteLink(node);
}
function syncSheet(sheet) {
  if (sheet._constructed) return;
  var el = sheet.ownerNode;
  var linked = el?._tag === 'link';
  if (!el || !el.isConnected || el._sheet !== sheet ||
      (el.type && el.type.toLowerCase() !== 'text/css')) {
    if (sheet._text !== '') {
      sheet._text = '';
      sheet._rules.length = 0;
      sheet._writable = false;
    }
    return;
  }
  if (linked && sheet._text !== null) return;
  var text = linked ? B.sheetText(el._attrs.href) : inspectableStyle(el);
  if (text === null) {
    const error = new Error('Cannot read a cross-origin stylesheet');
    error.name = 'SecurityError';
    throw error;
  }
  if (text === undefined) return;
  if (sheet._text === text) return;
  sheet._text = text;
  var descriptors = descriptorFromText(text, true, undefined, linked || text.length > 1024 ? {left:512} : null);
  sheet._writable = !linked && typeof el._children !== 'number' && representable(text, descriptors);
  sheet._rules = buildRules(descriptors || [], sheet, null);
}
function getPath(list, rule, path) {
  path = path || [];
  for (var i = 0; i < list.length; ++i) {
    if (list[i] === rule) return path.concat(i);
    if (list[i]._rules) {
      var hit = getPath(list[i]._rules, rule, path.concat(i));
      if (hit) return hit;
    }
  }
  return null;
}
function atPath(list, path) {
  if (!path) throw new Error('CSSOM: rule is detached');
  var node = list[path[0]];
  for (var i = 1; i < path.length; ++i) node = node.children[path[i]];
  return node;
}
function applyChange(sheet, fn) {
  syncSheet(sheet);
  if (!sheet._writable || (!sheet._constructed && (!sheet.ownerNode || sheet.ownerNode._tag !== 'style')))
    throw new Error('CSSOM: connected sheet cannot be inspected');
  var list = sheet._rules.map(descriptorOf);
  if (!fn(list)) throw new Error('CSSOM: invalid rule');
  var text = serializeDescriptors(list);
  var check = descriptorFromText(text, true);
  if (!representable(text, check))
    throw new Error('CSSOM: invalid rule');
  if (!sheet._constructed) sheet.ownerNode.textContent = text;
  else markAdopted(sheet);
  sheet._text = text;
  sheet._rules = buildRules(list, sheet, null, check);
}
function insertInto(owner, rule, index) {
  var sheet = owner._rootSheet || owner;
  syncSheet(sheet);
  var path = owner._kind ? getPath(sheet._rules, owner) : [];
  if (!path) throw new Error('CSSOM: rule is detached');
  index = index === undefined ? 0 : index >>> 0;
  var parsed = descriptorFromText(String(rule == null ? '' : rule), !path.length, childContext(owner));
  if (!parsed || parsed.length !== 1 || parsed[0]._kind === 'nested-declarations' ||
      !representable(String(rule), parsed)) throw new Error('CSSOM: invalid rule');
  if (sheet._constructed && parsed[0]._kind === 'import') throw new Error('CSSOM: constructed sheet cannot import');
  applyChange(sheet, function (list) {
    var container = path.length ? (atPath(list, path).children ||= []) : list;
    if (index > container.length) return false;
    container.splice(index, 0, parsed[0]);
    return true;
  });
  return index;
}
function deleteFrom(owner, index) {
  var sheet = owner._rootSheet || owner;
  syncSheet(sheet);
  var path = owner._kind ? getPath(sheet._rules, owner) : [];
  if (!path) throw new Error('CSSOM: rule is detached');
  index = index >>> 0;
  applyChange(sheet, function (list) {
    var container = path.length ? atPath(list, path).children : list;
    if (!container || index >= container.length) return false;
    container.splice(index, 1);
    return true;
  });
}
function replaceField(rule, field, value) {
  applyChange(rule._rootSheet, function (list) {
    atPath(list, getPath(rule._rootSheet._rules, rule))[field] = value;
    return true;
  });
}
function replaceRuleText(rule, text) {
  var sheet = rule._rootSheet;
  syncSheet(sheet);
  var path = getPath(sheet._rules, rule);
  if (!path) throw new Error('CSSOM: rule is detached');
  var parsed = descriptorFromText(String(text == null ? '' : text), path.length === 1, childContext(rule.parentRule));
  if (!parsed || parsed.length !== 1 || parsed[0]._kind !== rule._kind || !representable(String(text), parsed))
    throw new Error('CSSOM: invalid rule');
  applyChange(sheet, function (list) {
    var container = path.length > 1 ? atPath(list, path.slice(0, -1)).children : list;
    parsed[0].original = rule;
    container[path[path.length - 1]] = parsed[0];
    return true;
  });
}
function sheetsOf() {
  var out = [];
  if (!doc) return out;
  walk(doc, function (n) {
    if (n._tag !== 'style' && n._tag !== 'link') return;
    var s = n.sheet;
    if (s) out.push(s);
  });
  return out;
}
var styleSheetList = makeRuleList(sheetsOf, StyleSheetList.prototype);
function mediaParts(query) {
  var text = String(query).trim();
  if (!text) return [];
  if (text.length > 1024) return ['not all'];
  var parts = [], start = 0, depth = 0, quote = '';
  for (var i = 0; i <= text.length; ++i) {
    var c = text[i];
    if (i === text.length || (!quote && !depth && c === ',')) {
      var part = text.slice(start, i).trim();
      parts.push(B.cssList(part) === undefined ? 'not all' : part);
      start = i + 1;
    } else if (quote) { if (c === quote) quote = ''; }
)JS"
R"JS(    else if (c === '"' || c === "'") quote = c;
    else if (c === '(') ++depth;
    else if (c === ')' && depth) --depth;
  }
  return parts;
}

)JS"
#include "typed_api.inc"
R"JS(
/* ---------- attributes ---------- */
const dataset = lazyAPI('datasetAPI', load => load(SBL,setPlainAttribute,removePlainAttribute), ['DOMStringMap']);
Object.defineProperty(Element.prototype,'dataset',{
  configurable:true, enumerable:true, get() { return dataset().get(this); }
});
function attrName(el,name) {
  name = String(name);
  return el._ns === undefined ? name.toLowerCase() : name;
}
// Ordinary attributes still use the compact shared dictionaries. Only
// namespaced attributes need a (namespace,local name) key. A qualified name
// can occur more than once, e.g. href and an unprefixed namespaced href.
function nsKey(ns,local) { return ns + '\0' + local; }
function namespacedByName(el,name) {
  if (el._attrNS) for (const a of el._attrNS.values()) if (a.name === name) return a;
}
function foreignAttributes(el) {
  for (const name in el._attrs) {
    const ns = name.startsWith('xlink:') ? XLINK_NS : name.startsWith('xml:') ? XML_NS :
      name === 'xmlns' || name.startsWith('xmlns:') ? XMLNS_NS : null;
    if (!ns) continue;
    const local = name.slice(name.indexOf(':')+1), value = el._attrs[name];
    (el._attrNS ||= new Map()).set(nsKey(ns,local),{name,local,ns,value});
    delete writableAttrs(el)[name];
  }
}
function changeNS(el,ns,name,local,value) {
  const key = nsKey(ns,local), prior = el._attrNS?.get(key);
  if (value === null) {
    if (!prior) return;
    detachAttribute(el,ns,local,prior.value);
    el._attrNS.delete(key);
    if (!el._attrNS.size) delete el._attrNS;
  } else (el._attrNS ||= new Map()).set(key,{name:prior?.name ?? name,local,ns,value});
  const old = prior?.value ?? null;
  if (watchCount) changedValue(el,'attributes',local,old,ns);
  if (definitions.size) customAttribute(el,local,old,value,ns);
}
Element.prototype.getAttributeNS = function (namespace,local) {
  const ns = namespaceValue(namespace), k = String(local);
  if (ns) return this._attrNS?.get(nsKey(ns,k))?.value ?? null;
  const v = this._attrs[k];
  return v === true ? '' : v ?? null;
};
Element.prototype.hasAttributeNS = function (namespace,local) { return this.getAttributeNS(namespace,local) !== null; };
Element.prototype.setAttributeNS = function (namespace,name,value) {
  const ns = namespaceValue(namespace), k = String(name), {local} = qualifiedName(ns,k);
  if (ns) changeNS(this,ns,k,local,String(value));
  else setPlainAttribute.call(this,local,String(value));
};
Element.prototype.removeAttributeNS = function (namespace,local) {
  const ns = namespaceValue(namespace), k = String(local);
  if (ns) changeNS(this,ns,null,k,null);
  else removePlainAttribute.call(this,k);
};
Element.prototype.getAttribute = function (name) {
  var k = attrName(this,name);
  if (k === SBL) return null;
  var v = this._attrs[k];
  if (v == null) return this._attrNS ? namespacedByName(this,k)?.value ?? null : null;
  return v === true ? '' : String(v);
};
Element.prototype.hasAttribute = function (name) { return this.getAttribute(name) !== null; };
Element.prototype.hasAttributes = function () {
  if (this._attrNS) return true;
  for (const key in this._attrs) if (key !== SBL && Object.hasOwn(this._attrs,key)) return true;
  return false;
};
Element.prototype.getAttributeNames = function () {
  var out = [];
  for (var k in this._attrs) if (Object.prototype.hasOwnProperty.call(this._attrs, k) && k !== SBL) out.push(k);
  if (this._attrNS) for (const a of this._attrNS.values()) out.push(a.name);
  return out;
};
function disclosureChange(owner, opened) {
  if (opened && owner._attrs.name && liveEntry(owner)) {
    walk(doc, function (other) {
      if (other !== owner && other._tag === 'details' && other._attrs.name === owner._attrs.name && other.open)
        other.open = false;
    });
  }
  if (owner._togglePending) return;
  owner._togglePending = true;
  Promise.resolve().then(function () {
    owner._togglePending = false;
    const ev = new Ev('toggle', {bubbles:false, cancelable:false});
    ev.oldState = opened ? 'closed' : 'open';
    ev.newState = owner.open ? 'open' : 'closed';
    dispatch(owner, ev);
  });
}
Element.prototype.setAttribute = function (name, value) {
  const k = attrName(this,name), next = String(value);
  const a = this._attrNS && !(k in this._attrs) && namespacedByName(this,k);
  if (a) changeNS(this,a.ns,k,a.local,next);
  else setPlainAttribute.call(this,k,next);
};
function setPlainAttribute(k,next) {
  if (!k || k === SBL) return;
  const change = k === 'style' || k === 'class' || k === 'id';
  const old = this._attrs[k] ?? null;
  if (watchCount) changedValue(this,'attributes',k,old);
  if (change && old === next) {
    if (definitions.size) customAttribute(this, k, old, next);
    return;
  }
  if (change) B.beforeStyleChange?.(this,k,next);
  if (k === 'id') { idCache.delete(this._attrs.id); idCache.delete(next); }
  const opening = k === 'open' && this._tag === 'details' && !this.open;
  if (k === 'class' && (this._attrs === emptyAttrs ||
      (old !== null && Object.isFrozen(this._attrs) && Object.keys(this._attrs).length === 1)))
    this._attrs = attrsForClass(next);
  else writableAttrs(this)[k] = next;
  if (k === 'style') B.noteInlineViewName(next);
  if (this._tag === 'link' || this._tag === 'style') sheetAttribute(this, k);
  if (opening) disclosureChange(this, true);
  controlAttribute(this, k);
  if (k.length > 2 && k.slice(0, 2) === 'on') compileInline(this, k);
  mark(this);
  if (change) B.afterStyleChange?.(this);
  if (definitions.size) customAttribute(this, k, old, next);
  if (this._tag === 'script' && scriptHooks) {
    if (k === 'async') scriptHooks.explicit(this);
    if (k === 'src') scriptHooks.prepare(this);
  }
};
Element.prototype.removeAttribute = function (name) {
  const k = attrName(this,name);
  const a = this._attrNS && !(k in this._attrs) && namespacedByName(this,k);
  if (a) changeNS(this,a.ns,k,a.local,null);
  else removePlainAttribute.call(this,k);
};
function removePlainAttribute(k) {
  if (k === SBL) return;
  if (Object.prototype.hasOwnProperty.call(this._attrs, k)) {
    const old = this._attrs[k];
    const change = k === 'style' || k === 'class' || k === 'id';
    if (change) B.beforeStyleChange?.(this,k,null);
    if (k === 'id') idCache.delete(this._attrs.id);
    detachAttribute(this,null,k,old);
    if (Object.isFrozen(this._attrs) && Object.keys(this._attrs).length === 1) this._attrs = emptyAttrs;
    else delete writableAttrs(this)[k];
    if (watchCount) changedValue(this,'attributes',k,old);
    if (this._tag === 'link' || this._tag === 'style') sheetAttribute(this, k);
    if (k === 'open' && this._tag === 'details') disclosureChange(this, false);
    controlAttribute(this, k);
    if (k.length > 2 && k.slice(0, 2) === 'on') {
      const type = k.slice(2);
      if (windowEvent(this, type)) win[k] = null;
      else if (this._inline) this._inline[type] = null;
    }
    mark(this);
    if (change) B.afterStyleChange?.(this);
    if (definitions.size) customAttribute(this, k, old, null);
  }
};
Element.prototype.toggleAttribute = function (name, force) {
  var has = this.hasAttribute(name);
  if (force === true || (!has && force !== false)) { this.setAttribute(name, ''); return true; }
  if (has) this.removeAttribute(name);
  return false;
};

)JS"
#include "attributes.inc"
R"JS(
/* ---------- tree and selectors ---------- */
let beforeRemoval;
const traversal = lazyAPI('traversalAPI',load => load(Node,childAt,containsNode,hook => beforeRemoval = hook),
  ['TreeWalker','NodeIterator','NodeFilter']);
Document.prototype.createTreeWalker = function(root,mask = undefined,filter = null) {
  return traversal().walker(root,mask,filter);
};
Document.prototype.createNodeIterator = function(root,mask = undefined,filter = null) {
  return traversal().iterator(root,mask,filter);
};
function replaceContent(node, content) {
  const matched = watchCount && interested(node,'childList');
  const removed = matched ? childSnapshot(node) : null;
  clearChildren(node);
  if (typeof content === 'string') {
    if (content) node._children = content;
  } else {
    const batch = matched ? [] : null;
    for (const part of content) adopt(node, part, null, batch);
  }
  if (matched) changedChildren(node,matched,childSnapshot(node),removed);
  mark(node);
  if (node._tag === 'script' && scriptHooks && typeof content === 'string') queueScripts([node]);
}
N.prototype.appendChild = function (node) { return adopt(this, node, null); };
N.prototype.hasChildNodes = function () { return Array.isArray(this._children) ? !!this._children.length : this._children != null; };
N.prototype.insertBefore = function (node, ref) { return adopt(this, node, ref === undefined ? null : ref); };
N.prototype.removeChild = function (node) {
  if (!node || node._parent !== this) throw new Error('removeChild: node is not a child');
  unlink(node);
  mark(this,node);
  return node;
};
N.prototype.replaceChild = function (node, old) {
  if (!old || old._parent !== this) throw new Error('replaceChild: node is not a child');
  if (node !== old) editTree(() => replaceNode(this,old,[node]));
  return old;
};
function replaceNode(parent, old, items) {
  for (let i = 0; i < items.length; ++i) {
    if (!(items[i] instanceof Node)) items[i] = makeText(String(items[i]));
    checkInsertion(parent,items[i]);
  }
  let ref = old.nextSibling;
  while (ref && items.includes(ref)) ref = ref.nextSibling;
  const matched = watchCount && interested(parent,'childList');
  const added = matched ? [] : null;
  unlink(old,false,true);
  for (const part of items) adopt(parent,part,ref,added);
  if (matched) {
    const previous = added.length ? added[0].previousSibling : ref ? ref.previousSibling : parent.lastChild;
    changedChildren(parent,matched,added,[old],previous,ref);
  }
  mark(parent,old);
}
function insertMany(parent, items, ref) {
  // A variadic insertion transfers a single fragment, including any repeated
  // or already-connected nodes, so observers see one ordered addition.
  if (items.length > 1 && watchCount && interested(parent,'childList')) {
    const fragment = new DocumentFragment();
    for (const item of items) {
      const part = item instanceof Node ? item : makeText(String(item));
      checkInsertion(parent,part);
      adopt(fragment,part);
    }
    adopt(parent,fragment,ref);
  } else for (const item of items) adopt(parent, item instanceof Node ? item : makeText(String(item)), ref);
}
N.prototype.append = function (...items) {
  editTree(() => insertMany(this, items, null));
};
N.prototype.prepend = function (...items) {
  editTree(() => {
    let ref = this.firstChild;
    while (ref && items.includes(ref)) ref = ref.nextSibling;
    insertMany(this, items, ref);
  });
};
N.prototype.remove = function () { if (this._parent) this._parent.removeChild(this); };
N.prototype.before = function (...items) {
  const p = this._parent;
  if (!p) return;
  let ref = this;
  while (ref && items.includes(ref)) ref = ref.nextSibling;
  editTree(() => insertMany(p,items,ref));
};
N.prototype.after = function (...items) {
  const p = this._parent;
  if (!p) return;
  let ref = this.nextSibling;
  while (ref && items.includes(ref)) ref = ref.nextSibling;
  editTree(() => insertMany(p,items,ref));
};
N.prototype.replaceWith = function (...items) {
  const p = this._parent;
  if (p) editTree(() => replaceNode(p,this,items));
};
N.prototype.replaceChildren = function (...items) {
  for (let i = 0; i < items.length; ++i) {
    if (!(items[i] instanceof Node)) items[i] = makeText(String(items[i]));
    checkInsertion(this, items[i]);
  }
  editTree(() => replaceContent(this,items));
};
N.prototype.contains = function (node) { return !!node && containsNode(this, node); };
N.prototype.getRootNode = function () {
  let n = this;
  while (n._parent) n = n._parent;
  return n;
};
N.prototype.isSameNode = function (other) { return this === other; };
N.prototype.compareDocumentPosition = function (other) {
  if (!(other instanceof Node)) throw new TypeError('Expected a Node');
  if (other === this) return 0;
  if (containsNode(this,other)) return 16 | 4;
  if (containsNode(other,this)) return 8 | 2;
  const order = compareBoundary(this,0,other,0);
  if (!Number.isNaN(order)) return order < 0 ? 4 : 2;
  return 1 | 32 | (this._id < other._id ? 4 : 2);
};
N.prototype.normalize = function () {
  // Compact string and numeric style leaves are already normalized. Only
  // materialize a text node when a mutation actually needs its identity.
  const list = this._children;
  if (!Array.isArray(list)) {
    if (list instanceof Text && !list.length) this.removeChild(list);
    else if (isElement(list)) list.normalize();
    return;
  }
  for (let i = 0; i < list.length;) {
    const child = list[i];
    if (!isText(child)) {
      if (isElement(child) && child._children !== null) child.normalize();
      ++i;
      continue;
    }
    if (!textValue(child)) { this.removeChild(childAt(this,i)); continue; }
    let end = i+1;
    while (end < list.length && isText(list[end])) ++end;
    if (end !== i+1) {
      let text = textValue(child);
      for (let j = i+1; j < end; ++j) text += textValue(list[j]);
      childAt(this,i).data = text;
      for (let j = i+1; j < end; ++j) this.removeChild(childAt(this,i+1));
    }
    ++i;
  }
};
N.prototype.cloneNode = function (deep) { return copyNode(this,!!deep,this.ownerDocument); };
function copyNode(node, deep, owner) {
  if (node instanceof Attr) return createAttr(owner,node.namespaceURI,node.name,node.localName,node.value);
  const copy = node instanceof CharacterData ? makeText(node._text,node._tag) :
    N(nextId++, node._tag, Object.isFrozen(node._attrs) ? node._attrs : copyAttrs(node._attrs),node._ns,node._prefix);
  if (node instanceof Document) { owner = copy; decorateDocument(copy); }
  else if (owner !== doc) copy._owner = owner;
  if (node instanceof ProcessingInstruction) copy._target = node._target;
  if (node._attrNS) copy._attrNS = new Map(node._attrNS);
  if (scriptHooks) scriptHooks.clone(node,copy,deep);
  if (node._vector) copy._vector = true;
  if (deep && node instanceof HTMLTemplateElement) {
    if (node._source) copy._source = node._source;
    else if (node._content) copy._content = copyNode(node._content,true,templateDocument());
  }
  if (definitions.size) upgradeElement(copy);
  if (deep && (typeof node._children === 'string' || typeof node._children === 'number')) copy._children = node._children;
  else if (deep && node._children) {
    for (const child of objectChildren(node)) {
      const c = typeof child === 'string' ? child : copyNode(child,true,owner);
      if (typeof c !== 'string') c._parent = copy;
      appendRaw(copy,c);
    }
  }
  return copy;
};
function copyAttrs(attrs) {
  var out = Object.create(null);
  for (var k in attrs) if (Object.prototype.hasOwnProperty.call(attrs, k) && k !== SBL) out[k] = attrs[k];
  return out;
}
)JS"
#include "selectors.inc"
R"JS(
function descendants(root,tag,match) {
  const out = [];
  visitCandidates(root,tag,c => { if (match(c)) out.push(c); },true);
  return out;
}
N.prototype.getElementsByTagName = function (tag) {
  const q = String(tag), t = q.toLowerCase(), bucket = q === t && !q.includes(':') ? t : null;
  return collection(() => descendants(this,bucket,c =>
    t === '*' || qualifiedTag(c) === (c._ns === undefined ? t : q)));
};
N.prototype.getElementsByTagNameNS = function (namespace, local) {
  const ns = namespaceValue(namespace), name = String(local);
  return collection(() => descendants(this,name,c =>
    (ns === '*' || ns === c.namespaceURI) && (name === '*' || name === c._tag)));
};
N.prototype.getElementsByClassName = function (name) {
  const wanted = selectorKey(String(name)).split(/[\t\n\f\r ]+/).filter(Boolean);
  return collection(() => wanted.length ? descendants(this,null,c => hasClasses(c,wanted)) : []);
};
Object.defineProperty(Document.prototype,'all',{enumerable:true,configurable:true,get:documentAll});
Document.prototype.getElementsByName = function (value) {
  const name = String(value);
  return namedNodes(() => descendants(this,null,c => c._ns === undefined && c._attrs.name === name));
};
for (const [key,tag] of Object.entries({scripts:'script',images:'img',forms:'form',embeds:'embed',
    plugins:'embed',links:null,anchors:'a'})) {
  const slot = Symbol();
  Object.defineProperty(Document.prototype,key,{enumerable:true,configurable:true,get() {
    if (key === 'plugins') return this.embeds;
    return this[slot] ||= collection(() => descendants(this,tag,c => c._ns === undefined &&
      (tag ? c._tag === tag && (key !== 'anchors' || 'name' in c._attrs) :
        (c._tag === 'a' || c._tag === 'area') && 'href' in c._attrs)));
  }});
}
N.prototype.insertAdjacentHTML = function (where, html) {
  where = String(where).toLowerCase();
  const outside = where === 'beforebegin' || where === 'afterend';
  if (!outside && where !== 'afterbegin' && where !== 'beforeend') throw new DOMException('Invalid position', 'SyntaxError');
  const parent = outside ? this._parent : this;
  if (!parent || parent instanceof Document) throw new DOMException('Invalid parent', 'NoModificationAllowedError');
  const parts = parseFragment(String(html == null ? '' : html),parent._tag === 'html' ? null : parent);
  const ref = where === 'beforebegin' ? this : where === 'afterbegin' ? this.firstChild : where === 'afterend' ? this.nextSibling : null;
  editTree(() => insertMany(parent, parts, ref));
};


/* ---------- events ---------- */
function activateSummary(target) {
  for (let n = target; n; n = n._parent) {
    if (n._tag === 'a' && n.hasAttribute('href') || /^(input|select|button|textarea|label|video)$/.test(n._tag)) return;
    const owner = n._tag === 'summary' ? n._parent : n;
    if (!owner || owner._tag !== 'details') continue;
    const first = objectChildren(owner)?.find(c => c._tag === 'summary');
    // A native fallback summary has no script node. Its click is addressed to the owner.
    if (n === first || (!first && n === target)) owner.open = !owner.open;
    return;
  }
}
const clicking = new WeakSet();
N.prototype.click = function () {
  if (clicking.has(this) || /^(button|input|select|textarea)$/.test(this._tag) && disabledControl(this)) return;
  clicking.add(this);
  try {
    const ev = dispatch(this,new MouseEvent('click',{bubbles:true,cancelable:true,composed:true}));
    if (!ev.defaultPrevented && /^(button|input)$/.test(this._tag) && /^(submit|image)$/.test(controlType(this)) &&
        !disabledControl(this)) formOwner(this)?.requestSubmit(this);
  } finally { clicking.delete(this); }
};
N.prototype.focus = function () {
  const previous = activeEl;
  if (isElement(this)) {
    if (activeEl === this) return;
    if (activeEl) blurElement(activeEl,this);
    activeEl = this;
    if (this.isConnected) B.focus(this._id);
  }
  dispatch(this,new FocusEvent('focus',{view:win,composed:true,relatedTarget:previous}));
  if (activeEl === this) dispatch(this,new FocusEvent('focusin',{view:win,bubbles:true,composed:true,relatedTarget:previous}));
};
function blurElement(el,relatedTarget) {
  if (activeEl !== el) return;
  activeEl = null; B.focus(0);
  dispatch(el,new FocusEvent('blur',{view:win,composed:true,relatedTarget}));
  dispatch(el,new FocusEvent('focusout',{view:win,bubbles:true,composed:true,relatedTarget}));
}
N.prototype.blur = function () { blurElement(this,null); };

// HTMLBodyElement and HTMLFrameSetElement reflect these handlers onto Window.
// addEventListener on the element still owns a separate listener list.
const windowEvents = new Set(['load','error','resize','scroll','focus','blur','hashchange','popstate']);
function windowEvent(node, type) {
  return (node._tag === 'body' || node._tag === 'frameset') && windowEvents.has(type);
}
HANDLERS.forEach(function (t) {
  Object.defineProperty(N.prototype, 'on' + t, {
    configurable: true,
    get: function () { return windowEvent(this,t) ? win['on'+t] : (this._inline && this._inline[t]) || null; },
    set: function (v) {
      if (windowEvent(this,t)) { win['on'+t] = v; return; }
      if (!this._inline) this._inline = Object.create(null);
      this._inline[t] = typeof v === 'function' ? v : null;
    }
  });
});

function compileInline(node, name) {
  var code = node._attrs[name];
  if (code == null) return;
  const type = name.slice(2);
  const handlers = windowEvent(node,type) ? windowInline : (node._inline ||= Object.create(null));
  try {
    handlers[type] = handlers === windowInline && type === 'error' ?
      new Function('event','source','lineno','colno','error',String(code)) : new Function('event', String(code));
  } catch (e) {
    handlers[type] = null;
    reportError(e);
  }
}
function inlineHandlers(node) {
  for (var k in node._attrs) {
    if (Object.prototype.hasOwnProperty.call(node._attrs, k) && k.length > 2 && k.slice(0, 2) === 'on') compileInline(node, k);
  }
}

/* ---------- serialization ---------- */
function emit(node, out, raw, rendering, branch) {
  if (node._tag === '#pi') {
    if (!rendering) out.push('<?',node._target,' ',node._text,'>');
    return;
  }
  if (node._tag === '#comment') {
    if (!rendering) out.push('<!--',node._text,'-->');
    return;
  }
  if (typeof node === 'string' || node._tag === '#text') {
    const text = typeof node === 'string' ? node : node._text;
    if (rendering) rendering(text,!raw);
    else out.push(raw ? text : escText(text));
    return;
  }
  if (rendering && omittedFromLayout(node._tag)) return;
  // SVG is painted only through the passive raster decoded by the page loader.
  if (rendering && node._ns === SVG_NS && !(node._tag === 'svg' && node._vector)) return;
  if (rendering && node._sheet && node._sheet.disabled) return;
  var tag = qualifiedTag(node);
  // HTML tokenizers treat '<_' as text. Keep the DOM name for script reads.
  if (rendering && tag[0] === '_') tag = 'sbl-' + tag;
  const empty = tag === 'select' && node._selectionCleared && node.selectedIndex < 0;
  if (rendering) {
    let state = definitions.size && customState.get(node) ? 'defined' : undefined;
    if (tag === 'input' || tag === 'option' || tag === 'textarea' || tag === 'select') {
      const current = tag === 'option' ? node._selected : node._checked;
      const flags = (current == null ? '' : current ? ' on' : ' off') + (node._mixed ? ' mixed' : '') +
        (node._edited ? ' edited' : '') + (node._committed ? ' committed' : '');
      if (flags) state = flags.slice(1);
    }
    const animated = B.animatedStyle(node);
    rendering(tag,node._id,node._attrs === emptyAttrs ? null : node._attrs,animated || null,empty,state);
  } else {
    out.push('<', tag);
    for (var k in node._attrs) {
      if (!Object.prototype.hasOwnProperty.call(node._attrs, k)) continue;
      if (k === SBL || k === EMPTY_SELECT || k === CONTROL_STATE) continue;
      var v = node._attrs[k];
      if (v === true) { out.push(' ', k); continue; }
      out.push(' ', k, '="', escAttr(v), '"');
    }
    if (node._attrNS) for (const attr of node._attrNS.values()) out.push(' ',attr.name,'="',escAttr(attr.value),'"');
    out.push('>');
  }
  if (node._ns === undefined && VOID[tag] === 1) return;
  var keepRaw = node._ns === undefined && (rendering ? tag === 'style' : RAWTEXT[tag] === 1);
  if (node instanceof HTMLTemplateElement) node = node.content;
  var children = rendering && node._ns === SVG_NS ? null : node._children;
  if (branch && branch.has(node)) {
    const child = branch.get(node);
    if (node === doc.documentElement && doc.head && doc.head !== child) emit(doc.head, null, false, rendering);
    emit(child, null, false, rendering, branch);
  } else if (typeof children === 'number' || typeof children === 'string') {
    if (rendering) rendering(children,!keepRaw);
    else out.push(keepRaw ? content(node) : escText(content(node)));
  } else if (Array.isArray(children)) {
    for (var i = 0; i < children.length; i++) emit(children[i], out, keepRaw, rendering);
  } else if (children) emit(children, out, keepRaw, rendering);
  if (rendering) rendering('</' + tag + '>');
  else out.push('</', tag, '>');
}

/* ---------- HTML fragments and inert documents ---------- */
const parseHTML = B.parseHTML;
delete B.parseHTML;
function parseFragment(src, context, whole = false, contextual = false) {
  const out = [], parents = [];
  const tag = whole ? '' : isElement(context) ? context._tag : 'body';
  const ns = context?._ns === SVG_NS ? 1 : context?._ns === MATH_NS ? 2 : 0;
  parseHTML(String(src),tag,ns,rows => {
    for (const [depth,name,value,kind] of rows) {
      const parent = parents[depth-1];
      let child;
      if (name === '#text') {
        // A nested text leaf needs a JS wrapper only if page code reads it.
        if (!depth) { out.push(makeText(value)); continue; }
        appendRaw(parent,value);
        continue;
      } else if (name === '#comment') child = new Comment(value);
      else {
        const attrs = parsedAttrs(value);
        child = N(nextId++,name,attrs,kind === 1 ? SVG_NS : kind === 2 ? MATH_NS : HTML_NS);
        if (kind) foreignAttributes(child);
        // A detached body parsed by DOMParser must not set window.onload.
        if (!whole && name !== 'body' && name !== 'frameset') inlineHandlers(child);
        parents[depth] = child instanceof HTMLTemplateElement ? child.content : child;
      }
      if (!depth) out.push(child);
      else { child._parent = parent; appendRaw(parent,child); }
      if (contextual && child instanceof HTMLScriptElement) scriptElements().register(child);
    }
  });
  return out;
}
class DOMParser {
  parseFromString(input, type) {
    if (String(type) !== 'text/html') throw new TypeError('Only text/html is supported');
    const other = N(nextId++,'#document');
    decorateDocument(other);
    for (const child of parseFragment(input,null,true)) {
      child._parent = other;
      appendRaw(other,child);
    }
    return other;
  }
}
g.DOMParser = DOMParser;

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
)JS"
R"JS(      } else if (k === 'href' || k === 'pathname' || k === 'search') navigate(v);
    }
  });
});
var historyPast = 0, historyFuture = 0, historyState = null;
// History API URL changes leave the document's targeted element intact.
var targetHash = '', fragmentNode;
function currentTarget() {
  if (!targetHash) return null;
  if (fragmentNode !== undefined) return fragmentNode;
  const literal = targetHash.slice(1);
  let decoded, anchor, decodedId, decodedAnchor;
  if (literal.includes('%')) {
    try { decoded = decodeURIComponent(literal); } catch (_) { }
  }
  walk(doc, function (n) {
    const attrs = n._attrs;
    if (attrs.id === literal) { fragmentNode = n; return false; }
    if (n._tag === 'a' && attrs.name === literal) anchor ||= n;
    if (decoded) {
      if (attrs.id === decoded) decodedId ||= n;
      if (n._tag === 'a' && attrs.name === decoded) decodedAnchor ||= n;
    }
  });
  return fragmentNode ||= anchor || decodedId || decodedAnchor || null;
}
function restoreLocation(url, past, future, saved, viaHistory) {
  state = splitUrl(url);
  if (!viaHistory) { targetHash = state.hash; fragmentNode = undefined; }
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
  restoreLocation(url, push ? Math.min(100, historyPast + 1) : historyPast, push ? 0 : historyFuture, saved, viaHistory);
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

class DOMImplementation {
  createHTMLDocument(title) {
    const other = N(0, '#document');
    decorateDocument(other);
    const html = other.appendChild(other.createElement('html'));
    html.append(other.createElement('head'), other.createElement('body'));
    if (arguments.length) other.title = String(title);
    return other;
  }
}
Object.assign(g, {DOMImplementation});
Document.prototype.createCDATASection = function () {
  throw new DOMException('CDATA sections require an XML document','NotSupportedError');
};
Document.prototype.createProcessingInstruction = function (target,data) {
  target = String(target);
  data = String(data);
  if (!/^[a-zA-Z_:\p{L}][\p{L}\p{M}\p{N}_.:\-\u00b7]*$/u.test(target) || data.includes('?>'))
    throw new DOMException('Invalid processing instruction','InvalidCharacterError');
  const pi = makeText(data,'#pi');
  pi._target = target;
  if (this !== doc) pi._owner = this;
  return pi;
};
function decorateDocument(node) {
  const inert = node !== doc;
  const own = n => { if (inert) n._owner = node; return n; };
  node.implementation = new DOMImplementation();
  node.createEvent = createEvent;
  node.createElement = function (tag) {
    var el = makeElement(tag);
    if (el._tag === 'script') scriptElements().register(el);
    inlineHandlers(el);
    if (!inert && definitions.size) upgradeElement(el);
    return own(el);
  };
  node.createElementNS = function (namespace, name) {
    const ns = namespaceValue(namespace), {prefix,local} = qualifiedName(ns,String(name));
    const el = own(N(nextId++,local,emptyAttrs,ns,prefix));
    if (ns === HTML_NS && local === 'script') scriptElements().register(el);
    if (!inert && definitions.size) upgradeElement(el);
    return el;
  };
  node.createTextNode = function (v) { return own(makeText(String(v))); };
  node.createComment = function (v) { return own(new Comment(String(v))); };
  node.createDocumentFragment = function () { return own(new DocumentFragment()); };
  node.importNode = function (source, deep = false) {
    if (!(source instanceof Node)) throw new TypeError('Expected a Node');
    if (source instanceof Document) throw new DOMException('Cannot import a document','NotSupportedError');
    return copyNode(source,!!deep,node);
  };
  node.adoptNode = function (source) {
    if (!(source instanceof Node)) throw new TypeError('Expected a Node');
    if (source instanceof Document) throw new DOMException('Cannot adopt a document','NotSupportedError');
    if (source instanceof Attr) {
      source.ownerElement?.removeAttributeNode(source);
      source._owner = node;
      return source;
    }
    const owner = source.ownerDocument, parent = source._parent;
    editTree(() => {
      if (parent) { unlink(source); mark(parent,source); }
      if (node !== owner) {
        if (inert) source._owner = node;
        else delete source._owner;
        if (definitions.size) customTree(source,null,owner);
      }
    });
    return source;
  };
  node.getElementById = function (id) {
    var want = String(id), hit = null;
    if (!want) return null;
    if (!inert && idCache.has(want)) return idCache.get(want);
    walk(node, function (c) {
      if (c._tag !== '#text' && String(c._attrs.id == null ? '' : c._attrs.id) === want) { hit = c; return false; }
    });
    if (hit && !inert) idCache.set(want, hit);
    return hit;
  };
  node.getElementsByTagName = N.prototype.getElementsByTagName;
  node.getElementsByClassName = N.prototype.getElementsByClassName;
  node.querySelectorAll = N.prototype.querySelectorAll;
  node.querySelector = N.prototype.querySelector;
  Object.defineProperties(node, {
    documentElement: {
      get: function () {
        return objectChildren(node)?.find(c => c._tag === 'html') || null;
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
      get: function () { return inert ? node.head?.querySelector('title')?.textContent || '' : titleText; },
      set: function (v) {
        const text = String(v == null ? '' : v);
        if (inert) {
          const head = node.head;
          if (head) (head.querySelector('title') || head.appendChild(node.createElement('title'))).textContent = text;
        } else { titleText = text; B.title(text); }
      }
    },
    currentScript: { get: function () {
      if (inert) return null;
      const current = B.currentScript();
      return typeof current === 'number' ? classicScripts[current] || null : current;
    } },
    readyState: { get: function () { return inert ? 'complete' : readyState; } },
    compatMode: { get: function () { return inert || documentType ? 'CSS1Compat' : 'BackCompat'; } },
    visibilityState: { get: function () { return visibility; } },
    hidden: { get: function () { return visibility !== 'visible'; } },
    location: { get: function () { return inert ? null : location; } },
    defaultView: { get: function () { return inert ? null : win; } },
    activeElement: { get: function () { return activeEl; } },
    styleSheets: { get: function () { return styleSheetList; } },
    adoptedStyleSheets: { get: adoptedStyleSheets, set: adoptStyleSheets }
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
HANDLERS.concat('unhandledrejection','rejectionhandled').forEach(function (t) {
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
)JS"
#include "view.inc"
#include "text_geometry.inc"
R"JS(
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
g.queueMicrotask = B.microtask;
B.frameTime = performance.now.bind(performance);
g.requestAnimationFrame = function (cb) {
  if (typeof cb !== 'function') throw new TypeError('Expected a callback');
  return B.timerAdd(16,false,cb,true);
};
g.cancelAnimationFrame = function (id) { B.timerClear(Number(id) | 0,true); };
)JS"
#include "css_animations.inc"
R"JS(
let viewEffects;
const viewTransitions = lazyAPI('viewAPI', load => viewEffects = load(g,B,doc,priority,matchParts,walk),
  ['ViewTransition','ViewTransitionTypeSet']);
Object.defineProperties(Document.prototype, {
  activeViewTransition: {configurable:true,get() { return this === doc ? viewEffects?.current ?? null : null; }},
  startViewTransition: {configurable:true,writable:true,value:function startViewTransition(options) {
    if (this !== doc) throw new TypeError('Illegal invocation');
    return viewTransitions().start(options);
  }}
});
B.viewSelectorMatches = function(selector,pseudo) {
  if (!selector || !pseudo.startsWith('::view-transition-')) return false;
  const at = pseudo.indexOf('(');
  if (at < 0 || !selector.startsWith(pseudo.slice(0,at+1))) return false;
  const name = pseudo.slice(at+1,-1).trim(), [want,...classes] = selector.slice(at+1,-1).trim().split('.');
  return (!want || want === '*' || want === name) && classes.every(c => viewEffects?.current?._scene?.get(name)?.classes.includes(c));
};

// Track stylesheet changes even before the first document.fonts access.
const fontSheets = {changed:false, hasRules:false};
B.resetFonts = () => { fontSheets.changed = fontSheets.hasRules = false; };
B.fontRulesChanged = text => {
  if (text && /@font-face\b/i.test(text)) fontSheets.hasRules = true;
  fontSheets.changed = fontSheets.hasRules;
};
B.emitFontFaces = () => {};
const fonts = lazyAPI('fontsAPI', load => load(B,Event,EventTarget,dispatch,mark,parseStyle,walk,inspectableStyle,
  () => doc,() => adopted,fontSheets), ['FontFace','FontFaceSet','FontFaceSetLoadEvent','FontFaceFeatures',
  'FontFaceVariationAxis','FontFacePalettes','FontFacePalette']);
Object.defineProperty(Document.prototype,'fonts',{enumerable:true, configurable:true, get() {
  if (this !== doc) throw new TypeError('Expected current Document');
  return fonts().documentFonts();
}});

/* ---------- console ---------- */
var con = {};
['log', 'info', 'warn', 'error', 'debug', 'trace', 'dir', 'dirxml', 'table', 'assert', 'count', 'time',
  'timeEnd', 'group', 'groupCollapsed', 'groupEnd'].forEach(function (k) {
  con[k] = function () {};
});

function baseURL() { return (imageBase || state).href; }
let networkTypes, formTypes;
const network = lazyAPI('fetchAPI', load => networkTypes = load(B,splitUrl,() => state,baseURL,signalState,onAbort,
  AbortSignal,() => formTypes,forms),
  ['URL','URLSearchParams','TextEncoder','TextDecoder','DecompressionStream','Blob','Headers','Request','Response','fetch']);
const submitForm = B.submitForm;
delete B.submitForm;
const forms = lazyAPI('formsAPI',load => formTypes = load(B,network(),HTMLFormElement,formFields,formOwner,
  controlType,disabledControl,dispatch,Event,SubmitEvent,validateForm,liveEntry,submitForm),['File','FormData','FormDataEvent']);
const {cloneClass,postTask} = B;
delete B.cloneClass;
delete B.postTask;
lazyAPI('xhrAPI',load => load(B,network(),baseURL,Event,EventTarget,dispatch,AbortController,postTask),
  ['XMLHttpRequest','XMLHttpRequestEventTarget','XMLHttpRequestUpload','ProgressEvent']);
const messaging = lazyAPI('messagingAPI', load => load(g,Event,EventTarget,dispatch,eventState,cloneClass,postTask,
  () => state,network,() => networkTypes,DOMRect,DOMRectReadOnly),
  ['MessageChannel','MessagePort','MessageEvent','structuredClone','postMessage']);

/* ---------- host entry points ---------- */
B.resize = function (width, height, dpi) {
  if (doc?.activeViewTransition && (width !== viewWidth || height !== viewHeight)) doc.activeViewTransition.skipTransition();
  if (viewWidth === width && viewHeight === height && viewDpi === dpi) return;
  viewWidth = width;
  viewHeight = height;
  viewDpi = dpi;
  activeRegistrations = null;
  B.motionSheetChanged();
  if (doc) {
    dispatch(win, new Ev('resize', { bubbles: false, cancelable: false }));
    viewportChanged();
  }
};
B.build = function (readRows, title, url, width, height, dpi, edits, past, future, saved, rendered) {
  B.resize(width, height, dpi);
  adopted = adoptedView = registeredProperties = constructedSheets = activeRegistrations = null;
  B.resetMotionSheets();
  B.resetFonts();
  documentType = '';
  idCache.clear();
  tagBuckets = undefined;
  classAttrs.clear();
  tagNames.clear();
  classicScripts = [];
  templateOwner = undefined;
  doc = N(0, '#document');
  decorateDocument(doc);
  windowInline = Object.create(null);
  nextId = 1;
  // Retain only an element index and any forward references from embedders.
  var made = [doc], waiting = new Map(), links = [], hasBase = false, i;
  // A run of unique URLs near the top must not crowd out repeated strings
  // later in the page. Promote hits from the preceding batch and drop both
  // indexes before page scripts run. Never cache large data or script bodies.
  let recent = new Map(), previous = new Map();
  function shared(value) {
    if (value.length > 1024 || !value.length) return value;
    const hit = recent.get(value);
    if (hit !== undefined) return hit;
    const saved = previous.get(value) ?? value;
    if (recent.size >= 384) {
      previous.clear();
      const spare = previous;
      previous = recent;
      recent = spare;
    }
    recent.set(saved, saved);
    return saved;
  }
  function attach(parent, child) {
    if (child === parent) { child._id = 0; return; }
    if (typeof child === 'number') {
      if (parent._tag === 'style' && parent._children === null) { parent._children = child; return; }
      child = B.styleSource(child);
    }
    if (typeof child === 'string') {
      if (parent._tag === 'style') B.motionSheetChanged(child);
    } else child._parent = parent;
    appendRaw(parent,child);
  }
  for (var rows = readRows(); rows; rows = readRows()) {
    if (made.length === 1 && typeof rows[0]?.[5] === 'string') documentType = rows[0][5];
    for (var r of rows) {
      if (!r || r.length < 3) continue;
      var id = Number(r[0]) | 0, pid = Number(r[1]) | 0;
      var kind = r[5], tag = String(r[2] ?? ''), node;
      if (kind !== 1 && kind !== 2) tag = tag.toLowerCase();
      if (id >= nextId) nextId = id + 1;
      while (made.length < id && id <= 30000) made.push(null);
      if (tag === '#text') {
        node = typeof r[4] === 'number' ? r[4] : String(r[4] ?? '');
        if (typeof node === 'string') node = shared(node);
        made[id] = null;
      } else if (tag === '#comment') {
        node = N(id,tag);
        node._text = String(r[4] ?? '');
        made[id] = null;
      } else {
        // Only the native document encoder emits references. The element
        // index spans all row batches and is released before scripts run.
        var attrs = typeof r[3] === 'number' ? Object.freeze(made[r[3]]._attrs) : parsedAttrs(r[3], shared);
        node = made[id] = N(id, tag, attrs, kind === 1 ? SVG_NS : kind === 2 ? MATH_NS : HTML_NS);
        if (node._ns !== undefined) {
          foreignAttributes(node);
          if (kind === 1 && tag === 'svg' && attrs['data-vector']) node._vector = true;
        }
        if (node._attrs !== emptyAttrs) inlineHandlers(node);
        if (tag === 'link') links.push(node);
        if (tag === 'template' && typeof r[4] === 'number') node._source = r[4];
        if (tag === 'script') {
          if (typeof r[4] === 'number') node._children = r[4];
          else if (r[4] !== null && node.type.trim().toLowerCase() !== 'module') classicScripts.push(node);
        }
        if (tag === 'base' && 'href' in attrs) hasBase = true;
        if (waiting.has(id)) {
          for (var child of waiting.get(id)) attach(node,child);
          waiting.delete(id);
        }
      }
      if (made[pid]) attach(made[pid], node);
      else if (waiting.has(pid)) waiting.get(pid).push(node);
      else waiting.set(pid, [node]);
      if (tag === 'script' && r[4] === null) scriptElements().register(node);
    }
  }
  for (var children of waiting.values()) for (var child of children) attach(doc,child);
  // N already advanced nextId. Only stylesheet links need a connected tree.
  for (i = 0; i < links.length; i++) noteLink(links[i]);
  // The early layout accepted these edits before page scripts could listen for input.
  if (edits) Object.keys(edits).forEach(function (id) {
    var target = made[Number(id)];
    if (target) nativeInput(target, edits[id]);
  });
  titleText = title == null ? '' : String(title);
  /* the host takes the title from the update, so this is stored only */
  restoreLocation(url, past, future, saved);
  var base = hasBase && doc.querySelector('base[href]');
  imageBase = base ? splitUrl(resolve(base.getAttribute('href').trim())) : null;
  readyState = 'loading';
  // A native page is already visible. Serialize only changes and initial
  // keyframe samples, leaving the original control state intact otherwise.
  dirty = !rendered || !!edits;
  checkInitialAnimations = !dirty && B.hasKeyframes;
};
var checkInitialAnimations = false;
B.measureTree = function (write, target, fixed) {
  if (!dirty || !doc || !doc.documentElement) return;
  let branch;
  if (fixed) {
    branch = new Map();
    for (let n = target; n !== doc.documentElement; n = n._parent) {
      if (!n || !n._parent || branch.size >= 128) return;
      branch.set(n._parent, n);
    }
  }
  if (documentType) write(documentType);
  emit(doc.documentElement, null, false, write, branch);
  emitAdoptedStyles(write);
};
B.html = function (write) {
  // Starting an effect marks its target dirty. A sheet containing only
  // unused keyframes leaves the already rendered document intact.
  if (checkInitialAnimations) {
    checkInitialAnimations = false;
    if (!dirty) walk(doc,B.syncCSSAnimations);
  }
  B.flushAnimationPaint?.();
  if (!dirty || !doc) return;
  if (documentType) write(documentType);
  const children = doc._children;
  if (Array.isArray(children)) for (const child of children) emit(child, null, false, write);
  else if (children !== null) emit(children, null, false, write);
  emitAdoptedStyles(write);
  B.emitPseudoAnimations?.(write);
  dirty = false;
};
B.fire = function (kind) {
  classicScripts.length = 0;
  var k = String(kind);
  if (k === 'load') {
    readyState = 'complete';
    recordTiming('domComplete');
    dispatch(doc, new Event('readystatechange'));
    recordTiming('loadEventStart');
    dispatch(win, new Event('load'));
    recordTiming('loadEventEnd');
    dispatch(doc, new Event('load'));
    return;
  }
  readyState = 'interactive';
  recordTiming('domInteractive');
  dispatch(doc, new Event('readystatechange'));
  recordTiming('domContentLoadedEventStart');
  dispatch(doc, new Event('DOMContentLoaded', { bubbles: true }));
  recordTiming('domContentLoadedEventEnd');
};
/* Marker to node for hosts that dispatch by id. Only nodes connected under the
   document exist here, so dropped subtrees stay collectible. Entries are dropped
   lazily: a mutation makes them candidates and the next lookup keeps the live ones. */
var lookup = new Map(), lookupStale = false;
var writes = 0;
function omittedFromLayout(tag) {
  return tag === 'script' || tag === 'template' || tag === '#comment' || tag === '#pi';
}
function mark(node, child) {
  liveLists = undefined;
  if (++writes % 32 === 0) B.progress();
  // A connected script still participates in queries and observers. Its
  // own subtree never enters emit()'s rendering stream. Any visible changes
  // made by its code are marked independently, including moves across it.
  if (!dirty && node) {
    let omitted = child && omittedFromLayout(child._tag);
    for (let n = node; n !== doc; n = n._parent) {
      if (!n) return;
      if (!omitted && omittedFromLayout(n._tag)) omitted = true;
    }
    dirty = !omitted;
  } else dirty = true;
  lookupStale = true;
  fragmentNode = undefined;
  activeRegistrations = null;
}
function liveEntry(node) {
  if (!node || node._id <= 0) return false;
  for (var n = node; n._parent; n = n._parent) { }
  return n === doc;
}
function nodeFromId(id) {
)JS"
R"JS(  if (id === 0) return doc;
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
  node._edited = true;
  if (node._tag === 'select') {
    setSelection(node, new Set(text ? text.split(',').map(Number) : []));
  } else if (node._tag === 'input' && /^(checkbox|radio)$/i.test(node._attrs.type)) {
    node._mixed = false;
    setChecked(node, text === '1');
  } else if (node._tag === 'textarea') {
    if (watchCount) while (childCount(node)) unlink(childAt(node,0));
    else clearChildren(node);
    node._children = text || null;
    liveLists = undefined;
  } else writableAttrs(node).value = text;
}
function controlEvent(node, kind, value) {
  if (kind === 'input') nativeInput(node, value == null ? '' : String(value));
  if (kind === 'change') node._committed = true;
  const ev = kind === 'input' && node._tag !== 'select' ?
    new InputEvent(kind,{bubbles:true,composed:true,view:win,data:node.value}) : new Event(kind,{bubbles:true});
  ev.value = node.value;
  dispatch(node, ev);
  return ev.defaultPrevented;
}
B.replayEdit = function (id, value, changed) {
  dirty = true;
  var node = nodeFromId(id);
  if (!node || !/^(input|textarea|select)$/.test(node._tag)) return;
  if (value !== undefined) controlEvent(node, 'input', value);
  if (changed && liveEntry(node)) controlEvent(node, 'change', value);
};
B.dispatch = function (id, kind, value, submitter) {
  var node = nodeFromId(Number(id) | 0) || doc;
  var k = String(kind);
  if (k === 'hidden' || k === 'visible') {
    var next = k === 'visible' ? 'visible' : 'hidden';
    if (next === visibility) return false;
    visibility = next;
    if (next === 'hidden') doc.activeViewTransition?.skipTransition();
    dispatch(doc, new Ev('visibilitychange', { bubbles: true }));
    return false;
  }
  if (k === 'input' || k === 'change') return isElement(node) && controlEvent(node, k, value);
  if (k === 'scroll' && isElement(node)) {
    smoothScrolls.delete(node);
    notifyScroll(node, true, B.scrollTo(node._id,node.scrollLeft,node.scrollTop,false,0,0,0));
    return false;
  }
  if (k === 'submit' || k === 'reset') {
    var fev = k === 'submit' ? new SubmitEvent(k,{bubbles:true,cancelable:true,submitter:submitter ? nodeFromId(submitter) : null}) :
      new Ev(k,{bubbles:true});
    dispatch(node, fev);
    return fev.defaultPrevented;
  }
  const init = {view:win,bubbles:true,cancelable:true,composed:true};
  let ev;
  if (k === 'keydown' || k === 'keyup' || k === 'keypress') ev = new KeyboardEvent(k,{...init,key:value,code:value});
  else if (k === 'wheel') ev = new WheelEvent(k,{...init,deltaY:Number(value)||0});
  else if (k === 'focus' || k === 'blur') ev = new FocusEvent(k,{view:win,composed:true});
  else if (k.startsWith('pointer')) ev = new PointerEvent(k,init);
  else if (k.startsWith('mouse') || k === 'click' || k === 'dblclick' || k === 'contextmenu') ev = new MouseEvent(k,init);
  else ev = new Ev(k, { bubbles:true });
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
g.getComputedStyle = function (el, pseudo) {
  if (pseudo && el instanceof Element) {
    const target = el.pseudo(pseudo);
    if (target) return styleOf({_attrs:{}, _pseudoHost:el, _pseudoName:target.type}, true);
  }
  return styleOf(el && el._attrs ? el : { _attrs: {} }, true);
};
for (const method of ['addEventListener','removeEventListener','dispatchEvent'])
  bind(g, method, EventTarget.prototype[method].bind(win));
})();
)JS"
