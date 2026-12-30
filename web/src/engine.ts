import make, { type TminusModule } from './wasm/tminus.mjs';
import wasmUrl from './wasm/tminus.wasm?url';

export interface Reads { column: string; first: number; last: number; delay: number; atOpen: boolean }
export interface Problem { from: number; to: number; code: string; message: string; help: string; fix: string }
export interface Output { name: string; label: boolean; atOpen: boolean; late: number; memory: number; reads: Reads[] }
export interface Fact { from: number; to: number; known: number; reads: Reads[] }
export interface Compiled { errors: Problem[]; outputs: Output[]; facts: Fact[]; steps: number }

export const SYMBOLS = ['ASHN', 'BRKL', 'CNDR', 'DUNE', 'ELMR', 'FJRD', 'GRVE', 'HLYK'];
export const ROWS = 500;

/** The compiler and both engines, compiled from C++. */
export class Engine {
  private constructor(private m: TminusModule) {}
  static async load() {
    return new Engine(await make({ locateFile: () => wasmUrl }));
  }

  compile(source: string): Compiled {
    const out: Compiled = JSON.parse(this.m.ccall('tm_compile', 'string', ['string'], [source]));
    if (/^[\x00-\x7f]*$/.test(source)) return out;
    // The compiler counts bytes, the editor counts UTF-16 units.
    const at = new Map<number, number>();
    let bytes = 0;
    for (let i = 0; i < source.length; ) {
      at.set(bytes, i);
      const c = source.codePointAt(i)!;
      bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
      i += c < 0x10000 ? 1 : 2;
    }
    at.set(bytes, source.length);
    const near = (b: number) => {
      while (b > 0 && !at.has(b)) --b;
      return at.get(b) ?? 0;
    };
    for (const x of [...out.errors, ...out.facts]) {
      x.from = near(x.from);
      x.to = near(x.to);
    }
    return out;
  }

  cpp(): string { return this.m.ccall('tm_cpp', 'string'); }
  prepare(seed: number) {
    this.m.ccall('tm_prepare', null, ['number', 'number', 'number'], [SYMBOLS.length, ROWS, seed]);
    this.m.ccall('tm_history', null);
  }
  /** Milliseconds for one run of the history engine, averaged because browsers blur short times. */
  timeHistory(): number {
    const start = performance.now();
    let runs = 0;
    do {
      this.m.ccall('tm_history', null);
      ++runs;
    } while (performance.now() - start < 12);
    return (performance.now() - start) / runs;
  }
  advance(bars: number): number { return this.m.ccall('tm_live', 'number', ['number'], [bars]); }
  different(): number { return this.m.ccall('tm_different', 'number'); }
  scramble(cut: number, seed: number): number { return this.m.ccall('tm_scramble', 'number', ['number', 'number'], [cut, seed]); }
  /** A copy, because the memory may move when it grows. */
  values(output: number, symbol: number, live: boolean): Float64Array {
    const at = this.m.ccall('tm_output', 'number', ['number', 'number'], [output, live ? 1 : 0]) / 8 + symbol * ROWS;
    return this.m.HEAPF64.slice(at, at + ROWS);
  }
  digest(from: number, to: number): { digest: string; formulas: number; values: number } {
    return JSON.parse(this.m.ccall('tm_digest', 'string', ['number', 'number'], [from, to]));
  }
}
