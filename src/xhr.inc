R"JS(
(function (B,web,baseURL,Event,EventTarget,dispatch,AbortController,postTask) {
  'use strict';
  class ProgressEvent extends Event {
    #loaded; #total; #known;
    constructor(type,init) {
      if (!arguments.length) throw new TypeError('Expected event type');
      super(type,init);
      this.#loaded = Number(init?.loaded ?? 0);
      this.#total = Number(init?.total ?? 0);
      this.#known = !!init?.lengthComputable;
    }
    get loaded() { return this.#loaded; }
    get total() { return this.#total; }
    get lengthComputable() { return this.#known; }
    get [Symbol.toStringTag]() { return 'ProgressEvent'; }
  }
  class XMLHttpRequestEventTarget extends EventTarget {
    get [Symbol.toStringTag]() { return 'XMLHttpRequestEventTarget'; }
  }
  class XMLHttpRequestUpload extends XMLHttpRequestEventTarget {
    get [Symbol.toStringTag]() { return 'XMLHttpRequestUpload'; }
  }
  function handler(proto,type) {
    Object.defineProperty(proto,'on'+type,{configurable:true,enumerable:true,
      get() { return this._inline?.[type] ?? null; },
      set(fn) { (this._inline ||= Object.create(null))[type] = typeof fn === 'function' ? fn : null; }});
  }
  for (const type of ['loadstart','progress','abort','error','load','timeout','loadend'])
    handler(XMLHttpRequestEventTarget.prototype,type);
  function invalid() { throw new DOMException('Invalid request state','InvalidStateError'); }
  class XMLHttpRequest extends XMLHttpRequestEventTarget {
    #state = 0; #type = ''; #timeout = 0; #credentials = false; #upload;
    #method; #url; #mime; #headers; #reply; #value; #active; #generation = 0;
    get [Symbol.toStringTag]() { return 'XMLHttpRequest'; }
    get upload() { return this.#upload ||= new XMLHttpRequestUpload(); }
    get readyState() { return this.#state; }
    get responseURL() { return this.#reply?.url.split('#')[0] ?? ''; }
    get status() { return this.#reply?.status ?? 0; }
    get statusText() { return this.#reply?.statusText ?? ''; }
    get responseType() { return this.#type; }
    set responseType(type) {
      type = String(type);
      if (this.#state >= 3) invalid();
      if (['','text','json','blob','arraybuffer','document'].includes(type)) this.#type = type;
    }
    get responseText() {
      if (this.#type && this.#type !== 'text') invalid();
      return this.#value ?? '';
    }
    get response() {
      if (!this.#type || this.#type === 'text') return this.responseText;
      return this.#state === 4 ? this.#value ?? null : null;
    }
    get responseXML() {
      if (this.#type && this.#type !== 'document') invalid();
      return null;
    }
    get withCredentials() { return this.#credentials; }
    set withCredentials(v) {
      if (this.#state > 1 || this.#active) invalid();
      this.#credentials = !!v;
    }
    get timeout() { return this.#timeout; }
    set timeout(ms) {
      this.#timeout = Number(ms) >>> 0;
      if (this.#active) this.#arm(this.#active);
    }
    #arm(op) {
      if (op.timer) B.timerClear(op.timer);
      op.timer = 0;
      if (!this.#timeout) return;
      const left = () => Math.ceil(op.start + this.#timeout - performance.now());
      const check = () => {
        if (this.#active !== op) return;
        if (left() > 0) op.timer = B.timerAdd(left(),false,check);
        else this.#fail(op,'timeout');
      };
      op.timer = B.timerAdd(left(),false,check);
    }
    #change(state) {
      if (state === this.#state) return;
      this.#state = state;
      dispatch(this,new Event('readystatechange'));
    }
    #stop(cancel) {
      const op = this.#active;
      this.#active = null;
      if (op?.timer) B.timerClear(op.timer);
      if (cancel) op?.controller.abort();
    }
    #fail(op,type) {
      if (this.#active !== op) return;
      this.#stop(true);
      this.#reply = this.#value = null;
      this.#change(4);
      if (this.#generation === op.id) dispatch(this,new ProgressEvent(type));
      if (this.#generation === op.id) dispatch(this,new ProgressEvent('loadend'));
    }
    abort() {
      if (this.#active) this.#fail(this.#active,'abort');
      if (this.#state === 4) {
        ++this.#generation;
        this.#state = 0;
        this.#reply = this.#value = null;
      }
    }
    open(method,url,async = true,user,password) {
      if (arguments.length < 2) throw new TypeError('Expected a method and URL');
      method = String(method).toUpperCase();
      if (!/^[!#$%&'*+.^_|~\x60A-Z\d-]+$/.test(method)) throw new DOMException('Invalid method','SyntaxError');
      if (['CONNECT','TRACE','TRACK'].includes(method)) throw new DOMException('Invalid method','SecurityError');
      if (!async || user != null || password != null) throw new DOMException('Unsupported request','InvalidAccessError');
      try { url = new web.URL(url,baseURL()).href; }
      catch { throw new DOMException('Invalid URL','SyntaxError'); }
      ++this.#generation;
      this.#stop(true);
      this.#url = url;
      this.#method = method;
      this.#headers = this.#reply = this.#mime = this.#value = null;
      this.#change(1);
    }
    setRequestHeader(name,value) {
      if (arguments.length < 2) throw new TypeError('Expected a name and value');
      if (this.#state !== 1 || this.#active) invalid();
      try { (this.#headers ||= new web.Headers()).append(name,value); }
      catch { throw new DOMException('Invalid header','SyntaxError'); }
    }
    getResponseHeader(name) {
      if (!arguments.length) throw new TypeError('Expected header name');
      try { return this.#reply?.headers.get(name) ?? null; } catch { return null; }
    }
    getAllResponseHeaders() {
      let result = '';
      if (this.#reply) for (const [k,v] of this.#reply.headers) result += k+': '+v+'\r\n';
      return result;
    }
    overrideMimeType(type) {
      if (this.#state >= 3) invalid();
      this.#mime = String(type);
    }
    send(body = null) {
      if (this.#state !== 1 || this.#active) invalid();
      const op = {id:++this.#generation,controller:new AbortController(),start:performance.now()};
      this.#arm(op);
      this.#active = op;
      dispatch(this,new ProgressEvent('loadstart'));
      if (this.#active !== op) return;
      // Use the same transport, cancellation token and policy as fetch().
      web.fetch(this.#url,{method:this.#method,headers:this.#headers,signal:op.controller.signal,
        body:this.#method === 'GET' || this.#method === 'HEAD' ? null : body})
        .then(reply => this.#queue(op,reply),() => this.#queue(op,null));
    }
    #queue(op,reply) {
      if (this.#active !== op) return;
      try { postTask(() => this.#finish(op,reply)); }
      catch { this.#fail(op,'error'); }
    }
    #finish(op,reply) {
      if (this.#active !== op) return;
      if (!reply) return this.#fail(op,'error');
      this.#reply = reply;
      this.#change(2);
      if (this.#active !== op) return;
      // The host delivers one bounded chunk. Consume it once and retain only
      // the requested representation. Blob URLs may share immutable bytes.
      const bytes = this.#type === 'arraybuffer' ? web.takeMutable(reply.body) : web.take(reply.body);
      const length = bytes.length;
      const progress = {loaded:length,total:length,lengthComputable:length > 0};
      if (this.#type === 'arraybuffer') this.#value = bytes.buffer;
      else if (this.#type === 'blob') this.#value = web.makeBlob(bytes,this.#mime ?? this.getResponseHeader('content-type') ?? '');
      else if (this.#type === 'json') {
        try { this.#value = JSON.parse(B.decode(bytes)); } catch { this.#value = null; }
      } else if (this.#type !== 'document') this.#value = B.decode(bytes);
      if (length) {
        this.#change(3);
        if (this.#active !== op) return;
      }
      dispatch(this,new ProgressEvent('progress',progress));
      if (this.#active !== op) return;
      this.#stop(false);
      this.#change(4);
      if (this.#generation === op.id) dispatch(this,new ProgressEvent('load',progress));
      if (this.#generation === op.id) dispatch(this,new ProgressEvent('loadend',progress));
    }
  }
  handler(XMLHttpRequest.prototype,'readystatechange');
  for (const [key,value] of Object.entries({UNSENT:0,OPENED:1,HEADERS_RECEIVED:2,LOADING:3,DONE:4})) {
    Object.defineProperty(XMLHttpRequest,key,{value,enumerable:true});
    Object.defineProperty(XMLHttpRequest.prototype,key,{value,enumerable:true});
  }
  return {XMLHttpRequest,XMLHttpRequestEventTarget,XMLHttpRequestUpload,ProgressEvent};
})
)JS"
