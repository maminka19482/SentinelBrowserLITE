R"JS(
// Autonomous HTML elements share the page's heap, deadline and job budget.
// Keep definitions per realm. Weak keys let detached components be collected.
const definitions = new Map(), constructors = new Map(), pendingNames = new Map();
const customState = new WeakMap();
let defining = false;

function customName(name) {
  if (!/^[a-z][a-z0-9._-]*$/.test(name) || B.cssControl(name))
    throw new DOMException('Invalid custom element name', 'SyntaxError');
}
function constructHTML(ctor) {
  const def = constructors.get(ctor);
  if (!def) throw new TypeError('Illegal constructor');
  // super() during an upgrade must return the exact node already held by
  // the document and by page code, including its attributes and listeners.
  if (def.target !== undefined) {
    const node = def.target;
    if (!node) throw new TypeError('Already constructed');
    def.target = null;
    return Object.setPrototypeOf(node, ctor.prototype);
  }
  const node = Object.setPrototypeOf(N(nextId++, def.name), ctor.prototype);
  customState.set(node, def);
  return node;
}
function reaction(el, fn, ...args) {
  if (!fn) return;
  try { Reflect.apply(fn, el, args); } catch (e) { reportError(e); }
}
function customAttribute(el, name, prior, value, namespace = null) {
  const def = customState.get(el);
  if (def?.observed.has(name)) reaction(el, def.attributeChangedCallback, name, prior, value, namespace);
}
function upgradeElement(el) {
  const def = definitions.get(el._tag);
  if (!def || el._ns !== undefined || customState.has(el) || el.ownerDocument !== doc) return;
  // A failed upgrade is never attempted a second time. Snapshot observed
  // values before calling page code, which can freely mutate the same tree.
  customState.set(el, null);
  const attrs = def.observed.size ? Object.entries(el._attrs).filter(([k]) => def.observed.has(k)) : [];
  const previous = def.target;
  def.target = el;
  try {
    if (new def.ctor() !== el || def.target !== null) throw new TypeError('Invalid element constructor');
  } catch (e) {
    reportError(e);
    return;
  } finally { def.target = previous; }
  customState.set(el, def);
  mark(el); // :defined may change the layout even without any attribute writes.
  for (const [name,value] of attrs) reaction(el, def.attributeChangedCallback, name, null, value, null);
  if (liveEntry(el)) reaction(el, def.connectedCallback);
}

// Commit compound DOM edits before invoking page code. Each nested operation
// gets its own queue, so callbacks see the complete replacement or fragment.
let treeReactions;
function editTree(edit) {
  if (!definitions.size && !scriptHooks) return edit();
  const outer = treeReactions, outerScripts = treeScripts;
  const batch = treeReactions = definitions.size ? [] : null;
  treeScripts = null;
  try { return edit(); }
  finally {
    const scripts = treeScripts;
    treeScripts = outerScripts;
    treeReactions = outer;
    if (scripts) for (const el of scripts) scriptHooks.prepare(el);
    if (batch) for (const [el, fn, from, to] of batch) {
      if (!fn) upgradeElement(el);
      else if (from) reaction(el, fn, from, to);
      else reaction(el, fn);
    }
  }
}

// Record the affected elements and their transitions before callbacks can
// move them to another parent, reconnect them or change their owner.
function customTree(root, name, previousOwner, disconnected = false) {
  if (!definitions.size || root._tag === '#text') return;
  if (!treeReactions) return editTree(() => customTree(root, name, previousOwner, disconnected));
  const collect = el => {
    if (name ? el._tag !== name : !definitions.has(el._tag)) return;
    const def = customState.get(el);
    if (!def) {
      if (!previousOwner || liveEntry(el)) treeReactions.push([el]);
    } else if (previousOwner) {
      if (disconnected && def.disconnectedCallback) treeReactions.push([el, def.disconnectedCallback]);
      const owner = el.ownerDocument;
      if (owner !== previousOwner && def.adoptedCallback) treeReactions.push([el, def.adoptedCallback, previousOwner, owner]);
      if (def.connectedCallback && liveEntry(el)) treeReactions.push([el, def.connectedCallback]);
    }
  };
  collect(root);
  walk(root, collect);
}

class CustomElementRegistry {
  constructor() { throw new TypeError('Illegal constructor'); }
  define(name, ctor, options) {
    name = String(name);
    if (typeof ctor !== 'function') throw new TypeError('Expected a constructor');
    customName(name);
    if (defining || definitions.has(name) || constructors.has(ctor) || options?.extends !== undefined)
      throw new DOMException('Duplicate definition or unsupported extension', 'NotSupportedError');
    const def = {name, ctor, observed:new Set()};
    defining = true;
    try {
      const proto = ctor.prototype;
      if (!proto || typeof proto !== 'object') throw new TypeError('Invalid element prototype');
      for (const key of ['connectedCallback','disconnectedCallback','adoptedCallback','attributeChangedCallback']) {
        const fn = proto[key];
        if (fn !== undefined && typeof fn !== 'function') throw new TypeError('Invalid ' + key);
        def[key] = fn;
      }
      if (def.attributeChangedCallback) {
        const attrs = ctor.observedAttributes;
        if (attrs !== undefined) for (const k of attrs) def.observed.add(String(k));
      }
    } finally { defining = false; }
    definitions.set(name, def);
    constructors.set(ctor, def);
    customTree(doc, name);
    if (pendingNames.has(name)) {
      pendingNames.get(name).resolve(ctor);
      pendingNames.delete(name);
    }
  }
  get(name) { return definitions.get(String(name))?.ctor; }
  getName(ctor) { return constructors.get(ctor)?.name ?? null; }
  upgrade(root) {
    if (!(root instanceof Node)) throw new TypeError('Expected a node');
    customTree(root);
  }
  whenDefined(name) {
    try { name = String(name); customName(name); } catch (e) { return Promise.reject(e); }
    const def = definitions.get(name);
    if (def) return Promise.resolve(def.ctor);
    if (!pendingNames.has(name)) {
      const entry = {};
      entry.promise = new Promise(resolve => { entry.resolve = resolve; });
      pendingNames.set(name, entry);
    }
    return pendingNames.get(name).promise;
  }
}
g.CustomElementRegistry = CustomElementRegistry;
Object.defineProperty(g, 'customElements', {value:Object.create(CustomElementRegistry.prototype), configurable:true});
)JS"
