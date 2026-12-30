import '@fontsource-variable/overpass/wght.css';
import '@fontsource-variable/overpass-mono/wght.css';
import { BitView } from './bits';
import { Editor } from './editor';
import { Engine, ROWS, SYMBOLS, type Compiled, type Problem } from './engine';
import { EXAMPLES } from './examples';
import { Plot } from './plot';
import { drawRuler, rows } from './ruler';

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const calm = matchMedia('(prefers-reduced-motion: reduce)');
const DIGEST = 'a96f82bcc43264a5';

const engine = await Engine.load();
const plot = new Plot($<HTMLCanvasElement>('canvas'));
const bits = new BitView($('bits'));
const output = $<HTMLSelectElement>('output');
const symbol = $<HTMLSelectElement>('symbol');
const play = $<HTMLButtonElement>('play');
const scramble = $<HTMLButtonElement>('scramble');
const verdict = $('verdict');

let compiled: Compiled = { errors: [], outputs: [], facts: [], steps: 0 };
const seed = 3;
let playing = false;
let shuffled = 0;
let speed = '';
let head = 0;
let changed: number | null = null;
let waiting = 0;

SYMBOLS.forEach((s, i) => symbol.append(new Option(s, String(i))));

const editor = new Editor($('editor'), EXAMPLES[0]!.source, () => check());

EXAMPLES.forEach((example) => {
  const b = Object.assign(document.createElement('button'), { type: 'button', textContent: example.name });
  b.addEventListener('click', () => { editor.source = example.source; });
  $('examples').append(b);
});

function check() {
  const source = editor.source;
  compiled = engine.compile(source);
  editor.mark(compiled.errors);
  drawRuler($('ruler'), rows(source, compiled));
  showMessages(compiled.errors);
  for (const [i, b] of [...$('examples').children].entries()) b.setAttribute('aria-pressed', String(EXAMPLES[i]!.source === source));
  const ok = compiled.errors.length === 0;
  // Only as many bars as the page has can be shown, and a huge window would freeze it.
  const needed = Math.max(0, ...compiled.outputs.map((o) => Math.max(o.memory, o.late)));
  const run = ok && needed < ROWS;
  $('blocked').hidden = run;
  $('blocked-text').textContent = ok
    ? `This page has ${ROWS} bars, and the formula needs ${needed.toLocaleString('en')} before its first result.`
    : 'Nothing runs until the formula compiles.';
  $('apply-first').hidden = !compiled.errors[0]?.fix;
  for (const e of [output, symbol, play, scramble]) e.disabled = !run;
  if (!run) $('output-pick').hidden = true;
  $('bits').hidden = verdict.hidden = !run;
  $('cpp').hidden = !ok;
  if (ok && $<HTMLDetailsElement>('cpp').open) $('cpp-code').textContent = engine.cpp();
  clearTimeout(waiting);
  playing = false;
  if (run) {
    // The engines still hold the previous formula, so nothing may touch them until start().
    plot.view.blocked = true;
    waiting = window.setTimeout(start, plot.view.history.length ? 120 : 0);
  } else {
    play.textContent = 'Play';
    plot.view = { ...plot.view, blocked: true };
    plot.draw();
  }
}

function showMessages(problems: Problem[]) {
  const box = $('messages');
  box.replaceChildren();
  box.className = problems.length ? 'bad' : 'good';
  if (problems.length === 0) {
    const p = document.createElement('p');
    const signals = compiled.outputs.filter((o) => !o.label);
    const bars = (n: number) => `${n.toLocaleString('en')} ${n === 1 ? 'bar' : 'bars'}`;
    if (signals.length === 0) {
      p.textContent = `Compiles. It only has labels, which may use the future; the last one is known ${bars(Math.max(...compiled.outputs.map((o) => o.late)))} later.`;
    } else {
      const memory = Math.max(...signals.map((o) => o.memory));
      p.textContent = 'Compiles. No signal uses the future. ' + (signals.some((o) => o.memory < 0) ? 'It uses ema, so it needs every earlier bar.'
        : memory === 0 ? 'It needs no earlier bars.' : `It needs ${bars(memory).replace(' ', ' earlier ')}; more history cannot change it.`);
    }
    box.append(p);
    return;
  }
  for (const e of problems.slice(0, 4)) {
    const item = document.createElement('div');
    const message = Object.assign(document.createElement('p'), { className: 'message', textContent: e.message[0]!.toUpperCase() === e.message[0] ? e.message : e.message[0]!.toUpperCase() + e.message.slice(1) });
    item.append(message);
    if (e.help) item.append(Object.assign(document.createElement('p'), { textContent: e.help[0]!.toUpperCase() + e.help.slice(1) + (/[.?]$/.test(e.help) ? '' : '.') }));
    if (e.fix) {
      const b = Object.assign(document.createElement('button'), { type: 'button' });
      b.append('Change it to ', Object.assign(document.createElement('code'), { textContent: e.fix }));
      b.addEventListener('click', () => editor.apply(e));
      item.append(b);
    }
    box.append(item);
  }
}
$('apply-first').addEventListener('click', () => { if (compiled.errors[0]) editor.apply(compiled.errors[0]); });

