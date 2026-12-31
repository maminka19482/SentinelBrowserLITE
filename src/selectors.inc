R"JS(
/* Decode the renderer's selector tree once. Only the immutable selector is
   cached. Sibling positions, form groups and pointer state last one query. */
const selectorCache = new Map();
// In quirks mode only ID and class selectors fold ASCII case. Keep the
// original strings for getElementById, classList and exact attribute tests.
function selectorKey(value) {
  return documentType || !value ? value : value.replace(/[A-Z]/g, c => c.toLowerCase());
}
function hasClasses(node, wanted) {
  const classes = selectorKey(node._attrs.class);
  if (!classes) return false;
  if (wanted.length === 1) {
    if (classes === wanted[0]) return true;
    if (!classes.includes(wanted[0])) return false;
  }
  const have = classes.split(/[\t\n\f\r ]+/);
  for (const name of wanted) if (!have.includes(name)) return false;
  return true;
}
function selectorList(fields) {
  const groups = [];
  for (let n = +fields[fields.pos++]; n > 0; --n) {
    const parts = [];
    parts.weight = +fields[fields.pos++];
    for (let m = +fields[fields.pos++]; m > 0; --m) {
      const part = {comb:fields[fields.pos++], tag:fields[fields.pos++]};
      for (let k = +fields[fields.pos++]; k > 0; --k) {
        const test = fields[fields.pos++], name = test.slice(1);
        if (test[0] === '#') {
          const id = selectorKey(name);
          if (part.id && part.id !== id) part.impossible = true;
          part.id = id;
        } else if (test[0] === '.') (part.classes ||= []).push(selectorKey(name));
        else if (test[0] === '[') {
          const op = fields[fields.pos++], value = fields[fields.pos++];
          (part.attributes ||= []).push({name, op:op[0], folded:op.length > 1, value});
        } else if (test[1] === ':') parts.pseudo = (parts.pseudo || '') + test;
        else {
          const value = fields[fields.pos++], a = +fields[fields.pos++], b = +fields[fields.pos++];
          const list = selectorList(fields);
          (part.pseudos ||= []).push({name,value,a,b,list});
        }
      }
      parts.push(part);
    }
    groups.push(parts.reverse());
  }
  return groups;
}
function parseSelector(text, sheet = false) {
  const key = String(text);
  if (!sheet && selectorCache.has(key)) return selectorCache.get(key);
  const fields = B.selectors(sheet ? 'sheet' : 'dom', key);
  if (!fields) {
    if (sheet) return [];
    throw new DOMException('Invalid selector','SyntaxError');
  }
  fields.pos = 0;
  const groups = selectorList(fields);
  if (!sheet && key.length <= 256 && fields.length <= 96) {
    if (selectorCache.size >= 128) selectorCache.delete(selectorCache.keys().next().value);
    selectorCache.set(key,groups);
  }
  return groups;
}
Element.prototype.matches = function (sel) { return matchAny(this,parseSelector(sel),this,{}); };
Element.prototype.closest = function (sel) {
  const groups = parseSelector(sel), query = {};
  for (let n = this; isElement(n); n = n._parent) if (matchAny(n,groups,this,query)) return n;
  return null;
};
// A tag bucket contains only connected elements, in tree order. Class,
// attribute and state changes still run through the full matcher. Avoid
// retaining a second unbounded document or exposing the arrays to callers.
let tagBuckets;
function visitCandidates(root, tag, visit, all) {
  if (root !== doc || !tag || tag === '*' || tagBuckets === null || (!all && !tagBuckets))
    return walk(root, visit);
  if (!tagBuckets) {
    const byTag = new Map();
    let count = 0;
    const complete = walk(doc, el => {
      if (++count > 12288) return false;
      let list = byTag.get(el._tag);
      if (!list) {
        if (byTag.size >= 256) return false;
        byTag.set(el._tag, list = []);
      }
      list.push(el);
    });
    tagBuckets = complete ? byTag : null;
    if (!complete) return walk(root, visit);
  }
  const candidates = tagBuckets.get(tag);
  if (candidates) for (let i = 0; i < candidates.length; ++i) {
    if ((++visited & 1023) === 0) B.progress();
    if (visit(candidates[i]) === false) return false;
  }
  return true;
}
N.prototype.querySelector = B.bindQuery(queryElements, false);
N.prototype.querySelectorAll = B.bindQuery(queryElements, true);
delete B.bindQuery;
function queryElements(sel, all, simple) {
  const root = this;
  if (!(root instanceof Node)) throw new TypeError('Expected a node');
  let tag, matches;
  if (simple) {
    if (sel[0] === '#') {
      const id = selectorKey(sel.slice(1));
      if (documentType && root === doc && !all) return doc.getElementById(id);
      matches = node => selectorKey(node._attrs.id) === id;
    } else if (sel[0] === '.') {
      const names = [selectorKey(sel.slice(1))];
      matches = node => hasClasses(node, names);
    } else {
      tag = sel.toLowerCase();
      matches = node => tag === '*' || node._tag === tag;
    }
  } else {
    const groups = parseSelector(sel), query = {all};
    const scope = root instanceof Document ? root.documentElement : root;
    // Only use a bucket when every alternative requires the same subject.
    // One traversal preserves order and de-duplicates overlapping groups.
    tag = groups[0]?.at(-1)?.tag;
    if (!groups.every(parts => parts.at(-1)?.tag === tag)) tag = null;
    matches = node => matchAny(node,groups,scope,query);
  }
  let result = all ? [] : null;
  visitCandidates(root, tag, function (node) {
    if (!matches(node)) return;
    if (!all) { result = node; return false; }
    result.push(node);
  }, all);
  return all ? staticNodes(result) : result;
}
function matchAny(node, groups, scope, query) {
  if (!isElement(node)) return false;
  for (let i = 0; i < groups.length; ++i) {
    const parts = groups[i];
    if (!parts.pseudo && matchParts(node,parts,parts.length-1,scope,query)) return true;
  }
  return false;
}
function matchParts(node, parts, idx, scope, query) {
  if (!matchCompound(node,parts[idx],scope,query)) return false;
  if (!idx) return true;
  const comb = parts[idx].comb, parent = node._parent;
  if (!parent) return false;
  if (comb === '+' || comb === '~') {
    const siblings = parent._children;
    if (siblings === node) return false;
    for (let i = siblings.indexOf(node) - 1; i >= 0; --i) {
      if (!isElement(siblings[i])) continue;
      if (matchParts(siblings[i],parts,idx-1,scope,query)) return true;
      if (comb === '+') break;
    }
  } else for (let p = parent; isElement(p); p = p._parent) {
    if (matchParts(p,parts,idx-1,scope,query)) return true;
    if (comb === '>') break;
  }
  return false;
}
// :has() starts at the anchor and follows each relative combinator in order.
function matchRelative(node, parts, idx, scope, query) {
  const comb = parts[idx].comb;
  function test(candidate) {
    return matchCompound(candidate,parts[idx],scope,query) &&
      (idx+1 === parts.length || matchRelative(candidate,parts,idx+1,scope,query));
  }
  if (comb === ' ') return !walk(node,child => !test(child));
  const children = comb === '>' ? node._children : node._parent?._children;
  if (!Array.isArray(children)) return comb === '>' && isElement(children) && test(children);
  for (let i = comb === '>' ? 0 : children.indexOf(node)+1; i < children.length; ++i) {
    if (!isElement(children[i])) continue;
    if (test(children[i])) return true;
    if (comb === '+') break;
  }
  return false;
}
function matchCompound(node, part, scope, query) {
  if (part.impossible || (part.tag !== '*' && node._tag !== part.tag)) return false;
  if (part.id && selectorKey(node._attrs.id) !== part.id) return false;
  if (part.classes && !hasClasses(node, part.classes)) return false;
  if (part.attributes) for (const test of part.attributes) {
    let v = node._attrs[test.name];
    if (v == null || !Object.prototype.hasOwnProperty.call(node._attrs,test.name)) return false;
    if (!test.op) continue;
    if (test.folded) v = v.replace(/[A-Z]/g,c => c.toLowerCase());
    const want = test.value;
    if (test.op === '=') { if (v !== want) return false; }
    else if (test.op === '|') { if (v !== want && !v.startsWith(want + '-')) return false; }
    else if (!want) return false;
    else if (test.op === '~') { if (!v.split(/[\t\n\f\r ]+/).includes(want)) return false; }
    else if (test.op === '^') { if (!v.startsWith(want)) return false; }
    else if (test.op === '$') { if (!v.endsWith(want)) return false; }
    else if (test.op === '*' && !v.includes(want)) return false;
  }
  if (part.pseudos) for (const test of part.pseudos)
    if (!matchPseudo(node,test,scope,query ||= {})) return false;
  return true;
}
function nthPosition(node, test, scope, query) {
  const name = test.name, ofType = name.endsWith('of-type'), reverse = name.includes('last');
  const filter = test.list.length && test.list;
  if (!node._parent) return !filter || matchAny(node,filter,scope,query) ? 1 : 0;
  const siblings = node._parent._children;
  if (siblings === node) return !filter || matchAny(node,filter,scope,query) ? 1 : 0;
  // One-off matches can stop at the subject. A full query indexes each
  // sibling group in a single pass, including a zero for excluded nodes.
  let positions, counts;
  if (query.all && siblings.length > 8) {
    const cache = query.positions ||= new Map();
    positions = cache.get(test);
    if (!positions) cache.set(test,positions = new Map());
    if (positions.has(node)) return positions.get(node);
    if (ofType) counts = new Map();
  }
  let position = 0;
  for (let i = reverse ? siblings.length - 1 : 0; i >= 0 && i < siblings.length; i += reverse ? -1 : 1) {
    const child = siblings[i];
    if (!isElement(child)) continue;
    if (ofType && !counts && child._tag !== node._tag) continue;
    let rank = 0;
    if (counts) {
      rank = (counts.get(child._tag) || 0) + 1;
      counts.set(child._tag,rank);
    } else if (!filter || matchAny(child,filter,scope,query)) rank = ++position;
    if (positions) positions.set(child,rank);
    else if (node === child) return rank;
  }
  return positions?.get(node) || 0;
}
function editable(node) {
  if (node._tag === 'input' || node._tag === 'textarea')
    return !/^(hidden|range|color|button|submit|reset|image|file|checkbox|radio)$/.test(controlType(node)) &&
      !node.readOnly && !disabledControl(node);
  for (let p = node; isElement(p); p = p._parent) {
    const value = p._attrs.contenteditable?.toLowerCase();
    if (value === '' || value === 'true' || value === 'plaintext-only') return true;
    if (value === 'false') return false;
  }
  return false;
}
function autoDirection(node) {
  if (node._tag === 'input' || node._tag === 'textarea') return B.selectorLocale(node.value);
  const kids = node._children;
  if (typeof kids === 'number') return B.selectorLocale(content(node));
  if (typeof kids === 'string') return B.selectorLocale(kids);
  if (kids) for (const child of objectChildren(node)) {
    if (typeof child === 'string') {
      const dir = B.selectorLocale(child);
      if (dir) return dir;
      continue;
    }
    if (child._tag === '#comment' || /^(bdi|script|style|textarea|input)$/.test(child._tag) || /^(ltr|rtl|auto)$/i.test(child._attrs.dir)) continue;
    const dir = isElement(child) ? autoDirection(child) : B.selectorLocale(child._text);
    if (dir) return dir;
  }
  return '';
}
function elementDirection(node) {
  for (let p = node; isElement(p); p = p._parent) {
    const dir = p._attrs.dir?.toLowerCase();
    if (dir === 'ltr' || dir === 'rtl') return dir;
    if (dir === 'auto' || p._tag === 'bdi') {
      const strong = autoDirection(p);
      if (strong || p._tag === 'input' || p._tag === 'textarea') return strong || 'ltr';
    }
    if (p._tag === 'input' && controlType(p) === 'tel') return 'ltr';
  }
  return 'ltr';
}
function selectorActions() {
  const ids = B.selectorStates();
  const hover = ids?.[0] ? nodeFromId(ids[0]) : null;
  const focus = ids?.[2] ? nodeFromId(ids[2]) : activeEl;
  return {hover, active:ids?.[1] ? hover : null, focus, visible:ids?.[2] ? !!ids[3] : !!focus};
}
function matchPseudo(node, test, scope, query) {
  const name = test.name;
  switch (name) {
    case 'scope': return node === (scope || doc.documentElement);
    case 'root': return node === doc.documentElement;
    case 'empty': {
      const kids = node._children;
      if (typeof kids === 'number') return !content(node);
      if (kids instanceof CharacterData) return kids instanceof Comment || !kids.length;
      return !kids || (Array.isArray(kids) && !kids.some(n => typeof n === 'string' ? n : isElement(n) || n._tag === '#text' && n._text));
    }
    case 'first-child': case 'first-of-type': case 'last-child': case 'last-of-type':
      return nthPosition(node,test,scope,query) === 1;
    case 'only-child': case 'only-of-type':
      if (node._parent && node._parent._children !== node) for (const child of node._parent._children)
        if (child !== node && isElement(child) && (name === 'only-child' || child._tag === node._tag)) return false;
      return true;
    case 'nth-child': case 'nth-of-type': case 'nth-last-child': case 'nth-last-of-type': {
      const position = nthPosition(node,test,scope,query), diff = position - test.b;
      return position > 0 && (diff === 0 || (test.a && diff / test.a > 0 && diff % test.a === 0));
    }
    case 'is': case 'where': return matchAny(node,test.list,scope,query);
    case 'not': return !matchAny(node,test.list,scope,query);
    case 'has':
      for (const parts of test.list) if (matchRelative(node,parts,0,scope,query)) return true;
      return false;
    case 'lang':
      for (let p = node; isElement(p); p = p._parent) {
        const lang = p._attrs.lang ?? p._attrs['xml:lang'];
        if (lang != null) return B.selectorLocale(lang,test.value);
      }
      return B.selectorLocale('',test.value);
    case 'dir': return elementDirection(node) === test.value;
    case 'active-view-transition':
      return node === doc.documentElement && !!doc.activeViewTransition &&
        (!test.value || test.value.split(' ').some(type => doc.activeViewTransition.types.has(type)));
    case 'target': return node === currentTarget();
    case 'target-within': return containsNode(node,currentTarget());
    case 'visited': case 'host': return false;
    case 'link': case 'any-link': case 'local-link': {
      if ((node._tag !== 'a' && node._tag !== 'area') || node._attrs.href == null) return false;
      if (name !== 'local-link') return true;
      const href = node._attrs.href.trim(), base = imageBase || state;
      const url = href ? splitUrl(resolve(href,base)) : base;
      return url.origin === state.origin && url.pathname === state.pathname && url.search === state.search;
    }
    case 'focus': case 'focus-visible': case 'focus-within': case 'hover': case 'active': {
      const actions = query.actions ||= selectorActions();
      if (name === 'focus-within') return containsNode(node,actions.focus);
      if (name === 'focus' || name === 'focus-visible') return node === actions.focus && (name === 'focus' || actions.visible);
      return containsNode(node,actions[name]);
    }
    case 'snapped': case 'snapped-x': case 'snapped-y': case 'snapped-inline': case 'snapped-block': {
      if (!query.snapped) {
        query.snapped = new Map();
        const states = B.snapStates?.() || [];
        for (let i = 0; i < states.length; i += 2) query.snapped.set(states[i],states[i+1]);
      }
      const mask = name === 'snapped' ? 3 : name === 'snapped-x' || name === 'snapped-inline' ? 1 : 2;
      return !!(query.snapped.get(node._id) & mask);
    }
    case 'read-only': case 'read-write': return editable(node) === (name === 'read-write');
    case 'placeholder-shown': return node._attrs.placeholder != null &&
      (node._tag === 'textarea' || (node._tag === 'input' &&
       /^(text|search|tel|url|email|password|number)$/.test(controlType(node)))) && !node.value;
    default: return matchControl(node,name,query);
  }
}
)JS"
