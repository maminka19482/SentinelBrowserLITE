R"JS(
  // Keep HTTP resolution in the same implementation used by navigation.
  // Object URLs are scoped to this document and released with its runtime.
  function parseURL(value, base) {
    value = scalar(value).trim();
    if (/^(blob|data|about):/i.test(value)) {
      const parts = splitUrl(value);
      parts.origin = parts.protocol === 'blob:' && /^https?:\/\//i.test(parts.pathname) ?
        splitUrl(parts.pathname).origin : 'null';
      return parts;
    }
    if (base === undefined) {
      if (!/^https?:\/\//i.test(value)) throw new TypeError('An absolute URL is required');
      base = value;
    }
    const result = B.resolveURL(scalar(base), value);
    if (!result) throw new TypeError('Invalid URL');
    return splitUrl(result);
  }
  class URL {
    #parts;
    #params;
    constructor(value, base) {
      required(arguments);
      this.#parts = parseURL(value, base);
    }
    static canParse(value, base) {
      required(arguments);
      try { parseURL(value, base); return true; } catch { return false; }
    }
    static parse(value, base) {
      required(arguments);
      try { return new URL(value, base); } catch { return null; }
    }
    static createObjectURL(blob) {
      if (!blobBytes.has(blob)) throw new TypeError('Expected a Blob');
      const key = 'blob:' + currentURL().origin + '/' + B.objectId().toLowerCase();
      objectURLs.set(key, blob);
      return key;
    }
    static revokeObjectURL(url) { required(arguments); objectURLs.delete(scalar(url)); }
    get [Symbol.toStringTag]() { return 'URL'; }
    get href() { return this.#parts.href; }
    set href(value) {
      this.#parts = parseURL(value);
      if (this.#params) replacePairs(this.#params, this.search);
    }
    get origin() { return this.#parts.origin; }
    get protocol() { return this.#parts.protocol; }
    get host() { return this.#parts.host; }
    get hostname() { return this.#parts.hostname; }
    get port() { return this.#parts.port; }
    get pathname() { return this.#parts.pathname; }
    get search() { return this.#parts.search === '?' ? '' : this.#parts.search; }
    get hash() { return this.#parts.hash; }
    #web(url) {
      if (!this.host) return;
      try { this.#parts = parseURL(url); } catch { /* Invalid setters leave the URL intact. */ }
    }
    set protocol(value) {
      value = scalar(value).split(':')[0];
      if (/^https?$/i.test(value)) this.#web(value + this.href.slice(this.protocol.length - 1));
    }
    set host(value) {
      value = scalar(value);
      if (!/[\/?#@]/.test(value)) this.#web(this.protocol + '//' + value + this.pathname + this.search + this.hash);
    }
    set hostname(value) { this.host = scalar(value) + (this.port ? ':' + this.port : ''); }
    set port(value) { value = scalar(value); if (/^\d*$/.test(value)) this.host = this.hostname + (value ? ':' + value : ''); }
    set pathname(value) {
      value = scalar(value).replace(/\?/g,'%3F').replace(/#/g,'%23');
      this.#web(this.origin + (value.startsWith('/') ? '' : '/') + value + this.search + this.hash);
    }
    #query(value) {
      const query = value ? '?' + value.replace(/^\?/, '').replace(/#/g, '%23') : '';
      this.#parts = parseURL(this.href.split(/[?#]/)[0] + query + this.hash);
    }
    set search(value) {
      this.#query(scalar(value));
      if (this.#params) replacePairs(this.#params, this.search);
    }
    set hash(value) {
      value = scalar(value);
      this.#parts = parseURL(this.href.split('#')[0] + (value ? '#' + value.replace(/^#/, '') : ''));
    }
    get searchParams() {
      if (!this.#params) {
        this.#params = new URLSearchParams(this.search);
        linked.set(this.#params, () => this.#query(this.#params.toString()));
      }
      return this.#params;
    }
    toString() { return this.href; }
    toJSON() { return this.href; }
  }
)JS"
