// Exact sums of doubles, and the one place where they are rounded.
//
// Every windowed operator in this project is defined as "the exact answer, rounded once".
// The live engine and the history engine reach the exact answer in different ways; since both
// then go through round_exact(), they cannot differ in a single bit.
//
// A finite double is an integer times a power of two. Acc keeps one 64-bit counter per 32 bits
// of position, wide enough for any double (or any product of two). Adding a value touches at
// most three (or five) counters, and taking the same value out again undoes it exactly, so a
// window can slide forever without drifting. A counter holds the sum of at most `window` pieces
// below 2^32, so it cannot overflow for the window lengths that the compiler allows.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace tminus {

using i128 = __int128;
using u128 = unsigned __int128;

// x = mantissa * 2^(position - 1074), with mantissa a signed integer below 2^53 in size.
struct Parts {
    std::int64_t mantissa;
    int position;
};

inline Parts split(double x) {
    const auto bits = std::bit_cast<std::uint64_t>(x);
    const int exponent = static_cast<int>((bits >> 52) & 0x7ff);
    auto m = static_cast<std::int64_t>(bits & 0xfffffffffffffULL);
    int position = 0;
    if (exponent != 0) {
        m |= 1LL << 52;
        position = exponent - 1;
    }
    return {(bits >> 63) != 0 ? -m : m, position};
}

// Rounds (digits as a base-2^32 number) * 2^exponent to the nearest double, ties to even.
// digits[size - 1] may be zero. Overflow gives infinity.
inline double round_exact(bool negative, const std::uint32_t* digits, int size, int exponent) {
    while (size > 0 && digits[size - 1] == 0) --size;
    if (size == 0) return 0.0;
    const int top = 32 * size - std::countl_zero(digits[size - 1]);  // number of bits
    // Lowest bit that is kept: 53 bits in total, but never below 2^-1074.
    const int keep_from = std::max(top - 53, -1074 - exponent);
    std::uint64_t kept = 0;
    bool up = false;
    if (keep_from <= 0) {
        for (int i = size - 1; i >= 0; --i) kept = (kept << 32) | digits[i];
        // At most 53 bits long here, so shifting left cannot lose anything.
        return std::ldexp(negative ? -static_cast<double>(kept) : static_cast<double>(kept), exponent);
    }
    if (keep_from <= top) {
        const auto bit = [&](int i) { return i < top && ((digits[i / 32] >> (i % 32)) & 1U) != 0; };
        const int limb = keep_from / 32;
        const int shift = keep_from % 32;
        u128 window = 0;
        for (int i = std::min(size - 1, limb + 2); i >= limb; --i) window = (window << 32) | digits[i];
        kept = static_cast<std::uint64_t>(window >> shift);
        if (bit(keep_from - 1)) {
            const int half = keep_from - 1;
            bool rest = (digits[half / 32] & ((1U << (half % 32)) - 1U)) != 0;
            for (int i = half / 32 - 1; i >= 0 && !rest; --i) rest = digits[i] != 0;
            up = rest || (kept & 1U) != 0;
        }
    }
    kept += up ? 1 : 0;  // may become 2^53, which is still exact
    const double size_only = std::ldexp(static_cast<double>(kept), exponent + keep_from);
    return negative ? -size_only : size_only;
}

// A number as sign and base-2^32 digits; digit i has weight 2^(32 * (i + low)) * 2^base.
template <int Capacity>
struct Digits {
    std::uint32_t d[Capacity];
    int low = 0;
    int size = 0;
    bool negative = false;
};

template <int Limbs>
class Acc {
public:
    void clear() {
        std::memset(counts_, 0, sizeof counts_);
        low_ = Limbs;
        high_ = -1;
    }
    Acc() { clear(); }

    void add(double x) { put(split(x), 1); }
    void remove(double x) { put(split(x), -1); }
    // The same as adding x k times: remove() then takes away exactly what was put in.
    void add_times(double x, std::int64_t k) { put(split(x), k); }
    void add_product(double x, double y) { put_product(split(x), split(y), 1); }
    void remove_product(double x, double y) { put_product(split(x), split(y), -1); }

    // *this += sign * other
    void merge(const Acc& other, int sign) {
        for (int i = other.low_; i <= other.high_; ++i) counts_[i] += sign * other.counts_[i];
        low_ = std::min(low_, other.low_);
        high_ = std::max(high_, other.high_);
    }

    template <int Capacity>
    void digits(Digits<Capacity>& out) const {
        static_assert(Capacity >= Limbs + 2);
        out.low = low_ > high_ ? 0 : low_;
        out.size = 0;
        out.negative = false;
        if (low_ > high_) return;
        std::int64_t carry = 0;
        for (int i = low_; i <= high_; ++i) {
            const std::int64_t t = counts_[i] + carry;
            out.d[out.size++] = static_cast<std::uint32_t>(t);
            carry = t >> 32;
        }
        out.d[out.size++] = static_cast<std::uint32_t>(carry);
        out.d[out.size++] = static_cast<std::uint32_t>(carry >> 32);
        if (carry < 0) {  // two's complement: negate
            out.negative = true;
            std::uint64_t c = 1;
            for (int i = 0; i < out.size; ++i) {
                c += static_cast<std::uint32_t>(~out.d[i]);
                out.d[i] = static_cast<std::uint32_t>(c);
                c >>= 32;
            }
        }
        while (out.size > 0 && out.d[out.size - 1] == 0) --out.size;
    }

