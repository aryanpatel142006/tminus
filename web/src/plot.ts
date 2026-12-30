import { ROWS } from './engine';

const css = (name: string) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();

export interface View { history: Float64Array; live: Float64Array; before?: Float64Array; head: number; late: number; blocked: boolean }

/** The signal over time, with a line at the bar the live engine has reached. */
export class Plot {
  private context: CanvasRenderingContext2D;
  private pattern: CanvasPattern | null = null;
  private width = 0;
  private height = 0;
  hover = -1;
  view: View = { history: new Float64Array(ROWS).fill(NaN), live: new Float64Array(ROWS).fill(NaN), head: 0, late: 0, blocked: true };

  constructor(private canvas: HTMLCanvasElement) {
    this.context = canvas.getContext('2d')!;
    new ResizeObserver(() => this.resize()).observe(canvas.parentElement!);
    this.resize();
  }

  private resize() {
    const box = this.canvas.parentElement!.getBoundingClientRect();
    const ratio = Math.min(3, window.devicePixelRatio || 1);
    this.width = box.width;
    this.height = box.height;
    this.canvas.width = Math.round(box.width * ratio);
    this.canvas.height = Math.round(box.height * ratio);
    this.context.setTransform(ratio, 0, 0, ratio, 0, 0);
    const tile = document.createElement('canvas');
    tile.width = tile.height = 8 * ratio;
    const t = tile.getContext('2d')!;
    t.scale(ratio, ratio);
    t.strokeStyle = css('--hatch');
    t.lineWidth = 1;
    t.beginPath();
    for (const o of [-8, 0, 8]) { t.moveTo(o, 8); t.lineTo(o + 8, 0); }
    t.stroke();
    this.pattern = this.context.createPattern(tile, 'repeat');
    this.pattern?.setTransform(new DOMMatrix().scale(1 / ratio));
    this.draw();
  }

  private static readonly left = 48;
  private x(row: number) { return Plot.left + (row / (ROWS - 1)) * (this.width - Plot.left - 12); }
  rowAt(px: number) { return Math.round(Math.min(1, Math.max(0, (px - Plot.left) / (this.width - Plot.left - 12))) * (ROWS - 1)); }

  draw() {
    const { context: c, width: w, height: h, view: v } = this;
    c.clearRect(0, 0, w, h);
    const top = 16, bottom = h - 26;
    const now = v.blocked ? Plot.left : this.x(Math.max(0, v.head - 1));

    c.fillStyle = css('--unknown');
    c.fillRect(now, 0, w - now, bottom + 8);
    if (this.pattern) { c.fillStyle = this.pattern; c.fillRect(now, 0, w - now, bottom + 8); }

    c.font = `500 13px 'Overpass Variable', sans-serif`;
    c.textBaseline = 'middle';
    c.fillStyle = css('--quiet');
    c.textAlign = 'center';
    for (let bar = 0; bar < ROWS; bar += w < 560 ? 200 : 100) c.fillText(bar === 0 ? 'bar 0' : String(bar), this.x(bar) + (bar === 0 ? 8 : 0), h - 8);
    if (v.blocked) return;

    let low = Infinity, high = -Infinity;
    for (const list of [v.history, v.before]) if (list) for (const y of list) if (y === y) { low = Math.min(low, y); high = Math.max(high, y); }
    if (low > high) {
      c.fillText('Every value is missing for this stock.', w / 2, h / 2);
      return;
    }
    if (low === high) { low -= 1; high += 1; }
    const y = (value: number) => bottom - ((value - low) / (high - low)) * (bottom - top);

    // Two or three round numbers on the axis
    const step = 10 ** Math.floor(Math.log10(high - low));
    const unit = [5, 2, 1, 0.5].map((k) => k * step).find((k) => (high - low) / k >= 2)!;
    c.textAlign = 'right';
    c.lineWidth = 1;
    for (let g = Math.ceil(low / unit) * unit; g <= high + unit * 1e-9; g += unit) {
      c.strokeStyle = css('--line');
      c.beginPath(); c.moveTo(Plot.left, y(g)); c.lineTo(w, y(g)); c.stroke();
      c.fillStyle = css('--quiet');
      c.fillText(String(Number(g.toPrecision(3))).replace('-', '−'), Plot.left - 8, y(g));
    }

    const line = (list: Float64Array, from: number, to: number) => {
      c.beginPath();
      let pen = false;
      for (let i = Math.max(0, from); i < to; ++i) {
        const value = list[i]!;
        if (value !== value) { pen = false; continue; }
        if (pen) c.lineTo(this.x(i), y(value)); else c.moveTo(this.x(i), y(value));
        pen = true;
      }
      c.stroke();
    };
    c.lineJoin = 'round';
    const ready = v.head - v.late;
    if (v.before) {
      c.strokeStyle = css('--quiet'); c.lineWidth = 1; c.setLineDash([3, 3]);
      line(v.before, v.head - 1, ROWS);
      c.setLineDash([]);
    }
    c.strokeStyle = css(v.before ? '--future' : '--past-soft');
    c.lineWidth = 1.25;
    line(v.history, Math.max(0, ready - 1), ROWS);
    c.strokeStyle = css('--past'); c.lineWidth = 4; c.globalAlpha = 0.3;
    line(v.history, 0, ready);
    c.globalAlpha = 1;
    c.strokeStyle = css('--live'); c.lineWidth = 1.5;
    line(v.live, 0, ready);

    c.strokeStyle = css('--ink'); c.lineWidth = 2;
    c.beginPath(); c.moveTo(now, 0); c.lineTo(now, bottom + 8); c.stroke();
    c.font = `650 14px 'Overpass Variable', sans-serif`;
    c.fillStyle = css('--ink');
    const right = now < w - 130;
    c.textAlign = right ? 'left' : 'right';
    const label = v.head >= ROWS ? 'now, the last bar' : `now, bar ${v.head - 1}`;
    const size = c.measureText(label).width;
    c.fillStyle = css('--unknown');
    c.fillRect(right ? now + 4 : now - 10 - size, 3, size + 8, 20);
    c.fillStyle = css('--ink');
    c.fillText(label, now + (right ? 8 : -8), 14);

    if (this.hover >= 0) {
      c.strokeStyle = css('--quiet'); c.lineWidth = 1;
      c.beginPath(); c.moveTo(this.x(this.hover), 0); c.lineTo(this.x(this.hover), bottom + 8); c.stroke();
    }
  }
  position(row: number) { return this.x(row); }
}
