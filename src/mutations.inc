R"JS(
// Registrations live on the observed nodes. An observer keeps only weak links
// back to those nodes, plus the records awaiting its next microtask.
const watches = new WeakMap(), observerState = new WeakMap();
let watchCount = 0, notifyPending = false, pendingObservers = new Set();
class MutationRecord {
  constructor() { throw new TypeError('Illegal constructor'); }
  get [Symbol.toStringTag]() { return 'MutationRecord'; }
}
const noNodes = nodeSnapshot([]);
function scheduleObserver(observer) {
  pendingObservers.add(observer);
  if (!notifyPending) {
    notifyPending = true;
    B.microtask(notifyObservers);
  }
}
function clearTransient(reg) {
  if (reg.detached) {
    for (const node of reg.detached) watches.get(node)?.delete(reg);
    reg.detached = null;
  }
}
function takeMutations(state) {
  const result = state.records;
  state.records = [];
  return result;
}
function notifyObservers() {
  const batch = pendingObservers;
  pendingObservers = new Set();
  notifyPending = false;
  for (const observer of batch) {
    const state = observerState.get(observer);
    for (const reg of state.targets) clearTransient(reg);
    if (!state.records.length) continue;
    const records = takeMutations(state);
    try { state.callback.call(observer,records,observer); } catch (e) { reportError(e); }
  }
}
class MutationObserver {
  constructor(callback) {
    if (typeof callback !== 'function') throw new TypeError('Expected a callback');
    observerState.set(this,{callback,records:[],targets:new Set()});
  }
  get [Symbol.toStringTag]() { return 'MutationObserver'; }
  observe(target, options) {
    if (!(target instanceof Node) || !options) throw new TypeError('Expected a node and observation options');
    const filter = options.attributeFilter, prior = options.attributeOldValue, text = options.characterDataOldValue;
    const attributes = options.attributes, characterData = options.characterData;
    const opts = {subtree:!!options.subtree, childList:!!options.childList,
      attributes:attributes === undefined ? prior !== undefined || filter !== undefined : !!attributes,
      characterData:characterData === undefined ? text !== undefined : !!characterData,
      attributeOldValue:!!prior, characterDataOldValue:!!text};
    if ((!opts.childList && !opts.attributes && !opts.characterData) || (!opts.attributes && (prior || filter !== undefined)) ||
        (!opts.characterData && text)) throw new TypeError('Invalid mutation options');
    if (filter !== undefined) {
      if (Object(filter) !== filter || typeof filter[Symbol.iterator] !== 'function') throw new TypeError('Expected an attribute list');
      opts.filter = new Set(Array.from(filter,String));
    }
    const state = observerState.get(this);
    let list = watches.get(target);
    if (!list) watches.set(target,list = new Set());
    for (const reg of list) if (reg.observer === this && reg.target.deref() === target) {
      clearTransient(reg);
      reg.opts = opts;
      return;
    }
    const reg = {observer:this, target:new WeakRef(target), opts};
    // Weak targets can disappear between calls. Periodic geometric sweeps
    // keep one observer of short-lived nodes bounded without rescanning all
    // live registrations on every observe().
    if (state.targets.size >= (state.sweep || 32)) {
      for (const old of state.targets) if (!old.detached && !old.target.deref()) {
        state.targets.delete(old);
        --watchCount;
      }
      state.sweep = Math.max(32,state.targets.size*2);
    }
    state.targets.add(reg);
    list.add(reg);
    ++watchCount;
  }
  disconnect() {
    const state = observerState.get(this);
    for (const reg of state.targets) {
      clearTransient(reg);
      watches.get(reg.target.deref())?.delete(reg);
      --watchCount;
    }
    state.targets.clear();
    state.sweep = 32;
    state.records = [];
    pendingObservers.delete(this);
  }
  takeRecords() { return takeMutations(observerState.get(this)); }
}
// Merge overlapping registrations per observer. A detached subtree stays
// observable through the removal checkpoint, even for attribute-only watches.
function interested(target, type, name, removing, namespace = null) {
  let result;
  for (let n = target; n; n = n._parent) {
    const list = watches.get(n);
    if (!list) continue;
    for (const reg of list) {
      const {opts,observer} = reg;
      if (n !== target && !opts.subtree) continue;
      if (removing && opts.subtree) for (const child of removing) {
        if (typeof child === 'string' || reg.target.deref() === child) continue;
        let here = watches.get(child);
        if (!here) watches.set(child,here = new Set());
        here.add(reg);
        (reg.detached ||= new Set()).add(child);
        scheduleObserver(observer);
      }
      if (!opts[type] || (type === 'attributes' && opts.filter && (namespace !== null || !opts.filter.has(name)))) continue;
      const old = type === 'attributes' ? opts.attributeOldValue : opts.characterDataOldValue;
      (result ||= new Map()).set(observer,old || result.get(observer));
    }
  }
  return result;
}
function recordMutation(target, type, matched, name = null, old = null, added = noNodes, removed = noNodes,
                        previousSibling = null, nextSibling = null, attributeNamespace = null) {
  for (const [observer,prior] of matched) {
    const record = Object.assign(Object.create(MutationRecord.prototype),{type,target,addedNodes:added,removedNodes:removed,
      previousSibling,nextSibling,attributeName:name,attributeNamespace,oldValue:prior ? old : null});
    observerState.get(observer).records.push(Object.freeze(record));
    scheduleObserver(observer);
  }
}
function changedValue(target, type, name, old, namespace = null) {
  const matched = interested(target,type,name,null,namespace);
  if (matched) recordMutation(target,type,matched,name,old === true ? '' : old,noNodes,noNodes,null,null,namespace);
}
function changedChildren(node, matched, added, removed, previous, next) {
  if (!added?.length && !removed?.length) return;
  recordMutation(node,'childList',matched,null,null,added?.length ? nodeSnapshot(added) : noNodes,
    removed?.length ? nodeSnapshot(removed) : noNodes,previous,next);
}
function inserted(parent, added, matched) {
  if (!added.length) return;
  const index = childIndex(added[0]);
  changedChildren(parent,matched,added,null,index > 0 ? childAt(parent,index-1) : null,childAt(parent,index+added.length));
}
Object.assign(g,{MutationObserver,MutationRecord});
)JS"
