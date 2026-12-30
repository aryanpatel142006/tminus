// The WebAssembly build that the page ships.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import make from '../src/wasm/tminus.mjs';

const m = await make();
const call = (name, result, types = [], values = []) => m.ccall(name, result, types, values);
const compile = (source) => JSON.parse(call('tm_compile', 'string', ['string'], [source]));
const examples = [...readFileSync(new URL('../src/examples.ts', import.meta.url), 'utf8').matchAll(/source: `([^`]*)`/g)].map((x) => x[1]);

test('gives the same digest as the native builds', () => {
  let out;
  for (let k = 0; k < 2000; k += 100) out = JSON.parse(call('tm_digest', 'string', ['number', 'number'], [k, k + 100]));
  assert.deepEqual(out, { digest: 'a96f82bcc43264a5', formulas: 2000, values: 1440000 });
});

test('every example compiles, at the latest after its suggested fix, and both engines agree', () => {
  assert.equal(examples.length, 6);
  for (let source of examples) {
    let c = compile(source);
    for (let i = 0; i < 3 && c.errors.length; ++i) {
      const e = c.errors[0];
      if (!e.fix) {
        assert.equal(e.code, 'adjusted'); // needs thought, so there is no one-click fix
        source = source.replace('close < 20', 'close < mean(close, 20)');
      } else source = source.slice(0, e.from) + e.fix + source.slice(e.to);
      c = compile(source);
    }
    assert.deepEqual(c.errors, [], source);
    call('tm_prepare', null, ['number', 'number', 'number'], [8, 500, 3]);
    call('tm_history', null);
    assert.equal(call('tm_live', 'number', ['number'], [300]), 300);
    assert.equal(call('tm_different', 'number'), 0);
    assert.equal(call('tm_scramble', 'number', ['number', 'number'], [299, 1]), 0);
    call('tm_live', 'number', ['number'], [200]);
    assert.equal(call('tm_different', 'number'), 0, 'after the future changed');
  }
});
