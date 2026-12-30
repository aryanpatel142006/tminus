// The history engine: history is cut into tiles of rows that know nothing of each other.
//
// A formula with a finite memory of W rows gives the right answer from any starting point once it
// has seen W rows. So each tile starts W rows early, throws those rows away, and can run on any
// thread in any order. This only works because sums are exact: with ordinary running sums every
// starting point rounds differently.
#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "tminus/cross.hpp"
#include "tminus/engine.hpp"
#include "tiles.hpp"

namespace tminus {
namespace {

template <class F>
void parallel(int threads, std::ptrdiff_t count, F f) {
    threads = static_cast<int>(std::min<std::ptrdiff_t>(threads, count));
    if (threads <= 1) {
        for (std::ptrdiff_t i = 0; i < count; ++i) f(i, 0);
        return;
    }
#ifndef __EMSCRIPTEN__
    std::atomic<std::ptrdiff_t> next{0};
    std::exception_ptr error;
    std::mutex lock;
    std::vector<std::jthread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            try {
                for (std::ptrdiff_t i = next++; i < count; i = next++) f(i, t);
            } catch (...) {
                const std::scoped_lock guard(lock);
                error = std::current_exception();
                next = count;
            }
        });
    pool.clear();
    if (error) std::rethrow_exception(error);
#endif
}

struct Plan {
    const Program& program;
    std::ptrdiff_t symbols;
    std::ptrdiff_t rows;
    std::span<const double* const> columns;
    std::span<double* const> outputs;
    std::vector<char> shared;     // nodes that must be kept for all symbols of a tile
    std::vector<int> slot;        // buffer number within its kind
    int shared_count = 0;
    int private_count = 0;
    int levels = 1;
};

struct Worker {
    std::vector<double> buffers;  // private nodes: one symbol
    Scratch scratch;
    CrossSection cross;
    std::vector<double> row_in, row_out;
};

class Tile {
public:
    // Steps [first, last) of the program; outputs are kept from `keep` on.
    Tile(const Plan& p, std::ptrdiff_t first, std::ptrdiff_t keep, std::ptrdiff_t last, std::vector<double>& shared)
        : p_(p), first_(first), keep_(keep), size_(last - first), shared_(shared) {
        shared_.resize(static_cast<std::size_t>(p.shared_count * p.symbols * size_));
    }

    void symbol(int level, std::ptrdiff_t s, Worker& w) {
        w.buffers.resize(static_cast<std::size_t>(p_.private_count * size_));
        for (std::size_t i = 0; i < p_.program.nodes.size(); ++i) {
            const Node& n = p_.program.nodes[i];
            if (n.level == level && !is_cross(n.op)) run(i, n, s, w);
            // Private buffers are filled again when a later level needs them.
        }
        for (std::size_t o = 0; o < p_.program.outputs.size(); ++o) {
            const Output& output = p_.program.outputs[o];
            if (p_.program.nodes[static_cast<std::size_t>(output.node)].level == level) emit(o, output, s, w);
        }
    }

    void cross(std::size_t i, Worker& w) {
        const Node& n = p_.program.nodes[i];
        const auto symbols = static_cast<std::size_t>(p_.symbols);
        constexpr std::ptrdiff_t kRows = 32;  // rows turned at a time, to stay in cache
        w.row_in.resize(symbols * kRows);
        w.row_out.resize(symbols * kRows);
        for (std::ptrdiff_t from = 0; from < size_; from += kRows) {
            const std::ptrdiff_t count = std::min(kRows, size_ - from);
            for (std::ptrdiff_t s = 0; s < p_.symbols; ++s) {
                const double* x = buffer(n.a, s, w) + from;
                for (std::ptrdiff_t t = 0; t < count; ++t) w.row_in[static_cast<std::size_t>(t * p_.symbols + s)] = x[t];
            }
            for (std::ptrdiff_t t = 0; t < count; ++t) {
                const std::span<const double> x(w.row_in.data() + t * p_.symbols, symbols);
                const std::span<double> y(w.row_out.data() + t * p_.symbols, symbols);
                switch (n.op) {
                    case Op::CsRank: w.cross.rank(x, y); break;
                    case Op::CsMean: w.cross.mean(x, y); break;
                    case Op::CsDemean: w.cross.demean(x, y); break;
                    case Op::CsZscore: w.cross.zscore(x, y); break;
                    default: w.cross.scale(x, y); break;
                }
            }
            for (std::ptrdiff_t s = 0; s < p_.symbols; ++s) {
                double* y = buffer(static_cast<int>(i), s, w) + from;
                for (std::ptrdiff_t t = 0; t < count; ++t) y[t] = w.row_out[static_cast<std::size_t>(t * p_.symbols + s)];
            }
        }
    }

private:
    double* buffer(int node, std::ptrdiff_t s, Worker& w) {
        const auto i = static_cast<std::size_t>(node);
        if (p_.shared[i] != 0) return shared_.data() + (p_.slot[i] * p_.symbols + s) * size_;
        return w.buffers.data() + p_.slot[i] * size_;
    }

