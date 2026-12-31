R"JS(
/* Table collections are created only on first access. Read the current tree on
   demand so mutations through ordinary Node methods are visible immediately. */
const tableElementPrototype = (() => {
  function direct(parent, tag, result = []) {
    const children = objectChildren(parent);
    if (children) for (const child of children) {
      if (child._tag === tag || (tag === 'td' && child._tag === 'th')) result.push(child);
    }
    return result;
  }
  function rows(parent) {
    if (parent._tag !== 'table') return direct(parent, 'tr');
    const result = [], children = objectChildren(parent);
    if (!children) return result;
    // Direct rows and body sections share tree order, between heads and feet.
    for (const group of ['thead', 'tbody', 'tfoot']) for (const child of children) {
      if (child._tag === group) direct(child, 'tr', result);
      else if (group === 'tbody' && child._tag === 'tr') result.push(child);
    }
    return result;
  }
  function indexError() { throw new DOMException('Table index out of range', 'IndexSizeError'); }
  function insert(parent, tag, index) {
    index |= 0;
    if (index < -1) indexError();
    if (index === -1) return adopt(parent, makeElement(tag));
    const list = direct(parent, tag);
    if (index > list.length) indexError();
    return adopt(parent, makeElement(tag), list[index]);
  }
  function drop(list, index) {
    if (index < -1 || index >= list.length) indexError();
    const node = list[index === -1 ? list.length - 1 : index];
    if (node) { unlink(node); mark(); }
  }
  class HTMLTableElement extends HTMLElement {
    get rows() { return this._rows ||= collection(() => rows(this)); }
    get tBodies() { return this._tBodies ||= collection(() => direct(this, 'tbody')); }
    createTBody() {
      const bodies = direct(this, 'tbody');
      return adopt(this, makeElement('tbody'), bodies[bodies.length - 1]?.nextSibling);
    }
    insertRow(index = -1) {
      index |= 0;
      const list = rows(this);
      if (index < -1 || index > list.length) indexError();
      const row = makeElement('tr');
      if (!list.length) {
        const bodies = direct(this, 'tbody');
        if (bodies.length) return adopt(bodies[bodies.length - 1], row);
        const body = makeElement('tbody');
        adopt(body, row);
        adopt(this, body);
        return row;
      }
      const before = list[index];
      return adopt((before || list[list.length - 1])._parent, row, before);
    }
    deleteRow(index) {
      if (!arguments.length) throw new TypeError('Missing index');
      index |= 0;
      drop(rows(this), index);
    }
  }
  class HTMLTableSectionElement extends HTMLElement {
    get rows() { return this._rows ||= collection(() => rows(this)); }
    insertRow(index = -1) { return insert(this, 'tr', index); }
    deleteRow(index) {
      if (!arguments.length) throw new TypeError('Missing index');
      index |= 0;
      drop(direct(this, 'tr'), index);
    }
  }
  class HTMLTableRowElement extends HTMLElement {
    get cells() { return this._cells ||= collection(() => direct(this, 'td')); }
    get rowIndex() {
      const parent = this._parent, table = parent instanceof HTMLTableSectionElement ? parent._parent : parent;
      return table?._tag === 'table' ? rows(table).indexOf(this) : -1;
    }
    get sectionRowIndex() {
      const parent = this._parent;
      return parent instanceof HTMLTableSectionElement || parent?._tag === 'table' ? rows(parent).indexOf(this) : -1;
    }
    insertCell(index = -1) { return insert(this, 'td', index); }
    deleteCell(index) {
      if (!arguments.length) throw new TypeError('Missing index');
      index |= 0;
      drop(direct(this, 'td'), index);
    }
  }
  class HTMLTableCellElement extends HTMLElement {
    get cellIndex() { return this._parent?._tag === 'tr' ? direct(this._parent, 'td').indexOf(this) : -1; }
  }
  Object.assign(g, {HTMLTableElement, HTMLTableSectionElement, HTMLTableRowElement, HTMLTableCellElement});
  return function (tag) {
    switch (tag) {
      case 'table': return HTMLTableElement.prototype;
      case 'thead': case 'tbody': case 'tfoot': return HTMLTableSectionElement.prototype;
      case 'tr': return HTMLTableRowElement.prototype;
      case 'td': case 'th': return HTMLTableCellElement.prototype;
      default: return HTMLElement.prototype;
    }
  };
})();
)JS"