function start() {
  const kept = output.value;
  output.replaceChildren(...compiled.outputs.map((o) => new Option(o.label ? `${o.name} (label)` : o.name, o.name)));
  if (compiled.outputs.some((o) => o.name === kept)) output.value = kept;
  $('output-pick').hidden = compiled.outputs.length < 2;
  engine.prepare(seed);
  const ms = engine.timeHistory();
  speed = `The history engine took ${ms < 0.095 ? '<0.1' : ms.toFixed(1)} ms for all ${ROWS} bars of ${SYMBOLS.length} stocks.`;
  shuffled = 0;
  changed = null;
  plot.view = { history: new Float64Array(), live: new Float64Array(), head: 0, late: 0, blocked: false };
  head = engine.advance(calm.matches ? 300 : 80);
  playing = !calm.matches;
  refresh();
}

function refresh() {
  const o = Math.max(0, output.selectedIndex);
  const s = symbol.selectedIndex;
  const out = compiled.outputs[o]!;
  plot.view = { ...plot.view, history: engine.values(o, s, false), live: engine.values(o, s, true), head, late: out.late, blocked: false };
  plot.draw();
  const row = plot.hover >= 0 && plot.hover < head - out.late ? plot.hover : head - out.late - 1;
  bits.show(`${out.name} of ${SYMBOLS[s]} at bar ${row}, as 64 bits`, plot.view.history[row] ?? NaN, plot.view.live[row] ?? NaN);
  const values = compiled.outputs.reduce((n, x) => n + Math.max(0, head - x.late), 0) * SYMBOLS.length;
  const different = engine.different();
  verdict.replaceChildren(
    Object.assign(document.createElement('strong'), { textContent: `${different.toLocaleString('en')} of ${values.toLocaleString('en')} values differ in any bit.` }),
    ' ' + (changed === null ? speed : changed === 0
      ? 'Every price after the line was replaced and history computed again. No signal before the line changed.'
      : `Every price after the line was replaced. ${changed} earlier signal values changed.`));
  play.textContent = head >= ROWS ? 'Start again' : playing ? 'Pause' : 'Play';
  scramble.disabled = head >= ROWS;
}

let last = 0;
function frame(time: number) {
  requestAnimationFrame(frame);
  if (!playing || time - last < 40) return;
  last = time;
  head = engine.advance(1);
  if (head >= ROWS) playing = false;
  refresh();
}
requestAnimationFrame(frame);

play.addEventListener('click', () => {
  if (plot.view.blocked) return;
  if (head >= ROWS) return start();
  playing = !playing;
  refresh();
});
scramble.addEventListener('click', () => {
  if (plot.view.blocked) return;
  const before = engine.values(Math.max(0, output.selectedIndex), symbol.selectedIndex, false);
  changed = engine.scramble(head - 1, ++shuffled * 31 + seed);
  playing = false;
  plot.view.before = before;
  refresh();
});
for (const e of [output, symbol]) e.addEventListener('change', () => { if (plot.view.blocked) return; delete plot.view.before; refresh(); });

const box = $('plot');
const tip = $('tip');
box.addEventListener('pointermove', (e) => {
  if (plot.view.blocked) return;
  plot.hover = plot.rowAt(e.clientX - box.getBoundingClientRect().left);
  const h = plot.view.history[plot.hover]!, l = plot.view.live[plot.hover]!;
  const text = (x: number) => (Number.isNaN(x) ? 'missing' : x.toPrecision(6).replace('-', '−'));
  const known = plot.hover < head - plot.view.late;
  tip.textContent = `bar ${plot.hover}: history ${text(h)}, live ${known ? text(l) : 'not there yet'}`;
  tip.hidden = false;
  const x = plot.position(plot.hover);
  tip.style.transform = `translateX(${Math.min(Math.max(0, x + 10), box.clientWidth - tip.offsetWidth - 4)}px)`;
  refresh();
});
box.addEventListener('pointerleave', () => {
  plot.hover = -1;
  tip.hidden = true;
  if (!plot.view.blocked) refresh();
});

$('cpp').addEventListener('toggle', () => { if ($<HTMLDetailsElement>('cpp').open && compiled.errors.length === 0) $('cpp-code').textContent = engine.cpp(); });

$('digest').addEventListener('click', async () => {
  const button = $<HTMLButtonElement>('digest');
  const here = $('here');
  button.disabled = true;
  const from = performance.now();
  let result = engine.digest(0, 0);
  for (let k = 0; k < 2000; k += 40) {
    result = engine.digest(k, k + 40);
    here.textContent = `${k + 40} of 2,000 formulas`;
    await new Promise(requestAnimationFrame);
  }
  const same = result.digest === DIGEST;
  here.textContent = result.digest;
  here.className = same ? 'same' : 'not-same';
  here.append(Object.assign(document.createElement('small'), { textContent: same ? `the same, after ${((performance.now() - from) / 1000).toFixed(1)} s` : 'not the same: please report this' }));
  button.disabled = false;
  button.textContent = 'Run it again';
});

document.fonts.ready.then(() => plot.draw());
check();
