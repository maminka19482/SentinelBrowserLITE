R"JS(
(function(B) {
  "use strict";
  const canonical = B.intlCanonical, supported = B.intlSupported, defaultLocale = B.intlDefault;
  const create = B.intlCreate, format = B.intlFormat, compare = B.intlCompare, info = B.intlInfo, list = B.intlList;
  for (const key of ["intlCanonical","intlSupported","intlDefault","intlCreate","intlFormat","intlCompare","intlInfo","intlList"]) delete B[key];
  const records = new WeakMap();
  function getCanonicalLocales(locales) {
    if (locales === undefined) return [];
    if (typeof locales === "string") locales = [locales];
    if (locales === null) throw new TypeError("Invalid locale list");
    const result = [], length = Math.max(0,Math.floor(Number(locales.length) || 0));
    if (length > 128) throw new RangeError("Too many locales");
    for (let i=0; i<length; ++i) {
      if (!(i in Object(locales))) continue;
      const value = locales[i];
      if (typeof value !== "string" && (typeof value !== "object" || value === null)) throw new TypeError("Invalid locale");
      const tag = canonical(String(value));
      if (!result.includes(tag)) result.push(tag);
    }
    return result;
  }
  function supportedLocalesOf(locales, options) {
    if (options !== undefined) choice(Object(options),"localeMatcher",["lookup","best fit"],"best fit");
    return getCanonicalLocales(locales).filter(tag => supported(tag));
  }
  function optionsObject(value) {
    if (value === undefined) return Object.create(null);
    if (value === null) throw new TypeError("Invalid options");
    return Object(value);
  }
  function choice(options, key, values, fallback) {
    let value = options[key];
    if (value === undefined) return fallback;
    value = String(value);
    if (!values.includes(value)) throw new RangeError("Invalid " + key);
    return value;
  }
  function digits(options, key, low, high, fallback) {
    const raw = options[key];
    if (raw === undefined) return fallback;
    const value = Math.floor(Number(raw));
    if (!(value >= low && value <= high)) throw new RangeError("Invalid " + key);
    return value;
  }
  function initialize(self, kind, locales, options, resolved) {
    const list = getCanonicalLocales(locales);
    const locale = list.find(tag => supported(tag)) ?? defaultLocale();
    const token = create(kind,locale,options), native = info(token);
    delete native.pattern;
    records.set(self,{kind,token,resolved:{...resolved,...native}});
    return self;
  }
  function record(self, kind) {
    const state = records.get(self);
    if (!state || state.kind !== kind) throw new TypeError("Incompatible locale formatter");
    return state;
  }
  function NumberFormat(locales, options) {
    const self = new.target ? this : Object.create(NumberFormat.prototype), o = optionsObject(options), config = Object.create(null);
    choice(o,"localeMatcher",["lookup","best fit"],"best fit");
    config.style = choice(o,"style",["decimal","percent","currency"],"decimal");
    config.notation = choice(o,"notation",["standard","scientific","engineering","compact"],"standard");
    config.compactDisplay = choice(o,"compactDisplay",["short","long"],"short");
    config.currencyDisplay = choice(o,"currencyDisplay",["symbol","narrowSymbol","code","name"],"symbol");
    if (o.currency !== undefined) {
      config.currency = String(o.currency).toUpperCase();
      if (!/^[A-Z]{3}$/.test(config.currency)) throw new RangeError("Invalid currency");
    }
    if (config.style === "currency" && !config.currency) throw new TypeError("Currency is required");
    config.minimumIntegerDigits = digits(o,"minimumIntegerDigits",1,21,1);
    for (const key of ["minimumFractionDigits","maximumFractionDigits"]) {
      const value = digits(o,key,0,100,undefined);
      if (value !== undefined) config[key] = value;
    }
    if (config.maximumFractionDigits < config.minimumFractionDigits) throw new RangeError("Invalid fraction digits");
    if (o.minimumSignificantDigits !== undefined || o.maximumSignificantDigits !== undefined) {
      config.minimumSignificantDigits = digits(o,"minimumSignificantDigits",1,21,1);
      config.maximumSignificantDigits = digits(o,"maximumSignificantDigits",1,21,21);
      if (config.maximumSignificantDigits < config.minimumSignificantDigits) throw new RangeError("Invalid significant digits");
    }
    config.useGrouping = o.useGrouping === undefined ? "true" : String(!!o.useGrouping);
    const resolved = {style:config.style,notation:config.notation,useGrouping:config.useGrouping === "true",
      minimumIntegerDigits:config.minimumIntegerDigits};
    if (config.style === "currency") Object.assign(resolved,{currency:config.currency,currencyDisplay:config.currencyDisplay});
    if (config.notation === "compact") resolved.compactDisplay = config.compactDisplay;
    if (config.maximumSignificantDigits) Object.assign(resolved,{minimumSignificantDigits:config.minimumSignificantDigits,maximumSignificantDigits:config.maximumSignificantDigits});
    return initialize(self,0,locales,config,resolved);
  }
  Object.defineProperty(NumberFormat.prototype,"format",{configurable:true,get() {
    const state = record(this,0);
    return state.bound ||= value => format(state.token,Number(value),false);
  }});
  NumberFormat.prototype.formatToParts = function(value) { return format(record(this,0).token,Number(value),true); };
  function DateTimeFormat(locales, options) {
    const self = new.target ? this : Object.create(DateTimeFormat.prototype), o = optionsObject(options), config = Object.create(null), resolved = {};
    choice(o,"localeMatcher",["lookup","best fit"],"best fit");
    const pieces = {weekday:["EEEEE","EEE","EEEE"],era:["GGGGG","G","GGGG"],year:["yy","y"],
      month:["MM","M","MMMMM","MMM","MMMM"],day:["dd","d"],hour:["jj","j"],minute:["mm","m"],second:["ss","s"],
      timeZoneName:["z","zzzz","O","OOOO","v","vvvv"]};
    const styles = {weekday:["narrow","short","long"],era:["narrow","short","long"],year:["2-digit","numeric"],
      month:["2-digit","numeric","narrow","short","long"],day:["2-digit","numeric"],hour:["2-digit","numeric"],
      minute:["2-digit","numeric"],second:["2-digit","numeric"],
      timeZoneName:["short","long","shortOffset","longOffset","shortGeneric","longGeneric"]};
    let skeleton = "";
    for (const key of Object.keys(pieces)) {
      const value = choice(o,key,styles[key],undefined);
      if (value !== undefined) { resolved[key] = value; skeleton += pieces[key][styles[key].indexOf(value)]; }
    }
    const fraction = digits(o,"fractionalSecondDigits",1,3,undefined);
    if (fraction !== undefined) { skeleton += "S".repeat(fraction); resolved.fractionalSecondDigits = fraction; }
    const dateStyle = choice(o,"dateStyle",["full","long","medium","short"],undefined);
    const timeStyle = choice(o,"timeStyle",["full","long","medium","short"],undefined);
    if (dateStyle || timeStyle) {
      if (skeleton) throw new TypeError("Styles cannot be combined with date components");
      if (dateStyle) { resolved.dateStyle = dateStyle; skeleton += ({full:"EEEEyMMMMd",long:"yMMMMd",medium:"yMMMd",short:"yMd"})[dateStyle]; }
      if (timeStyle) { resolved.timeStyle = timeStyle; skeleton += ({full:"jmmsszzzz",long:"jmmssz",medium:"jmmss",short:"jmm"})[timeStyle]; }
    } else if (!skeleton) { skeleton = "yMd"; Object.assign(resolved,{year:"numeric",month:"numeric",day:"numeric"}); }
    let cycle = choice(o,"hourCycle",["h11","h12","h23","h24"],undefined);
    if (o.hour12 !== undefined) cycle = o.hour12 ? "h12" : "h23";
    if (skeleton.includes("j") && cycle) {
      skeleton = skeleton.replaceAll("j",({h11:"K",h12:"h",h23:"H",h24:"k"})[cycle]);
      resolved.hourCycle = cycle; resolved.hour12 = cycle === "h11" || cycle === "h12";
    }
    if (o.timeZone !== undefined) {
      config.timeZone = String(o.timeZone);
      if (/^(utc|etc\/utc|etc\/gmt|gmt)$/i.test(config.timeZone)) config.timeZone = "UTC";
    }
    config.skeleton = skeleton;
    return initialize(self,1,locales,config,resolved);
  }
  Object.defineProperty(DateTimeFormat.prototype,"format",{configurable:true,get() {
    const state = record(this,1);
    return state.bound ||= value => format(state.token,value === undefined ? Date.now() : Number(value),false);
  }});
  DateTimeFormat.prototype.formatToParts = function(value) { return format(record(this,1).token,value === undefined ? Date.now() : Number(value),true); };
  function Collator(locales, options) {
    const self = new.target ? this : Object.create(Collator.prototype), o = optionsObject(options), config = Object.create(null);
    choice(o,"localeMatcher",["lookup","best fit"],"best fit");
    config.usage = choice(o,"usage",["sort","search"],"sort");
    config.sensitivity = choice(o,"sensitivity",["base","accent","case","variant"],"variant");
    config.numeric = String(!!o.numeric); config.ignorePunctuation = String(!!o.ignorePunctuation);
    return initialize(self,2,locales,config,{usage:config.usage,sensitivity:config.sensitivity,
      numeric:config.numeric === "true",ignorePunctuation:config.ignorePunctuation === "true",collation:"default",caseFirst:"false"});
  }
  Object.defineProperty(Collator.prototype,"compare",{configurable:true,get() {
    const state = record(this,2);
    return state.bound ||= (a,b) => compare(state.token,String(a),String(b));
  }});
)JS"
R"JS(
  class RelativeTimeFormat {
    constructor(locales, options) {
      const o = optionsObject(options), config = Object.create(null);
      choice(o,"localeMatcher",["lookup","best fit"],"best fit");
      config.style = choice(o,"style",["long","short","narrow"],"long");
      config.numeric = choice(o,"numeric",["always","auto"],"always");
      initialize(this,3,locales,config,{style:config.style,numeric:config.numeric,numberingSystem:"latn"});
    }
    format(value, unit) {
      const normalized = String(unit).replace(/s$/,"");
      return format(record(this,3).token,Number(value),false,normalized);
    }
    formatToParts(value, unit) {
      const normalized = String(unit).replace(/s$/,"");
      return format(record(this,3).token,Number(value),true,normalized).map(part =>
        part.type === "literal" ? part : {...part,unit:normalized});
    }
  }
  class ListFormat {
    constructor(locales, options) {
      const o = optionsObject(options), config = Object.create(null);
      choice(o,"localeMatcher",["lookup","best fit"],"best fit");
      config.type = choice(o,"type",["conjunction","disjunction","unit"],"conjunction");
      config.style = choice(o,"style",["long","short","narrow"],"long");
      initialize(this,4,locales,config,{type:config.type,style:config.style});
    }
    format(values) { return list(record(this,4).token,listStrings(values),false); }
    formatToParts(values) { return list(record(this,4).token,listStrings(values),true); }
  }
  function listStrings(values) {
    const strings = [];
    if (values !== undefined) for (const value of values) {
      if (typeof value !== "string") throw new TypeError("List elements must be strings");
      if (strings.length === 128) throw new RangeError("List too large");
      strings.push(value);
    }
    return strings;
  }
  for (const [Constructor,kind,name] of [[NumberFormat,0,"NumberFormat"],[DateTimeFormat,1,"DateTimeFormat"],[Collator,2,"Collator"],
    [RelativeTimeFormat,3,"RelativeTimeFormat"],[ListFormat,4,"ListFormat"]]) {
    Object.defineProperty(Constructor,"supportedLocalesOf",{configurable:true,writable:true,value:supportedLocalesOf});
    Object.defineProperty(Constructor.prototype,"resolvedOptions",{configurable:true,writable:true,value:function() { return {...record(this,kind).resolved}; }});
    Object.defineProperty(Constructor.prototype,Symbol.toStringTag,{configurable:true,value:"Intl."+name});
    for (const key of Object.keys(Constructor.prototype)) Object.defineProperty(Constructor.prototype,key,{enumerable:false});
  }
  const Intl = {getCanonicalLocales,NumberFormat,DateTimeFormat,Collator,RelativeTimeFormat,ListFormat};
  Object.defineProperty(Intl,Symbol.toStringTag,{configurable:true,value:"Intl"});
  return {Intl};
})
)JS"
