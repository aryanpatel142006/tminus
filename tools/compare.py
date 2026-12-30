"""pandas and Polars on the same job: speed, and whether results depend on where the data starts.

    python3 tools/compare.py build/tminus
"""
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
import pandas as pd
import polars as pl

ROWS, SYMBOLS = 20_000, 64
rng = np.random.default_rng(1)
moves = 1 + 0.02 * (rng.random((ROWS, SYMBOLS)) - 0.5)
close = np.round(100 * np.cumprod(moves, axis=0), 2)
frame = pd.DataFrame(close)
plain = pl.DataFrame(close, schema=[f"s{i}" for i in range(SYMBOLS)])


def best(f, seconds=4.0):
    """The fastest of many runs, because other programs can only slow a run down."""
    fastest, stop = float("inf"), time.perf_counter() + seconds
    while time.perf_counter() < stop:
        start = time.perf_counter()
        f()
        fastest = min(fastest, time.perf_counter() - start)
    return fastest * 1e9 / (ROWS * SYMBOLS)


def pandas_momentum(x):
    ret = x / x.shift(1) - 1
    return (ret.rolling(20).mean() / ret.rolling(60).std()).rank(axis=1, pct=True)


print(f"pandas {pd.__version__}, Polars {pl.__version__}; {SYMBOLS} symbols, {ROWS} bars; ns per symbol and bar")
print(f"  mean(close, 20)   pandas {best(lambda: frame.rolling(20).mean()):6.1f}   Polars, all threads {best(lambda: plain.select(pl.all().rolling_mean(20))):6.1f}")
print(f"  std(close, 20)    pandas {best(lambda: frame.rolling(20).std()):6.1f}   Polars, all threads {best(lambda: plain.select(pl.all().rolling_std(20))):6.1f}")
print(f"  momentum.tm       pandas {best(lambda: pandas_momentum(frame)):6.1f}")

# The same rows, once with all history and once without the first 1,000 rows. After the window has
# filled, nothing should change.
print("\nshare of results whose bits change when the first 1,000 rows are left out")
skip, warm = 1000, 100
largest = 0.0
formulas = {
    "mean(close, 20)": (lambda x: x.rolling(20).mean(), lambda x: x.select(pl.all().rolling_mean(20))),
    "std(close, 20)": (lambda x: x.rolling(20).std(), lambda x: x.select(pl.all().rolling_std(20))),
    "std(returns(close, 1), 60)": (lambda x: (x / x.shift(1) - 1).rolling(60).std(),
                                   lambda x: x.select((pl.all() / pl.all().shift(1) - 1).rolling_std(60))),
}
with tempfile.TemporaryDirectory() as folder:
    for name, (by_pandas, by_polars) in formulas.items():
        changed = {}
        a, b = by_pandas(frame).to_numpy(), by_pandas(frame.iloc[skip:]).to_numpy()
        changed["pandas"] = np.mean(a[skip + warm:] != b[warm:])
        largest = max(largest, np.max(np.abs(a[skip + warm:] / b[warm:] - 1)))
        a, b = by_polars(plain).to_numpy(), by_polars(plain.slice(skip)).to_numpy()
        changed["Polars"] = np.mean(a[skip + warm:] != b[warm:])
        largest = max(largest, np.max(np.abs(a[skip + warm:] / b[warm:] - 1)))
        formula = Path(folder, "f.tm")
        formula.write_text(f"signal s = {name}\n")
        results = []
        for start in (0, skip):
            data = Path(folder, "d.csv")
            with data.open("w") as f:
                f.write("time,symbol,close\n")
                for t in range(start, ROWS):
                    f.writelines(f"{t:06d},{s},{float(close[t, s])!r}\n" for s in range(SYMBOLS))
            text = subprocess.run([sys.argv[1], "run", formula, data], check=True, capture_output=True, text=True).stdout
            results.append(np.array([line.rsplit(",", 1)[1] for line in text.splitlines()[1:]]).reshape(-1, SYMBOLS))
        changed["tminus"] = np.mean(results[0][skip + warm:] != results[1][warm:])
        print(f"  {name:28}" + "".join(f"  {k} {v:7.2%}" for k, v in changed.items()))
print(f"  largest relative change, pandas or Polars: {largest:.1e}")
