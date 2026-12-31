R"JS(
(function(insert,baseURL,liveEntry,walk,queue,postTask,notify) {
'use strict';
// An unstarted script can acquire a src or text later. Already started
// scripts, innerHTML, DOMParser and their clones remain inert.
const available = 1, forced = 2;
const flags = new WeakMap(), branches = new WeakSet();
function remember(node) {
  for (; node && !branches.has(node); node = node._parent) branches.add(node);
}
function register(el) {
  flags.set(el,available | ('async' in el._attrs ? 0 : forced));
  remember(el);
}
function clone(original,copy,deep) {
  if (flags.get(original) & available) register(copy);
  else if (deep && branches.has(original)) remember(copy);
}
function explicit(el) {
  if (flags.has(el)) flags.set(el,flags.get(el) & ~forced);
}
function asyncValue(el) { return !!(flags.get(el) & forced) || 'async' in el._attrs; }
function prepare(el) {
  if (!(flags.get(el) & available) || !liveEntry(el)) return;
  const attrs = el._attrs;
  const type = (attrs.type ?? (attrs.language ? 'text/' + attrs.language : '')).trim().toLowerCase();
  const module = type === 'module', map = type === 'importmap';
  if (type && !module && !map && !/^(?:text|application)\/(?:javascript|ecmascript)$|^application\/x-javascript$/.test(type)) return;
  const external = 'src' in attrs;
  const source = external ? attrs.src.trim() : el.text;
  if (!external && !source) return;
  // Mark before evaluation. A script may synchronously change or move itself.
  flags.set(el,flags.get(el) & ~available);
  if (!module && !map && 'nomodule' in attrs) return;
  const credentials = (attrs.crossorigin ?? '').toLowerCase() === 'use-credentials';
  if (!insert(el,source,baseURL(),external,module,!asyncValue(el),map,credentials) && postTask())
    postTask(() => notify(el,false));
}
function inserted(parent,node) {
  const subtree = branches.has(node);
  if (!subtree && parent._tag !== 'script') return;
  if (subtree) remember(parent);
  if (!liveEntry(node)) return;
  // Collect before the first evaluation. Earlier scripts can move or remove
  // any later sibling, so prepare() rechecks its connection at execution.
  const list = [];
  function add(el) { if (flags.get(el) & available) list.push(el); }
  add(parent);
  if (subtree) { add(node); walk(node,add); }
  if (list.length) queue(list);
}
return {register,clone,explicit,asyncValue,prepare,inserted};
})
)JS"
