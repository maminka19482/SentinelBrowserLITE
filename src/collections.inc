R"JS(
// One cache per DOM revision. Invalidating it drops the backing arrays even
// when a page keeps a collection but never reads it again after a removal.
let liveLists;
const childNodesKey = Symbol(), childrenKey = Symbol(), optionsKey = Symbol();
const {collection,childNodes,staticNodes,namedNodes,nodeSnapshot,formControls,documentAll} = (() => {
  const source = Symbol();
  const markHTMLAll = B.markHTMLAll;
  delete B.markHTMLAll;
  const index = k => typeof k === 'string' && String(k >>> 0) === k && k !== '4294967295';
  function matchesName(el,key) {
    return el._attrs.id === key || (el._ns === undefined && el._attrs.name === key);
  }
  function item(i) {
    if (!arguments.length) throw new TypeError('Missing index');
    return this[i >>> 0] ?? null;
  }
  class NodeList {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'NodeList'; }
    get length() { return this[source].length(); }
  }
  class HTMLCollection {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'HTMLCollection'; }
    get length() { return this[source].length(); }
    namedItem(key) {
      if (!arguments.length) throw new TypeError('Missing name');
      key = '' + key;
      return this[source].named(key);
    }
    // Older bridge clients popped a copy. Preserve that read without
    // allowing a caller to change the shared traversal results.
    pop() { return this[source].list().at(-1); }
  }
  class HTMLFormControlsCollection extends HTMLCollection {
    get [Symbol.toStringTag]() { return 'HTMLFormControlsCollection'; }
  }
  class HTMLAllCollection {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'HTMLAllCollection'; }
    get length() { return this[source].length(); }
    item(key = undefined) { return this[source].lookup(key); }
    namedItem(key) {
      if (!arguments.length) throw new TypeError('Missing name');
      return this[source].named('' + key);
    }
    [Symbol.iterator]() { return Array.prototype.values.call(this); }
  }
  class RadioNodeList extends NodeList {
    get [Symbol.toStringTag]() { return 'RadioNodeList'; }
    get value() {
      return this[source].list().find(el => controlType(el) === 'radio' && el.checked)?.value ?? '';
    }
    set value(value) {
      value = String(value);
      const radio = this[source].list().find(el => controlType(el) === 'radio' && el.value === value);
      if (radio) radio.checked = true;
    }
  }
  for (const proto of [NodeList.prototype,HTMLCollection.prototype]) {
    Object.defineProperty(proto,'item',{value:item,writable:true,configurable:true});
    for (const name of ['entries','keys','values','forEach',Symbol.iterator,
        'map','filter','indexOf','includes','find','findIndex','some','every','slice','at'])
      Object.defineProperty(proto,name,Object.getOwnPropertyDescriptor(Array.prototype,name));
  }
  class ListProperties {
    constructor(read,cls,parent,items) {
      this.read = read;
      this.html = cls === HTMLCollection || cls === HTMLFormControlsCollection;
      this.controls = cls === HTMLFormControlsCollection;
      this.parent = parent;
      this.items = items;
    }
    list() {
      if (this.items) return this.items;
      let list = liveLists?.get(this);
      if (!list) {
        list = this.read();
        (liveLists ||= new WeakMap()).set(this,list);
      }
      return list;
    }
    length() { return this.parent ? childCount(this.parent) : this.list().length; }
    named(key) {
      if (!key) return null;
      let first = null;
      for (const el of this.list()) {
        if (!matchesName(el,key)) continue;
        if (!this.controls) return el;
        if (first) return create(() => this.list().filter(item => matchesName(item,key)),RadioNodeList);
        first = el;
      }
      return first;
    }
    entry(t,k) {
      if (typeof k !== 'string') return;
      if (index(k)) return this.parent ? childAt(this.parent,+k) ?? undefined : this.list()[k];
      if (this.html && !(k in t)) return this.named(k) ?? undefined;
    }
    get(t,k,r) {
      if (k === source) return this;
      return this.entry(t,k) ?? Reflect.get(t,k,r);
    }
    has(t,k) { return k in t || (index(k) ? +k < this.length() : !!this.entry(t,k)); }
    getOwnPropertyDescriptor(t,k) {
      const value = this.entry(t,k);
      if (value) return {value,configurable:true,enumerable:index(k),writable:false};
      return Reflect.getOwnPropertyDescriptor(t,k);
    }
    nameOf(el) { return el._ns === undefined && el._attrs.name; }
    ownKeys(t) {
      const keys = [];
      for (let i = 0, n = this.length(); i < n; ++i) keys.push(String(i));
      if (this.html) {
        const names = new Set();
        for (const el of this.list()) for (const key of [el._attrs.id,this.nameOf(el)])
          if (key && !(key in t) && !index(key)) names.add(key);
        for (const name of names) keys.push(name);
      }
      return keys.concat(Reflect.ownKeys(t));
    }
    defineProperty(t,k,desc) { return !index(k) && !this.entry(t,k) && Reflect.defineProperty(t,k,desc); }
    deleteProperty(t,k) { return !this.entry(t,k) && Reflect.deleteProperty(t,k); }
    preventExtensions() { return false; }
  }
  function create(read,cls = NodeList,parent,items) {
    return new Proxy(Object.create(cls.prototype),new ListProperties(read,cls,parent,items));
  }
  class AllProperties extends ListProperties {
    nameOf(el) {
      return el._ns === undefined && /^(a|button|embed|form|frame|frameset|iframe|img|input|map|meta|object|select|textarea)$/.test(el._tag) && el._attrs.name;
    }
    named(key) {
      if (!key) return null;
      const matches = el => el._attrs.id === key || this.nameOf(el) === key;
      let first = null;
      for (const el of this.list()) {
        if (!matches(el)) continue;
        if (first) return create(() => this.list().filter(matches),HTMLCollection);
        first = el;
      }
      return first;
    }
    lookup(key) {
      if (key === undefined) return null;
      key = '' + key;
      return index(key) ? this.list()[key] ?? null : this.named(key);
    }
  }
  const allKey = Symbol();
  function documentAll() {
    // The HTMLDDA object is falsy, so cache by strict identity.
    if (this[allKey] !== undefined) return this[allKey];
    const handler = new AllProperties(() => descendants(this,null,() => true),HTMLCollection);
    const target = key => handler.lookup(key);
    delete target.name;
    delete target.length;
    Object.setPrototypeOf(target,HTMLAllCollection.prototype);
    const all = new Proxy(target,handler);
    markHTMLAll(all);
    return this[allKey] = all;
  }
  Object.assign(g,{NodeList,HTMLCollection,HTMLAllCollection,HTMLFormControlsCollection,RadioNodeList});
  return {documentAll,collection:read => create(read,HTMLCollection),formControls:read => create(read,HTMLFormControlsCollection),
          childNodes:parent => create(null,NodeList,parent),
          staticNodes:items => create(null,NodeList,null,items),namedNodes:read => create(read),
          nodeSnapshot:items => Object.freeze(Object.setPrototypeOf(items,NodeList.prototype))};
})();
function childSnapshot(node,transfer = false) {
  if (transfer && Array.isArray(node._children)) {
    const items = node._children;
    for (let i = 0; i < items.length; ++i) if (typeof items[i] === 'string') childAt(node,i);
    return items;
  }
  const list = [];
  for (let i = 0, n = childCount(node); i < n; ++i) list.push(childAt(node,i));
  return list;
}
function elementChildren(node) {
  const list = node._children;
  if (!Array.isArray(list)) return isElement(list) ? [list] : [];
  return list.every(isElement) ? list : list.filter(isElement);
}
)JS"
