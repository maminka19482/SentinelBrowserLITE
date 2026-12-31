R"JS(
  function view(value) {
    if (value instanceof ArrayBuffer) return new Uint8Array(value);
    if (!ArrayBuffer.isView(value)) throw new TypeError('Expected a buffer or view');
    return new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
  }
  function concat(chunks) {
    if (chunks.length === 1) return chunks[0];
    let size = 0;
    for (const chunk of chunks) size += chunk.byteLength;
    const bytes = new Uint8Array(size);
    let at = 0;
    for (const chunk of chunks) { bytes.set(chunk, at); at += chunk.byteLength; }
    return bytes;
  }
  class TextEncoder {
    get encoding() { return 'utf-8'; }
    get [Symbol.toStringTag]() { return 'TextEncoder'; }
    encode(value = '') { return B.encode(String(value).toWellFormed()); }
    encodeInto(value, destination) {
      if (!(destination instanceof Uint8Array)) throw new TypeError('Expected Uint8Array');
      const input = String(value).toWellFormed();
      let read = 0, written = 0;
      for (const ch of input) {
        const c = ch.codePointAt(0), length = c < 128 ? 1 : c < 2048 ? 2 : c <= 65535 ? 3 : 4;
        if (written + length > destination.length) break;
        read += ch.length;
        written += length;
      }
      destination.set(B.encode(input.slice(0,read)));
      return { read, written };
    }
  }
  class TextDecoder {
    #rest;
    #started = false;
    #fatal;
    #ignore;
    constructor(label = 'utf-8', options) {
      if (!/^(utf-?8|unicode-1-1-utf-8|unicode11utf8|unicode20utf8|x-unicode20utf8)$/i.test(String(label).trim()))
        throw new RangeError('Only UTF-8 is available');
      this.#fatal = !!options?.fatal;
      this.#ignore = !!options?.ignoreBOM;
    }
    get [Symbol.toStringTag]() { return 'TextDecoder'; }
    get encoding() { return 'utf-8'; }
    get fatal() { return this.#fatal; }
    get ignoreBOM() { return this.#ignore; }
    decode(input = new Uint8Array(), options) {
      let bytes = view(input);
      if (this.#rest) { bytes = concat([this.#rest, bytes]); this.#rest = null; }
      const stream = !!options?.stream;
      if (stream && bytes.length) {
        // Keep only a valid, incomplete UTF-8 prefix for the next chunk.
        let at = bytes.length - 1;
        while (at && at > bytes.length - 4 && (bytes[at] & 192) === 128) --at;
        const c = bytes[at], next = bytes[at+1];
        const size = c < 194 || c > 244 ? 1 : c < 224 ? 2 : c < 240 ? 3 : 4;
        if (bytes.length - at < size && !(c === 224 && next < 160 || c === 237 && next > 159 ||
            c === 240 && next < 144 || c === 244 && next > 143)) {
          this.#rest = bytes.slice(at);
          bytes = bytes.subarray(0,at);
        }
      }
      const ignore = this.#ignore || this.#started;
      this.#started = stream && (this.#started || bytes.length > 0);
      try { return B.decode(bytes, ignore, this.#fatal); }
      catch (err) { this.#started = false; this.#rest = null; throw err; }
    }
  }

  // The loader delivers a complete, bounded response. A byte reader exposes
  // that response in one chunk, with independent locks for cloned bodies.
  const streams = new WeakMap();
  function take(stream) {
    if (!stream) return new Uint8Array();
    const s = streams.get(stream);
    if (s.lock || s.used) throw new TypeError('Body already used or locked');
    s.used = true;
    const data = s.data;
    s.data = null;
    return data;
  }
  // A response freshly delivered by the loader has exclusive ownership of
  // the full buffer. A blob, clone or tee can still reference the same bytes.
  function takeMutable(stream) {
    const bytes = take(stream);
    if (!stream || streams.get(stream).owned) return bytes;
    return bytes instanceof Uint8Array ? bytes.slice() : bytes.then(data => data.slice());
  }
  function share(stream) {
    if (!stream) return null;
    const s = streams.get(stream);
    if (s.used || s.lock) throw new TypeError('Body already used or locked');
    s.owned = false;
    return new ByteStream(s.data);
  }
  class ByteStream {
    constructor(data,owned = false) { streams.set(this, {data, owned, used:false, lock:null}); }
    get locked() { return !!streams.get(this).lock; }
    async cancel() {
      if (this.locked) throw new TypeError('Body is locked');
      const s = streams.get(this);
      s.used = true; s.data = null;
    }
    getReader(options) {
      if (this.locked || options?.mode != null) throw new TypeError('Byte reader unavailable');
      const s = streams.get(this);
      let done, fail, pending = 0;
      const closed = new Promise((resolve,reject) => { done = resolve; fail = reject; });
      closed.catch(() => {});
      if (s.used) done();
      return s.lock = {
        closed,
        async read() {
          if (s.lock !== this) throw new TypeError('Reader released');
          if (s.used) { await closed; return {value:undefined, done:true}; }
          s.used = true;
          const data = s.data; s.data = null;
          ++pending;
          try {
            const bytes = await data;
            done();
            return bytes.length ? {value:s.owned ? bytes : bytes.slice(), done:false} : {value:undefined, done:true};
          } catch (e) { fail(e); throw e; }
          finally { --pending; }
        },
        async cancel() {
          if (s.lock !== this) throw new TypeError('Reader released');
          s.used = true; s.data = null; done();
        },
        releaseLock() {
          if (s.lock !== this) return;
          if (pending) throw new TypeError('Pending read');
          s.lock = null;
          fail(new TypeError('Reader released'));
        }
      };
    }
    tee() {
      const data = take(this);
      streams.get(this).lock = true;
      return [new ByteStream(data), new ByteStream(data)];
    }
    pipeThrough(transform) {
      if (this.locked || transform.writable.locked) throw new TypeError('Stream locked');
      const result = transform.readable;
      this.pipeTo(transform.writable).catch(() => {});
      return result;
    }
    async pipeTo(destination) {
      if (this.locked) throw new TypeError('Body is locked');
      const writer = destination.getWriter(), reader = this.getReader();
      try {
        const {done,value} = await reader.read();
        if (!done) await writer.write(value);
        await writer.close();
      } catch (e) {
        await writer.abort(e);
        throw e;
      } finally { reader.releaseLock(); writer.releaseLock(); }
    }
    async *[Symbol.asyncIterator]() {
      const reader = this.getReader();
      try {
        const {done,value} = await reader.read();
        if (!done) yield value;
      } finally { reader.releaseLock(); }
    }
  }
  // Buffer small writes until the final checksum is available. The native
  // decoder rejects truncation, trailing bytes and oversized output.
  class DecompressionStream {
    #readable;
    #writable;
    constructor(format) {
      const bits = new Map([['deflate',15],['gzip',31],['deflate-raw',-15]]).get(String(format));
      if (!bits) throw new TypeError('Unsupported compression format');
      let resolve, reject, lock = null, finished = false, chunks = [], length = 0;
      const output = new Promise((ok,fail) => { resolve = ok; reject = fail; });
      output.catch(() => {});
      this.#readable = new ByteStream(output);
      function abort(reason) { if (!finished) { finished = true; chunks = []; reject(reason); } }
      this.#writable = {
        get locked() { return !!lock; },
        async abort(reason) { if (lock) throw new TypeError('Stream locked'); abort(reason); },
        getWriter() {
          if (lock) throw new TypeError('Stream locked');
          return lock = {
            async write(chunk) {
              if (lock !== this || finished) throw new TypeError('Closed writer');
              try {
                const bytes = view(chunk);
                if ((length += bytes.length) > 4 * 1024 * 1024) throw new RangeError('Compressed data limit');
                if (bytes.length) chunks.push(bytes.slice());
              } catch (e) { abort(e); throw e; }
            },
            async close() {
              if (lock !== this || finished) throw new TypeError('Closed writer');
              try {
                const data = concat(chunks);
                chunks = [];
                resolve(new Uint8Array(B.inflate(data, bits)));
                finished = true;
              } catch (e) { abort(e); throw e; }
            },
            async abort(reason) { if (lock !== this) throw new TypeError('Writer released'); abort(reason); },
            releaseLock() { if (lock === this) lock = null; }
          };
        }
      };
    }
    get readable() { return this.#readable; }
    get writable() { return this.#writable; }
    get [Symbol.toStringTag]() { return 'DecompressionStream'; }
  }
)JS"
