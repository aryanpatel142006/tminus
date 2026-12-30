// Source text -> checked program.
//
// Time model. Row t is one bar. Something is known at the open of bar t (time 2t) or at its close
// (time 2t + 1). Every expression has a type (number, truth value) and a "known at" time, measured
// from the open of its own row. A column delivered d bars late is known at 2d later. lag(x, n)
// moves that time back by 2n, lead(x, n) moves it forward, and everything else takes the latest
// time of its inputs. A signal decided at the close may use what is known at time 1, a signal
// decided at the open what is known at time 0. Anything later is look-ahead and does not compile.
//
// Adjusted prices leak in a second way: when a stock splits, its whole history is rescaled, so the
// level of an old adjusted price depends on splits that came later. Columns declared "adjusted"
// may therefore only be used in ways that cancel an unknown common factor, such as ratios. The
// rules follow Tu, Xiang and Huang, arXiv:2611.07751.
//
// Rows before the first bar exist, with every input missing. This makes every operator commute
// with shifting in time, which is what allows lags to be moved around and history to be split.
#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace tminus {

struct Span {
    int begin = 0;  // byte offsets into the source
    int end = 0;
};

struct Diagnostic {
    Span span;
    std::string code;     // "look-ahead", "whole-sample", "adjusted", "syntax", "name", "type", "argument"
    std::string message;
    std::string help;     // what to write instead; may be empty
    std::vector<std::pair<Span, std::string>> notes;
    std::string fix;      // text to put in place of the span, if there is an obvious one
};

enum class Op : std::uint8_t {
    Input, Const,
    // one row, one symbol
    Neg, Abs, Sign, Sqrt, Log, Exp, Not, IsMissing,
    Add, Sub, Mul, Div, Min2, Max2, Less, LessEqual, Equal, And, Or, Fill,
    If,
    // earlier rows, one symbol
    Delay, Sum, Mean, Var, Std, Wma, Cov, Corr, Min, Max, ArgMin, ArgMax, Rank, Median, Ema,
    // one row, all symbols
    CsRank, CsMean, CsDemean, CsZscore, CsScale,
};

const char* op_name(Op op);
inline bool is_window(Op op) { return op >= Op::Sum && op <= Op::Median; }
inline bool is_cross(Op op) { return op >= Op::CsRank; }

inline constexpr int kForever = std::numeric_limits<int>::max() / 4;

struct Node {
    Op op;
    int a = -1, b = -1, c = -1;  // operands, always earlier in the list
    int n = 0;                   // Input: column; Delay: bars; windows and Ema: length
    double value = 0.0;          // Const
    int memory = 0;              // earlier rows that can still change the result; kForever for Ema
    int level = 0;               // number of cross-sectional steps before this node can run
    bool at_open = false;        // can be computed at the open of the bar
};

struct Column {
    std::string name;
    bool at_open = false;
    int delay = 0;  // the value for row t is delivered with row t + delay
};

// What an output reads from one column, as rows relative to its own: first <= last.
struct Reads {
    int column;
    int first;
    int last;
};

struct Output {
    std::string name;
    bool label = false;    // labels may read the future; they come out `late` rows afterwards
    bool at_open = false;
    int node = -1;
    int late = 0;
    int known_at = 0;      // in half bars from the open of its own row
    std::vector<Reads> reads;
};

// For editors: what the checker worked out about a piece of the source.
struct Fact {
    Span span;
    int known_at;
    std::vector<Reads> reads;
    bool truth;
};

struct Program {
    std::vector<Column> columns;  // only the ones that are used
    std::vector<Node> nodes;      // operands before users
    std::vector<Output> outputs;
    std::vector<Fact> facts;
    int memory = 0;               // rows needed before a result is final; kForever if none is enough
};

struct Compiled {
    Program program;
    std::vector<Diagnostic> errors;
    bool ok() const { return errors.empty(); }
};

Compiled compile(std::string_view source);

// Compiler-style text with the source line and carets.
std::string render(std::string_view source, const Diagnostic& d);

}  // namespace tminus