    void run(std::size_t i, const Node& n, std::ptrdiff_t s, Worker& w) {
        double* out = buffer(static_cast<int>(i), s, w);
        const double* a = n.a < 0 ? nullptr : buffer(n.a, s, w);
        const double* b = n.b < 0 ? nullptr : buffer(n.b, s, w);
        const double* c = n.c < 0 ? nullptr : buffer(n.c, s, w);
        const std::ptrdiff_t size = size_;
        const auto each = [out, size](auto f) {
            for (std::ptrdiff_t t = 0; t < size; ++t) out[t] = f(t);
        };
        const auto window = [&](auto state) {
            for (std::ptrdiff_t t = 0; t < size; ++t) out[t] = state.push(a[t]);
        };
        switch (n.op) {
            case Op::Input: {
                const double* x = p_.columns[static_cast<std::size_t>(n.n)] + s * p_.rows;
                const std::ptrdiff_t shift = first_ - p_.program.columns[static_cast<std::size_t>(n.n)].delay;
                each([&](std::ptrdiff_t t) { return t + shift >= 0 && t + shift < p_.rows ? clean(x[t + shift]) : kMissing; });
                break;
            }
            case Op::Const: each([&](std::ptrdiff_t) { return n.value; }); break;
            case Op::Neg: each([&](std::ptrdiff_t t) { return scalar::neg(a[t]); }); break;
            case Op::Abs: each([&](std::ptrdiff_t t) { return scalar::abs(a[t]); }); break;
            case Op::Sign: each([&](std::ptrdiff_t t) { return scalar::sign(a[t]); }); break;
            case Op::Sqrt: each([&](std::ptrdiff_t t) { return scalar::sqrt(a[t]); }); break;
            case Op::Log: each([&](std::ptrdiff_t t) { return scalar::log(a[t]); }); break;
            case Op::Exp: each([&](std::ptrdiff_t t) { return scalar::exp(a[t]); }); break;
            case Op::Not: each([&](std::ptrdiff_t t) { return scalar::logical_not(a[t]); }); break;
            case Op::IsMissing: each([&](std::ptrdiff_t t) { return scalar::is_missing(a[t]); }); break;
            case Op::Add: each([&](std::ptrdiff_t t) { return scalar::add(a[t], b[t]); }); break;
            case Op::Sub: each([&](std::ptrdiff_t t) { return scalar::sub(a[t], b[t]); }); break;
            case Op::Mul: each([&](std::ptrdiff_t t) { return scalar::mul(a[t], b[t]); }); break;
            case Op::Div: each([&](std::ptrdiff_t t) { return scalar::div(a[t], b[t]); }); break;
            case Op::Min2: each([&](std::ptrdiff_t t) { return scalar::smaller(a[t], b[t]); }); break;
            case Op::Max2: each([&](std::ptrdiff_t t) { return scalar::larger(a[t], b[t]); }); break;
            case Op::Less: each([&](std::ptrdiff_t t) { return scalar::less(a[t], b[t]); }); break;
            case Op::LessEqual: each([&](std::ptrdiff_t t) { return scalar::less_equal(a[t], b[t]); }); break;
            case Op::Equal: each([&](std::ptrdiff_t t) { return scalar::equal(a[t], b[t]); }); break;
            case Op::And: each([&](std::ptrdiff_t t) { return scalar::logical_and(a[t], b[t]); }); break;
            case Op::Or: each([&](std::ptrdiff_t t) { return scalar::logical_or(a[t], b[t]); }); break;
            case Op::Fill: each([&](std::ptrdiff_t t) { return scalar::fill(a[t], b[t]); }); break;
            case Op::If: each([&](std::ptrdiff_t t) { return scalar::choose(a[t], b[t], c[t]); }); break;
            case Op::Delay: each([&](std::ptrdiff_t t) { return t >= n.n ? a[t - n.n] : kMissing; }); break;
            case Op::Sum:
            case Op::Mean: tile_sum(a, size, n.n, n.op == Op::Mean, out, w.scratch); break;
            case Op::Var:
            case Op::Std: tile_var(a, size, n.n, n.op == Op::Std, out, w.scratch); break;
            case Op::Cov:
            case Op::Corr: tile_pair(a, b, size, n.n, n.op == Op::Corr, out, w.scratch); break;
            case Op::Min:
            case Op::Max: tile_extreme(a, size, n.n, n.op == Op::Max, out, w.scratch); break;
            case Op::Rank: tile_rank(a, size, n.n, out, w.scratch); break;
            case Op::Wma: window(WmaWindow(n.n)); break;
            case Op::ArgMin:
            case Op::ArgMax: window(ExtremeWindow(n.n, n.op == Op::ArgMax, true)); break;
            case Op::Median: window(MedianWindow(n.n)); break;
            case Op::Ema: window(Ema(n.n)); break;
            default: break;  // cross-sectional nodes have their own loop
        }
    }

