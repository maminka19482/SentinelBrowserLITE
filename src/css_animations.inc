R"JS(
/* CSS animations use the same sampled effects as Element.animate(). Keep the
   index per document and avoid parsing sheets or styles on ordinary pages. */
(function () {
  let index, mayAnimate = false, mayTransition = false, hasTransitions = false, hasViewStyles = false;
  let parsedSheets = new WeakMap();
  const motionName = /^(?:animation|transition|(?:scroll|view)-timeline|timeline-scope|scroll-behavior)(?:-|$)/;
  B.isMotionName = name => motionName.test(name);
  const motionText = /(?:^|[^\w-])(?:animation|transition|(?:scroll|view)-timeline|timeline-scope|scroll-behavior)(?:-[a-z-]+)?\s*:/i;
  const viewName = /view-transition-name\s*:/i;
  const animationText = /(?:^|[^\w-])animation(?:-name)?\s*:/i;
  const transitionText = /(?:^|[^\w-])transition(?:-[a-z-]+)?\s*:/i;
  const motionSheet = text => !!text && (motionText.test(text) || viewName.test(text) || /@keyframes\b|::view-transition\b/i.test(text));
  B.resetMotionSheets = function() {
    mayAnimate = mayTransition = hasTransitions = hasViewStyles = B.inlineViewNames = B.hasKeyframes = false;
    index = null;
    parsedSheets = new WeakMap();
  };
  B.noteInlineViewName = function(text) { if (!B.inlineViewNames && viewName.test(text)) B.inlineViewNames = true; };
  B.motionSheetChanged = function(text) {
    B.fontRulesChanged(text);
    index = null;
    if (text && (viewName.test(text) || /::view-transition\b/i.test(text))) hasViewStyles = true;
    if (text && /@keyframes\b/i.test(text)) B.hasKeyframes = true;
    if (text && transitionText.test(text)) mayTransition = true;
    if (B.hasKeyframes || (text && motionText.test(text))) mayAnimate = true;
    return motionSheet(text);
  };
  B.adoptedMotionChanged = function() {
    B.motionSheetChanged();
    for (const sheet of adopted) B.motionSheetChanged(sheet._text);
  };
  function expand(map) {
    const result = Object.create(null);
    for (const k in map) {
      if (!motionName.test(k)) continue;
      const v = map[k], important = priority.test(v);
      const pairs = B.motion(k, v.replace(priority, '').trim());
      if (!pairs) continue;
      const parts = Object.create(null);
      for (let i = 0; i < pairs.length; i += 2) (parts[pairs[i]] ||= []).push(pairs[i+1]);
      for (const key in parts) if (important || !result[key]?.important) {
        result[key] = parts[key];
        if (important) result[key].important = true;
      }
    }
    return result;
  }
  B.motionLonghand = function(map, k) {
    if (!motionName.test(k) || !(map.animation || map.transition || map['scroll-timeline'] ||
        map['view-timeline'] || map['animation-range'])) return;
    const values = expand(map)[k];
    if (values) return values.join(', ') + (values.important ? ' !important' : '');
  };
  // Keep the recursive visitor out of the hot lookup path. Creating it on
  // each cache hit leaves a closure cycle for the JS collector per element.
  function styleIndex(all = false) { return index && (!all || index.all) ? index : buildStyleIndex(all); }
  // Start with just the animation and transition declarations. A request for
  // an ordinary computed property can expand this index later. Do not pin a
  // CSSOM, its media lists or every rule's parent chain just for matching.
  function buildStyleIndex(all) {
    const result = {all, frames:new Map(), rules:new Map(), motion:new Map(), starts:new Set(), viewNames:[], transitions:new Map()};
    let order = 0;
    function add(map, key, entry) {
      const bucket = map.get(key);
      if (bucket) bucket.push(entry);
      else map.set(key,[entry]);
    }
    function visit(rules, sheet) {
      for (const rule of rules) {
        if (rule._kind === 'keyframes') {
          const frames = buildRules([rule],sheet,null)[0];
          result.frames.set(frames.name,frames);
        }
        else if (rule._kind === 'style') {
          const text = rule.styleText, hasMotion = motionText.test(text);
          if (!all && !hasMotion && !viewName.test(text) && !/::view-transition\b/i.test(rule.head)) continue;
          for (const parts of parseSelector(rule.head,true)) {
            const entry = {parts, weight:parts.weight, order:order++, text, pseudo:parts.pseudo ? canonicalPseudo(parts.pseudo) : ''};
            if (entry.pseudo === null) continue;
            const target = parts[parts.length - 1];
            const key = target.id ? '#' + target.id : target.classes ? '.' + target.classes[0] : target.tag;
            if (all) add(result.rules,key,entry);
            if (!entry.pseudo && viewName.test(text)) result.viewNames.push(entry);
            if (entry.pseudo.startsWith('::view-transition')) result.viewPseudos = true;
            else if (hasMotion) {
              add(result.motion,key,entry);
              if (animationText.test(text)) {
                result.starts.add(key);
                if (entry.pseudo) (result.pseudos ||= new Set()).add(entry.pseudo);
              }
              if (!entry.pseudo && transitionText.test(text)) add(result.transitions,key,entry);
            }
          }
        } else if (rule._kind === 'layer' ||
          (rule._kind === 'media' && matchMedia(rule.head).matches) ||
          (rule._kind === 'supports' && CSS.supports(rule.head))) visit(rule.children,sheet);
      }
    }
    function sheet(s, text) {
      if (!s || s.disabled || (s.media.length && !matchMedia(s.media.mediaText).matches) || !text ||
          (!all && !motionSheet(text))) return;
      let cached = parsedSheets.get(s);
      if (!cached || cached.text !== text) {
        cached = {text, rules:descriptorFromText(text,true,undefined,{left:512})};
        parsedSheets.set(s,cached);
      }
      const rules = cached.rules;
      if (rules) visit(rules,s);
    }
    if (doc) walk(doc, node => {
      if (node._tag === 'style') {
        const text = inspectableStyle(node);
        if (all || motionSheet(text)) sheet(node.sheet,text);
      } else if (node._tag === 'link' && !node._opaque && (all || node._hasMotion) && stylesheetLink(node)) {
        sheet(node.sheet,B.sheetText(node._attrs.href));
      }
    });
    if (adopted) for (const s of adopted) sheet(s,s._text);
    return index = result;
  }
  // Every selector belongs to exactly one bucket. Restore source order for
  // ties across buckets before applying importance and inline declarations.
  function candidates(el, map) {
    if (!map.size) return false;
    const id = el._attrs.id, classes = el._attrs.class;
    if (map instanceof Set) {
      if (map.has('*') || map.has(el._tag) || (id && map.has('#'+selectorKey(id)))) return true;
      if (classes) for (const c of selectorKey(classes).split(/[\t\n\f\r ]+/)) if (map.has('.'+c)) return true;
      return false;
    }
    let found = map.get('*');
    const tag = map.get(el._tag), byId = id && map.get('#'+selectorKey(id));
    if (tag) found = found ? found.concat(tag) : tag;
    if (byId) found = found ? found.concat(byId) : byId;
    if (classes) {
      const names = selectorKey(classes).split(/[\t\n\f\r ]+/);
      for (let i = 0; i < names.length; ++i) {
        const list = map.get('.'+names[i]);
        if (!list) continue;
        if (names.indexOf(names[i]) === i) found = found ? found.concat(list) : list;
      }
    }
    return found;
  }
  function bySpecificity(a,b) { return a.weight - b.weight || a.order - b.order; }
  function cascade(el, pseudo, all, inline) {
    const result = Object.create(null);
    function merge(src) {
      for (const k in src) if (!priority.test(result[k]) || priority.test(src[k])) result[k] = src[k];
    }
    const entries = all || mayAnimate ? candidates(el,all ? styleIndex(true).rules : styleIndex().motion) : null;
    if (entries) for (const entry of entries.sort(bySpecificity)) {
      if ((entry.pseudo === pseudo || (pseudo && B.viewSelectorMatches?.(entry.pseudo,pseudo))) &&
          matchParts(el,entry.parts,entry.parts.length-1))
        merge(entry.props ||= parseStyle(entry.text,true));
    }
    if (inline && !pseudo && el._attrs.style) merge(parseStyle(el._attrs.style,true));
    return result;
  }
  B.baseSheetValue = function(el,key,pseudo = '') {
    if (!el?.isConnected) return '';
    const map = cascade(el, pseudo, true, false);
    return (B.motionLonghand(map,key) ?? map[key] ?? '').replace(priority,'').trim();
  };
  // Restrict transition capture to live naming rules. Temporary feature probes
  // and pseudo-element animation rules do not make every node a participant.
  B.viewNameRules = () => hasViewStyles ? styleIndex().viewNames : [];
  B.viewPseudoRules = () => hasViewStyles && styleIndex().viewPseudos;
  B.cascadedStyle = el => cascade(el, '', true, true);
)JS"
R"JS(
  const auth = {}, animations = new WeakMap(), transitions = new WeakMap(), before = new WeakMap();
  let effects;
  const playback = lazyAPI('animationsAPI', load => effects = load(g,B,doc,Element,Document,Event,EventTarget,
    dispatch,walk,parseStyle,writeStyle,styleText,kebabCase,priority,canonicalPseudo,pseudoTypes,layoutBox,asBox,
    () => new DOMRect(0,0,viewWidth,viewHeight),SBL,() => dirty,() => { dirty = true; },auth,transitions,
    AnimationEvent,TransitionEvent), ['Animation','AnimationEffect','KeyframeEffect','AnimationPlaybackEvent',
    'AnimationTimeline','DocumentTimeline','ScrollTimeline','ViewTimeline','AnimationNodeList','GroupEffect',
    'SequenceEffect','CSSAnimation','CSSTransition']);
  // Keep feature detection, ordinary scrolls and computed style reads cheap.
  // CSS matching can start the first effect during the read itself.
  Object.defineProperties(Element.prototype, {
    animate: {value(input,options = {}) { return playback().animate(this,input,options); }},
    getAnimations: {value(options) { return effects || B.hasKeyframes ? playback().animations(this,options) : []; }}
  });
  Object.defineProperties(Document.prototype, {
    timeline: {get() { return playback().timeline(); }},
    getAnimations: {value() { return effects || B.hasKeyframes ? playback().animations(this) : []; }}
  });
  B.baseComputedValue = function(el, key, pseudo = '') {
    const value = (!pseudo && computedValue(el,key,true)) || B.baseSheetValue?.(el,key,pseudo) || '';
    if (!pseudo || (value && value !== 'inherit' && value !== 'unset')) return value;
    if (value !== 'inherit' && !/^(?:color$|-webkit-text-fill-color$|font(?:-|$)|line-height$|(?:letter|word)-spacing$|text-(?:shadow|transform)$|hyphens$|hyphenate-character$|--)/.test(key)) return value;
    const parent = pseudo.match(/^(::(?:first-letter|before|after))::/)?.[1] || (pseudo === '::first-letter' ? '::first-line' : '');
    return B.baseComputedValue(el,key,parent);
  };
  B.animationValues = function(el,pseudo,sync = true) {
    if (sync && B.hasKeyframes) B.syncCSSAnimations(el);
    return effects?.animationValues(el,pseudo);
  };
  B.applyAnimationValues = function(el,values) {
    const sampled = B.animationValues(el);
    if (sampled) for (const k in sampled) if (!priority.test(values[k])) values[k] = sampled[k];
  };
  B.animatedStyle = function(el) {
    if (B.hasKeyframes) B.syncCSSAnimations(el);
    return effects?.animatedStyle(el);
  };
  function item(values,key,i,fallback) {
    const list = values[key];
    const value = list?.[i % list.length];
    return value == null || /^(initial|inherit|unset|revert|revert-layer)$/i.test(value) ? fallback : value;
  }
  function ms(text) { return text === 'auto' ? 'auto' : parseFloat(text) * (/ms$/i.test(text) ? 1 : 1000); }
  function declaredTimeline(node,name) {
    const values = expand(cascade(node,'',false,true));
    for (const kind of ['view','scroll']) {
      const prefix = kind + '-timeline-';
      const i = values[prefix+'name']?.lastIndexOf(name) ?? -1;
      if (i < 0) continue;
      const axis = item(values,prefix+'axis',i,'block');
      if (kind === 'view') return new effects.ViewTimeline({axis,subject:node,inset:item(values,'view-timeline-inset',i,'auto')});
      return new effects.ScrollTimeline({axis,source:node});
    }
    return null;
  }
  function clock(el,text) {
    if (text === 'auto') return playback().timeline();
    if (text === 'none') return null;
    const fn = text.match(/^(scroll|view)\((.*)\)$/i);
    if (fn) {
      const args = fn[2].trim().toLowerCase().split(/\s+/).filter(Boolean);
      const index = args.findIndex(s => ['x','y','block','inline'].includes(s));
      const axis = index < 0 ? 'block' : args.splice(index,1)[0];
      if (fn[1].toLowerCase() === 'view') return new effects.ViewTimeline({subject:el,axis,inset:args.length ? args : 'auto'});
      let source = args[0] === 'self' ? el : doc.scrollingElement;
      if (!args.length || args[0] === 'nearest') for (let p = el.parentElement; p; p = p.parentElement) {
        if (axis === 'y' || axis === 'block' ? p.scrollHeight > p.clientHeight : p.scrollWidth > p.clientWidth) {
          source = p;
          break;
        }
      }
      return new effects.ScrollTimeline({source,axis});
    }
    for (let p = el; p instanceof Element; p = p.parentElement) {
      const found = declaredTimeline(p,text);
      if (found) return found;
      const scope = expand(cascade(p,'',false,true))['timeline-scope'];
      if (scope && (scope.includes(text) || scope.includes('all'))) {
        let candidate, count = 0;
        walk(p, n => {
          const match = declaredTimeline(n,text);
          if (match) { candidate = match; if (++count > 1) return false; }
        });
        return count === 1 ? candidate : null;
      }
    }
    return null;
  }
  function keyframes(rule,easing) {
    const offsets = new Map();
    for (const frame of rule.cssRules) {
      const map = parseStyle(frame._styleText,'keyframe');
      for (let text of frame.keyText.split(',')) {
        const at = parseFloat(text) / 100;
        if (!(at >= 0 && at <= 1)) continue;
        if (!offsets.has(at)) offsets.set(at,{offset:at,easing});
        const props = offsets.get(at);
        for (const k in map) {
          if (k === 'animation-timing-function') props.easing = B.motion(k,map[k])?.[1] || easing;
          else if (k === 'animation-composition') props.composite = B.motion(k,map[k])?.[1] || 'replace';
          else if (!motionName.test(k)) props[k === 'offset' ? 'cssOffset' : k] = map[k];
        }
      }
    }
    return [...offsets.values()].sort((a,b) => a.offset - b.offset);
  }
  function startAnimations(el,pseudo,idx,previous,next) {
    const map = cascade(el,pseudo,false,true);
    if (!map.animation && !map['animation-name']) return;
    for (const k in map) if (motionName.test(k) && /(?:var|ident)\(/i.test(map[k])) map[k] = computedValue(el,k,true);
    const values = expand(map), names = values['animation-name'];
    for (let i = 0; i < (names?.length || 0); ++i) {
      if (names[i].toLowerCase() === 'none') continue;
      const name = names[i].replace(/^(['"])(.*)\1$/,'$2');
      const rule = idx.frames.get(name);
      if (!rule) continue;
      const key = pseudo + ':' + i + ':' + name;
      const field = (suffix,fallback) => item(values,'animation-'+suffix,i,fallback);
      const paused = field('play-state','running').toLowerCase() === 'paused';
      const repeat = field('iteration-count','1').toLowerCase();
      const opts = {duration:ms(field('duration','auto').toLowerCase()), delay:ms(field('delay','0s')),
        direction:field('direction','normal').toLowerCase(), fill:field('fill-mode','none').toLowerCase(),
        iterations:repeat === 'infinite' ? Infinity : Number(repeat), composite:field('composition','replace').toLowerCase(),
        pseudoElement:pseudo || null};
      const easing = field('timing-function','ease'), timeline = field('timeline','auto');
      const start = field('range-start','normal'), end = field('range-end','normal');
      const signature = JSON.stringify([opts,easing,timeline,start,end,rule.cssText]);
      let a = previous?.get(key);
      if (a && a._signature === signature) {
        if (paused !== a._paused) { a._paused = paused; if (paused) a.pause(); else a.play(); }
      } else {
        const {KeyframeEffect,CSSAnimation} = playback();
        const effect = new KeyframeEffect(el,keyframes(rule,easing),opts);
        const line = clock(el,timeline);
        if (!a) a = new CSSAnimation(auth,effect,line,name);
        else { a.effect = effect; a.timeline = line; }
        if (start !== 'normal') a.rangeStart = start;
        if (end !== 'normal') a.rangeEnd = end;
        a._signature = signature;
        a._paused = paused;
        if (paused) a.pause(); else a.play();
        a._sampled(a._time() ?? -Infinity,a.playState);
      }
      next.set(key,a);
    }
  }
  B.syncCSSAnimations = function(el) {
    if (!mayAnimate || ((!B.hasKeyframes || (index && !index.frames.size)) && !animations.has(el)) || !(el instanceof Element)) return;
    const previous = animations.get(el);
    if (previous && previous.writes === writes && index) return;
    const idx = styleIndex();
    if (!previous && (!idx.frames.size || (!candidates(el,idx.starts) && !animationText.test(el._attrs.style || '')))) return;
    const next = new Map();
    if (idx.frames.size && el.isConnected) {
      startAnimations(el,'',idx,previous,next);
      if (idx.pseudos) for (const p of idx.pseudos) startAnimations(el,p,idx,previous,next);
    }
    if (previous) for (const [key,a] of previous) if (!next.has(key)) a.cancel();
    if (next.size) { next.writes = writes; animations.set(el,next); }
    else if (previous) animations.delete(el);
  };
)JS"
R"JS(
  // Only the after-change style can start a transition. Test that small set
  // of selectors before doing two full cascades for a class or ID change.
  B.beforeStyleChange = function(el, key, value) {
    if (!el?._parent || !(el instanceof Element) || !el.isConnected) return;
    if (!transitions.has(el) && !transitionText.test((key === 'style' ? value : el._attrs.style) || '')) {
      if (!mayTransition || !styleIndex().transitions.size) return;
      const original = el._attrs;
      let match = false;
      try {
        el._attrs = copyAttrs(original);
        if (value == null) delete el._attrs[key];
        else el._attrs[key] = value;
        const entries = candidates(el,index.transitions);
        if (entries) for (const entry of entries) {
          if (matchParts(el,entry.parts,entry.parts.length-1)) { match = true; break; }
        }
      } finally { el._attrs = original; }
      if (!match) return;
    }
    before.set(el,cascade(el,'',true,true));
  };
  B.afterStyleChange = function(el) {
    if (animations.has(el)) B.syncCSSAnimations(el);
    const old = before.get(el);
    if (!old) return;
    before.delete(el);
    const changed = cascade(el,'',true,true), values = expand(changed);
    const props = values['transition-property'] || ['all'];
    let running = transitions.get(el);
    const clean = (map,key) => (map[key] || '').replace(priority,'').trim();
    const properties = new Set([...Object.keys(old),...Object.keys(changed)]);
    for (const key of properties) {
      if (motionName.test(key)) continue;
      const i = Math.max(props.lastIndexOf(key),props.lastIndexOf('all'));
      const duration = ms(item(values,'transition-duration',i,'0s'));
      const delay = ms(item(values,'transition-delay',i,'0s'));
      const a = running?.get(key);
      if (i < 0 || duration + delay <= 0) { a?.cancel(); continue; }
      const prior = clean(old,key), value = clean(changed,key);
      if (prior === value) continue;
      const from = a ? B.animationValues(el,'',false)?.[key] || prior : prior;
      a?.cancel();
      if (!from || !value || from === value) continue;
      if (item(values,'transition-behavior',i,'normal') !== 'allow-discrete' &&
          !/^(?:transform|translate|rotate|scale|filter|background|fill|stroke)$|color$/.test(key) &&
          !(/^[+-.\d]/.test(from) && /^[+-.\d]/.test(value))) continue;
      const easing = item(values,'transition-timing-function',i,'ease');
      const {KeyframeEffect,CSSTransition} = playback();
      const effect = new KeyframeEffect(el,[{[key]:from},{[key]:value}],{duration,delay,easing,fill:'backwards'});
      const t = new CSSTransition(auth,effect,key);
      hasTransitions = true;
      if (!running) running = new Map();
      transitions.set(el,running);
      running.set(key,t);
      effects.event(t,'run',Math.min(-delay,duration));
      t.play();
      t._sampled(0,t.playState);
    }
  };
  B.detachMotion = function(el) {
    if (!mayAnimate && !hasTransitions && !index) return;
    const cancel = node => {
      const running = animations.get(node), changing = transitions.get(node);
      if (running) {
        for (const a of running.values()) a.cancel();
        animations.delete(node);
      }
      if (changing) for (const t of changing.values()) t.cancel();
      if (node._tag === 'style') B.motionSheetChanged();
    };
    cancel(el);
    walk(el,cancel);
  };
})();
)JS"
