"""Checks both engines against the definitions, computed with exact fractions.

This shares no code with the C++: every window is recomputed from scratch from its definition.
    python3 tests/reference.py build/tminus
"""
import math
import random
import subprocess
import sys
import tempfile
from fractions import Fraction as F
from pathlib import Path

ROWS, SYMBOLS = 70, 4


def rounded(f):
    """Nearest double. Dividing whole numbers in Python rounds correctly."""
    try:
        return f.numerator / f.denominator
    except OverflowError:
        return math.inf


def finite(x):
    return None if x is None or not math.isfinite(x) else x + 0.0


def deviation(x, y):
    n, x, y = len(x), [F(v) for v in x], [F(v) for v in y]
    return finite(rounded(n * sum(a * b for a, b in zip(x, y)) - sum(x) * sum(y)))


def var(x, y=None):
    d = deviation(x, y or x)
    return None if d is None else finite(d / (len(x) * (len(x) - 1.0)))


def std(x):
    v = var(x)
    return None if v is None else math.sqrt(v)


def corr(x, y):
    a, b, c = deviation(x, y), deviation(x, x), deviation(y, y)
    if None in (a, b, c) or math.sqrt(b) * math.sqrt(c) in (0, math.inf):
        return None
    return max(-1.0, min(1.0, a / (math.sqrt(b) * math.sqrt(c))))


def total(x):
    return finite(rounded(sum(map(F, x))))


def mean(x):
    t = total(x)
    return None if t is None else finite(t / len(x))


def wma(x):
    n = len(x)
    return finite(rounded(sum(F(v) * (i + 1) for i, v in enumerate(x))) / (0.5 * n * (n + 1.0)))


def ts_rank(x):
    return (sum(v < x[-1] for v in x) + 0.5 * (sum(v == x[-1] for v in x) + 1)) / len(x)


def median(x):
    s = sorted(x)
    return finite(0.5 * s[(len(s) - 1) // 2] + 0.5 * s[len(s) // 2])


WINDOWS = {
    "sum": total, "mean": mean, "var": var, "std": std, "wma": wma, "min": min, "max": max,
    "argmin": lambda x: float(min(range(len(x)), key=lambda k: x[::-1][k])),
    "argmax": lambda x: float(max(range(len(x)), key=lambda k: x[::-1][k])),
    "ts_rank": ts_rank, "median": median,
}


def cross(name, row):
    here = [v for v in row if v is not None]
    if not here:
        return [None] * len(row)
    m = mean(here)
    if name == "rank":
        f = lambda v: (sum(o < v for o in here) + 0.5 * (sum(o == v for o in here) + 1)) / len(here)
    elif name == "cs_mean":
        f = lambda v: m
    elif name == "demean":
        f = lambda v: None if m is None else finite(v - m)
    elif name == "scale":
        size = total([abs(v) for v in here])
        f = lambda v: None if not size else finite(v / size)
    else:
        s = std(here) if len(here) > 1 else None
        f = lambda v: None if not s or m is None else finite((v - m) / s)
    return [None if v is None else f(v) for v in row]


def main(program):
    r = random.Random(5)
    checked = 0
    for case in range(60):
        kind = case % 4

        def value():
            if r.random() < 0.02:
                return None
            if kind == 0:
                return round(100 * math.exp(r.gauss(0, 0.05)), 2)
            if kind == 1:
                return float(r.randrange(-2, 3))
            if kind == 2:
                return r.uniform(-1, 1) * 2.0 ** r.randrange(-300, 300)
            return r.gauss(0, 0.01) * (1e12 if r.random() < 0.05 else 1)

        a = [[value() for _ in range(ROWS)] for _ in range(SYMBOLS)]
        b = [[value() for _ in range(ROWS)] for _ in range(SYMBOLS)]
        n = r.choice([2, 3, 5, 20])
        want, lines = {}, ["input a, b"]
        for name, f in WINDOWS.items():
            lines.append(f"signal s_{name} = {name}(a, {n})")
            want[f"s_{name}"] = [[f(x[t - n + 1:t + 1]) if t >= n - 1 and None not in x[t - n + 1:t + 1] else None
                                  for t in range(ROWS)] for x in a]
        for name, f in {"cov": var, "corr": corr}.items():
            lines.append(f"signal s_{name} = {name}(a, b, {n})")
            want[f"s_{name}"] = [[f(x[t - n + 1:t + 1], y[t - n + 1:t + 1])
                                  if t >= n - 1 and None not in x[t - n + 1:t + 1] + y[t - n + 1:t + 1] else None
                                  for t in range(ROWS)] for x, y in zip(a, b)]
        for name in ["rank", "cs_mean", "demean", "cs_zscore", "scale"]:
            lines.append(f"signal s_{name} = {name}(a)")
            by_row = [cross(name, [a[s][t] for s in range(SYMBOLS)]) for t in range(ROWS)]
            want[f"s_{name}"] = [[by_row[t][s] for t in range(ROWS)] for s in range(SYMBOLS)]
        with tempfile.TemporaryDirectory() as folder:
            formula, data = Path(folder, "f.tm"), Path(folder, "d.csv")
            formula.write_text("\n".join(lines) + "\n")
            text = lambda v: "" if v is None else repr(v)
            data.write_text("time,symbol,a,b\n" + "".join(
                f"{t:04d},{s},{text(a[s][t])},{text(b[s][t])}\n" for t in range(ROWS) for s in range(SYMBOLS)))
            for engine in ("history", "live"):
                out = subprocess.run([program, "run", formula, data, "--engine", engine],
                                     check=True, capture_output=True, text=True).stdout.splitlines()
                names = out[0].split(",")[2:]
                for line in out[1:]:
                    t, s, *values = line.split(",")
                    for name, got in zip(names, values):
                        expected = want[name][int(s)][int(t)]
                        got = float(got) if got else None
                        checked += 1
                        if got != expected:
                            sys.exit(f"{engine} {name} n={n} kind={kind} row {t} symbol {s}: got {got}, expected {expected}")
    print(f"reference: {checked} values equal to the last bit")


main(sys.argv[1])
