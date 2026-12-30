# Design

## Time
Row `t` is one bar. Its open is time `2t`, its close `2t + 1`. Every expression carries the time at which it is known,
relative to the open of its own row.

| Expression | Known at |
|---|---|
| a constant | always |
| a column known at the open / at the close | 0 / 1 |
| a column declared `delay d` | 2d later |
| `lag(x, n)`, `lead(x, n)` | that of `x`, minus / plus 2n |
| anything else | the latest of its inputs |

`signal` needs a time of at most 1, `signal at open` at most 0. A `label` may have any time and cannot be used by
anything else.

**Rows before the first bar** exist, and all their inputs are missing; so do rows after the last one. That makes
every operator commute with shifting in time: `f(lag(x, n))` equals `lag(f(x), n)`, also at the edges. The compiler uses
this to move lags outwards, share work and give `lead` a meaning in the live engine: a label is computed as soon as its last input
arrives and handed out that many bars late.

Without this rule, `lag(lead(x, 3), 3)` would lose its first three values in one engine and its last three in
the other, although it is harmless on paper.

## Adjusted prices
A split at bar `s` multiplies all earlier adjusted prices by one unknown factor. A signal at `t < s` is safe only if a
common factor cancels. Each expression therefore records how it reacts to the factor `c` of each `input ... adjusted` line:
multiplied by `c^k`, shifted by `k log c`, unchanged, or something else. Signals and labels must be unchanged.
Columns on one `input` line share a factor. Volume moves the other way round, so the compiler insists on a line of its own.

## Stocks without data
The table has a row for every stock and bar, also before a stock was listed. There its values are missing, and functions that
compare stocks skip missing values. `fill` and `is_missing` could turn them into numbers, and then a listing next year would change
today's ranks. So each expression also records whether it can be a number when a stock has no data at all, and `rank` and the others
refuse such an argument. `fill(rank(x), 0)` is fine.

## Numbers
- Results are finite or missing. Infinity becomes missing, `-0` becomes `0`, and there is one kind of NaN.
- Sum, mean, `wma`: exact sum, rounded; then one division. (So a mean is not always the closest double to the true mean.)
- Variance and covariance: `n * sum(xy) - sum(x) * sum(y)` is exact, rounded once, then divided by `n(n-1)`. So a variance is
  never negative, and it is zero exactly when all values are equal. Correlation divides by two square roots and is cut to [-1, 1].
- No fused multiply-add (`-ffp-contract=off`), no `-ffast-math`, own `log` and `exp`.

The live engine keeps one 64-bit counter per 32 bits of position over the whole range of doubles (72 counters for sums, 136 for
products). Adding a value touches three to five of them, and subtracting it later undoes that exactly, because it is cut into the same pieces.
`wma` adds each value n times and subtracts it once per bar. The longest window is 32,768 bars, so that no counter can overflow.

The history engine looks at the lowest and highest bit used in a tile. If everything fits, with room for the window, it uses
64-bit integers with 128-bit products, else 128-bit integers with 256-bit products, else the live windows. For deviations a
constant is subtracted first, which does not change them and makes the integers smaller.

## Tiles
A formula with a memory of `W` rows is right from any starting point after `W` rows. A tile starts `W` rows early and discards
them. Tiles are at least `8W` long, so at most an eighth of the work is repeated. A formula with `ema` has no finite
memory; it runs as one tile, and the stocks are shared out between threads.

## What is tested, and how
See the table in the README. Two choices matter most:
- The random test hands the live engine the number 777 for every column that has not arrived yet, so an early read would show.
- The Python reference recomputes every window from its definition with fractions and shares no code with the C++.
