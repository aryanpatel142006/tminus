import type { Compiled, Reads } from './engine';

interface Row { name: string; atOpen: boolean; label: boolean; reads: Reads[] }

const PAST = 9; // bars drawn one by one before the current one; older ones are folded into a count

/** What each output reads, also for signals that were rejected: then from the largest checked piece of its line. */
export function rows(source: string, c: Compiled): Row[] {
  if (c.errors.length === 0) return c.outputs;
  const out: Row[] = [];
  let at = 0;
  for (const line of source.split('\n')) {
    const m = /^\s*signal\s+(at\s+(open|close)\s+)?([A-Za-z_]\w*)\s*=/.exec(line);
    if (m) {
      const from = at + m[0].length, to = at + line.length;
      const facts = c.facts.filter((f) => f.from >= from && f.to <= to).sort((a, b) => b.to - b.from - (a.to - a.from));
      if (facts[0]) out.push({ name: m[3]!, atOpen: m[2] === 'open', label: false, reads: facts[0].reads });
    }
    at += line.length + 1;
  }
  return out;
}

/** Known too late for this row? Time is in half bars from the open of the current one. */
export const tooLate = (row: Row, r: Reads, bar: number) => 2 * (bar + r.delay) + (r.atOpen ? 0 : 1) > (row.atOpen ? 0 : 1);

const plural = (n: number) => `${n} ${n === 1 ? 'bar' : 'bars'}`;

function sentence(row: Row, r: Reads): string {
  const endless = r.first < -1e6;
  const place = (n: number) => (n === 0 ? 'the current bar' : n < 0 ? `${plural(-n)} ago` : `${plural(n)} ahead`);
  const range = r.first === r.last ? place(r.last) : `${endless ? 'the first bar' : place(r.first)} to ${place(r.last)}`;
  return `${row.name} reads ${r.column}: ${range}.${!row.label && tooLate(row, r, r.last) ? ' Some of this is not known in time.' : ''}`;
}

export function drawRuler(parent: HTMLElement, list: Row[]) {
  parent.replaceChildren();
  if (list.length === 0) {
    const p = document.createElement('p');
    p.className = 'empty';
    p.textContent = 'Write a line that starts with “signal” to see which bars it uses.';
    parent.append(p);
    return;
  }
  for (const row of list) {
    const ahead = Math.min(6, Math.max(3, ...row.reads.map((r) => r.last + 1)));
    const block = document.createElement('div');
    block.className = 'ruler-block';
    block.style.setProperty('--cells', String(PAST + 1 + ahead));
    const title = document.createElement('p');
    title.className = 'ruler-title';
    const strong = document.createElement('strong');
    strong.textContent = row.name;
    title.append(strong, row.label ? ' is a label, so it may look ahead' : ` is decided at the ${row.atOpen ? 'open' : 'close'} of bar t`);
    block.append(title);

    const grid = document.createElement('div');
    grid.className = 'ruler';
    grid.setAttribute('aria-hidden', 'true');
    // The line sits where the decision is made: after the current bar, or at its start.
    grid.style.setProperty('--now', String(PAST + (row.atOpen ? 0 : 1)));
    for (const r of row.reads) {
      const name = document.createElement('span');
      name.className = 'column';
      name.textContent = r.column;
      if (r.delay > 0) name.append(Object.assign(document.createElement('small'), { textContent: `${plural(r.delay)} late` }));
      if (r.first < -PAST) name.append(Object.assign(document.createElement('small'), { textContent: r.first < -1e6 ? 'all earlier bars' : `back to −${-r.first}` }));
      grid.append(name);
      const cells = document.createElement('div');
      cells.className = 'cells';
      for (let bar = -PAST; bar <= ahead; ++bar) {
        const cell = document.createElement('i');
        if (bar >= r.first && bar <= r.last) cell.className = row.label && bar > 0 ? 'label' : tooLate(row, r, bar) ? 'late' : 'read';
        else if (row.atOpen ? bar >= 0 : bar > 0) cell.className = 'unknown';
        if (bar === -PAST && r.first < -PAST) cell.className += ' more';
        cells.append(cell);
      }
      grid.append(cells);
    }
    const axis = document.createElement('div');
    axis.className = 'cells axis';
    for (let bar = -PAST; bar <= ahead; ++bar)
      axis.append(Object.assign(document.createElement('i'), { textContent: bar === 0 ? 't' : bar % 3 === 0 || bar === 1 ? (bar > 0 ? `+${bar}` : `−${-bar}`) : '' }));
    grid.append(document.createElement('span'), axis);
    block.append(grid);
    const text = document.createElement('p');
    text.className = 'hidden';
    text.textContent = row.reads.map((r) => sentence(row, r)).join(' ');
    block.append(text);
    parent.append(block);
  }
}