    // The exact value times 2^-1074 (sums) or 2^-2148 (products), rounded once.
    double value(int base) const {
        Digits<Limbs + 2> n;
        digits(n);
        return round_exact(n.negative, n.d, n.size, base + 32 * n.low);
    }

private:
    void touch(int from, int to) {
        low_ = std::min(low_, from);
        high_ = std::max(high_, to);
    }
    void put(Parts p, std::int64_t times) {
        if (p.mantissa == 0) return;
        const std::int64_t s = p.mantissa < 0 ? -times : times;
        const u128 v = static_cast<u128>(p.mantissa < 0 ? -p.mantissa : p.mantissa) << (p.position & 31);
        const int at = p.position >> 5;
        counts_[at] += s * static_cast<std::int64_t>(static_cast<std::uint32_t>(v));
        counts_[at + 1] += s * static_cast<std::int64_t>(static_cast<std::uint32_t>(v >> 32));
        counts_[at + 2] += s * static_cast<std::int64_t>(static_cast<std::uint32_t>(v >> 64));
        touch(at, at + 2);
    }
    void put_bits(u128 v, int position, std::int64_t s) {
        const int shift = position & 31;
        const int at = position >> 5;
        const u128 low = v << shift;
        const std::uint32_t top = shift == 0 ? 0 : static_cast<std::uint32_t>(v >> (128 - shift));
        for (int i = 0; i < 4; ++i)
            counts_[at + i] += s * static_cast<std::int64_t>(static_cast<std::uint32_t>(low >> (32 * i)));
        counts_[at + 4] += s * static_cast<std::int64_t>(top);
        touch(at, at + 4);
    }
    void put_product(Parts a, Parts b, int sign) {
        if (a.mantissa == 0 || b.mantissa == 0) return;
        const std::int64_t s = (a.mantissa < 0) != (b.mantissa < 0) ? -sign : sign;
        put_bits(static_cast<u128>(std::abs(a.mantissa)) * static_cast<u128>(std::abs(b.mantissa)),
                 a.position + b.position, s);
    }

    std::int64_t counts_[Limbs];
    int low_;
    int high_;
};

inline constexpr int kSumBase = -1074;
inline constexpr int kProductBase = -2148;
using SumAcc = Acc<72>;       // positions up to 2045 + 117
using ProductAcc = Acc<136>;  // positions up to 4090 + 128

// n * sum(x*y) - sum(x) * sum(y), exactly, then rounded once. With x == y it is never negative,
// and it is zero exactly when all values in the window are equal.
inline double cross_deviation(std::int64_t n, const ProductAcc& xy, const SumAcc& x, const SumAcc& y) {
    Digits<140> p;
    Digits<74> a;
    Digits<74> b;
    xy.digits(p);
    x.digits(a);
    y.digits(b);

    // Put both terms on one grid that starts at the lower of the two.
    const bool have_p = p.size > 0;
    const bool have_ab = a.size > 0 && b.size > 0;
    if (!have_p && !have_ab) return 0.0;
    const int low_ab = a.low + b.low;
    const int low = !have_p ? low_ab : !have_ab ? p.low : std::min(p.low, low_ab);
    constexpr int kSize = 160;
    std::uint32_t left[kSize] = {};
    std::uint32_t right[kSize] = {};
    int size = 1;
    if (have_p) {
        std::uint64_t carry = 0;
        int at = p.low - low;
        for (int i = 0; i < p.size; ++i, ++at) {
            carry += static_cast<std::uint64_t>(p.d[i]) * static_cast<std::uint64_t>(n);
            left[at] = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
        left[at++] = static_cast<std::uint32_t>(carry);
        size = std::max(size, at);
    }
    if (have_ab) {
        const int from = low_ab - low;
        for (int i = 0; i < a.size; ++i) {
            std::uint64_t carry = 0;
            for (int j = 0; j < b.size; ++j) {
                carry += static_cast<std::uint64_t>(a.d[i]) * b.d[j] + right[from + i + j];
                right[from + i + j] = static_cast<std::uint32_t>(carry);
                carry >>= 32;
            }
            right[from + i + b.size] = static_cast<std::uint32_t>(carry);
        }
        size = std::max(size, from + a.size + b.size);
    }
    const bool right_negative = have_ab && a.negative != b.negative;
    const int base = kProductBase + 32 * low;
    std::uint32_t out[kSize + 1];
    if (p.negative != right_negative) {  // left - right adds sizes
        std::uint64_t carry = 0;
        for (int i = 0; i < size; ++i) {
            carry += static_cast<std::uint64_t>(left[i]) + right[i];
            out[i] = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
        out[size] = static_cast<std::uint32_t>(carry);
        return round_exact(p.negative, out, size + 1, base);
    }
    int compare = 0;
    for (int i = size - 1; i >= 0 && compare == 0; --i)
        compare = left[i] == right[i] ? 0 : left[i] > right[i] ? 1 : -1;
    if (compare == 0) return 0.0;
    const std::uint32_t* big = compare > 0 ? left : right;
    const std::uint32_t* small = compare > 0 ? right : left;
    std::int64_t borrow = 0;
    for (int i = 0; i < size; ++i) {
        borrow += static_cast<std::int64_t>(big[i]) - small[i];
        out[i] = static_cast<std::uint32_t>(borrow);
        borrow >>= 32;
    }
    return round_exact(p.negative != (compare < 0), out, size, base);
}

}  // namespace tminus
