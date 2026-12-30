// Random formulas and unpleasant data.
#pragma once
#include <bit>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "tminus/engine.hpp"
#include "tminus/scalar.hpp"

namespace tminus::testing {

class Formulas {
public:
    // leads: allow lead(); adjusted: only use the adjusted price columns
    Formulas(std::uint64_t seed, bool leads, bool endless = true) : r_(seed), leads_(leads), endless_(endless) {}

    std::string number(int depth) {
        if (depth <= 0 || pick(8) == 0) {
            static const char* columns[] = {"open", "high", "low", "close", "volume", "eps"};
            static const char* constants[] = {"0", "1", "2.5", "0.1", "1e9"};
            return pick(6) == 0 ? constants[pick(5)] : columns[pick(6)];
        }
        const auto sub = [&] { return number(depth - 1); };
        const std::string n = std::to_string(1 + pick(pick(4) == 0 ? 40 : 6));
        const std::string n2 = std::to_string(2 + pick(pick(4) == 0 ? 40 : 6));
        switch (pick(27)) {
            case 0: case 1: return "(" + sub() + " + " + sub() + ")";
            case 2: case 3: return "(" + sub() + " - " + sub() + ")";
            case 4: return "(" + sub() + " * " + sub() + ")";
            case 5: case 6: return "(" + sub() + " / " + sub() + ")";
            case 7: return "lag(" + sub() + ", " + n + ")";
            case 8: return leads_ ? "lead(" + sub() + ", " + n + ")" : "lag(" + sub() + ", " + n + ")";
            case 9: return "sum(" + sub() + ", " + n + ")";
            case 10: return "mean(" + sub() + ", " + n + ")";
            case 11: return "std(" + sub() + ", " + n2 + ")";
            case 12: return "var(" + sub() + ", " + n2 + ")";
            case 13: return "corr(" + sub() + ", " + sub() + ", " + n2 + ")";
            case 14: return "cov(" + sub() + ", " + sub() + ", " + n2 + ")";
            case 15: return std::string(pick(2) ? "min(" : "max(") + sub() + ", " + n + ")";
            case 16: return std::string(pick(2) ? "argmin(" : "argmax(") + sub() + ", " + n + ")";
            case 17: return "ts_rank(" + sub() + ", " + n + ")";
            case 18: return "median(" + sub() + ", " + n + ")";
            case 19: return endless_ ? "ema(" + sub() + ", " + n + ")" : "wma(" + sub() + ", " + n + ")";
            case 20: return "wma(" + sub() + ", " + n + ")";
            case 21: {
                static const char* cross[] = {"rank", "cs_mean", "demean", "cs_zscore", "scale"};
                return std::string(cross[pick(5)]) + "(" + sub() + ")";
            }
            case 22: {
                static const char* one[] = {"abs", "sign", "sqrt", "log", "exp", "-"};
                return std::string(one[pick(6)]) + "(" + sub() + ")";
            }
            case 23: return "(if " + truth(depth - 1) + " then " + sub() + " else " + sub() + ")";
            case 24: return "fill(" + sub() + ", " + sub() + ")";
            case 25: return "returns(" + sub() + ", " + n + ")";
            default: return std::string(pick(2) ? "smaller(" : "larger(") + sub() + ", " + sub() + ")";
        }
    }
    std::string truth(int depth) {
        static const char* compare[] = {" < ", " <= ", " > ", " >= ", " == ", " != "};
        switch (depth <= 0 ? 0 : pick(5)) {
            case 1: return "(" + truth(depth - 1) + " and " + truth(depth - 1) + ")";
            case 2: return "(" + truth(depth - 1) + " or " + truth(depth - 1) + ")";
            case 3: return "(not " + truth(depth - 1) + ")";
            case 4: return "is_missing(" + number(depth - 1) + ")";
            default: return "(" + number(depth - 1) + compare[pick(6)] + number(depth - 1) + ")";
        }
    }
    std::uint64_t pick(std::uint64_t n) { return r_() % n; }

private:
    std::mt19937_64 r_;
    bool leads_, endless_;
};

struct Table {
    int symbols;
    std::ptrdiff_t rows;
    std::vector<std::vector<double>> columns;
    std::vector<const double*> pointers() const {
        std::vector<const double*> p;
        for (const auto& c : columns) p.push_back(c.data());
        return p;
    }
};

// kind 0: price-like; 1: many ties and zeros; 2: any size of number; 3: price-like with outliers
inline Table random_table(const Program& program, int symbols, std::ptrdiff_t rows, int kind, std::uint64_t seed) {
    std::mt19937_64 r(seed);
    const auto uniform = [&] { return static_cast<double>(r() >> 11) * 0x1p-53; };
    Table t{symbols, rows, {}};
    const double holes = r() % 3 == 0 ? 0.0 : 0.01;
    for (std::size_t c = 0; c < program.columns.size(); ++c) {
        auto& x = t.columns.emplace_back();
        for (int s = 0; s < symbols; ++s) {
            double level = 100 * portable_exp(uniform() - 0.5);
            for (std::ptrdiff_t i = 0; i < rows; ++i) {
                level *= 1 + 0.02 * (uniform() - 0.5);
                double v = level;
                if (kind == 0 || kind == 3) v = r() % 2 == 0 ? std::round(level * 100) / 100 : level;
                if (kind == 1) v = static_cast<double>(r() % 5) - 2;
                if (kind == 2) v = std::ldexp(uniform() - 0.5, static_cast<int>(r() % 2090) - 1070);
                if (kind == 3 && r() % 200 == 0) v *= std::ldexp(1.0, static_cast<int>(r() % 300) - 150);
                if (uniform() < holes) v = r() % 4 == 0 ? HUGE_VAL : kMissing;
                x.push_back(v);
            }
        }
    }
    return t;
}

using Result = std::vector<std::vector<double>>;

inline Result batch(const Program& p, const Table& t, BatchOptions options = {}) {
    Result out(p.outputs.size(), std::vector<double>(static_cast<std::size_t>(t.symbols * t.rows), -12345.0));
    std::vector<double*> to;
    for (auto& o : out) to.push_back(o.data());
    run_batch(p, t.symbols, t.rows, t.pointers(), to, options);
    return out;
}

// Feeds the live engine one bar at a time, handing over only what has arrived.
inline Result live(const Program& p, const Table& t) {
    const auto symbols = static_cast<std::size_t>(t.symbols);
    Result out(p.outputs.size(), std::vector<double>(symbols * static_cast<std::size_t>(t.rows), -12345.0));
    Live engine(p, t.symbols);
    int late = 0;
    for (const Output& o : p.outputs) late = std::max(late, o.late);
    std::vector<std::vector<double>> now(p.columns.size(), std::vector<double>(symbols));
    std::vector<const double*> pointers;
    for (const auto& c : now) pointers.push_back(c.data());
    const auto load = [&](std::ptrdiff_t step, bool at_open) {
        for (std::size_t c = 0; c < now.size(); ++c)
            for (std::size_t s = 0; s < symbols; ++s) {
                const std::ptrdiff_t row = step - p.columns[c].delay;
                const bool arrived = p.columns[c].at_open || !at_open;
                // 777 would show up in the output if the engine looked at a column before its time
                now[c][s] = !arrived ? 777.0 : row >= 0 && row < t.rows ? t.columns[c][s * static_cast<std::size_t>(t.rows) + static_cast<std::size_t>(row)] : kMissing;
            }
    };
    const auto take = [&](std::ptrdiff_t step, bool at_open) {
        for (std::size_t o = 0; o < p.outputs.size(); ++o) {
            const std::ptrdiff_t row = step - p.outputs[o].late;
            if (p.outputs[o].at_open != at_open || row < 0 || row >= t.rows) continue;
            for (std::size_t s = 0; s < symbols; ++s)
                out[o][s * static_cast<std::size_t>(t.rows) + static_cast<std::size_t>(row)] = engine.output(o)[s];
        }
    };
    for (std::ptrdiff_t step = 0; step < t.rows + late; ++step) {
        load(step, true);
        engine.open(pointers);
        take(step, true);
        load(step, false);
        engine.close(pointers);
        take(step, false);
    }
    return out;
}

inline std::ptrdiff_t different_bits(const std::vector<double>& a, const std::vector<double>& b) {
    std::ptrdiff_t n = 0;
    for (std::size_t i = 0; i < a.size(); ++i) n += std::bit_cast<std::uint64_t>(a[i]) != std::bit_cast<std::uint64_t>(b[i]);
    return n;
}

// One number for the results of many formulas from both engines (tests/digest.cpp).
inline constexpr std::uint64_t kDigestStart = 14695981039346656037ULL;
inline void digest_formula(std::uint64_t k, std::uint64_t& hash, int& formulas, int& values) {
    Compiled c;
    for (std::uint64_t attempt = 0; attempt == 0 || !c.ok(); ++attempt)  // a few are rejected (stocks without data)
        c = compile("input eps delay 2\nlabel s = " + Formulas(k + 5000 + attempt * 1'000'003, true).number(4));
    ++formulas;
    const Table t = random_table(c.program, 3, 120, static_cast<int>(k % 4), k);
    for (const Result& r : {batch(c.program, t), live(c.program, t)})
        for (const double v : r[0]) {
            hash = (hash ^ std::bit_cast<std::uint64_t>(v)) * 1099511628211ULL;
            ++values;
        }
}

}  // namespace tminus::testing
