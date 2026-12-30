#include <stdexcept>
#include <variant>

#include "tminus/cross.hpp"
#include "tminus/engine.hpp"

namespace tminus {

int warmup(const Program& program) {
    std::vector<int> need;
    int most = 0;
    for (const Node& n : program.nodes) {
        int w = 0;
        for (const int x : {n.a, n.b, n.c})
            if (x >= 0) w = std::max(w, need[static_cast<std::size_t>(x)]);
        if (n.op == Op::Delay) w += n.n;
        if (is_window(n.op)) w += n.n - 1;
        need.push_back(w);
        most = std::max(most, w);
    }
    return most;
}

namespace {
using AnyWindow = std::variant<std::monostate, Ring, SumWindow, MeanWindow, VarWindow, PairWindow, WmaWindow, ExtremeWindow,
                               RankWindow, MedianWindow, Ema>;

AnyWindow make_window(const Node& n) {
    switch (n.op) {
        case Op::Delay: return Ring(n.n);
        case Op::Sum: return SumWindow(n.n);
        case Op::Mean: return MeanWindow(n.n);
        case Op::Var: return VarWindow(n.n, false);
        case Op::Std: return VarWindow(n.n, true);
        case Op::Cov: return PairWindow(n.n, false);
        case Op::Corr: return PairWindow(n.n, true);
        case Op::Wma: return WmaWindow(n.n);
        case Op::Min: return ExtremeWindow(n.n, false, false);
        case Op::Max: return ExtremeWindow(n.n, true, false);
        case Op::ArgMin: return ExtremeWindow(n.n, false, true);
        case Op::ArgMax: return ExtremeWindow(n.n, true, true);
        case Op::Rank: return RankWindow(n.n);
        case Op::Median: return MedianWindow(n.n);
        case Op::Ema: return Ema(n.n);
        default: return std::monostate{};
    }
}
}  // namespace

struct Live::State {
    Program program;
    std::size_t symbols;
    std::vector<std::vector<double>> values;     // by node, then symbol
    std::vector<std::vector<AnyWindow>> windows;  // by node, then symbol; empty where not needed
    CrossSection cross;
    bool opened = false;

    template <class W, class F>
    void slide(std::size_t i, F f) {
        for (std::size_t s = 0; s < symbols; ++s) values[i][s] = f(*std::get_if<W>(&windows[i][s]), s);
    }

