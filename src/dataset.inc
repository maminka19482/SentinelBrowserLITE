R"JS(
(function (reserved, setAttribute, removeAttribute) {
  'use strict';
  const cache = Symbol();
  class DOMStringMap {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'DOMStringMap'; }
  }
  function attribute(key) {
    if (typeof key !== 'string' || /-[a-z]/.test(key)) return null;
    return 'data-' + key.replace(/[A-Z]/g,c => '-' + c.toLowerCase());
  }
  function lookup(el,key) {
    const name = attribute(key);
    if (name === null || name === reserved) return;
    const value = el._attrs[name];
    return value === true ? '' : value;
  }
  // Share traps between elements. The handler owns the element reference so
  // the map has no internal properties in its key list, even for symbols.
  class DataProperties {
    constructor(el) { this.el = el; }
    get(t,k,r) { return lookup(this.el,k) ?? Reflect.get(t,k,r); }
    has(t,k) { return lookup(this.el,k) !== undefined || k in t; }
    getOwnPropertyDescriptor(t,k) {
      const value = lookup(this.el,k);
      return value === undefined ? Reflect.getOwnPropertyDescriptor(t,k) :
        {value,configurable:true,writable:true,enumerable:true};
    }
    ownKeys(t) {
      const keys = [];
      for (const name in this.el._attrs) {
        if (name !== reserved && name.startsWith('data-') && !/[A-Z]/.test(name))
          keys.push(name.slice(5).replace(/-[a-z]/g,pair => pair[1].toUpperCase()));
      }
      return keys.concat(Reflect.ownKeys(t));
    }
    set(t,k,v,r) {
      if (typeof k !== 'string') return Reflect.set(t,k,v,r);
      const name = attribute(k);
      if (!name) throw new DOMException('Invalid dataset key','SyntaxError');
      if (/[\0\t\n\f\r />=]/.test(name)) throw new DOMException('Invalid attribute name','InvalidCharacterError');
      if (typeof v === 'symbol') throw new TypeError('Expected a string');
      setAttribute.call(this.el,name,String(v));
      return true;
    }
    defineProperty(t,k,desc) {
      if (typeof k !== 'string') return Reflect.defineProperty(t,k,desc);
      if ('get' in desc || 'set' in desc || desc.configurable === false) return false;
      return this.set(t,k,desc.value);
    }
    deleteProperty(t,k) {
      if (typeof k !== 'string') return Reflect.deleteProperty(t,k);
      const name = attribute(k);
      if (name) removeAttribute.call(this.el,name);
      return true;
    }
    preventExtensions() { return false; }
  }
  return {DOMStringMap, get(el) {
    return el[cache] ||= new Proxy(Object.create(DOMStringMap.prototype),new DataProperties(el));
  }};
})
)JS"
