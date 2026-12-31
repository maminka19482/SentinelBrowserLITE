R"JS(
(function (B,web,HTMLFormElement,formFields,formOwner,controlType,disabledControl,dispatch,Event,
           SubmitEvent,validateForm,liveEntry,submitForm) {
  'use strict';
  const {Blob,URLSearchParams,makeBlob} = web;
  const scalar = s => String(s).toWellFormed();
  class File extends Blob {
    #name; #modified;
    constructor(parts,name,options) {
      if (arguments.length < 2) throw new TypeError('Expected file parts and name');
      super(parts,options);
      this.#name = scalar(name);
      this.#modified = options?.lastModified === undefined ? Date.now() : Math.trunc(Number(options.lastModified)) || 0;
    }
    get name() { return this.#name; }
    get lastModified() { return this.#modified; }
    get webkitRelativePath() { return ''; }
    get [Symbol.toStringTag]() { return 'File'; }
  }
  function copyFile(file,name = file.name) { return new File([file],name,{type:file.type,lastModified:file.lastModified}); }
  function entry(name,value,filename) {
    name = scalar(name);
    if (value instanceof File) return [name,filename === undefined ? value : copyFile(value,filename)];
    if (value instanceof Blob) return [name,new File([value],filename === undefined ? 'blob' : filename,{type:value.type})];
    if (filename !== undefined) throw new TypeError('Expected a Blob');
    return [name,scalar(value)];
  }
  const building = new WeakSet(), submitting = new WeakSet();
  function checkSubmitter(form,submitter) {
    if (!(form instanceof HTMLFormElement)) throw new TypeError('Expected a form');
    if (submitter != null) {
      if (!['button','input'].includes(submitter?._tag) || !['submit','image'].includes(controlType(submitter)))
        throw new TypeError('Expected a submit button');
      if (formOwner(submitter) !== form) throw new DOMException('Submitter belongs to another form','NotFoundError');
    }
  }
  function collect(data,form,submitter) {
    if (building.has(form)) throw new DOMException('Form data already being collected','InvalidStateError');
    building.add(form);
    try {
      for (const {field,owner,type} of formFields(form,{})) {
        if (owner !== form || disabledControl(field) || field.closest('datalist')) continue;
        if (type === 'reset' || type === 'button' || (type === 'submit' || type === 'image') && submitter !== field) continue;
        const name = field.name;
        if (type === 'image') {
          const prefix = name ? name + '.' : '';
          data.append(prefix+'x','0'); data.append(prefix+'y','0');
        } else if (name && (type !== 'checkbox' && type !== 'radio' || field.checked)) {
          if (type === 'select') {
            for (const o of field.options) if (o.selected && !disabledControl(o)) data.append(name,o.value);
          } else if (type === 'file') data.append(name,new File([],'',{type:'application/octet-stream'}));
          else data.append(name,type === 'hidden' && name.toLowerCase() === '_charset_' ? 'UTF-8' : field.value);
        }
      }
      dispatch(form,new FormDataEvent('formdata',{formData:data,bubbles:true}));
    } finally { building.delete(form); }
  }
  class FormData {
    #list = [];
    constructor(form,submitter) {
      if (form !== undefined) {
        checkSubmitter(form,submitter);
        collect(this,form,submitter);
      }
    }
    get [Symbol.toStringTag]() { return 'FormData'; }
    append(name,value,filename) {
      if (arguments.length < 2) throw new TypeError('Expected a name and value');
      this.#list.push(entry(name,value,filename));
    }
    set(name,value,filename) {
      if (arguments.length < 2) throw new TypeError('Expected a name and value');
      const pair = entry(name,value,filename);
      const index = this.#list.findIndex(p => p[0] === pair[0]);
      if (index < 0) this.#list.push(pair);
      else {
        this.#list[index] = pair;
        this.#list = this.#list.filter((p,i) => i === index || p[0] !== pair[0]);
      }
    }
    get(name) { name = scalar(name); return this.#list.find(p => p[0] === name)?.[1] ?? null; }
    getAll(name) { name = scalar(name); return this.#list.filter(p => p[0] === name).map(p => p[1]); }
    has(name) { name = scalar(name); return this.#list.some(p => p[0] === name); }
    delete(name) { name = scalar(name); this.#list = this.#list.filter(p => p[0] !== name); }
    *entries() { for (let i = 0; i < this.#list.length; ++i) yield this.#list[i].slice(); }
    *keys() { for (const [k] of this) yield k; }
    *values() { for (const [,v] of this) yield v; }
    forEach(fn,receiver) { for (const [k,v] of this) fn.call(receiver,v,k,this); }
  }
  FormData.prototype[Symbol.iterator] = FormData.prototype.entries;
  class FormDataEvent extends Event {
    #data;
    constructor(type,init) {
      super(type,init);
      if (!(init?.formData instanceof FormData)) throw new TypeError('Expected FormData');
      this.#data = init.formData;
    }
    get formData() { return this.#data; }
    get [Symbol.toStringTag]() { return 'FormDataEvent'; }
  }
  const normalize = s => s.replace(/\r\n|[\r\n]/g,'\r\n');
  function submit(form,submitter,request) {
    checkSubmitter(form,submitter);
    if (!liveEntry(form) || building.has(form)) return;
    if (request) {
      if (submitting.has(form)) return;
      submitting.add(form);
      try {
        if (!form.noValidate && !submitter?.formNoValidate && !validateForm(form)) return;
        const event = new SubmitEvent('submit',{bubbles:true,cancelable:true,submitter});
        if (dispatch(form,event).defaultPrevented || !liveEntry(form)) return;
      } finally { submitting.delete(form); }
    }
    // Handlers may have changed the fields, submitter or destination.
    const data = new FormData();
    collect(data,form,submitter);
    if (!liveEntry(form)) return;
    const method = submitter?.formMethod || form.method;
    const enctype = submitter?._attrs.formenctype ?? form._attrs.enctype;
    if (method === 'dialog' || method === 'post' && /^(multipart\/form-data|text\/plain)$/i.test(enctype)) return;
    const action = submitter?.hasAttribute('formaction') ? submitter.formAction : form.action;
    const target = submitter?._attrs.formtarget ?? form.target;
    const pairs = new URLSearchParams();
    for (const [key,value] of data) pairs.append(normalize(key),normalize(value instanceof File ? value.name : value));
    submitForm(action,pairs.toString(),method === 'post',/^_blank$/i.test(target));
  }
  const quoted = s => s.replace(/[\r\n"]/g,c => c === '"' ? '%22' : c === '\n' ? '%0A' : '%0D');
  function encode(data) {
    // Blob normalizes the MIME type to lowercase. Keep the bytes identical.
    const parts = [], boundary = '----sbl' + B.objectId().toLowerCase();
    for (const [key,value] of data) {
      let header = '--' + boundary + '\r\nContent-Disposition: form-data; name="' + quoted(normalize(key)) + '"';
      if (value instanceof File) header += '; filename="' + quoted(value.name) + '"\r\nContent-Type: ' + (value.type || 'application/octet-stream');
      parts.push(header+'\r\n\r\n',typeof value === 'string' ? normalize(value) : value,'\r\n');
    }
    parts.push('--'+boundary+'--\r\n');
    return new Blob(parts,{type:'multipart/form-data; boundary='+boundary});
  }
  // Split in bytes so binary file content is never decoded as a UTF-8 string.
  function find(bytes,start,seq) {
    for (let i = start; (i = bytes.indexOf(seq[0],i)) !== -1; ++i) {
      let j = 1;
      while (j < seq.length && bytes[i+j] === seq[j]) ++j;
      if (j === seq.length) return i;
    }
    return -1;
  }
  function decode(bytes,type) {
    const data = new FormData();
    if (/^application\/x-www-form-urlencoded\s*(?:;|$)/i.test(type)) {
      for (const [k,v] of new URLSearchParams(B.decode(bytes))) data.append(k,v);
      return data;
    }
    const match = /^multipart\/form-data\s*;.*?\bboundary=(?:"([^"]+)"|([^;\s]+))/i.exec(type);
    if (!match || (match[1] || match[2]).length > 70) throw new TypeError('Invalid form content type');
    const delimiter = B.encode('\r\n--' + (match[1] || match[2]));
    const separator = [13,10,13,10];
    if (find(bytes,0,delimiter.subarray(2)) !== 0) throw new TypeError('Missing form boundary');
    let at = delimiter.length - 2;
    while (bytes[at] === 13 && bytes[at+1] === 10) {
      const split = find(bytes,at+2,separator);
      if (split < 0 || split-at > 8192) break;
      const end = find(bytes,split+4,delimiter);
      if (end < 0) break;
      const headers = B.decode(bytes.subarray(at+2,split));
      const disposition = /^content-disposition:\s*form-data\s*;([^\r\n]+)/im.exec(headers)?.[1];
      const name = /(?:^|;)\s*name="([^"]*)"/i.exec(disposition)?.[1];
      if (name === undefined) break;
      const filename = /(?:^|;)\s*filename="([^"]*)"/i.exec(disposition)?.[1];
      const value = bytes.subarray(split+4,end);
      if (filename === undefined) data.append(name,B.decode(value));
      else {
        const mime = /^content-type:[ \t]*([^\r\n]*)/im.exec(headers)?.[1] || 'text/plain';
        data.append(name,makeBlob(value,mime),filename);
      }
      at = end + delimiter.length;
    }
    if (bytes[at] !== 45 || bytes[at+1] !== 45) throw new TypeError('Invalid multipart form');
    return data;
  }
  return {File,FormData,FormDataEvent,submit,encode,decode,copyFile,isForm:x => x instanceof FormData,isFile:x => x instanceof File};
})
)JS"
