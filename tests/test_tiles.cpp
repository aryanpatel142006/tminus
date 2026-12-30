// The integer kernels of the history engine against the sliding windows, over every spread of sizes.
#include <cmath>
#include <random>

#include "check.hpp"
#include "tiles.hpp"

using namespace tminus;

int main() {
    std::mt19937_64 r(3);
    Scratch scratch;
    constexpr int kSize = 90;
    std::vector<double> x(kSize), y(kSize), out(kSize);
    const auto compare = [&](auto window, const char* what, int k) {
        for (std::size_t i = 0; i < kSize; ++i) {
            double e;
            if constexpr (requires { window.push(1.0, 1.0); }) e = window.push(x[i], y[i]);
            else e = window.push(x[i]);
            if (std::bit_cast<std::uint64_t>(e) == std::bit_cast<std::uint64_t>(out[i])) continue;
            std::printf("%s, case %d, row %zu: %a %a\n", what, k, i, e, out[i]);
            CHECK(!"same bits");
            return;
        }
    };
    for (int k = 0; k < 20000 && failures < 5; ++k) {
        const int n = 2 + static_cast<int>(r() % (k % 5 == 0 ? 60 : 8));
        const auto spread = r() % 135;
        const int offset = k % 7 == 0 ? static_cast<int>(r() % 2090) - 1070 : 0;
        const bool holes = k % 3 == 0;
        const auto value = [&] {
            if (holes && r() % 50 == 0) return kMissing;
            if (k % 11 == 0) return static_cast<double>(r() % 3);
            const double m = static_cast<double>(r() >> 11) * 0x1p-53 - 0.5;
            return std::ldexp(m, std::min(offset, 850) + (r() % 6 == 0 ? static_cast<int>(r() % (spread + 1)) : 0));
        };
        for (double& v : x) v = value();
        for (double& v : y) v = value();
        tile_sum(x.data(), kSize, n, false, out.data(), scratch);
        compare(SumWindow(n), "sum", k);
        tile_sum(x.data(), kSize, n, true, out.data(), scratch);
        compare(MeanWindow(n), "mean", k);
        tile_var(x.data(), kSize, n, false, out.data(), scratch);
        compare(VarWindow(n, false), "var", k);
        tile_var(x.data(), kSize, n, true, out.data(), scratch);
        compare(VarWindow(n, true), "std", k);
        tile_pair(x.data(), y.data(), kSize, n, false, out.data(), scratch);
        compare(PairWindow(n, false), "cov", k);
        tile_pair(x.data(), y.data(), kSize, n, true, out.data(), scratch);
        compare(PairWindow(n, true), "corr", k);
        tile_extreme(x.data(), kSize, n, true, out.data(), scratch);
        compare(ExtremeWindow(n, true, false), "max", k);
        tile_extreme(x.data(), kSize, n, false, out.data(), scratch);
        compare(ExtremeWindow(n, false, false), "min", k);
        tile_rank(x.data(), kSize, n, out.data(), scratch);
        compare(RankWindow(n), "ts_rank", k);
    }
    // The longest window the compiler allows, with every counter as full as it can get.
    {
        constexpr int n = 32768;
        const double most = 0x1.fffffffffffffp+0;
        WmaWindow weighted(n);
        SumWindow plain(n);
        VarWindow spread(n, false);
        double a = 0, b = 0, c = 0;
        for (int i = 0; i < 3 * n; ++i) {
            const double x = i < n ? -most : most;
            a = weighted.push(x);
            b = plain.push(x);
            c = spread.push(x);
        }
        SumAcc exact;
        for (int w = 1; w <= n; ++w) exact.add_times(most, w);
        CHECK(a == finish::wma(exact.value(kSumBase), n));
        CHECK(b == most * n);
        CHECK(c == 0);
    }
    // Windows slide for a long time without drifting.
    for (const int n : {390, 4096, 32768}) {
        std::mt19937_64 r(3);
        const auto rows = static_cast<std::size_t>(std::max(400000, 12 * n));
        std::vector<double> x(rows);
        for (double& v : x) v = static_cast<double>(r() >> 11) * 0x1p-50;
        WmaWindow weighted(n);
        PairWindow pair(n, false);
        double a = 0, b = 0;
        for (std::size_t i = 0; i < rows; ++i) {
            a = weighted.push(x[i]);
            b = pair.push(x[i], x[rows - 1 - i]);
        }
        WmaWindow fresh_weighted(n);
        PairWindow fresh_pair(n, false);
        double c = 0, d = 0;
        for (std::size_t i = rows - static_cast<std::size_t>(n); i < rows; ++i) {
            c = fresh_weighted.push(x[i]);
            d = fresh_pair.push(x[i], x[rows - 1 - i]);
        }
        CHECK(a == c);
        CHECK(b == d);
    }
    return finish_tests("test_tiles");
}
