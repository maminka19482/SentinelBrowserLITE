R"JS(
(function (native) {
  'use strict';
  const enabled = native(0, false);
  delete __sbl.storage;
  navigator.cookieEnabled = enabled;
  const toString = value => `${value}`;
  Object.defineProperty(document, 'cookie', {
    get() { return enabled ? native(1, false) : ''; },
    set(value) { if (enabled) native(2, false, toString(value)); }
  });
  class DOMException extends Error {
    constructor(message = '', name = 'Error') {
      super(message); this.name = name;
      this.code = ({IndexSizeError:1,HierarchyRequestError:3,InvalidCharacterError:5,NotFoundError:8,
        NotSupportedError:9,InvalidStateError:11,SyntaxError:12,InvalidModificationError:13,NamespaceError:14,
        SecurityError:18,NetworkError:19,AbortError:20,QuotaExceededError:22,TimeoutError:23,DataCloneError:25})[name] || 0;
    }
  }
  const stores = new WeakMap();
  function session(self) {
    if (!stores.has(self)) throw new TypeError('Illegal invocation');
    return stores.get(self);
  }
  function write(area, ...args) {
    if (!native(5, area, ...args)) throw new DOMException('Storage is full or unavailable.', 'QuotaExceededError');
  }
  class Storage {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'Storage'; }
    get length() { return native(3, session(this)).length; }
    key(index) {
      if (!arguments.length) throw new TypeError('Missing index');
      return native(3, session(this))[index >>> 0] ?? null;
    }
    getItem(key) {
      if (!arguments.length) throw new TypeError('Missing key');
      return native(4, session(this), toString(key));
    }
    setItem(key, value) {
      if (arguments.length < 2) throw new TypeError('Missing key or value');
      write(session(this), toString(key), toString(value));
    }
    removeItem(key) {
      if (!arguments.length) throw new TypeError('Missing key');
      write(session(this), toString(key));
    }
    clear() { write(session(this)); }
  }
  function install(name, area) {
    const store = new Proxy(Object.create(Storage.prototype), {
      get(target, key, receiver) {
        if (typeof key !== 'string' || key in target) return Reflect.get(target, key, receiver);
        return native(4, area, key) ?? undefined;
      },
      set(target, key, value) {
        if (typeof key !== 'string') return Reflect.set(target, key, value);
        write(area, key, toString(value)); return true;
      },
      deleteProperty(target, key) {
        if (typeof key !== 'string') return Reflect.deleteProperty(target, key);
        write(area, key); return true;
      },
      has(target, key) { return key in target || (typeof key === 'string' && native(4, area, key) !== null); },
      ownKeys(target) { return native(3, area).concat(Reflect.ownKeys(target)); },
      getOwnPropertyDescriptor(target, key) {
        if (typeof key !== 'string') return Reflect.getOwnPropertyDescriptor(target, key);
        if (key in target) return undefined;
        const value = native(4, area, key);
        if (value !== null) return { value, writable:true, enumerable:true, configurable:true };
      },
      defineProperty(target, key, desc) {
        if (typeof key !== 'string') return Reflect.defineProperty(target, key, desc);
        if (!('value' in desc) || desc.configurable === false) return false;
        write(area, key, toString(desc.value)); return true;
      },
      preventExtensions() { return false; }
    });
    stores.set(store, area);
    Object.defineProperty(globalThis, name, { get() {
      if (!enabled) throw new DOMException('Storage requires an HTTP or HTTPS origin.', 'SecurityError');
      return store;
    }});
  }
  globalThis.Storage = Storage;
  globalThis.DOMException = DOMException;
  install('localStorage', false);
  install('sessionStorage', true);
})(__sbl.storage);
)JS"
