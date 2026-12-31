R"JS(
(function (g,Event,EventTarget,dispatch,eventState,brand,postTask,currentURL,network,loadedNetwork,DOMRect,DOMRectReadOnly) {
  'use strict';
  const ports = new WeakMap(), detached = new WeakSet();
  const errors = {Error,TypeError,RangeError,ReferenceError,SyntaxError,EvalError,URIError};
  const transferBuffer = Function.call.bind(ArrayBuffer.prototype.transfer);
  const isDetached = Function.call.bind(Object.getOwnPropertyDescriptor(ArrayBuffer.prototype,'detached').get);
  function invalid() { throw new DOMException('Value cannot be cloned','DataCloneError'); }
  function primitive(x) {
    if (typeof x === 'symbol' || typeof x === 'function') invalid();
    return x === null || typeof x !== 'object';
  }
  // Visited objects preserve cycles and aliases, including views sharing a
  // backing store. Hold off moving buffers and ports until every getter and
  // validation step has succeeded. Most messages need no transfer bookkeeping.
  function serialize(data,list,source,outputPorts,canPost) {
    if (list === undefined && primitive(data)) return data;
    const seen = new Map();
    let moves, late, fix;
    if (list !== undefined) {
      if (Object(list) !== list) throw new TypeError('Expected a transfer list');
      for (const item of list) {
        if (item === source || seen.has(item)) invalid();
        const buffer = brand(item) === 'ArrayBuffer';
        if (buffer ? isDetached(item) || item.immutable : !ports.has(item) || detached.has(item)) invalid();
        const slot = buffer ? {} : Object.create(MessagePort.prototype);
        seen.set(item,slot);
        (moves ||= []).push([item,slot,buffer]);
        if (buffer) (late ||= new Map()).set(slot,null);
        else outputPorts?.push(slot);
      }
    }
    function resolve(x) { return late?.get(x) ?? x; }
    function field(out,key,value,enumerable) {
      Object.defineProperty(out,key,{value,enumerable,configurable:true,writable:true});
      if (late?.has(value)) (fix ||= []).push(() => { out[key] = resolve(value); });
    }
    function copy(value) {
      if (primitive(value)) return value;
      if (seen.has(value)) return seen.get(value);
      const kind = brand(value);
      let out;
      switch (kind) {
        case 'Object': {
          if (value instanceof EventTarget || value instanceof Event || value instanceof MessageChannel) invalid();
          const web = loadedNetwork();
          if (web && value instanceof web.Blob) { out = web.copyBlob(value); break; }
          if (value instanceof DOMRectReadOnly) {
            out = (value instanceof DOMRect ? DOMRect : DOMRectReadOnly).fromRect(value);
            break;
          }
          if (web && (web.isForm(value) || value instanceof web.Response || value instanceof web.Request || value instanceof web.Headers || value instanceof web.URL ||
                      value instanceof web.URLSearchParams)) invalid();
          out = {};
          break;
        }
        case 'Array': out = new Array(value.length); break;
        case 'ArrayBuffer': {
          if (isDetached(value)) invalid();
          out = new ArrayBuffer(value.byteLength,value.resizable ? {maxByteLength:value.maxByteLength} : undefined);
          new Uint8Array(out).set(new Uint8Array(value));
          break;
        }
        case 'Map': out = new Map(); break;
        case 'Set': out = new Set(); break;
        case 'Date': out = new Date(Date.prototype.getTime.call(value)); break;
        case 'RegExp': out = new RegExp(value.source,value.flags); break;
        case 'Number': case 'String': case 'Boolean': case 'BigInt':
          out = Object(g[kind].prototype.valueOf.call(value)); break;
        case 'Error': {
          const name = value.name;
          const Ctor = Object.hasOwn(errors,name) ? errors[name] : Error;
          out = value instanceof DOMException ? new DOMException(value.message,name) : new Ctor(value.message);
          if (typeof value.stack === 'string') field(out,'stack',value.stack,false);
          break;
        }
        default: {
          if (!ArrayBuffer.isView(value)) invalid();
          const buffer = copy(value.buffer), offset = value.byteOffset;
          const length = kind === 'DataView' ? value.byteLength : value.length;
          const Ctor = g[kind];
          if (late?.has(buffer)) {
            out = {};
            late.set(out,null);
            (fix ||= []).push(() => late.set(out,new Ctor(resolve(buffer),offset,length)));
          } else out = new Ctor(buffer,offset,length);
        }
      }
      seen.set(value,out);
      if (kind === 'Map') {
        for (const [k,v] of Map.prototype.entries.call(value)) {
          const key = copy(k), item = copy(v);
          if (late) (fix ||= []).push(() => out.set(resolve(key),resolve(item)));
          else out.set(key,item);
        }
      } else if (kind === 'Set') {
        for (const v of Set.prototype.values.call(value)) {
          const item = copy(v);
          if (late) (fix ||= []).push(() => out.add(resolve(item)));
          else out.add(item);
        }
      } else if (kind === 'Error') {
        if (Object.hasOwn(value,'cause')) field(out,'cause',copy(value.cause),false);
      } else if (kind === 'Array' || kind === 'Object' && Object.getPrototypeOf(out) === Object.prototype) {
        for (const key of Object.keys(value)) if (Object.hasOwn(value,key)) field(out,key,copy(value[key]),true);
      }
      return out;
    }
    const result = copy(data);
    if (moves) {
      for (const [item,,buffer] of moves) if (buffer ? isDetached(item) : detached.has(item)) invalid();
      if (canPost) canPost();
      for (const [item,slot,buffer] of moves) {
        if (buffer) late.set(slot,transferBuffer(item));
        else {
          const endpoint = ports.get(item);
          detached.add(item);
          ports.delete(item);
          endpoint.owner = slot;
          endpoint.started = false;
          ports.set(slot,endpoint);
        }
      }
      if (fix) for (const apply of fix) apply();
    }
    return resolve(result);
  }
  function structuredClone(value, options) {
    if (!arguments.length) throw new TypeError('Missing value');
    return serialize(value,options?.transfer);
  }

  class MessageEvent extends Event {
    constructor(type, init) {
      if (!arguments.length) throw new TypeError('Expected event type');
      super(type,init);
      Object.assign(eventState.get(this),{data:init?.data ?? null,origin:String(init?.origin ?? ''),
        lastEventId:String(init?.lastEventId ?? ''),source:init?.source ?? null,ports:Object.freeze(Array.from(init?.ports ?? []))});
    }
    get [Symbol.toStringTag]() { return 'MessageEvent'; }
    get data() { return eventState.get(this).data; }
    get origin() { return eventState.get(this).origin; }
    get lastEventId() { return eventState.get(this).lastEventId; }
    get source() { return eventState.get(this).source; }
    get ports() { return eventState.get(this).ports; }
    initMessageEvent(type,bubbles,cancelable,data = null,origin = '',lastEventId = '',source = null,ports = []) {
      const s = eventState.get(this);
      if (s.path) return;
      this.initEvent(type,bubbles,cancelable);
      Object.assign(s,{data,origin:String(origin),lastEventId:String(lastEventId),source,ports:Object.freeze(Array.from(ports))});
    }
  }
  function message(data,transfer,source,canPost) {
    const ports = [];
    const value = serialize(data,transfer,source,ports,canPost);
    const event = new MessageEvent('message',{ports});
    eventState.get(event).data = value;
    return event;
  }
  // One reusable callback per endpoint. A port transferred before delivery
  // keeps its pending messages, but its new owner must start the port again.
  function endpoint() {
    const owner = Object.create(MessagePort.prototype);
    const end = {owner,peer:null,started:false,queue:[],scheduled:0,deliver() {
      --end.scheduled;
      if (end.started && end.queue.length) dispatch(end.owner,end.queue.shift());
    }};
    ports.set(owner,end);
    return end;
  }
  function schedule(end) {
    while (end.started && end.scheduled < end.queue.length) {
      postTask(end.deliver);
      ++end.scheduled;
    }
  }
  function requireTasks(count = 1) {
    if (count > postTask()) throw new RangeError('Too many queued tasks');
  }
  function capacity(end) {
    if (end.queue.length >= 256) throw new RangeError('Too many messages');
    if (end.started) requireTasks(end.queue.length + 1 - end.scheduled);
  }
  class MessagePort extends EventTarget {
    constructor() { throw new TypeError('Illegal constructor'); }
    get [Symbol.toStringTag]() { return 'MessagePort'; }
    start() {
      const end = ports.get(this);
      if (end && !end.started) {
        if (end.queue.length > end.scheduled) requireTasks(end.queue.length - end.scheduled);
        end.started = true;
        schedule(end);
      }
    }
    close() {
      const end = ports.get(this);
      if (!end) return;
      if (end.peer) end.peer.peer = null;
      end.peer = null;
      end.queue.length = 0;
      end.started = false;
    }
    postMessage(data, options) {
      if (!arguments.length) throw new TypeError('Missing message');
      const end = ports.get(this), receiver = end?.peer;
      if (receiver?.queue.length >= 256) throw new RangeError('Too many messages');
      const transfer = options?.[Symbol.iterator] ? options : options?.transfer;
      const event = message(data,transfer,this,receiver && transfer != null ? () => capacity(receiver) : null);
      if (!receiver || end.peer !== receiver || event.ports.includes(receiver.owner)) return;
      if (receiver.queue.length >= 256) throw new RangeError('Too many messages');
      receiver.queue.push(event);
      try { schedule(receiver); } catch (e) { receiver.queue.pop(); throw e; }
    }
  }
  for (const type of ['message','messageerror']) Object.defineProperty(MessagePort.prototype,'on'+type,{
    enumerable:true,configurable:true,
    get() { return this._inline?.[type] ?? null; },
    set(fn) {
      (this._inline ||= Object.create(null))[type] = typeof fn === 'function' ? fn : null;
      if (type === 'message' && this._inline[type]) this.start();
    }
  });
  class MessageChannel {
    #first; #second;
    constructor() {
      const a = endpoint(), b = endpoint();
      a.peer = b; b.peer = a;
      this.#first = a.owner; this.#second = b.owner;
    }
    get port1() { return this.#first; }
    get port2() { return this.#second; }
    get [Symbol.toStringTag]() { return 'MessageChannel'; }
  }
  function postMessage(data,target = '/',transfer) {
    if (!arguments.length) throw new TypeError('Missing message');
    if (target !== null && typeof target === 'object') {
      transfer = target.transfer;
      target = target.targetOrigin ?? '/';
    }
    const origin = currentURL().origin;
    target = String(target);
    if (target !== '*' && target !== '/') {
      const url = network().URL.parse(target);
      if (!url) throw new DOMException('Invalid target origin','SyntaxError');
      target = url.origin;
    }
    const deliver = target === '*' || target === '/' || target !== 'null' && target === origin;
    const event = message(data,transfer,undefined,deliver ? requireTasks : null);
    if (!deliver) return;
    Object.assign(eventState.get(event),{source:g,origin});
    postTask(() => dispatch(g,event));
  }
  return {MessageEvent,MessageChannel,MessagePort,structuredClone,postMessage};
})
)JS"
