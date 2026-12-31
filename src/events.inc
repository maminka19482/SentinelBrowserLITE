R"JS(
// Only targets with listeners need a table. Page scripts own the global namespace.
const listeners = new WeakMap(), eventState = new WeakMap();
class EventTarget {
  addEventListener(type, fn, options) { addListener(this, String(type), fn, options); }
  removeEventListener(type, fn, options) { removeListener(this, String(type), fn, captureFlag(options)); }
  dispatchEvent(event) { return !dispatch(this, event).defaultPrevented; }
}
function Ev(type, init) {
  const data = {type:String(type), bubbles:init?.bubbles !== false, cancelable:init?.cancelable !== false,
    composed:!!init?.composed, timeStamp:performance.now(), canceled:false, target:null, current:null,
    phase:0, stopped:false, immediate:false, passive:false, path:null};
  eventState.set(this, data);
  if (init) for (const key in init) if (!(key in data) && Object.hasOwn(init,key)) this[key] = init[key];
}
function Event(type, init) {
  if (!new.target || !arguments.length) throw new TypeError('Expected new Event(type)');
  Ev.call(this, type, {bubbles:!!init?.bubbles, cancelable:!!init?.cancelable, composed:!!init?.composed});
}
Event.prototype = Ev.prototype;
Event.prototype.constructor = Event;
for (const key of ['type','target','bubbles','cancelable','composed','timeStamp'])
  Object.defineProperty(Event.prototype,key,{get() { return eventState.get(this)[key]; }, enumerable:true, configurable:true});
