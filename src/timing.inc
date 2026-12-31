R"JS(
const recordTiming = (function (clock) {
  'use strict';
  // QuickJS starts its monotonic clock when it creates the context, after
  // navigation and resource loading. Expose the page's epoch in milliseconds.
  const offset = B.navigationElapsed === undefined ? 0 : Math.max(0,B.navigationElapsed - clock());
  const now = () => offset + clock();
  const origin = Date.now() - now();
  const p = g.performance = {now};
  Object.defineProperty(p,'timeOrigin',{value:origin,enumerable:true});
  const stamp = () => Math.floor(origin + now());
  const start = Math.floor(origin), times = {
    navigationStart:start, unloadEventStart:0, unloadEventEnd:0, redirectStart:0, redirectEnd:0,
    fetchStart:start, domainLookupStart:start, domainLookupEnd:start, connectStart:start,
    connectEnd:start, secureConnectionStart:0, requestStart:start,
    responseStart:Math.floor(origin + (B.responseStart ?? 0)),
    responseEnd:Math.floor(origin + (B.responseEnd ?? 0)), domLoading:stamp(),
    domInteractive:0, domContentLoadedEventStart:0, domContentLoadedEventEnd:0,
    domComplete:0, loadEventStart:0, loadEventEnd:0
  };
  delete B.navigationElapsed;
  delete B.responseStart;
  delete B.responseEnd;
  // Only pages reading the legacy interface need its live property getters.
  let timing;
  Object.defineProperty(p,'timing',{enumerable:true,get() {
    if (!timing) {
      timing = {toJSON:() => ({...times})};
      for (const key of Object.keys(times)) Object.defineProperty(timing,key,{enumerable:true,get:() => times[key]});
    }
    return timing;
  }});
  let entries = [];

  function add(name, entryType, startTime, duration) {
    const entry = Object.freeze({ name, entryType, startTime, duration });
    if (entries.length === 128) entries.shift();
    entries.push(entry);
    return entry;
  }
  function markTime(name) {
    name = String(name);
    for (let i = entries.length - 1; i >= 0; --i) {
      const e = entries[i];
      if (e.entryType === 'mark' && e.name === name) return e.startTime;
    }
    throw new SyntaxError('Unknown performance mark');
  }
  function select(type, name) {
    if (type !== undefined) type = String(type);
    if (name !== undefined) name = String(name);
    return entries.filter(e => (type === undefined || e.entryType === type) &&
                               (name === undefined || e.name === name))
                  .sort((a, b) => a.startTime - b.startTime);
  }
  function clear(type, name) {
    if (name !== undefined) name = String(name);
    entries = entries.filter(e => e.entryType !== type || (name !== undefined && e.name !== name));
  }
  p.mark = function (name) { return add(String(name), 'mark', now(), 0); };
  p.measure = function (name, start, end) {
    const from = start === undefined ? 0 : markTime(start);
    const to = end === undefined ? now() : markTime(end);
    return add(String(name), 'measure', from, to - from);
  };
  p.getEntries = () => select();
  p.getEntriesByType = type => select(String(type));
  p.getEntriesByName = (name, type) => select(type, String(name));
  p.clearMarks = name => clear('mark', name);
  p.clearMeasures = name => clear('measure', name);
  return key => { times[key] = stamp(); };
})(performance.now.bind(performance));
)JS"
