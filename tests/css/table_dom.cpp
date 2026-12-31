#include "fixture.h"

CSS_TEST(table_dom) {
    const auto result = css_script(R"JS(
        function check(value, message) { if (!value) throw Error(message); }
        function invalid(f) {
            try { f(); } catch (e) {
                check(e instanceof DOMException && e.name === 'IndexSizeError' && e.code === 1, String(e));
                return;
            }
            throw Error('expected IndexSizeError');
        }
        try {
            const el = tag => document.createElement(tag);
            const table = el('table'), rows = table.rows, bodies = table.tBodies;
            document.body.append(table);
            check(table instanceof HTMLTableElement && table instanceof HTMLElement, 'table type');
            check(rows instanceof HTMLCollection && rows === table.rows && bodies === table.tBodies, 'collections');
            check(!('insertRow' in el('title')) && !('insertCell' in table), 'prototype scope');
            invalid(() => table.insertRow(-2));
            invalid(() => table.insertRow(1));
            invalid(() => table.deleteRow(0));
            table.deleteRow(-1);
            check(!rows.length && !table.firstChild, 'invalid insertion was not atomic');
            const first = table.insertRow(0), body = bodies.item(0), sectionRows = body.rows;
            check(body instanceof HTMLTableSectionElement && body.tagName === 'TBODY', 'implicit body');
            check(first instanceof HTMLTableRowElement && first.parentNode === body, 'row type');
            check(rows.length === 1 && sectionRows === body.rows && sectionRows[0] === first, 'live rows');
            check(first.rowIndex === 0 && first.sectionRowIndex === 0, 'row indexes');
            const cells = first.cells, th = el('th');
            first.append(' ', th, el('span'));
            th.id = 'label';
            check(th instanceof HTMLTableCellElement && th.cellIndex === 0, 'heading cell');
            const tail = first.insertCell(), lead = first.insertCell('0'), middle = first.insertCell(2.8);
            tail.name = 'value';
            tail.textContent = 'value & units';
            check(lead.tagName === 'TD' && lead instanceof HTMLTableCellElement, 'data cell');
            check(first.cells === cells && cells.length === 4 && cells[2] === middle, 'filtered cells');
            check(th.cellIndex === 1 && cells.label === th && cells.namedItem('value') === tail, 'named cells');
            check(cells.namedItem('') === null && cells.item(-1) === null && cells[4] === undefined, 'missing cells');
            check('label' in cells && 3 in cells && !(4 in cells), 'lookup');
            check(Object.keys(cells).join() === '0,1,2,3' && [...cells][3] === tail, 'enumeration');
            invalid(() => first.insertCell(5));
            invalid(() => first.insertCell(-2));
            invalid(() => first.deleteCell(4));
            const iter = cells[Symbol.iterator]();
            check(iter.next().value === lead, 'iterator start');
            first.deleteCell(1);
            check(iter.next().value === middle, 'live iterator');
            check(th.cellIndex === -1 && !cells.label && middle.cellIndex === 1, 'cell deletion');
            invalid(() => body.insertRow(2));
            invalid(() => body.insertRow(-3));
            const second = body.insertRow(undefined), start = body.insertRow(null);
            check(sectionRows[0] === start && sectionRows[2] === second, 'section indexes');
            body.deleteRow(0);
            check(start.rowIndex === -1 && start.sectionRowIndex === -1, 'removed row');
            const foot = el('tfoot'), head = el('thead'), direct = el('tr');
            table.prepend(foot);
            table.append(direct, head);
            const end = foot.insertRow(), top = head.insertRow();
            check(rows[0] === top && rows[1] === first && rows[3] === direct && rows[4] === end, 'table order');
            check(direct.sectionRowIndex === 3 && second.rowIndex === 2 && second.sectionRowIndex === 1, 'mixed rows');
            const last = table.insertRow(rows.length), header = table.insertRow(0);
            check(last.parentNode === foot && header.parentNode === head && head.rows[0] === header, 'row parents');
            table.deleteRow(-1);
            check(last.parentNode === null && foot.rows[0] === end, 'table deletion');
            const nested = el('table');
            middle.append(nested);
            nested.insertRow().insertCell();
            check(rows.length === 6 && cells.length === 3 && bodies.length === 1, 'nested tables excluded');
            const clone = table.cloneNode(true);
            check(clone.rows.length === rows.length && clone.rows[2].cells.length === 3, 'cloning');
            const other = el('table');
            other.innerHTML = '<tbody></tbody><tfoot></tfoot>';
            const target = other.createTBody();
            check(target.nextSibling.tagName === 'TFOOT' && other.tBodies[1] === target, 'body placement');
            check(other.insertRow().parentNode === target, 'last empty body');
            target.append(second);
            check(sectionRows.length === 1 && second.rowIndex === 1 && rows.length === 5, 'moved row');
            other.innerHTML = '';
            check(second.rowIndex === -1 && second.sectionRowIndex === 1, 'detached section');
            document.title = 'ok';
        } catch (e) { document.title = String(e) + e.stack; }
    )JS");
    if (result.title != "ok") std::fprintf(stderr, "%s\n", result.title.c_str());
    CHECK(result.title == "ok");
    CHECK(result.html.find("value &amp; units") != std::string::npos);
}
