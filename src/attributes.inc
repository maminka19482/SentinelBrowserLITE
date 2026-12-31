R"JS(
// Attribute values stay in the shared dictionaries. Only scripts that request
// a node or the collection pay for wrappers, and both have stable identities.
const attrNodes = new WeakMap(), attrOwners = new WeakMap();
class Attr extends Node {
  get nodeType() { return 2; }
  get nodeName() { return this._name; }
  get name() { return this._name; }
  get localName() { return this._local; }
  get namespaceURI() { return this._ns; }
  get prefix() { return this._name === this._local ? null : this._name.split(':')[0]; }
  get specified() { return true; }
  get ownerElement() { return this._element; }
  get ownerDocument() { return this._element?.ownerDocument ?? this._owner; }
  get value() {
    return this._element ? this._element.getAttributeNS(this._ns,this._local) : this._value;
  }
  set value(v) {
    v = String(v);
    if (!this._element) this._value = v;
    else if (this._ns) changeNS(this._element,this._ns,this._name,this._local,v);
    else setPlainAttribute.call(this._element,this._local,v);
  }
  get nodeValue() { return this.value; }
  set nodeValue(v) { this.value = v ?? ''; }
  get textContent() { return this.value; }
  set textContent(v) { this.value = v ?? ''; }
  get [Symbol.toStringTag]() { return 'Attr'; }
}
function createAttr(owner,ns,name,local,value = '',el = null) {
  const a = Object.create(Attr.prototype);
  a._tag = '#attribute'; a._parent = a._children = null;
  a._owner = el ? null : owner; a._element = el;
  a._ns = ns; a._name = name; a._local = local; a._value = value;
  return a;
}
Document.prototype.createAttribute = function (name) {
  name = String(name).toLowerCase();
  if (!name || /[\0\t\n\f\r \/>=]/.test(name)) throw new DOMException('Invalid attribute name','InvalidCharacterError');
  return createAttr(this,null,name,name);
};
Document.prototype.createAttributeNS = function (namespace,name) {
  const ns = namespaceValue(namespace), k = String(name), {local} = qualifiedName(ns,k);
  return createAttr(this,ns,k,local);
};
function attributesOf(el) {
  let refs = attrNodes.get(el);
  if (!refs) attrNodes.set(el,refs = new Map());
  return refs;
}
function wrapAttribute(el,ns,name,local) {
  const refs = attributesOf(el), key = ns ? nsKey(ns,local) : local;
  let a = refs.get(key);
  if (!a) refs.set(key,a = createAttr(null,ns,name,local,'',el));
  return a;
}
function detachAttribute(el,ns,local,value) {
  const refs = attrNodes.get(el);
  if (!refs) return;
  const key = ns ? nsKey(ns,local) : local, a = refs.get(key);
  if (!a) return;
  a._owner = el.ownerDocument;
  a._element = null;
  a._value = value === true ? '' : value;
  refs.delete(key);
}
Element.prototype.getAttributeNodeNS = function (namespace,local) {
  const ns = namespaceValue(namespace), key = String(local);
  if (!ns) return key !== SBL && Object.hasOwn(this._attrs,key) ? wrapAttribute(this,null,key,key) : null;
  const a = this._attrNS?.get(nsKey(ns,key));
  return a ? wrapAttribute(this,ns,a.name,key) : null;
};
Element.prototype.getAttributeNode = function (name) {
  const k = attrName(this,name), plain = this.getAttributeNodeNS(null,k);
  if (plain || !this._attrNS) return plain;
  const a = namespacedByName(this,k);
  return a ? wrapAttribute(this,a.ns,k,a.local) : null;
};
Element.prototype.setAttributeNode = Element.prototype.setAttributeNodeNS = function (a) {
  if (!(a instanceof Attr)) throw new TypeError('Expected an attribute');
  if (a._element === this) return a;
  if (a._element || (!a._ns && a._local === SBL)) throw new DOMException('Unavailable attribute','InUseAttributeError');
  const old = this.getAttributeNodeNS(a._ns,a._local);
  if (old) detachAttribute(this,a._ns,a._local,old.value);
  const value = a._value;
  a._element = this; a._owner = null; a._value = '';
  attributesOf(this).set(a._ns ? nsKey(a._ns,a._local) : a._local,a);
  if (a._ns) {
    if (old) this._attrNS.set(nsKey(a._ns,a._local),{name:a.name,local:a._local,ns:a._ns,value:old.value});
    changeNS(this,a._ns,a.name,a._local,value);
  } else setPlainAttribute.call(this,a._local,value);
  return old;
};
Element.prototype.removeAttributeNode = function (a) {
  if (!(a instanceof Attr)) throw new TypeError('Expected an attribute');
  if (a._element !== this) throw new DOMException('Missing attribute','NotFoundError');
  this.removeAttributeNS(a._ns,a._local);
  return a;
};
function removeNamed(el,a) {
  if (!a) throw new DOMException('Missing attribute','NotFoundError');
  return el.removeAttributeNode(a);
}
class NamedNodeMap {
  constructor() { throw new TypeError('Illegal constructor'); }
  get [Symbol.toStringTag]() { return 'NamedNodeMap'; }
  get length() {
    const el = attrOwners.get(this);
    return Object.keys(el._attrs).length + (el._attrNS?.size ?? 0);
  }
  item(index) {
    if (!arguments.length) throw new TypeError('Expected an index');
    const el = attrOwners.get(this), keys = Object.keys(el._attrs);
    index >>>= 0;
    if (index < keys.length) return el.getAttributeNodeNS(null,keys[index]);
    index -= keys.length;
    if (el._attrNS) for (const a of el._attrNS.values()) if (index-- === 0) return wrapAttribute(el,a.ns,a.name,a.local);
    return null;
  }
  getNamedItem(k) { return attrOwners.get(this).getAttributeNode(k); }
  getNamedItemNS(ns,k) { return attrOwners.get(this).getAttributeNodeNS(ns,k); }
  setNamedItem(a) { return attrOwners.get(this).setAttributeNode(a); }
  setNamedItemNS(a) { return attrOwners.get(this).setAttributeNodeNS(a); }
  removeNamedItem(k) { return removeNamed(attrOwners.get(this),this.getNamedItem(k)); }
  removeNamedItemNS(ns,k) { return removeNamed(attrOwners.get(this),this.getNamedItemNS(ns,k)); }
  [Symbol.iterator]() { return Array.prototype.values.call(this); }
}
function attributeIndex(key) { return typeof key === 'string' && key !== '4294967295' && String(key >>> 0) === key; }
function attributeProperty(t,key) {
  if (typeof key !== 'string' || key in t) return;
  return (attributeIndex(key) ? t.item(+key) : t.getNamedItem(key)) ?? undefined;
}
const attributeProperties = {
  get(t,k,r) { return attributeProperty(t,k) ?? Reflect.get(t,k,r); },
  has(t,k) { return k in t || !!attributeProperty(t,k); },
  getOwnPropertyDescriptor(t,k) {
    const value = attributeProperty(t,k);
    if (value) return {value,configurable:true,enumerable:attributeIndex(k),writable:false};
    return Reflect.getOwnPropertyDescriptor(t,k);
  },
  ownKeys(t) {
    const names = attrOwners.get(t).getAttributeNames(), keys = new Set();
    for (let i=0; i<names.length; ++i) keys.add(String(i));
    for (const key of names) if (!(key in t) && !attributeIndex(key)) keys.add(key);
    return [...keys,...Reflect.ownKeys(t)];
  },
  deleteProperty(t,k) { return !attributeProperty(t,k) && Reflect.deleteProperty(t,k); },
  defineProperty(t,k,d) { return !attributeIndex(k) && !attributeProperty(t,k) && Reflect.defineProperty(t,k,d); },
  preventExtensions() { return false; }
};
Object.defineProperty(Element.prototype,'attributes',{configurable:true,enumerable:true,get() {
  const refs = attributesOf(this);
  if (!refs.collection) {
    const t = Object.create(NamedNodeMap.prototype);
    refs.collection = new Proxy(t,attributeProperties);
    attrOwners.set(t,this);
    attrOwners.set(refs.collection,this);
  }
  return refs.collection;
}});
Object.assign(g,{Attr,NamedNodeMap});
)JS"
