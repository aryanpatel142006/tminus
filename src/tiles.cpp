#include "tiles.hpp"

namespace tminus {
namespace {

// Every present value is an integer below 2^bits in size, times 2^(position - 1074).
struct Grid {
    int position = 0;
    int bits = 0;
};

Grid grid_of(const double* x, std::ptrdiff_t size) {
    // Lowest set bit and highest set bit over the tile. The first loop needs no branches.
    std::uint64_t largest = 0;
    int lowest = 1 << 20;
    for (std::ptrdiff_t i = 0; i < size; ++i) {
        const std::uint64_t magnitude = std::bit_cast<std::uint64_t>(x[i]) & 0x7fffffffffffffffULL;
        if (magnitude > 0x7ff0000000000000ULL || magnitude == 0) continue;
        largest = std::max(largest, magnitude);
        const int exponent = static_cast<int>(magnitude >> 52);
        const std::uint64_t mantissa = (magnitude & 0xfffffffffffffULL) | (exponent != 0 ? 1ULL << 52 : 0);
        lowest = std::min(lowest, std::max(exponent, 1) - 1 + std::countr_zero(mantissa));
    }
    if (largest == 0) return {};
    const Parts top = split(std::bit_cast<double>(largest));
    const int highest = top.position + 64 - std::countl_zero(static_cast<std::uint64_t>(top.mantissa));
    return {lowest, highest - lowest};
}

template <class Int>
Int on_grid(double x, Grid g) {
    if (!present(x) || x == 0) return 0;
    const Parts p = split(x);
    const int shift = p.position - g.position;
    if (shift < 0) return static_cast<Int>(p.mantissa >> -shift);  // the bits dropped are zeros
    return static_cast<Int>(p.mantissa) * (static_cast<Int>(1) << shift);
}

int bits_of(int n) { return 32 - std::countl_zero(static_cast<unsigned>(n)); }

// v * 2^exponent, rounded once.
double rounded(i128 v, int exponent) {
    const bool negative = v < 0;
    const u128 size = negative ? -static_cast<u128>(v) : static_cast<u128>(v);
    if (exponent >= -1074 && size >> 63 == 0) {
        // The conversion rounds. Below 2^-1022 nothing is lost afterwards: the value is a multiple of 2^-1074
        // with fewer than 53 bits. Above the largest double the result is infinite either way.
        const double d = static_cast<double>(static_cast<std::int64_t>(v));
        if (exponent >= -1022 && exponent <= 1023)
            return d * std::bit_cast<double>(static_cast<std::uint64_t>(exponent + 1023) << 52);
        return std::ldexp(d, exponent);
    }
    const std::uint32_t digits[4] = {static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(size >> 32),
                                     static_cast<std::uint32_t>(size >> 64), static_cast<std::uint32_t>(size >> 96)};
    return round_exact(negative, digits, 4, exponent);
}

// 256-bit two's complement.
struct Int256 {
    u128 low = 0;
    u128 high = 0;
    Int256& operator+=(Int256 o) {  // by value: d += d must work
        low += o.low;
        high += o.high + (low < o.low ? 1 : 0);
        return *this;
    }
    Int256& operator-=(Int256 o) {
        const u128 before = low;
        low -= o.low;
        high -= o.high + (before < o.low ? 1 : 0);
        return *this;
    }
};

Int256 product(i128 a, i128 b) {
    const bool negative = (a < 0) != (b < 0);
    const u128 x = a < 0 ? -static_cast<u128>(a) : static_cast<u128>(a);
    const u128 y = b < 0 ? -static_cast<u128>(b) : static_cast<u128>(b);
    const auto lo = [](u128 v) { return static_cast<u128>(static_cast<std::uint64_t>(v)); };
    const u128 ll = lo(x) * lo(y);
    const u128 lh = lo(x) * (y >> 64);
    const u128 hl = (x >> 64) * lo(y);
    const u128 hh = (x >> 64) * (y >> 64);
    const u128 middle = (ll >> 64) + lo(lh) + lo(hl);
    Int256 out{(middle << 64) | lo(ll), hh + (lh >> 64) + (hl >> 64) + (middle >> 64)};
    if (negative) {
        Int256 zero;
        zero -= out;
        return zero;
    }
    return out;
}

double rounded(Int256 v, int exponent) {
    const bool negative = v.high >> 127 != 0;
    if (negative) {
        Int256 zero;
        zero -= v;
        v = zero;
    }
    std::uint32_t digits[8];
    for (int i = 0; i < 4; ++i) {
        digits[i] = static_cast<std::uint32_t>(v.low >> (32 * i));
        digits[i + 4] = static_cast<std::uint32_t>(v.high >> (32 * i));
    }
    return round_exact(negative, digits, 8, exponent);
}

// Calls f(i, leaving) for every i, where leaving is the index that drops out or -1, and writes f's
// result where the last n values are all present.
template <class Slide, class Result>
void sweep(const double* x, const double* y, std::ptrdiff_t size, int n, double* out, Slide slide, Result result) {
    std::ptrdiff_t usable = 0;  // length of the run of present values that ends here
    for (std::ptrdiff_t i = 0; i < size; ++i) {
        slide(i, i - n);
        usable = present(x[i]) && (y == nullptr || present(y[i])) ? usable + 1 : 0;
        out[i] = usable >= n ? result() : kMissing;
    }
}

template <class Int>
void sum_on_grid(const double* x, std::ptrdiff_t size, int n, bool mean, double* out, Grid g, std::vector<Int>& v) {
    v.resize(static_cast<std::size_t>(size));
    Int* p = v.data();
    for (std::ptrdiff_t i = 0; i < size; ++i) p[i] = on_grid<Int>(x[i], g);
    Int sum = 0;
    sweep(x, nullptr, size, n, out, [&](std::ptrdiff_t i, std::ptrdiff_t old) { sum += p[i] - (old >= 0 ? p[old] : 0); },
          [&] {
              const double s = clean(rounded(static_cast<i128>(sum), g.position - 1074));
              return mean ? finish::mean(s, n) : s;
          });
}

// Deviations do not change when a constant is taken off every value, which makes the integers smaller.
template <class Int>
int center(const double* x, std::ptrdiff_t size, Grid g, std::vector<Int>& v) {
    v.resize(static_cast<std::size_t>(size));
    Int middle = 0;
    for (std::ptrdiff_t i = 0; i < size; ++i)
        if (present(x[i])) {
            middle = on_grid<Int>(x[i], g);
            break;
        }
    Int most = 0;
    for (std::ptrdiff_t i = 0; i < size; ++i) {
        const Int d = present(x[i]) ? on_grid<Int>(x[i], g) - middle : 0;
        v[static_cast<std::size_t>(i)] = d;
        most = std::max(most, d < 0 ? -d : d);
    }
    int bits = 0;
    while (bits < 127 && (static_cast<u128>(most) >> bits) != 0) ++bits;
    return bits;
}

// Sums of integers and of their products; Square is wide enough for n * sum(products).
template <class Int, class Square>
struct Moments {
    const Int* a;
    const Int* b;
    Int sum_a = 0, sum_b = 0;
    Square ab{};
    static Square times(Int x, Int y) {
        if constexpr (std::is_same_v<Square, i128>) return static_cast<i128>(x) * y;
        else return product(x, y);
    }
    void slide(std::ptrdiff_t i, std::ptrdiff_t old) {
        sum_a += a[i];
        sum_b += b[i];
        ab += times(a[i], b[i]);
        if (old >= 0) {
            sum_a -= a[old];
            sum_b -= b[old];
            ab -= times(a[old], b[old]);
        }
    }
    double deviation(int n, int exponent) const {
        Square d;
        if constexpr (std::is_same_v<Square, i128>) {
            d = ab * n - static_cast<i128>(sum_a) * sum_b;
        } else {
            // n * ab, one bit of n at a time
            d = Int256{};
            for (int bit = 31 - std::countl_zero(static_cast<unsigned>(n)); bit >= 0; --bit) {
                d += d;
                if (((n >> bit) & 1) != 0) d += ab;
            }
            d -= product(sum_a, sum_b);
        }
        return rounded(d, exponent);
    }
};

template <class Int, class Square>
void var_on_grid(const double* x, std::ptrdiff_t size, int n, bool root, double* out, Grid g, const std::vector<Int>& v) {
    Moments<Int, Square> m{v.data(), v.data()};
    sweep(x, nullptr, size, n, out, [&](std::ptrdiff_t i, std::ptrdiff_t old) { m.slide(i, old); },
          [&] {
              const double d = m.deviation(n, 2 * (g.position - 1074));
              return root ? finish::std(d, n) : finish::var(d, n);
          });
}

template <class Int, class Square>
void pair_on_grid(const double* x, const double* y, std::ptrdiff_t size, int n, bool corr, double* out, Grid gx, Grid gy,
                  std::vector<Int>& vx, std::vector<Int>& vy) {
    // A row counts only when both values are there.
    for (std::ptrdiff_t i = 0; i < size; ++i)
        if (!present(x[i]) || !present(y[i])) vx[static_cast<std::size_t>(i)] = vy[static_cast<std::size_t>(i)] = 0;
    Moments<Int, Square> xy{vx.data(), vy.data()};
    Moments<Int, Square> xx{vx.data(), vx.data()};
    Moments<Int, Square> yy{vy.data(), vy.data()};
    const int ex = gx.position - 1074;
    const int ey = gy.position - 1074;
    sweep(x, y, size, n, out,
          [&](std::ptrdiff_t i, std::ptrdiff_t old) {
              xy.slide(i, old);
              if (corr) {
                  xx.slide(i, old);
                  yy.slide(i, old);
              }
          },
          [&] {
              const double d = xy.deviation(n, ex + ey);
              return corr ? finish::corr(d, xx.deviation(n, 2 * ex), yy.deviation(n, 2 * ey)) : finish::var(d, n);
          });
}

template <class Window>
void slowly(Window w, const double* x, std::ptrdiff_t size, double* out) {
    for (std::ptrdiff_t i = 0; i < size; ++i) out[i] = w.push(x[i]);
}

}  // namespace

void tile_sum(const double* x, std::ptrdiff_t size, int n, bool mean, double* out, Scratch& scratch) {
    const Grid g = grid_of(x, size);
    const int bits = g.bits + bits_of(n) + 1;
    if (bits <= 63) return sum_on_grid(x, size, n, mean, out, g, scratch.small);
    if (bits <= 127) return sum_on_grid(x, size, n, mean, out, g, scratch.wide);
    if (mean) slowly(MeanWindow(n), x, size, out);
    else slowly(SumWindow(n), x, size, out);
}

void tile_var(const double* x, std::ptrdiff_t size, int n, bool root, double* out, Scratch& scratch) {
    const Grid g = grid_of(x, size);
    if (g.bits <= 62) {
        const int bits = center(x, size, g, scratch.small) + bits_of(n) + 1;
        if (bits <= 63) return var_on_grid<std::int64_t, i128>(x, size, n, root, out, g, scratch.small);
    }
    if (g.bits <= 126) {
        const int bits = center(x, size, g, scratch.wide) + bits_of(n) + 1;
        if (bits <= 127) return var_on_grid<i128, Int256>(x, size, n, root, out, g, scratch.wide);
    }
    slowly(VarWindow(n, root), x, size, out);
}

void tile_pair(const double* x, const double* y, std::ptrdiff_t size, int n, bool corr, double* out, Scratch& scratch) {
    const Grid gx = grid_of(x, size);
    const Grid gy = grid_of(y, size);
    const int widest = std::max(gx.bits, gy.bits);
    if (widest <= 62) {
        const int bits = std::max(center(x, size, gx, scratch.small), center(y, size, gy, scratch.small2)) + bits_of(n) + 1;
        if (bits <= 63) return pair_on_grid<std::int64_t, i128>(x, y, size, n, corr, out, gx, gy, scratch.small, scratch.small2);
    }
    if (widest <= 126) {
        const int bits = std::max(center(x, size, gx, scratch.wide), center(y, size, gy, scratch.wide2)) + bits_of(n) + 1;
        if (bits <= 127) return pair_on_grid<i128, Int256>(x, y, size, n, corr, out, gx, gy, scratch.wide, scratch.wide2);
    }
    PairWindow w(n, corr);
    for (std::ptrdiff_t i = 0; i < size; ++i) out[i] = w.push(x[i], y[i]);
}

// Van Herk and Gil-Werman: cut the tile into blocks of n. A window is the end of one block and the
// start of the next, so two running extremes answer it, whatever n is.
void tile_extreme(const double* x, std::ptrdiff_t size, int n, bool largest, double* out, Scratch& scratch) {
    // Missing wins every comparison here, so it spreads to every window that contains it.
    const auto pick = [largest](double a, double b) { return a != a ? a : (largest ? a > b : a < b) ? a : b; };
    scratch.forward.resize(static_cast<std::size_t>(size));
    scratch.backward.resize(static_cast<std::size_t>(size));
    double* f = scratch.forward.data();
    double* b = scratch.backward.data();
    for (std::ptrdiff_t from = 0; from < size; from += n) {
        const std::ptrdiff_t to = std::min<std::ptrdiff_t>(from + n, size);
        f[from] = x[from];
        for (std::ptrdiff_t i = from + 1; i < to; ++i) f[i] = pick(f[i - 1], x[i]);
        b[to - 1] = x[to - 1];
        for (std::ptrdiff_t i = to - 1; i-- > from;) b[i] = pick(b[i + 1], x[i]);
    }
    for (std::ptrdiff_t i = 0; i < std::min<std::ptrdiff_t>(n - 1, size); ++i) out[i] = kMissing;
    for (std::ptrdiff_t i = n - 1; i < size; ++i) out[i] = pick(b[i - n + 1], f[i]);
}

void tile_rank(const double* x, std::ptrdiff_t size, int n, double* out, Scratch& scratch) {
    scratch.below.assign(static_cast<std::size_t>(size), 0);
    scratch.ties.assign(static_cast<std::size_t>(size), 1);
    int* below = scratch.below.data();
    int* ties = scratch.ties.data();
    for (std::ptrdiff_t k = 1; k < std::min<std::ptrdiff_t>(n, size); ++k)
        for (std::ptrdiff_t i = k; i < size; ++i) {
            below[i] += x[i - k] < x[i];
            ties[i] += x[i - k] == x[i];
        }
    std::ptrdiff_t usable = 0;
    for (std::ptrdiff_t i = 0; i < size; ++i) {
        usable = present(x[i]) ? usable + 1 : 0;
        out[i] = usable >= n ? finish::rank(below[i], ties[i], n) : kMissing;
    }
}

}  // namespace tminus
