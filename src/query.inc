R"JS(
const {URL,URLSearchParams} = (function () {
  'use strict';
  const scalar = value => `${value}`.toWellFormed();
  const encode = text => encodeURIComponent(text).replace(/%20|[!'()~]/g,
    ch => ch === '%20' ? '+' : '%' + ch.charCodeAt(0).toString(16).toUpperCase());

  // Form data replaces malformed UTF-8 subsequences and keeps literal stray percent signs.
  function decodeBytes(run) {
    const byte = i => parseInt(run.slice(i + 1, i + 3), 16);
    let result = '';
    for (let i = 0; i < run.length;) {
      const lead = byte(i);
      i += 3;
      if (lead < 128) { result += String.fromCharCode(lead); continue; }
      if (lead < 0xc2 || lead > 0xf4) { result += '\ufffd'; continue; }
      let remaining = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
      let point = lead & (63 >> remaining);
      let low = lead === 0xe0 ? 0xa0 : lead === 0xf0 ? 0x90 : 0x80;
      let high = lead === 0xed ? 0x9f : lead === 0xf4 ? 0x8f : 0xbf;
      while (remaining && i < run.length) {
        const next = byte(i);
        if (next < low || next > high) break;
        point = point * 64 + (next & 63);
        low = 0x80; high = 0xbf;
        --remaining; i += 3;
      }
      result += remaining ? '\ufffd' : String.fromCodePoint(point);
    }
    return result;
  }
  function decode(text) {
    text = text.replace(/\+/g, ' ');
    try { return decodeURIComponent(text); }
    catch { return text.replace(/(?:%[0-9a-f]{2})+/gi, decodeBytes); }
  }
  function required(args, count = 1) {
    if (args.length < count) throw new TypeError('Missing query parameter argument');
  }

  const linked = new WeakMap();
  let replacePairs;
  class URLSearchParams {
    #pairs = [];
    static { replacePairs = (params, query) => { params.#pairs = new URLSearchParams(query).#pairs; }; }
    constructor(init = '') {
      if (init !== null && (typeof init === 'object' || typeof init === 'function')) {
        if (init[Symbol.iterator] != null) {
          for (const pair of init) {
            const values = [];
            for (const item of pair) {
              if (values.length === 2) throw new TypeError('Expected a pair');
              values.push(scalar(item));
            }
            if (values.length !== 2) throw new TypeError('Expected a pair');
            this.#pairs.push(values);
          }
        } else {
          for (const key of Object.keys(init)) this.#pairs.push([scalar(key), scalar(init[key])]);
        }
        return;
      }
      for (const field of scalar(init).replace(/^\?/, '').split('&')) {
        if (!field) continue;
        const eq = field.indexOf('=');
        this.#pairs.push(eq < 0 ? [decode(field), ''] : [decode(field.slice(0, eq)), decode(field.slice(eq + 1))]);
      }
    }
    get [Symbol.toStringTag]() { return 'URLSearchParams'; }
    get size() { return this.#pairs.length; }
    append(name, value) {
      required(arguments, 2);
      this.#pairs.push([scalar(name), scalar(value)]);
      linked.get(this)?.();
    }
    get(name) {
      required(arguments);
      name = scalar(name);
      return this.#pairs.find(p => p[0] === name)?.[1] ?? null;
    }
    getAll(name) {
      required(arguments);
      name = scalar(name);
      return this.#pairs.filter(p => p[0] === name).map(p => p[1]);
    }
    has(name, value) {
      required(arguments);
      name = scalar(name);
      if (value !== undefined) value = scalar(value);
      return this.#pairs.some(p => p[0] === name && (value === undefined || p[1] === value));
    }
    delete(name, value) {
      required(arguments);
      name = scalar(name);
      if (value !== undefined) value = scalar(value);
      this.#pairs = this.#pairs.filter(p => p[0] !== name || (value !== undefined && p[1] !== value));
      linked.get(this)?.();
    }
    set(name, value) {
      required(arguments, 2);
      name = scalar(name); value = scalar(value);
      const first = this.#pairs.findIndex(p => p[0] === name);
      if (first < 0) this.#pairs.push([name, value]);
      else {
        this.#pairs[first][1] = value;
        this.#pairs = this.#pairs.filter((p, i) => i === first || p[0] !== name);
      }
      linked.get(this)?.();
    }
    sort() {
      this.#pairs.sort(([a], [b]) => a < b ? -1 : a > b ? 1 : 0);
      linked.get(this)?.();
    }
    *entries() { for (let i = 0; i < this.size; ++i) yield this.#pairs[i].slice(); }
    *keys() { for (const [key] of this) yield key; }
    *values() { for (const [, value] of this) yield value; }
    forEach(fn, receiver) {
      if (typeof fn !== 'function') throw new TypeError('Expected a callback');
      for (const [k, v] of this) fn.call(receiver, v, k, this);
    }
    toString() { return this.#pairs.map(([k, v]) => encode(k) + '=' + encode(v)).join('&'); }
  }
  URLSearchParams.prototype[Symbol.iterator] = URLSearchParams.prototype.entries;
)JS"
#include "url.inc"
R"JS(
  return {URL,URLSearchParams};
})();
)JS"
