// bench [symbols] [rows]: nanoseconds per symbol and bar, single operators and whole formulas.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>

#include "many.hpp"
#include "momentum.hpp"
#include "random.hpp"

using namespace tminus;
using namespace tminus::testing;

// The fastest of many runs, because other programs can only slow a run down.
static double best_within(double seconds, const std::function<void()>& f) {
    using Clock = std::chrono::steady_clock;
    const auto stop = Clock::now() + std::chrono::duration<double>(seconds);
    double best = 1e300;
    do {
        const auto start = Clock::now();
        f();
        best = std::min(best, std::chrono::duration<double, std::nano>(Clock::now() - start).count());
    } while (Clock::now() < stop);
    return best;
}

// The usual way: add the newest value, subtract the oldest. Fast, but it drifts.
static void running_mean(const double* x, std::ptrdiff_t rows, int n, double* out) {
    double sum = 0;
    for (std::ptrdiff_t i = 0; i < rows; ++i) {
        sum += x[i];
        if (i >= n) sum -= x[i - n];
        out[i] = i >= n - 1 ? sum / n : kMissing;
    }
}

int main(int argc, char** argv) {
    const int symbols = argc > 1 ? std::atoi(argv[1]) : 64;
    const std::ptrdiff_t rows = argc > 2 ? std::atoll(argv[2]) : 20000;
    const double cells = static_cast<double>(symbols) * static_cast<double>(rows);
    const int cores = static_cast<int>(std::thread::hardware_concurrency());
    std::printf("%d symbols, %td bars, %d threads available; ns per symbol and bar\n\n", symbols, rows, cores);
    std::printf("%-42s %10s %10s %10s\n", "", "live", "history", "history");
    std::printf("%-42s %10s %10s %10s\n", "", "1 thread", "1 thread", "all");
    const char* formulas[] = {
        "close / lag(close, 1) - 1", "mean(close, 20)", "mean(returns(close, 1), 20)", "std(close, 20)", "std(returns(close, 1), 20)",
        "corr(returns(close, 1), volume, 20)", "max(close, 20)", "max(close, 250)", "ts_rank(close, 20)", "median(close, 20)", "ema(close, 20)",
        "wma(close, 20)", "rank(close)", "cs_zscore(close)"};
    std::vector<std::string> sources;
    for (const char* f : formulas) sources.push_back(std::string("signal s = ") + f);
    sources.push_back("ret = close / lag(close, 1) - 1\nsignal momentum = rank(mean(ret, 20) / std(ret, 60))");
    for (const std::string& source : sources) {
        const Compiled c = compile(source);
        const Table t = random_table(c.program, symbols, rows, 0, 1);
        const auto in = t.pointers();
        std::vector<std::vector<double>> out(c.program.outputs.size(), std::vector<double>(static_cast<std::size_t>(cells)));
        std::vector<double*> to;
        for (auto& o : out) to.push_back(o.data());
        const double one = best_within(0.8, [&] { run_batch(c.program, symbols, rows, in, to, {.threads = 1}); });
        const double all = best_within(0.8, [&] { run_batch(c.program, symbols, rows, in, to); });
        // The live engine takes one row of all symbols; the table is turned beforehand.
        std::vector<std::vector<double>> turned(t.columns.size(), std::vector<double>(static_cast<std::size_t>(cells)));
        for (std::size_t k = 0; k < t.columns.size(); ++k)
            for (int s = 0; s < symbols; ++s)
                for (std::ptrdiff_t r = 0; r < rows; ++r)
                    turned[k][static_cast<std::size_t>(r * symbols + s)] = t.columns[k][static_cast<std::size_t>(s * rows + r)];
        const double live_time = best_within(0.8, [&] {
            Live engine(c.program, symbols);
            std::vector<const double*> now(turned.size());
            for (std::ptrdiff_t r = 0; r < rows; ++r) {
                for (std::size_t k = 0; k < now.size(); ++k) now[k] = turned[k].data() + r * symbols;
                engine.open(now);
                engine.close(now);
            }
        });
        std::string name = source.starts_with("signal s = ") ? source.substr(11) : "momentum.tm, without its label";
        std::printf("%-42s %10.2f %10.2f %10.2f\n", name.c_str(), live_time / cells, one / cells, all / cells);
    }

    const Compiled c = compile("signal s = close");
    const Table t = random_table(c.program, 1, 200000, 0, 1);
    std::vector<double> out(200000);
    std::printf("\nordinary running mean, 20 bars, not exact: %.2f\n",
                best_within(0.5, [&] { running_mean(t.columns[0].data(), 200000, 20, out.data()); }) / 200000);

    // One bar of the generated class, for all symbols.
    momentum<64> generated;
    std::vector<double> row(64, 100.0);
    std::vector<double> times;
    std::mt19937_64 r(1);
    for (int i = 0; i < 40000; ++i) {
        for (double& v : row) v *= 1 + 0.001 * (static_cast<double>(r() % 201) - 100) / 100;
        const auto start = std::chrono::steady_clock::now();
        generated.open();
        generated.close(row.data());
        times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
    }
    std::sort(times.begin(), times.end());
    std::printf("generated momentum.tm, one bar for 64 symbols: median %.1f us, 99th percentile %.1f us\n",
                times[times.size() / 2], times[times.size() * 99 / 100]);
}