    // Step t of a label belongs to row t - late.
    void emit(std::size_t o, const Output& output, std::ptrdiff_t s, Worker& w) {
        const double* x = buffer(output.node, s, w);
        double* to = p_.outputs[o] + s * p_.rows;
        const std::ptrdiff_t from_row = std::max<std::ptrdiff_t>(0, keep_ - output.late);
        const std::ptrdiff_t to_row = std::min(p_.rows, first_ + size_ - output.late);
        for (std::ptrdiff_t r = from_row; r < to_row; ++r) to[r] = x[r + output.late - first_];
    }

    const Plan& p_;
    std::ptrdiff_t first_, keep_, size_;
    std::vector<double>& shared_;
};

}  // namespace

void run_batch(const Program& program, int symbols, std::ptrdiff_t rows, std::span<const double* const> columns,
               std::span<double* const> outputs, BatchOptions options) {
    if (symbols < 1 || rows < 0) throw std::invalid_argument("bad size");
    if (columns.size() != program.columns.size() || outputs.size() != program.outputs.size())
        throw std::invalid_argument("wrong number of columns");
    if (rows == 0) return;

    Plan plan{program, symbols, rows, columns, outputs, {}, {}};
    const std::size_t count = program.nodes.size();
    plan.shared.assign(count, 0);
    plan.slot.assign(count, 0);
    for (std::size_t i = 0; i < count; ++i) {
        const Node& n = program.nodes[i];
        plan.levels = std::max(plan.levels, n.level + 1);
        if (is_cross(n.op)) plan.shared[i] = 1;
        for (const int x : {n.a, n.b, n.c})
            if (x >= 0 && (is_cross(n.op) || program.nodes[static_cast<std::size_t>(x)].level != n.level))
                plan.shared[static_cast<std::size_t>(x)] = 1;
    }
    for (std::size_t i = 0; i < count; ++i) plan.slot[i] = plan.shared[i] != 0 ? plan.shared_count++ : plan.private_count++;

    int threads = options.threads > 0 ? options.threads : static_cast<int>(std::max(1U, std::thread::hardware_concurrency()));
#ifdef __EMSCRIPTEN__
    threads = 1;
#endif
    const std::ptrdiff_t before = warmup(program);
    int late = 0;
    for (const Output& o : program.outputs) late = std::max(late, o.late);
    const bool endless = program.memory >= kForever;
    // Small enough for every thread to get some, large enough that the extra rows cost little.
    std::ptrdiff_t tile = std::clamp<std::ptrdiff_t>(rows / (2 * threads), std::max<std::ptrdiff_t>(512, 8 * before),
                                                     std::max<std::ptrdiff_t>(4096, 8 * before));
    if (options.tile > 0) tile = options.tile;
    if (endless) tile = rows + late;
    const std::ptrdiff_t tiles = (rows + late + tile - 1) / tile;

    for (std::size_t o = 0; o < outputs.size(); ++o)
        if (program.outputs[o].late > 0) std::fill_n(outputs[o], symbols * rows, kMissing);

    // Many tiles: one thread each. Few tiles: share the symbols of each tile.
    const bool by_tile = tiles >= threads;
    std::vector<Worker> workers(static_cast<std::size_t>(threads));
    std::vector<std::vector<double>> shared(by_tile ? static_cast<std::size_t>(threads) : 1);
    parallel(by_tile ? threads : 1, tiles, [&](std::ptrdiff_t k, int thread) {
        const std::ptrdiff_t keep = k * tile;
        Tile t(plan, keep - before, keep, std::min(keep + tile, rows + late), shared[static_cast<std::size_t>(thread)]);
        const int inner = by_tile ? 1 : threads;
        for (int level = 0; level < plan.levels; ++level) {
            for (std::size_t i = 0; i < count; ++i)
                if (program.nodes[i].level == level && is_cross(program.nodes[i].op))
                    t.cross(i, workers[static_cast<std::size_t>(thread)]);
            parallel(inner, symbols, [&](std::ptrdiff_t s, int u) {
                t.symbol(level, s, workers[static_cast<std::size_t>(by_tile ? thread : u)]);
            });
        }
    });
}

}  // namespace tminus
