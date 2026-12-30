# tminus

**[Live demo](https://tminus-compiler.vercel.app)**: write a formula and watch both engines run in the browser.

**A trading formula that reads tomorrow's price should not compile.** tminus is a small language for trading
signals and a C++20 compiler for it. It works out when every number in a formula is known and rejects the ones
that come too late. What compiles runs in two engines, one for years of history and one for live data, and
their results are the same down to the last bit.

    trend = mean(close, 20)
    signal genius = lead(trend, 5) / trend - 1

    error[look-ahead]: 'lead(trend, 5)' reads 5 bars into the future
      |
    2 | signal genius = lead(trend, 5) / trend - 1
      |                 ^^^^^^^^^^^^^^
    help: a signal cannot use lead(); if this is what you want to predict, start the line with 'label'

## What it catches

| Mistake | Example |
|---|---|
| Reading a later bar | `lead(close, 1)`, `lag(close, -1)`, `bfill(close)` |
| Using today's close to trade at today's open | `signal at open s = open / close - 1` |
| Using data before it is delivered | `input eps delay 2` and then `eps` without a lag of 2 |
| Statistics over the whole sample | `zscore(close)` without a number of bars |
| Rules on the level of split-adjusted prices, which later splits rewrite | `input close adjusted` and then `close < 20` |
| Counting stocks before they are listed | `rank(fill(close, 0))` |
| A signal that uses the thing it should predict | a `label` inside a `signal` |

Each value has a time at which it is known, counted in half bars: a bar's open comes before its close. `lag` moves
that time back, `lead` moves it forward, and everything else is known when its latest input is. The one rule
is that a signal may not use anything known after the moment it is decided. Formulas that look ahead and come back,
such as `lag(lead(close, 3), 3)`, are fine.

**What it cannot catch:** wrong timestamps, adjusted prices that are not declared `adjusted`, history that a vendor corrected later, companies missing from the data,
picking the best of a hundred formulas, and honest signals that lose money.

## Two engines, the same bits

An ordinary running sum adds the newest value and subtracts the oldest. Its rounding errors depend on where
the data started, so a backtest and a live system that started last week disagree in the last digits. Results whose bits
change when the first 1,000 of 20,000 rows are left out, long after the window has filled
(`results/compare.txt`):

| 64 stocks | pandas 3.1.2 | Polars 2.2.0 | tminus |
|---|---:|---:|---:|
| `mean(close, 20)` | 23% | 23% | 0% |
| `std(close, 20)` | 100% | 0% | 0% |
| `std(returns(close, 1), 60)` | 99% | 48% | 0% |

The changes are tiny, at most four parts in a billion here. They matter because nobody can then test with a plain
equals sign that the live system does what the backtest did.

In tminus every sum inside a window is exact and is rounded once; a mean, deviation or correlation then follows from it by
ordinary divisions and square roots. A double is a whole number times a power of two, so sums, sums of squares and sums of
products can be kept exactly in integers. The engines reach them in different ways:

- **Live** (`src/live.cpp`, `include/tminus/windows.hpp`) takes one bar at a time, in two steps: columns known at the
  open, then the rest. It keeps wide accumulators that cover every possible double.
- **History** (`src/batch.cpp`, `src/tiles.cpp`) cuts time into tiles that know nothing of each other and
  runs them on all cores. Inside a tile, values become 64-bit or 128-bit integers on one common grid. This only works
  because exact sums do not care where a tile starts.

Running the live engine in a loop over history would give equal results too, but slowly. Nanoseconds per stock and
bar, 64 stocks, 20,000 bars, Apple M4 Pro shared with other work (`results/bench.txt`, `results/compare.txt`):

| | pandas | Polars, all threads | live, in a loop | history, 1 thread | history, 14 threads |
|---|---:|---:|---:|---:|---:|
| `mean(close, 20)` | 4.8 | 0.9 | 20.3 | 3.4 | 0.4 |
| `std(close, 20)` | 11.5 | 1.3 | 66.1 | 12.4 | 1.5 |
| `formulas/momentum.tm` | 40.7 | | 101.0 | 25.8 | 3.0 |

Both scripts keep the fastest of many runs. On one thread the history engine is close to pandas for simple functions, and Polars
is a little faster for the standard deviation. Prices in cents are the easy case: they share a coarse grid, while the mean of
returns takes 12.9 ns. For `median`, `wma` and the comparisons between stocks, the history engine only gains from more
threads.

The price of exactness: an ordinary running mean takes about 1.3 ns on one thread, the exact one 3.4 to 12.9.

`tminus emit` also writes the live engine for one formula as a C++ class (`formulas/momentum.tm`: median 7.8
microseconds per bar for 64 stocks). Compile it with `-ffp-contract=off`: a compiler that fuses multiplications and additions
changes last digits. With Clang the headers switch that off themselves.

## How it is checked

| Check | Result |
|---|---|
| 60,000 random formulas on unpleasant data (gaps, ties, infinities, sizes over the whole range of doubles), live against history with different tiles and threads | 21.2 million values, 0 different bits |
| The 34,105 of them accepted as signals, after replacing all data that was not yet known | 0 changed |
| The same, after adding a stock that has no data yet | 0 changed |
| The 25,081 rejected for look-ahead | 87% shown to change with the future; the others are formulas the compiler is too strict about, or cases the test did not catch |
| Four deliberately broken checkers (`tests/mutants.sh`) | all caught |
| Every windowed function except `ema`, and every comparison between stocks, against its definition in exact fractions, written separately in Python | equal to the last bit |
| ARM64, x86-64 (under Rosetta) and WebAssembly, 1.44 million values | the same digest, `a96f82bcc43264a5` |
| 2,595 formulas on adjusted prices after a later 4-for-1 split | the same bits (see limits for other splits) |
| All tests under the address and undefined-behaviour sanitizers | pass |

`ctest` runs 6,000 of the random formulas; `build/test_random 10000 11` to `16` are the 60,000. The other 814 of them were
rejected because they count stocks without data.

Bugs found on the way:
- Two in the history engine, by the random test on data with huge outliers: a lost carry when a 256-bit number was added
  to itself, and a shift by more than 63 bits.
- `wma` with very long windows went wrong after about 150,000 bars, **in both engines at once**, because what was subtracted was not
  cut into the same pieces as what had been added. Comparing the engines cannot find a shared mistake. A long run against a
  fresh window did, and is now a test.
- A stock listed in the future could change today's ranks through `fill` or `is_missing`. The compiler now rejects that.

## Use it

    cmake -S . -B build && cmake --build build -j
    ctest --test-dir build -j 4

    build/tminus check  formulas/momentum.tm              # what it reads and how much history it needs
    build/tminus run    formulas/momentum.tm bars.csv     # all of history
    build/tminus verify formulas/momentum.tm bars.csv     # both engines, every bit compared
    build/tminus emit   formulas/momentum.tm --class Momentum > momentum.hpp

`bars.csv` has a header and one line per bar and stock, sorted by time: `time,symbol,open,high,low,close,volume`, plus any
column a formula declares with `input`. No market data is included. For the page: `cd web && pnpm install && pnpm dev`.

## The language

| | |
|---|---|
| Lines | `name = ...`, `signal [at open] name = ...`, `label name = ...`, `input a, b [at open] [delay N] [adjusted]` |
| One stock over time | `lag lead delta returns sum mean var std wma ema min max argmin argmax ts_rank median zscore cov corr` |
| All stocks at one bar | `rank cs_mean demean cs_zscore scale`; stocks with a missing value do not count |
| Value by value | `+ - * / < <= > >= == != and or not`, `if a then b else c`, `abs sign sqrt log exp pow smaller larger clip fill is_missing` |

A missing value in a window makes the result missing, and bars before the first one count as missing. Dividing by zero gives a
missing value too. More in
[docs/design.md](docs/design.md).

## Limits
- Windows of up to 32,768 bars. One kind of bar per formula. Mixing daily and hourly data is not supported.
- The `adjusted` check is about formulas, not rounding. After a 5-for-1 split `close / lag(close, 1)` can differ in the last digit,
  so a comparison such as `>= 1.1` can flip when the prices sit exactly on the limit. Volume moves the other way round than
  prices and needs its own `adjusted` line, so price times volume is rejected although it would be safe.
- `ema` remembers everything, so its results do depend on where the data starts, and it cannot be cut into tiles. The
  compiler says so.
- `log` and `exp` are the project's own, accurate to about one unit in the last digit but not perfectly rounded.
- Tests are not a proof. The claim is that no counterexample was found.

## Related work
Checking look-ahead with types is not new, and neither is equal output in batch and live.
- **Fonseca** ([arXiv:2607.04958](https://arxiv.org/abs/2607.04958), 2026) defines a type system for look-ahead
  and proves it sound for a part of it. **Tu, Xiang and Huang** ([arXiv:2611.07751](https://arxiv.org/abs/2611.07751), 2026) do it for adjusted
  prices; the `adjusted` rules here follow theirs.
- **[sigc](https://github.com/esploro-group/sigc)** is an actively developed open source signal compiler in Rust. It also
  rejects future reads at compile time, has a backtester, and has updating versions of several rolling functions. Look there
  for a tool to use; this project is a smaller one about making two whole engines agree in every bit.
- **[KunQuant](https://github.com/Menooker/KunQuant)** compiles factor formulas for batch and stream and is built for speed.
  No look-ahead check or claim of equal bits was found in its documents.
- **Causify DataFlow** ([arXiv:2512.23977](https://arxiv.org/abs/2512.23977)) runs one graph in batch and live and finds
  look-ahead by testing.
- **Exact sums:** Neal, "Fast exact summation using small and large superaccumulators"
  ([arXiv:1505.05571](https://arxiv.org/abs/1505.05571)). **Sliding extremes:** van Herk (1992), Gil and Werman (1993).
- The idea that a delay is the only way to the past goes back to synchronous languages such as Lustre.

What this project adds is the combination: the check, two separate engines, and tests that whole formulas agree in every bit.