    void run(std::size_t i, std::span<const double* const> columns) {
        const Node& n = program.nodes[i];
        double* out = values[i].data();
        const auto input = [&](int x) { return x < 0 ? nullptr : values[static_cast<std::size_t>(x)].data(); };
        const double* a = input(n.a);
        const double* b = input(n.b);
        const double* c = input(n.c);
        const auto each = [&](auto f) {
            for (std::size_t s = 0; s < symbols; ++s) out[s] = f(s);
        };
        switch (n.op) {
            case Op::Input: {
                const double* x = columns[static_cast<std::size_t>(n.n)];
                each([&](std::size_t s) { return clean(x[s]); });
                break;
            }
            case Op::Const: break;  // set once
            case Op::Neg: each([&](std::size_t s) { return scalar::neg(a[s]); }); break;
            case Op::Abs: each([&](std::size_t s) { return scalar::abs(a[s]); }); break;
            case Op::Sign: each([&](std::size_t s) { return scalar::sign(a[s]); }); break;
            case Op::Sqrt: each([&](std::size_t s) { return scalar::sqrt(a[s]); }); break;
            case Op::Log: each([&](std::size_t s) { return scalar::log(a[s]); }); break;
            case Op::Exp: each([&](std::size_t s) { return scalar::exp(a[s]); }); break;
            case Op::Not: each([&](std::size_t s) { return scalar::logical_not(a[s]); }); break;
            case Op::IsMissing: each([&](std::size_t s) { return scalar::is_missing(a[s]); }); break;
            case Op::Add: each([&](std::size_t s) { return scalar::add(a[s], b[s]); }); break;
            case Op::Sub: each([&](std::size_t s) { return scalar::sub(a[s], b[s]); }); break;
            case Op::Mul: each([&](std::size_t s) { return scalar::mul(a[s], b[s]); }); break;
            case Op::Div: each([&](std::size_t s) { return scalar::div(a[s], b[s]); }); break;
            case Op::Min2: each([&](std::size_t s) { return scalar::smaller(a[s], b[s]); }); break;
            case Op::Max2: each([&](std::size_t s) { return scalar::larger(a[s], b[s]); }); break;
            case Op::Less: each([&](std::size_t s) { return scalar::less(a[s], b[s]); }); break;
            case Op::LessEqual: each([&](std::size_t s) { return scalar::less_equal(a[s], b[s]); }); break;
            case Op::Equal: each([&](std::size_t s) { return scalar::equal(a[s], b[s]); }); break;
            case Op::And: each([&](std::size_t s) { return scalar::logical_and(a[s], b[s]); }); break;
            case Op::Or: each([&](std::size_t s) { return scalar::logical_or(a[s], b[s]); }); break;
            case Op::Fill: each([&](std::size_t s) { return scalar::fill(a[s], b[s]); }); break;
            case Op::If: each([&](std::size_t s) { return scalar::choose(a[s], b[s], c[s]); }); break;
            // The newest value goes in at the end of the bar, so a delay cannot see it early.
            case Op::Delay: slide<Ring>(i, [](Ring& w, std::size_t) { return w.oldest(); }); break;
            case Op::Sum: slide<SumWindow>(i, [&](SumWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Mean: slide<MeanWindow>(i, [&](MeanWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Var:
            case Op::Std: slide<VarWindow>(i, [&](VarWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Wma: slide<WmaWindow>(i, [&](WmaWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Cov:
            case Op::Corr: slide<PairWindow>(i, [&](PairWindow& w, std::size_t s) { return w.push(a[s], b[s]); }); break;
            case Op::Min:
            case Op::Max:
            case Op::ArgMin:
            case Op::ArgMax: slide<ExtremeWindow>(i, [&](ExtremeWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Rank: slide<RankWindow>(i, [&](RankWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Median: slide<MedianWindow>(i, [&](MedianWindow& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::Ema: slide<Ema>(i, [&](Ema& w, std::size_t s) { return w.push(a[s]); }); break;
            case Op::CsRank: cross.rank({a, symbols}, {out, symbols}); break;
            case Op::CsMean: cross.mean({a, symbols}, {out, symbols}); break;
            case Op::CsDemean: cross.demean({a, symbols}, {out, symbols}); break;
            case Op::CsZscore: cross.zscore({a, symbols}, {out, symbols}); break;
            case Op::CsScale: cross.scale({a, symbols}, {out, symbols}); break;
        }
    }

    void part(bool at_open, std::span<const double* const> columns) {
        for (std::size_t i = 0; i < program.nodes.size(); ++i)
            if (program.nodes[i].at_open == at_open) run(i, columns);
    }
    void end_of_bar() {
        for (std::size_t i = 0; i < program.nodes.size(); ++i) {
            const Node& n = program.nodes[i];
            if (n.op != Op::Delay) continue;
            const double* a = values[static_cast<std::size_t>(n.a)].data();
            for (std::size_t s = 0; s < symbols; ++s) std::get_if<Ring>(&windows[i][s])->push(a[s]);
        }
    }
};

Live::Live(Program program, int symbols) : state_(std::make_unique<State>()) {
    if (symbols < 1) throw std::invalid_argument("at least one symbol is needed");
    State& s = *state_;
    s.program = std::move(program);
    s.symbols = static_cast<std::size_t>(symbols);
    for (const Node& n : s.program.nodes) {
        s.values.emplace_back(s.symbols, n.op == Op::Const ? n.value : kMissing);
        s.windows.emplace_back();
        if (n.op == Op::Delay || is_window(n.op) || n.op == Op::Ema)
            for (std::size_t k = 0; k < s.symbols; ++k) s.windows.back().push_back(make_window(n));
    }
    const std::vector<double> nothing(s.symbols, kMissing);
    const std::vector<const double*> columns(s.program.columns.size(), nothing.data());
    for (int i = warmup(s.program); i > 0; --i) {
        open(columns);
        close(columns);
    }
}
Live::~Live() = default;
Live::Live(Live&&) noexcept = default;

void Live::open(std::span<const double* const> columns) {
    if (state_->opened) throw std::logic_error("open() twice without close()");
    state_->part(true, columns);
    state_->opened = true;
}
void Live::close(std::span<const double* const> columns) {
    if (!state_->opened) throw std::logic_error("close() without open()");
    state_->part(false, columns);
    state_->end_of_bar();
    state_->opened = false;
}
std::span<const double> Live::output(std::size_t index) const {
    return state_->values[static_cast<std::size_t>(state_->program.outputs[index].node)];
}

}  // namespace tminus
