// One row, one symbol. Both engines, constant folding and generated code use these definitions.
//
// Rules that make the same bits come out everywhere (ARM, x86, WebAssembly):
//  - build with -ffp-contract=off and never with -ffast-math;
//  - results are either finite or missing: clean() turns infinities and every kind of NaN into one
//    NaN, and -0 into +0;
//  - log and exp are written here from + - * / and bit operations, because system maths libraries
//    differ in the last bit. (Square root is exact by the standard.)
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

// Clang can be told here; other compilers need the flag.
#if defined(__clang__)
#define TMINUS_NO_FMA _Pragma("clang fp contract(off)")
#else
#define TMINUS_NO_FMA
#endif

namespace tminus {

inline const double kMissing = std::bit_cast<double>(0x7ff8000000000000ULL);

inline bool present(double x) { return x == x; }
inline double clean(double x) { return std::abs(x) <= 1.7976931348623157e308 ? x + 0.0 : kMissing; }

// log(x) = k log 2 + log(m), m in [sqrt(1/2), sqrt(2)); log(m) = 2 atanh((m-1)/(m+1)).
// The method and coefficients are the classic ones of fdlibm (Sun Microsystems, 1993, freely
// distributable), error below one unit in the last place.
inline double portable_log(double x) {
    TMINUS_NO_FMA
    if (!(x > 0)) return kMissing;
    int k = 0;
    if (x < 0x1p-1022) {
        x *= 0x1p54;
        k = -54;
    }
    auto bits = std::bit_cast<std::uint64_t>(x);
    k += static_cast<int>(bits >> 52) - 1023;
    bits = (bits & 0xfffffffffffffULL) | 0x3ff0000000000000ULL;
    double m = std::bit_cast<double>(bits);
    if (m > 1.4142135623730951) {
        m *= 0.5;
        ++k;
    }
    constexpr double ln2_high = 6.93147180369123816490e-01;
    constexpr double ln2_low = 1.90821492927058770002e-10;
    const double f = m - 1.0;
    const double s = f / (2.0 + f);
    const double z = s * s;
    const double r = z * (6.666666666666735130e-01 + z * (3.999999999940941908e-01 + z * (2.857142874366239149e-01 +
                     z * (2.222219843214978396e-01 + z * (1.818357216161805012e-01 + z * (1.531383769920937332e-01 +
                     z * 1.479819860511658591e-01))))));
    const double half = 0.5 * f * f;
    return k * ln2_high - ((half - (s * (half + r) + k * ln2_low)) - f);
}

inline double portable_exp(double x) {
    TMINUS_NO_FMA
    if (!present(x) || x > 709.782712893384) return kMissing;
    if (x < -745.1332191019412) return 0.0;
    constexpr double ln2_high = 6.93147180369123816490e-01;
    constexpr double ln2_low = 1.90821492927058770002e-10;
    const int k = static_cast<int>(1.44269504088896338700 * x + (x < 0 ? -0.5 : 0.5));
    const double high = x - k * ln2_high;
    const double low = k * ln2_low;
    const double r = high - low;
    const double t = r * r;
    const double c = r - t * (1.66666666666666019037e-01 + t * (-2.77777777770155933842e-03 +
                     t * (6.61375632143793436117e-05 + t * (-1.65339022054652515390e-06 + t * 4.13813679705723846039e-08))));
    const double y = 1.0 - ((low - (r * c) / (2.0 - c)) - high);
    // Two steps, so that results below 2^-1022 are rounded once.
    const int first = k / 2;
    const auto power = [](int e) { return std::bit_cast<double>(static_cast<std::uint64_t>(e + 1023) << 52); };
    return y * power(first) * power(k - first);
}

namespace scalar {
inline double neg(double a) { return clean(-a); }
inline double abs(double a) { return clean(std::abs(a)); }
inline double sign(double a) { return present(a) ? static_cast<double>((a > 0) - (a < 0)) : kMissing; }
inline double sqrt(double a) { return clean(std::sqrt(a)); }
inline double log(double a) { return clean(portable_log(a)); }
inline double exp(double a) { return clean(portable_exp(a)); }
inline double logical_not(double a) { return present(a) ? 1.0 - a : kMissing; }
inline double is_missing(double a) { return present(a) ? 0.0 : 1.0; }
inline double add(double a, double b) { return clean(a + b); }
inline double sub(double a, double b) { return clean(a - b); }
inline double mul(double a, double b) { return clean(a * b); }
inline double div(double a, double b) { return clean(a / b); }
inline double smaller(double a, double b) { return present(a) && present(b) ? (b < a ? b : a) : kMissing; }
inline double larger(double a, double b) { return present(a) && present(b) ? (b > a ? b : a) : kMissing; }
inline double less(double a, double b) { return present(a) && present(b) ? (a < b ? 1.0 : 0.0) : kMissing; }
inline double less_equal(double a, double b) { return present(a) && present(b) ? (a <= b ? 1.0 : 0.0) : kMissing; }
inline double equal(double a, double b) { return present(a) && present(b) ? (a == b ? 1.0 : 0.0) : kMissing; }
inline double logical_and(double a, double b) { return present(a) && present(b) ? a * b : kMissing; }
inline double logical_or(double a, double b) { return present(a) && present(b) ? (a > b ? a : b) : kMissing; }
inline double fill(double a, double b) { return present(a) ? a : b; }
inline double choose(double c, double a, double b) { return present(c) ? (c != 0 ? a : b) : kMissing; }
}  // namespace scalar

}  // namespace tminus