Object.defineProperties(Event.prototype, {
  currentTarget:{get() { return eventState.get(this).current; }},
  eventPhase:{get() { return eventState.get(this).phase; }},
  defaultPrevented:{get() { return eventState.get(this).canceled; }},
  isTrusted:{value:false},
  srcElement:{get() { return this.target; }},
  cancelBubble:{get() { return eventState.get(this).stopped; }, set(v) { if (v) this.stopPropagation(); }},
  returnValue:{get() { return !this.defaultPrevented; }, set(v) { if (!v) this.preventDefault(); }},
  [Symbol.toStringTag]:{value:'Event', configurable:true}
});
for (const [key,value] of Object.entries({NONE:0, CAPTURING_PHASE:1, AT_TARGET:2, BUBBLING_PHASE:3})) {
  Object.defineProperty(Event,key,{value, enumerable:true});
  Object.defineProperty(Event.prototype,key,{value, enumerable:true});
}
Event.prototype.preventDefault = function () {
  const s = eventState.get(this);
  if (s.cancelable && !s.passive) s.canceled = true;
};
Event.prototype.stopPropagation = function () { eventState.get(this).stopped = true; };
Event.prototype.stopImmediatePropagation = function () {
  const s = eventState.get(this);
  s.stopped = s.immediate = true;
};
Event.prototype.composedPath = function () { return eventState.get(this).path?.slice() || []; };
Event.prototype.initEvent = function (type, bubbles = false, cancelable = false) {
  const s = eventState.get(this);
  if (s.path) return;
  s.type = String(type); s.bubbles = !!bubbles; s.cancelable = !!cancelable;
  s.target = null;
  s.uninitialized = s.canceled = s.stopped = s.immediate = false;
};
class SubmitEvent extends Event {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type,init);
    const button = init?.submitter ?? null;
    if (button !== null && !(button instanceof HTMLElement)) throw new TypeError('Expected an HTML element');
    eventState.get(this).submitter = button;
  }
  get submitter() { return eventState.get(this).submitter; }
  get [Symbol.toStringTag]() { return 'SubmitEvent'; }
}
class CustomEvent extends Event {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type,init);
    eventState.get(this).detail = init?.detail ?? null;
  }
  get detail() { return eventState.get(this).detail; }
  get [Symbol.toStringTag]() { return 'CustomEvent'; }
  initCustomEvent(type,bubbles,cancelable,detail = null) {
    const s = eventState.get(this);
    if (s.path) return;
    this.initEvent(type,bubbles,cancelable);
    s.detail = detail;
  }
}
// Use the same private state for the base event and its interface fields.
// Constructors read only the members of their own initialization dictionary.
function eventFields(cls, fields, constants) {
  const proto = cls.prototype;
  Object.defineProperty(proto,Symbol.toStringTag,{value:cls.name,configurable:true});
  for (const name of fields.split(' ')) Object.defineProperty(proto,name,{
    get() { return eventState.get(this)[name]; }, enumerable:true, configurable:true
  });
  if (constants) for (const [name,value] of Object.entries(constants)) {
    Object.defineProperty(cls,name,{value,enumerable:true});
    Object.defineProperty(proto,name,{value,enumerable:true});
  }
}
class UIEvent extends Event {
  constructor(type, init) {
    if (!arguments.length) throw new TypeError('Expected event type');
    super(type,init);
    const s = eventState.get(this);
    s.view = init?.view ?? null;
    s.detail = init?.detail | 0;
    s.which = 0;
  }
  initUIEvent(type, bubbles, cancelable, view = null, detail = 0) {
    const s = eventState.get(this);
    if (s.path) return;
    this.initEvent(type,bubbles,cancelable);
    s.view = view; s.detail = detail | 0;
  }
}
eventFields(UIEvent,'detail view which');
class FocusEvent extends UIEvent {
  constructor(...args) { super(...args); eventState.get(this).relatedTarget = args[1]?.relatedTarget ?? null; }
}
eventFields(FocusEvent,'relatedTarget');
function initModifiers(s,init) {
  s.ctrlKey = !!init?.ctrlKey; s.metaKey = !!init?.metaKey;
  s.shiftKey = !!init?.shiftKey; s.altKey = !!init?.altKey;
  for (const key of ['AltGraph','CapsLock','Fn','FnLock','Hyper','NumLock','ScrollLock','Super','Symbol','SymbolLock'])
    if (init?.['modifier'+key]) (s.modifiers ||= new Set()).add(key);
}
function getModifierState(key) {
  const s = eventState.get(this);
  switch (String(key)) {
    case 'Control': return s.ctrlKey;
    case 'Shift': return s.shiftKey;
    case 'Meta': return s.metaKey;
    case 'Alt': return s.altKey;
    default: return !!s.modifiers?.has(String(key));
  }
}
function modifierFields(cls, fields, constants) {
  eventFields(cls,fields+' ctrlKey shiftKey metaKey altKey',constants);
  Object.defineProperty(cls.prototype,'getModifierState',{value:getModifierState,writable:true,configurable:true});
}
class KeyboardEvent extends UIEvent {
  constructor(...args) {
    super(...args);
    const init = args[1], s = eventState.get(this);
    initModifiers(s,init);
    s.key = String(init?.key ?? ''); s.code = String(init?.code ?? '');
    s.location = init?.location >>> 0; s.repeat = !!init?.repeat; s.isComposing = !!init?.isComposing;
    s.keyCode = init?.keyCode >>> 0; s.charCode = init?.charCode >>> 0;
    s.which = (init?.which ?? s.keyCode) >>> 0;
  }
}
modifierFields(KeyboardEvent,'key code location repeat isComposing keyCode charCode',{
  DOM_KEY_LOCATION_STANDARD:0,DOM_KEY_LOCATION_LEFT:1,DOM_KEY_LOCATION_RIGHT:2,DOM_KEY_LOCATION_NUMPAD:3
});
class InputEvent extends UIEvent {
  constructor(...args) {
    super(...args);
    const init = args[1], s = eventState.get(this), data = init?.data;
    s.data = data == null ? null : String(data);
    s.inputType = String(init?.inputType ?? ''); s.isComposing = !!init?.isComposing;
    s.dataTransfer = init?.dataTransfer ?? null;
    if (init?.targetRanges) s.ranges = Array.from(init.targetRanges);
  }
  getTargetRanges() { return eventState.get(this).ranges?.slice() ?? []; }
}
eventFields(InputEvent,'data inputType isComposing dataTransfer');
class TouchEvent extends UIEvent {
  constructor(...args) {
    super(...args);
    const init = args[1], s = eventState.get(this);
    initModifiers(s,init);
    for (const k of ['touches','changedTouches','targetTouches']) {
      const list = Array.from(init?.[k] ?? []);
      Object.defineProperty(list,'item',{value:touchItem});
      s[k] = Object.freeze(list);
    }
  }
}
function touchItem(i) { return this[i >>> 0] ?? null; }
modifierFields(TouchEvent,'touches changedTouches targetTouches');
class PromiseRejectionEvent extends Event {
  constructor(type, init) {
    super(type,init);
    const s = eventState.get(this);
    const promise = init?.promise;
    if (Object(promise) !== promise) throw new TypeError('Expected promise');
    s.promise = promise;
    s.reason = init.reason;
  }
}
eventFields(PromiseRejectionEvent,'promise reason');
// Only rejected promises still reachable from the page need a later handled event.
const unhandled = new WeakSet();
B.promiseRejection = function (promise, reason, handled) {
  if (handled && !unhandled.delete(promise)) return;
  if (!handled) unhandled.add(promise);
  const type = handled ? 'rejectionhandled' : 'unhandledrejection';
  dispatch(win,new PromiseRejectionEvent(type,{promise,reason,cancelable:!handled}));
};
function createEvent(name) {
  let ev;
  switch (String(name).toLowerCase()) {
    case 'event': case 'events': case 'htmlevents': ev = new Event(''); break;
    case 'customevent': ev = new CustomEvent(''); break;
    case 'messageevent': ev = new (messaging().MessageEvent)(''); break;
    case 'uievent': case 'uievents': ev = new UIEvent(''); break;
    case 'keyboardevent': case 'keyevents': ev = new KeyboardEvent(''); break;
    case 'focusevent': ev = new FocusEvent(''); break;
    case 'touchevent': ev = new TouchEvent(''); break;
    case 'mouseevent': case 'mouseevents': ev = new MouseEvent(''); break;
    default: throw new DOMException('Unsupported event interface','NotSupportedError');
  }
  eventState.get(ev).uninitialized = true;
  return ev;
}
var windowInline;
function captureFlag(opts) { return typeof opts === 'boolean' ? opts : !!opts?.capture; }
function addListener(obj, type, fn, opts) {
  const capture = captureFlag(opts), once = !!opts?.once, passive = !!opts?.passive, signal = opts?.signal;
  if (signal !== undefined && signalState(signal).aborted || fn == null) return;
  if (Object(fn) !== fn) throw new TypeError('Invalid event listener');
  let map = listeners.get(obj);
  if (!map) listeners.set(obj, map = Object.create(null));
  const list = map[type] ||= [];
  for (const item of list) if (item.fn === fn && item.capture === capture) return;
  const item = {fn,capture,once,passive,removed:false};
  if (signal) item.cleanup = onAbort(signal, () => removeListener(obj,type,fn,capture));
  list.push(item);
  if (type === 'abort') retainDependent(obj);
}
function removeListener(obj,type,fn,capture) {
  const map = listeners.get(obj), list = map?.[type];
  if (!list) return;
  for (let i = 0; i < list.length; ++i) {
    const item = list[i];
    if (item.fn !== fn || item.capture !== capture) continue;
    item.removed = true;
    item.cleanup?.();
    list.splice(i,1);
    if (!list.length) delete map[type];
    if (type === 'abort') retainDependent(obj);
    if (type === 'change' && obj instanceof MediaQueryList) trackMedia(obj);
    return;
  }
}
function invoke(obj, ev, s, capture) {
  s.current = obj;
  const list = listeners.get(obj)?.[s.type];
  if (list) {
    const copy = list.length === 1 ? list : list.slice();
    const count = copy.length;
    for (let i = 0; i < count; ++i) {
      const h = copy[i];
      if (h.removed || h.capture !== capture) continue;
      if (h.once) removeListener(obj,s.type,h.fn,capture);
      s.passive = h.passive;
      try {
        if (typeof h.fn === 'function') h.fn.call(obj,ev);
        else h.fn.handleEvent(ev);
      } catch (e) { reportError(e); }
      s.passive = false;
      if (s.immediate) return;
    }
  }
  if (capture || ev._skipInline) return;
  const inline = obj === win ? win['on' + s.type] : obj._inline?.[s.type];
  if (typeof inline === 'function') {
    try { if (inline.call(obj,ev) === false) ev.preventDefault(); } catch (e) { reportError(e); }
  }
}
function dispatch(target, ev) {
  if (!target) return ev;
  const s = eventState.get(ev);
  if (!s) throw new TypeError('Expected an Event');
  if (s.path || s.uninitialized) throw new DOMException('Event is not ready for dispatch','InvalidStateError');
  const path = [target];
  if (target instanceof Node) {
    for (let n = target._parent; n; n = n._parent) path.push(n);
    if (path[path.length-1] === doc && s.type !== 'load') path.push(win);
  }
  s.path = path;
  s.target = target;
  try {
    for (let i = path.length - 1; i >= 0 && !s.stopped; --i) {
      s.phase = i ? 1 : 2;
      invoke(path[i],ev,s,true);
    }
    const count = s.bubbles ? path.length : 1;
    for (let i = 0; i < count && !s.stopped; ++i) {
      s.phase = i ? 3 : 2;
      invoke(path[i],ev,s,false);
    }
  } finally {
    s.phase = 0;
    s.path = s.current = null;
    s.stopped = s.immediate = s.passive = false;
  }
  if (s.type === 'click' && !s.canceled && target instanceof Node) activateSummary(target);
  return ev;
}
Object.assign(g,{EventTarget,Event,CustomEvent,SubmitEvent,UIEvent,KeyboardEvent,InputEvent,FocusEvent,TouchEvent,
  PromiseRejectionEvent});
)JS"
