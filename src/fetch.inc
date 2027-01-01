R"JS(
(function (B,splitUrl,currentURL,baseURL,signalState,onAbort,AbortSignal,loadedForms,forms) {
  'use strict';
  const blobBytes = new WeakMap(), objectURLs = new Map();
)JS"
#include "query.inc"
#include "bytes.inc"
R"JS(
  function mime(type = '') {
    type = String(type);
    return /[^\x20-\x7e]/.test(type) ? '' : type.toLowerCase();
  }
  function toBytes(value) {
    if (blobBytes.has(value)) return blobBytes.get(value);
    if (value instanceof ArrayBuffer || ArrayBuffer.isView(value)) return view(value).slice();
    return B.encode(String(value).toWellFormed());
  }
  // Byte arrays are private and immutable until handed to script. A blob,
  // object URL, slice and unconsumed response clone may share one allocation.
  function makeBlob(bytes, type) {
    const blob = new Blob([], {type});
    blobBytes.set(blob, bytes);
    return blob;
  }
  class Blob {
    #type;
    constructor(parts = [], options) {
      const chunks = [];
      if (parts === null || typeof parts !== 'object') throw new TypeError('Expected blob parts');
      const ending = options?.endings ?? 'transparent';
      if (ending !== 'transparent' && ending !== 'native') throw new TypeError('Invalid line endings');
      for (let part of parts) {
        if (ending === 'native' && typeof part === 'string') part = part.replace(/\r\n|\r|\n/g,'\r\n');
        chunks.push(toBytes(part));
      }
      blobBytes.set(this, concat(chunks));
      this.#type = mime(options?.type);
    }
    get [Symbol.toStringTag]() { return 'Blob'; }
    get size() { return blobBytes.get(this).byteLength; }
    get type() { return this.#type; }
    slice(start, end, type) { return makeBlob(blobBytes.get(this).subarray(start,end), type); }
    async bytes() { return blobBytes.get(this).slice(); }
    async arrayBuffer() { return blobBytes.get(this).slice().buffer; }
    async text() { return B.decode(blobBytes.get(this)); }
    stream() { return new ByteStream(blobBytes.get(this)); }
  }

  function headerKey(name) {
    name = String(name).toLowerCase();
    if (!/^[!#$%&'*+.^_|~\x60a-z\d-]+$/.test(name)) throw new TypeError('Invalid header name');
    return name;
  }
  function headerValue(value) {
    value = String(value).replace(/^[ \t\r\n]+|[ \t\r\n]+$/g,'');
    if (/[\0\r\n\u0100-\uffff]/.test(value)) throw new TypeError('Invalid header value');
    return value;
  }
  const frozen = new WeakSet();
  class Headers {
    #map = new Map();
    constructor(init = {}) {
      if (init === null || typeof init !== 'object') throw new TypeError('Expected headers');
      for (const entry of init[Symbol.iterator] ? init : Object.entries(init)) {
        const pair = Array.from(entry);
        if (pair.length !== 2) throw new TypeError('Expected header pair');
        this.append(pair[0], pair[1]);
      }
    }
    get [Symbol.toStringTag]() { return 'Headers'; }
    #writable() { if (frozen.has(this)) throw new TypeError('Immutable headers'); }
    append(key, value) {
      this.#writable();
      key = headerKey(key); value = headerValue(value);
      this.#map.set(key, this.#map.has(key) ? this.#map.get(key) + ', ' + value : value);
    }
    set(key, value) { this.#writable(); this.#map.set(headerKey(key), headerValue(value)); }
    delete(key) { this.#writable(); this.#map.delete(headerKey(key)); }
    get(key) { return this.#map.get(headerKey(key)) ?? null; }
    has(key) { return this.#map.has(headerKey(key)); }
    *keys() { yield* Array.from(this.#map.keys()).sort(); }
    *entries() { for (const k of this.keys()) yield [k,this.#map.get(k)]; }
    *values() { for (const k of this.keys()) yield this.#map.get(k); }
    forEach(fn, receiver) { for (const [k,v] of this) fn.call(receiver,v,k,this); }
  }
  Headers.prototype[Symbol.iterator] = Headers.prototype.entries;

  class Body {
    #body = null;
    constructor(body, headers) {
      if (body != null) {
        if (loadedForms()?.isForm(body)) body = forms().encode(body);
        if (streams.has(body)) {
          if (streams.get(body).used || body.locked) throw new TypeError('Body already used or locked');
          this.#body = body;
        } else {
          this.#body = new ByteStream(toBytes(body),!blobBytes.has(body));
          const type = blobBytes.has(body) ? body.type : body instanceof URLSearchParams ?
            'application/x-www-form-urlencoded;charset=UTF-8' : body instanceof ArrayBuffer || ArrayBuffer.isView(body) ?
            '' : 'text/plain;charset=UTF-8';
          if (type && !headers.has('content-type')) headers.set('content-type', type);
        }
      }
    }
    get body() { return this.#body; }
    get bodyUsed() { return !!streams.get(this.#body)?.used; }
    async text() { return B.decode(await take(this.#body)); }
    async json() { return JSON.parse(await this.text()); }
    async arrayBuffer() { return (await takeMutable(this.#body)).buffer; }
    async bytes() { return takeMutable(this.#body); }
    async blob() { return makeBlob(await take(this.#body), this.headers.get('content-type') ?? ''); }
    async formData() { return forms().decode(await take(this.#body),this.headers.get('content-type') ?? ''); }
  }
  const metadata = new WeakMap();
  class Response extends Body {
    constructor(body = null, init = {}) {
      const status = init?.status === undefined ? 200 : Math.trunc(Number(init.status));
      if (!(status >= 200 && status <= 599)) throw new RangeError('Invalid response status');
      const statusText = init?.statusText === undefined ? '' : String(init.statusText);
      if (/[^\t\x20-\x7e\x80-\xff]/.test(statusText)) throw new TypeError('Invalid status text');
      if (body != null && [204,205,304].includes(status)) throw new TypeError('Status forbids a body');
      const headers = new Headers(init?.headers);
      super(body,headers);
      metadata.set(this, {status,statusText,headers,type:'default',url:'',redirected:false});
    }
    static error() { return emptyResponse('error',''); }
    static redirect(url,status = 302) {
      const href = new URL(url,baseURL()).href;
      status = Math.trunc(Number(status));
      if (![301,302,303,307,308].includes(status)) throw new RangeError('Invalid redirect status');
      const response = new Response(null,{status,headers:{location:href}});
      frozen.add(response.headers);
      return response;
    }
    static json(value, init) {
      const data = JSON.stringify(value);
      if (data === undefined) throw new TypeError('Not JSON serializable');
      const headers = new Headers(init?.headers);
      if (!headers.has('content-type')) headers.set('content-type','application/json');
      return new Response(data, {...init, headers});
    }
    get [Symbol.toStringTag]() { return 'Response'; }
    get ok() { return this.status >= 200 && this.status < 300; }
    get status() { return metadata.get(this).status; }
    get statusText() { return metadata.get(this).statusText; }
    get type() { return metadata.get(this).type; }
    get url() { return metadata.get(this).url; }
    get redirected() { return metadata.get(this).redirected; }
    get headers() { return metadata.get(this).headers; }
    clone() {
      const info = metadata.get(this);
      if (!info.status) return emptyResponse(info.type,info.url);
      const copy = new Response(share(this.body), this);
      if (frozen.has(this.headers)) frozen.add(copy.headers);
      metadata.set(copy, {...info, headers:copy.headers});
      return copy;
    }
  }
  function emptyResponse(type,url) {
    const resp = new Response();
    frozen.add(resp.headers);
    Object.assign(metadata.get(resp),{status:0,type,url});
    return resp;
  }
  B.__response = function (status, bytes, type, url, redirected, statusText = '', extra = '', opaque = false, owned = true) {
    if (opaque) return emptyResponse('opaqueredirect',url);
    const resp = new Response(bytes === null ? null : new ByteStream(bytes,owned), {
      status, statusText, headers: type ? {'content-type':type} : {}
    });
    if (extra) for (const line of extra.split('\n')) {
      const i = line.indexOf(':');
      if (i > 0) resp.headers.append(line.slice(0,i),line.slice(i+1));
    }
    frozen.add(resp.headers);
    Object.assign(metadata.get(resp), {url,redirected,type:'basic'});
    return resp;
  };
  B.__error = msg => new TypeError(String(msg ?? 'fetch failed'));
  function option(value, allow) {
    value = String(value);
    if (!allow.includes(value)) throw new TypeError('Invalid request option');
    return value;
  }
)JS"
R"JS(  const credentials = ['same-origin','omit','include'], redirects = ['follow','error','manual'];
  const requests = new WeakMap(), cloning = {};
  class Request extends Body {
    constructor(input,init) {
      if (!arguments.length) throw new TypeError('Missing URL');
      const old = requests.get(input);
      const url = old ? old.url : new URL(input,baseURL()).href;
      const method = String(init?.method ?? old?.method ?? 'GET').toUpperCase();
      if (!/^[!#$%&'*+.^_|~\x60A-Z\d-]+$/.test(method) || ['CONNECT','TRACE','TRACK'].includes(method))
        throw new TypeError('Invalid request method');
      const headers = new Headers(init?.headers ?? old?.headers);
      const suppliedSignal = init?.signal;
      const signal = suppliedSignal === undefined ? old?.source : suppliedSignal;
      if (signal != null) signalState(signal);
      const supplied = init?.body, inherit = old && supplied == null && input.body;
      const body = inherit ? (init === cloning ? share(inherit) : new ByteStream(null)) : supplied;
      if (body != null && (method === 'GET' || method === 'HEAD')) throw new TypeError('Body not allowed');
      super(body,headers);
      requests.set(this,{url,method,headers,source:signal,
        credentials:option(init?.credentials ?? old?.credentials ?? 'same-origin',credentials),
        redirect:option(init?.redirect ?? old?.redirect ?? 'follow',redirects),
        mode:option(init?.mode ?? old?.mode ?? 'cors',['cors','no-cors','same-origin']),
        cache:option(init?.cache ?? old?.cache ?? 'default',['default','no-store','reload','no-cache','force-cache','only-if-cached']),
        keepalive:!!(init?.keepalive ?? old?.keepalive)});
      // Constructing from a Request consumes its input. Only clone() keeps
      // both bodies readable. Do this after all option conversions succeed.
      if (inherit && init !== cloning) {
        const source = streams.get(inherit);
        const result = streams.get(body);
        result.data = take(inherit);
        result.owned = source.owned;
        source.lock = true;
      }
    }
    get [Symbol.toStringTag]() { return 'Request'; }
    get signal() {
      const state = requests.get(this);
      return state.signal ||= AbortSignal.any(state.source == null ? [] : [state.source]);
    }
    clone() { return new Request(this,cloning); }
  }
  for (const key of ['url','method','headers','credentials','redirect','mode','cache','keepalive'])
    Object.defineProperty(Request.prototype,key,{configurable:true,enumerable:true,get() { return requests.get(this)[key]; }});
  function fetch(input, init) {
    try {
      if (!arguments.length) throw new TypeError('Missing URL');
      const request = new Request(input,init), state = requests.get(request);
      const url = request.url, method = request.method;
      if (!['GET','HEAD','POST'].includes(method)) throw new TypeError('Unsupported request method');
      const signal = state.source, omit = request.credentials === 'omit';
      const direct = redirects.indexOf(request.redirect), headers = request.headers;
      let lines = '';
      if (headers) for (const [name,value] of headers) {
        if (!/^(?:sec-|proxy-)|^(?:accept-charset|accept-encoding|access-control-request-headers|access-control-request-method|connection|content-length|cookie2?|date|dnt|expect|host|keep-alive|origin|referer|te|trailer|transfer-encoding|upgrade|via|user-agent|x-http-method|x-http-method-override|x-method-override)$/.test(name))
          lines += name+': '+value+'\n';
      }
      if (signal != null) {
        const state = signalState(signal);
        if (state.aborted) throw state.reason;
      }
      if (!url || /^\s*data:/i.test(url)) throw new TypeError('Unsupported URL');
      if (/^\s*blob:/i.test(url)) {
        const key = url.trim().split('#')[0], blob = objectURLs.get(key);
        if (!blob || method !== 'GET') throw new TypeError('Object URL unavailable');
        const resp = B.__response(200, blobBytes.get(blob), blob.type, key, false,'OK','content-length:'+blob.size,false,false);
        return Promise.resolve(resp);
      }
      function send(bytes) {
        if (signal != null && signalState(signal).aborted) throw signalState(signal).reason;
        const pending = B.fetch(url, method === 'HEAD', signal != null, omit, direct, lines, method, bytes);
        if (signal == null) return pending;
        const clear = onAbort(signal, reason => B.abortFetch(pending,reason));
        pending.then(clear,clear);
        return pending;
      }
      const bytes = request.body ? takeMutable(request.body) : null;
      return bytes && typeof bytes.then === 'function' ? bytes.then(send) : send(bytes);
    } catch (e) { return Promise.reject(e); }
  }
  return {URL,URLSearchParams,TextEncoder,TextDecoder,DecompressionStream,Blob,Headers,Request,Response,fetch,
    makeBlob, take, takeMutable,
    isForm:x => loadedForms()?.isForm(x),
    copyBlob(blob) { return loadedForms()?.isFile(blob) ? forms().copyFile(blob) : makeBlob(blobBytes.get(blob),blob.type); }};
})
)JS"
