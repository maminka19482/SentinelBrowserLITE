R"JS(
// Keep interface identity separate from the public constructor properties.
// A page can replace window.HTMLDivElement without changing createElement().
class HTMLDivElement extends HTMLElement {}
class HTMLSpanElement extends HTMLElement {}
class HTMLAnchorElement extends HTMLElement {
  get text() { return this.textContent; }
  set text(v) { this.textContent = String(v); }
}
class HTMLAreaElement extends HTMLElement {}
class HTMLOptionElement extends HTMLElement {
  get text() { return this.textContent.replace(/[\t\n\f\r ]+/g,' ').trim(); }
  set text(v) { this.textContent = String(v); }
  get index() { return this.closest('select')?.options.indexOf(this) ?? 0; }
  get form() { return this.closest('select')?.form ?? null; }
  get label() { return this.getAttribute('label') ?? this.text; }
  set label(v) { this.setAttribute('label',v); }
}
class HTMLCanvasElement extends HTMLElement {
  getContext() { return null; }
}
for (const [k,initial] of [['width',300],['height',150]]) {
  Object.defineProperty(HTMLCanvasElement.prototype,k,{enumerable:true,configurable:true,
    get() {
      const value = this.getAttribute(k);
      return /^\s*\+?\d+\s*$/.test(value) && +value <= 2147483647 ? +value : initial;
    },
    set(value) { this.setAttribute(k,value >>> 0); }});
}
class HTMLMediaElement extends HTMLElement {
  get currentSrc() { return this.src; }
  get loop() { return this.hasAttribute('loop'); }
  set loop(value) { this.toggleAttribute('loop',!!value); }
  get muted() { return this.hasAttribute('muted'); }
  set muted(value) { this.toggleAttribute('muted',!!value); }
  get controls() { return this.hasAttribute('controls'); }
  set controls(value) { this.toggleAttribute('controls',!!value); }
  get autoplay() { return this.hasAttribute('autoplay'); }
  set autoplay(value) { this.toggleAttribute('autoplay',!!value); }
}
class HTMLVideoElement extends HTMLMediaElement {}
class HTMLAudioElement extends HTMLMediaElement {}
class HTMLSourceElement extends HTMLElement {}
class HTMLUnknownElement extends HTMLElement {}
for (const cls of [HTMLMediaElement,HTMLSourceElement]) Object.defineProperty(cls.prototype,'src',imageSource);
Object.defineProperty(HTMLVideoElement.prototype,'poster',{
  configurable:true,enumerable:true,
  get() { const s = this.getAttribute('poster'); return s ? resolve(s.trim(),imageBase) : ''; },
  set(v) { this.setAttribute('poster',v); }
});
function linkURL(el) {
  const ref = el.getAttribute('href');
  return ref === null ? null : network().URL.parse(ref,baseURL());
}
for (const cls of [HTMLAnchorElement,HTMLAreaElement]) {
  const proto = cls.prototype;
  Object.defineProperties(proto,{
    href:{enumerable:true,configurable:true,
      get() { return linkURL(this)?.href ?? this.getAttribute('href') ?? ''; },
      set(value) { this.setAttribute('href',value); }},
    origin:{enumerable:true,configurable:true,get() { return linkURL(this)?.origin ?? ''; }},
    toString:{configurable:true,writable:true,value() { return this.href; }}
  });
  for (const key of ['protocol','host','hostname','port','pathname','search','hash']) {
    Object.defineProperty(proto,key,{enumerable:true,configurable:true,
      get() { return linkURL(this)?.[key] ?? (key === 'protocol' ? ':' : ''); },
      set(value) {
        const url = linkURL(this);
        if (url) { url[key] = value; this.href = url.href; }
      }});
  }
  for (const key of ['rel','relList','type'])
    Object.defineProperty(proto,key,Object.getOwnPropertyDescriptor(HTMLLinkElement.prototype,key));
  for (const key of ['target','download','referrerPolicy','hreflang']) {
    const name = key.toLowerCase();
    Object.defineProperty(proto,key,{enumerable:true,configurable:true,
      get() { return this.getAttribute(name) ?? ''; },set(v) { this.setAttribute(name,v); }});
  }
}
Object.assign(g,{HTMLDivElement,HTMLSpanElement,HTMLAnchorElement,HTMLAreaElement,HTMLOptionElement,HTMLCanvasElement,
  HTMLMediaElement,HTMLVideoElement,HTMLAudioElement,HTMLSourceElement,HTMLUnknownElement});
const htmlInterfaces = Object.assign(Object.create(null),{
  div:HTMLDivElement,span:HTMLSpanElement,a:HTMLAnchorElement,area:HTMLAreaElement,option:HTMLOptionElement,
  canvas:HTMLCanvasElement,video:HTMLVideoElement,audio:HTMLAudioElement,source:HTMLSourceElement,
  iframe:HTMLIFrameElement,input:HTMLInputElement,textarea:HTMLTextAreaElement,select:HTMLSelectElement,
  form:HTMLFormElement,button:HTMLButtonElement,link:HTMLLinkElement,style:HTMLStyleElement,script:HTMLScriptElement,
  template:HTMLTemplateElement,img:HTMLImageElement,details:HTMLDetailsElement
});
// Generic semantics for known HTML tags whose specialized members are not
// implemented. Unknown non-custom names have a distinct prototype.
for (const tag of ('abbr address article aside b base bdi bdo blockquote body br caption cite code col colgroup data datalist ' +
  'dd del dfn dialog dl dt em embed fieldset figcaption figure footer h1 h2 h3 h4 h5 h6 head header hgroup hr html i ' +
  'ins kbd label legend li main map mark menu meta meter nav noscript object ol optgroup output p picture pre progress ' +
  'q rp rt ruby s samp search section slot small strong sub summary sup time title track u ul var wbr acronym big ' +
  'center dir font frame frameset listing marquee nobr noembed noframes param plaintext strike tt xmp').split(' '))
  htmlInterfaces[tag] = HTMLElement;
function htmlPrototype(tag) {
  const cls = htmlInterfaces[tag];
  if (cls) return cls.prototype;
  if (tag[0] === 't') {
    const proto = tableElementPrototype(tag);
    if (proto !== HTMLElement.prototype) return proto;
  }
  return tag.includes('-') ? HTMLElement.prototype : HTMLUnknownElement.prototype;
}
)JS"
