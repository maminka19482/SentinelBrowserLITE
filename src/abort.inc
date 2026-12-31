R"JS(
// Internal abort steps run even if an abort event listener stops propagation.
const abortStates = new WeakMap();
function signalState(signal) {
  const state = abortStates.get(signal);
  if (!state) throw new TypeError('Expected an AbortSignal');
  return state;
}
function onAbort(signal, fn) {
  const s = signalState(signal), steps = s.steps ||= new Set();
  steps.add(fn);
  if (s.link) s.link.keep = signal;
  return () => {
    steps.delete(fn);
    if (s.link) retainDependent(signal);
  };
}
// Unobserved clones must not be retained by a long-lived controller. Each
// root stores one weak link per dependent, with a strong reference only for
// the duration of an abort listener or an outstanding abort algorithm.
function retainDependent(signal) {
  const s = abortStates.get(signal);
  if (s?.link) s.link.keep = s.steps?.size || signal._inline?.abort || listeners.get(signal)?.abort?.length ? signal : null;
}
function linkDependent(list,link) {
  if (list.size >= (list.sweep || 32)) {
    for (const item of list) if (!item.deref()) list.delete(item);
    list.sweep = Math.max(32,2*list.size);
  }
  list.add(link);
}
function newSignal() {
  const signal = Object.create(AbortSignal.prototype);
  abortStates.set(signal, {aborted:false,reason:undefined,steps:null});
  return signal;
}
function abortSteps(signal,s) {
  if (s.steps) {
    for (const action of s.steps) action(s.reason);
    s.steps.clear();
    s.steps = null;
  }
  dispatch(signal,new Event('abort'));
}
function abortSignal(signal, reason) {
  const s = signalState(signal);
  if (s.aborted) return;
  s.aborted = true;
  s.reason = reason === undefined ? new DOMException('The operation was aborted','AbortError') : reason;
  // Commit every reason before a source listener can abort another root.
  let pending;
  if (s.dependents) {
    for (const link of s.dependents) {
      const child = link.deref();
      if (!child) continue;
      const state = signalState(child);
      state.aborted = true;
      state.reason = s.reason;
      for (const root of state.sources) root.deref()?.delete(link);
      state.sources = state.link = link.keep = null;
      (pending ||= []).push(child);
    }
    s.dependents = null;
  }
  abortSteps(signal,s);
  if (pending) for (const child of pending) abortSteps(child,signalState(child));
}
class AbortController {
  #signal = newSignal();
  get signal() { return this.#signal; }
  abort(reason) { abortSignal(this.#signal,reason); }
  get [Symbol.toStringTag]() { return 'AbortController'; }
}
class AbortSignal extends EventTarget {
  constructor() { throw new TypeError('Illegal constructor'); }
  get [Symbol.toStringTag]() { return 'AbortSignal'; }
  get aborted() { return signalState(this).aborted; }
  get reason() { return signalState(this).reason; }
  get onabort() { return this._inline?.abort ?? null; }
  set onabort(fn) {
    this._inline = {abort:typeof fn === 'function' ? fn : null};
    retainDependent(this);
  }
  throwIfAborted() { const s = signalState(this); if (s.aborted) throw s.reason; }
  static abort(reason) {
    const signal = newSignal();
    abortSignal(signal,reason);
    return signal;
  }
  static timeout(ms) {
    ms = Math.trunc(+ms);
    if (!Number.isSafeInteger(ms) || ms < 0) throw new TypeError('Invalid timeout');
    const signal = newSignal(), end = performance.now() + ms;
    function check() {
      const left = Math.ceil(end - performance.now());
      if (left > 0) B.timerAdd(left,false,check);
      else abortSignal(signal,new DOMException('The operation timed out','TimeoutError'));
    }
    B.timerAdd(ms,false,check);
    return signal;
  }
  static any(signals) {
    if (signals == null || typeof signals[Symbol.iterator] !== 'function') throw new TypeError('Expected signals');
    const inputs = Array.from(signals,signalState);
    for (const input of inputs) if (input.aborted) return AbortSignal.abort(input.reason);
    // Flatten nested any() calls. Aborting a chain requires one traversal
    // regardless of how many times an intermediate Request was cloned.
    const sources = new Set();
    for (const input of inputs) {
      if (input.sources) {
        for (const ref of input.sources) if (ref.deref()) sources.add(ref);
      } else {
        const list = input.dependents ||= new Set();
        sources.add(list.ref ||= new WeakRef(list));
      }
    }
    const result = newSignal(), state = signalState(result);
    state.sources = sources;
    if (sources.size) {
      state.link = new WeakRef(result);
      for (const ref of sources) {
        const list = ref.deref();
        if (list) linkDependent(list,state.link);
      }
    }
    return result;
  }
}
Object.assign(g,{AbortController,AbortSignal});
)JS"
