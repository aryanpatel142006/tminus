const view = new DataView(new ArrayBuffer(8));
export function bitsOf(x: number): string {
  view.setFloat64(0, x);
  return view.getUint32(0).toString(2).padStart(32, '0') + view.getUint32(4).toString(2).padStart(32, '0');
}

/** The latest value of both engines, as its 64 bits. */
export class BitView {
  private rows: { value: HTMLElement; cells: HTMLElement[] }[] = [];
  private where: HTMLElement;
  constructor(parent: HTMLElement) {
    this.where = Object.assign(document.createElement('p'), { className: 'bits-title' });
    parent.append(this.where);
    for (const name of ['history', 'live']) {
      const row = Object.assign(document.createElement('div'), { className: `bits-row ${name}` });
      const value = Object.assign(document.createElement('span'), { className: 'bits-value' });
      const cells = Object.assign(document.createElement('div'), { className: 'bits-cells' });
      cells.setAttribute('aria-hidden', 'true');
      const list = Array.from({ length: 64 }, () => document.createElement('i'));
      cells.append(...list);
      row.append(Object.assign(document.createElement('span'), { className: 'bits-name', textContent: name }), value, cells);
      parent.append(row);
      this.rows.push({ value, cells: list });
    }
  }
  show(where: string, history: number, live: number) {
    this.where.textContent = where;
    const pair = [bitsOf(history), bitsOf(live)];
    [history, live].forEach((x, k) => {
      const row = this.rows[k]!;
      row.value.textContent = Number.isNaN(x) ? 'missing' : String(x).replace('-', '−');
      row.cells.forEach((cell, i) => { cell.className = (pair[k]![i] === '1' ? 'one' : '') + (pair[0]![i] !== pair[1]![i] ? ' wrong' : ''); });
    });
  }
}
