R"JS(
(function (Node,childAt,contains,track) {
  'use strict';
  const ACCEPT = 1, REJECT = 2, SKIP = 3, ALL = 0xffffffff, TEXT = 4;
  const NodeFilter = {};
  for (const [name,value] of Object.entries({FILTER_ACCEPT:ACCEPT,FILTER_REJECT:REJECT,FILTER_SKIP:SKIP,
      SHOW_ALL:ALL,SHOW_ELEMENT:1,SHOW_ATTRIBUTE:2,SHOW_TEXT:TEXT,SHOW_CDATA_SECTION:8,
      SHOW_ENTITY_REFERENCE:16,SHOW_ENTITY:32,SHOW_PROCESSING_INSTRUCTION:64,SHOW_COMMENT:128,
      SHOW_DOCUMENT:256,SHOW_DOCUMENT_TYPE:512,SHOW_DOCUMENT_FRAGMENT:1024,SHOW_NOTATION:2048}))
    Object.defineProperty(NodeFilter,name,{value,enumerable:true});
  Object.defineProperty(NodeFilter,Symbol.toStringTag,{value:'NodeFilter',configurable:true});

  function requireNode(node) {
    if (!(node instanceof Node)) throw new TypeError('Expected a Node');
    return node;
  }
  function state(root,mask = ALL,filter = null) {
    requireNode(root);
    mask >>>= 0;
    if (filter !== null && Object(filter) !== filter) throw new TypeError('Expected a NodeFilter');
    return {root,mask,filter,active:false,positions:null};
  }
  function checkActive(s) {
    if (s.active) throw new DOMException('Filter is already active','InvalidStateError');
  }
  function test(s,node) {
    checkActive(s);
    if (!(s.mask & (1 << (node.nodeType-1)))) return SKIP;
    const filter = s.filter;
    if (!filter) return ACCEPT;
    s.active = true;
    try { return (typeof filter === 'function' ? filter(node) : filter.acceptNode(node)) & 65535; }
    finally { s.active = false; }
  }

  // A missing anchor starts at the first or last child. Skip compact text
  // directly when the mask excludes it. Hints for wide sibling lists are
  // checked on every use so insertion, removal and reordering are safe.
  function seek(s,parent,dir,anchor) {
    const list = parent._children;
    if (list === null) return null;
    if (!Array.isArray(list)) {
      if (anchor) return null;
      return typeof list === 'object' ? list : s.mask & TEXT ? childAt(parent,0) : null;
    }
    let i = dir > 0 ? 0 : list.length-1;
    if (anchor) {
      let at = s.positions?.get(list);
      if (at === undefined || list[at] !== anchor) at = list.indexOf(anchor);
      if (at < 0) return null;
      i = at + dir;
    }
    for (; i >= 0 && i < list.length; i += dir) {
      const value = list[i];
      if (typeof value !== 'object' && !(s.mask & TEXT)) continue;
      if (list.length >= 16) (s.positions ||= new WeakMap()).set(list,i);
      return typeof value === 'object' ? value : childAt(parent,i);
    }
    return null;
  }
  function sibling(s,node,dir) {
    return node._parent && seek(s,node._parent,dir,node);
  }
  function following(s,node,root) {
    while (node && node !== root) {
      const next = sibling(s,node,1);
      if (next) return next;
      node = node._parent;
    }
    return null;
  }
  function preceding(s,node,root) {
    if (node === root) return null;
    let prev = sibling(s,node,-1);
    if (!prev) return node._parent;
    for (;;) {
      const last = seek(s,prev,-1);
      if (!last) return prev;
      prev = last;
    }
  }

  // Only iterators rooted above a removal can be affected. Neither a root
  // nor a live tree should keep an otherwise unreachable iterator alive.
  let roots;
  function register(s) {
    if (!roots) { roots = new WeakMap(); track(removing); }
    let group = roots.get(s.root);
    if (!group) roots.set(s.root,group = {refs:new Set(),sweep:16});
    if (group.refs.size >= group.sweep) {
      for (const ref of group.refs) if (!ref.deref()) group.refs.delete(ref);
      group.sweep = Math.max(16,group.refs.size*2);
    }
    group.refs.add(new WeakRef(s));
  }
  // Positions include filtered-out text. A bulk clear has the same final
  // position as removing the parent's children one at a time in tree order.
  const unfiltered = {mask:ALL,positions:null};
  function adjust(s,ptr,parent,child) {
    if (child ? !contains(child,ptr.node) : ptr.node === parent || !contains(parent,ptr.node)) return;
    if (ptr.before) {
      const next = following(unfiltered,child || parent,s.root);
      if (next) { ptr.node = next; return; }
    }
    ptr.node = child ? preceding(unfiltered,child,s.root) : parent;
    ptr.before = false;
  }
  function removing(parent,child) {
    for (let root = parent; root; root = root._parent) {
      const group = roots.get(root);
      if (!group) continue;
      for (const ref of group.refs) {
        const s = ref.deref();
        if (!s) { group.refs.delete(ref); continue; }
        adjust(s,s.ref,parent,child);
        if (s.candidate.node) adjust(s,s.candidate,parent,child);
      }
      if (!group.refs.size) roots.delete(root);
    }
  }
  function iterate(s,forward) {
    checkActive(s);
    const ptr = s.candidate;
    ptr.node = s.ref.node;
    ptr.before = s.ref.before;
    try {
      for (;;) {
        if (ptr.before !== forward) {
          ptr.node = forward ? seek(s,ptr.node,1) || following(s,ptr.node,s.root) : preceding(s,ptr.node,s.root);
          if (!ptr.node) return null;
        }
        ptr.before = !forward;
        const node = ptr.node;
        if (test(s,node) === ACCEPT) {
          // A filter can remove its own candidate. Return the inspected node
          // but keep the adjusted position for the next traversal.
          s.ref.node = ptr.node;
          s.ref.before = ptr.before;
          return node;
        }
      }
    } finally { ptr.node = null; }
  }
  const token = Symbol();
  class NodeIterator {
    #s;
    constructor(key,s) {
      if (key !== token) throw new TypeError('Illegal constructor');
      this.#s = s;
      s.ref = {node:s.root,before:true};
      s.candidate = {node:null,before:false};
      register(s);
    }
    get [Symbol.toStringTag]() { return 'NodeIterator'; }
    get root() { return this.#s.root; }
    get whatToShow() { return this.#s.mask; }
    get filter() { return this.#s.filter; }
    get referenceNode() { return this.#s.ref.node; }
    get pointerBeforeReferenceNode() { return this.#s.ref.before; }
    nextNode() { return iterate(this.#s,true); }
    previousNode() { return iterate(this.#s,false); }
    detach() {}
  }

  function relative(s,dir,children) {
    let node = s.current;
    if (!children && node === s.root) return null;
    let next = children ? seek(s,node,dir) : sibling(s,node,dir);
    if (children && !next) return null;
    for (;;) {
      while (next) {
        node = next;
        const result = test(s,node);
        if (result === ACCEPT) return s.current = node;
        next = (children ? result === SKIP : result !== REJECT) && seek(s,node,dir) || sibling(s,node,dir);
      }
      node = node._parent;
      if (!node || node === s.root || (children ? node === s.current : test(s,node) === ACCEPT)) return null;
      next = sibling(s,node,dir);
    }
  }
  class TreeWalker {
    #s;
    constructor(key,s) {
      if (key !== token) throw new TypeError('Illegal constructor');
      this.#s = s;
      s.current = s.root;
    }
    get [Symbol.toStringTag]() { return 'TreeWalker'; }
    get root() { return this.#s.root; }
    get whatToShow() { return this.#s.mask; }
    get filter() { return this.#s.filter; }
    get currentNode() { return this.#s.current; }
    set currentNode(node) { this.#s.current = requireNode(node); }
    parentNode() {
      const s = this.#s;
      for (let n = s.current; n !== s.root && n._parent;) {
        n = n._parent;
        if (test(s,n) === ACCEPT) return s.current = n;
      }
      return null;
    }
    firstChild() { return relative(this.#s,1,true); }
    lastChild() { return relative(this.#s,-1,true); }
    nextSibling() { return relative(this.#s,1,false); }
    previousSibling() { return relative(this.#s,-1,false); }
    nextNode() {
      const s = this.#s;
      let node = s.current, result = ACCEPT;
      while ((node = (result !== REJECT && seek(s,node,1)) || following(s,node,s.root))) {
        result = test(s,node);
        if (result === ACCEPT) return s.current = node;
      }
      return null;
    }
    previousNode() {
      const s = this.#s;
      let node = s.current;
      while (node !== s.root) {
        let prev;
        while ((prev = sibling(s,node,-1))) {
          node = prev;
          let result = test(s,node);
          while (result !== REJECT && (prev = seek(s,node,-1))) {
            node = prev;
            result = test(s,node);
          }
          if (result === ACCEPT) return s.current = node;
        }
        if (node === s.root || !node._parent) return null;
        node = node._parent;
        if (test(s,node) === ACCEPT) return s.current = node;
      }
      return null;
    }
  }
  return {TreeWalker,NodeIterator,NodeFilter,
    walker:(root,mask,filter) => new TreeWalker(token,state(root,mask,filter)),
    iterator:(root,mask,filter) => new NodeIterator(token,state(root,mask,filter))};
})
)JS"
