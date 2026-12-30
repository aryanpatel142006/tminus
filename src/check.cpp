#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>

#include "parse.hpp"
#include "tminus/scalar.hpp"

namespace tminus {
namespace {

constexpr int kAlways = -kForever;  // known_at of constants
constexpr int kLongestWindow = 32768;  // the counters of WmaWindow hold n * n * 2^32
constexpr int kFurthest = 1'000'000;   // lags and leads together

struct Failed {};

// How a value reacts when an adjusted column is rescaled by an unknown factor c.
// Times: it is multiplied by c^power. Plus: log(c) * power is added to it. No powers: unaffected.
struct Scale {
    enum Kind { Times, Plus } kind = Times;
    std::map<int, double> power;  // by adjusted input statement
    bool mixed = false;           // reacts in some other way
    Span where;                   // for mixed: the first expression that caused it

    bool free() const { return !mixed && power.empty(); }
    bool same(const Scale& o) const {
        return !mixed && !o.mixed && power == o.power && (kind == o.kind || power.empty());
    }
};

struct Value {
    int node = -1;
    int shift = 0;  // the value for row t is the node's output at step t + shift
    bool constant = false;
    double number = 0;
    bool truth = false;
    int known_at = kAlways;
    std::vector<Reads> reads;
    Scale scale;
    bool from_label = false;
    bool without_data = false;  // can be a number for a stock that has no data at all
};

double fold(Op op, double a, double b, double c) {
    switch (op) {
        case Op::Neg: return scalar::neg(a);
        case Op::Abs: return scalar::abs(a);
        case Op::Sign: return scalar::sign(a);
        case Op::Sqrt: return scalar::sqrt(a);
        case Op::Log: return scalar::log(a);
        case Op::Exp: return scalar::exp(a);
        case Op::Not: return scalar::logical_not(a);
        case Op::IsMissing: return scalar::is_missing(a);
        case Op::Add: return scalar::add(a, b);
        case Op::Sub: return scalar::sub(a, b);
        case Op::Mul: return scalar::mul(a, b);
        case Op::Div: return scalar::div(a, b);
        case Op::Min2: return scalar::smaller(a, b);
        case Op::Max2: return scalar::larger(a, b);
        case Op::Less: return scalar::less(a, b);
        case Op::LessEqual: return scalar::less_equal(a, b);
        case Op::Equal: return scalar::equal(a, b);
        case Op::And: return scalar::logical_and(a, b);
        case Op::Or: return scalar::logical_or(a, b);
        case Op::Fill: return scalar::fill(a, b);
        case Op::If: return scalar::choose(a, b, c);
        default: return kMissing;
    }
}

std::string bars(int n) { return std::to_string(n) + (n == 1 ? " bar" : " bars"); }

struct Function {
    enum Shape { One, Two, Window, PairWindow, Cross, Special } shape;
    Op op;
};

const std::map<std::string, Function, std::less<>>& functions() {
    using F = Function;
    static const std::map<std::string, Function, std::less<>> table = {
        {"abs", {F::One, Op::Abs}},           {"sign", {F::One, Op::Sign}},
        {"sqrt", {F::One, Op::Sqrt}},         {"log", {F::One, Op::Log}},
        {"exp", {F::One, Op::Exp}},           {"is_missing", {F::One, Op::IsMissing}},
        {"smaller", {F::Two, Op::Min2}},      {"larger", {F::Two, Op::Max2}},
        {"fill", {F::Two, Op::Fill}},         {"sum", {F::Window, Op::Sum}},
        {"mean", {F::Window, Op::Mean}},      {"var", {F::Window, Op::Var}},
        {"std", {F::Window, Op::Std}},        {"wma", {F::Window, Op::Wma}},
        {"min", {F::Window, Op::Min}},        {"max", {F::Window, Op::Max}},
        {"argmin", {F::Window, Op::ArgMin}},  {"argmax", {F::Window, Op::ArgMax}},
        {"ts_rank", {F::Window, Op::Rank}},   {"median", {F::Window, Op::Median}},
        {"ema", {F::Window, Op::Ema}},        {"cov", {F::PairWindow, Op::Cov}},
        {"corr", {F::PairWindow, Op::Corr}},  {"rank", {F::Cross, Op::CsRank}},
        {"cs_mean", {F::Cross, Op::CsMean}},  {"demean", {F::Cross, Op::CsDemean}},
        {"cs_zscore", {F::Cross, Op::CsZscore}}, {"scale", {F::Cross, Op::CsScale}},
        {"lag", {F::Special, Op::Delay}},     {"lead", {F::Special, Op::Delay}},
        {"delta", {F::Special, Op::Delay}},   {"returns", {F::Special, Op::Delay}},
        {"zscore", {F::Special, Op::Delay}},  {"clip", {F::Special, Op::Delay}},
        {"pow", {F::Special, Op::Delay}},
    };
    return table;
}

int distance(std::string_view a, std::string_view b) {
    std::vector<int> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = static_cast<int>(j);
    for (std::size_t i = 1; i <= a.size(); ++i) {
        int diagonal = row[0];
        row[0] = static_cast<int>(i);
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const int up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

class Checker {
public:
    Checker(std::string_view source, std::vector<Diagnostic>& errors) : source_(source), errors_(errors) {}

    Program run(const std::vector<Statement>& statements) {
        for (const char* name : {"open", "high", "low", "close", "volume"})
            columns_[name] = {{name, std::string_view(name) == "open", 0}, -1, -1};
        for (const Statement& s : statements)
            if (s.kind == Statement::Input) declare(s);
        for (const Statement& s : statements) {
            if (s.kind == Statement::Input) continue;
            try {
                define(s);
            } catch (const Failed&) {
                broken_.insert(s.name);
            }
        }
        if (errors_.empty() && program_.outputs.empty())
            report({{0, static_cast<int>(source_.size())}, "syntax", "nothing is computed: there is no signal",
                    "start a line with 'signal', for example: signal s = close / lag(close, 1) - 1", {}, ""});
        if (errors_.empty()) finish();
        return std::move(program_);
    }

private:
    struct Known {
        Column column;
        int group;  // adjusted statement, or -1
        int index;  // in program_.columns, or -1 while unused
    };
    struct Definition {
        const Statement* statement;
        Value value;
    };

    // ---- errors

    void report(Diagnostic d) {
        for (const auto& e : errors_)
            if (e.span.begin == d.span.begin && e.span.end == d.span.end && e.code == d.code) return;
        errors_.push_back(std::move(d));
    }
    [[noreturn]] void fail(Span span, std::string code, std::string message, std::string help = "", std::string fix = "") {
        report({span, std::move(code), std::move(message), std::move(help), {}, std::move(fix)});
        throw Failed{};
    }
    std::string text(Span s) const {
        std::string t(source_.substr(static_cast<std::size_t>(s.begin), static_cast<std::size_t>(s.end - s.begin)));
        return t.size() <= 40 && t.find('\n') == std::string::npos ? t : t.substr(0, std::min<std::size_t>(37, t.find('\n'))) + "...";
    }

    // ---- statements

    void declare(const Statement& s) {
        if (functions().contains(s.name)) {
            report({s.name_span, "name", "'" + s.name + "' is a function", "give the column another name", {}, ""});
            return;
        }
        if (!declared_.insert(s.name).second) {
            report({s.name_span, "name", "'" + s.name + "' is declared twice", "", {}, ""});
            return;
        }
        const bool at_open = s.timed ? s.at_open : s.name == "open";
        columns_[s.name] = {{s.name, at_open, s.delay}, s.adjusted, -1};
        if (s.adjusted < 0) return;
        // A 2-for-1 split halves earlier prices and doubles earlier volumes.
        auto& [first, count] = adjusted_lines_[s.adjusted];
        if (++count == 1) first = &s;
        for (const Statement* x : {first, &s})
            if (count > 1 && x->name == "volume")
                report({x->name_span, "adjusted", "volume is adjusted the other way round than prices, so it cannot share their line",
                        "give it a line of its own: input volume adjusted", {}, ""});
    }

    void define(const Statement& s) {
        if (functions().contains(s.name)) fail(s.name_span, "name", "'" + s.name + "' is a function", "choose another name");
        if (columns_.contains(s.name)) fail(s.name_span, "name", "'" + s.name + "' is an input column", "choose another name");
        if (definitions_.contains(s.name) || broken_.contains(s.name))
            fail(s.name_span, "name", "'" + s.name + "' is defined twice", "names cannot be changed later; choose another one");
        Value v = eval(*s.value);
        if (s.kind == Statement::Signal) check_signal(s, v);
        if (s.kind == Statement::Label) v.from_label = true;
        definitions_[s.name] = {&s, v};
        if (s.kind == Statement::Let) return;
        if (!v.scale.free()) {
            const Span where = v.scale.mixed ? v.scale.where : s.value->span;
            Diagnostic d{where, "adjusted",
                         "'" + text(where) + "' depends on the level of an adjusted price, and that level changes when the stock splits later",
                         "use something that does not change when all prices are doubled, such as close / lag(close, 1)", {}, ""};
            if (v.scale.mixed) d.notes.push_back({s.name_span, "used by '" + s.name + "'"});
            report(std::move(d));
            throw Failed{};
        }
        Output o;
        o.name = s.name;
        o.label = s.kind == Statement::Label;
        o.at_open = s.at_open;
        o.late = std::max(0, v.shift);
        o.node = delayed(v, o.late);
        o.known_at = v.known_at;
        o.reads = v.reads;
        program_.outputs.push_back(std::move(o));
    }

    void check_signal(const Statement& s, const Value& v) {
        const int limit = s.at_open ? 0 : 1;
        if (v.known_at <= limit) return;
        blamed_.clear();
        blame(*s.value, limit, 0, s);
        throw Failed{};
    }

    // Walks down to the pieces that are known too late. `limit` is what the current expression may
    // use, `moved` how far the lags around it have already moved it into the past.
    void blame(const Expr& e, int limit, int moved, const Statement& s) {
        const Value& v = values_.at(&e);
        if (v.known_at <= limit || !blamed_.insert({&e, limit}).second) return;
        const auto note = [&](Diagnostic d) {
            if (d.span.begin < s.value->span.begin || d.span.end > s.value->span.end)
                d.notes.push_back({s.name_span, "used by signal '" + s.name + "'"});
            report(std::move(d));
        };
        const std::string when = s.at_open ? "the open" : "the close";
        if (blamed_.size() > 2000) {  // names of names of names: point at the signal itself
            report({s.value->span, "look-ahead", "'" + s.name + "' uses data that is not known at " + when, "", {}, ""});
            return;
        }
        if (e.kind == Expr::Name) {
            const auto def = definitions_.find(e.text);
            if (def != definitions_.end()) return blame(*def->second.statement->value, limit, moved, s);
            const Known& k = columns_.at(e.text);
            const int needed = (v.known_at - limit + 1) / 2;
            const std::string instead = "lag(" + e.text + ", " + std::to_string(needed) + ")";
            std::string why;
            if (k.column.delay > 0)
                why = "'" + e.text + "' arrives " + bars(k.column.delay) + " after the bar it describes";
            else if (s.at_open && v.known_at == 1 && moved == 0)
                why = "'" + e.text + "' is only known when the bar closes";
            else
                why = "'" + e.text + "' is read " + bars(needed) + " too early";
            note({e.span, "look-ahead", why + ", but '" + s.name + "' is decided at " + when,
                  "write " + instead + (moved > 0 ? " here as well" : ""), {}, instead});
            return;
        }
        if (e.kind == Expr::Call && e.text == "lead") {
            const int n = static_cast<int>(values_.at(e.args[1].get()).number);
            const Value& inner = values_.at(e.args[0].get());
            if (inner.known_at <= limit) {
                note({e.span, "look-ahead", "'" + text(e.span) + "' reads " + bars(n) + " into the future",
                      "a signal cannot use lead(); if this is what you want to predict, start the line with 'label'", {},
                      "lag" + std::string(source_.substr(static_cast<std::size_t>(e.text_span.end), static_cast<std::size_t>(e.span.end - e.text_span.end)))});
                return;
            }
            return blame(*e.args[0], limit - 2 * n, moved - n, s);
        }
        int inner_limit = limit;
        int inner_moved = moved;
        if (e.kind == Expr::Call && e.text == "lag") {
            const int n = static_cast<int>(values_.at(e.args[1].get()).number);
            inner_limit += 2 * n;
            inner_moved += n;
        }
        for (const auto& a : e.args) blame(*a, inner_limit, inner_moved, s);
    }

    // ---- program graph

    int add(Node n) {
        if (n.op == Op::Add || n.op == Op::Mul || n.op == Op::And || n.op == Op::Or || n.op == Op::Equal ||
            n.op == Op::Min2 || n.op == Op::Max2 || n.op == Op::Cov || n.op == Op::Corr)
            if (n.a > n.b) std::swap(n.a, n.b);
        const auto key = std::make_tuple(n.op, n.a, n.b, n.c, n.n, std::bit_cast<std::uint64_t>(n.value));
        const auto [it, fresh] = seen_.try_emplace(key, static_cast<int>(program_.nodes.size()));
        if (!fresh) return it->second;
        int memory = 0;
        int level = 0;
        bool at_open = true;
        for (const int x : {n.a, n.b, n.c}) {
            if (x < 0) continue;
            const Node& o = program_.nodes[static_cast<std::size_t>(x)];
            memory = std::max(memory, o.memory);
            level = std::max(level, o.level);
            at_open = at_open && o.at_open;
        }
        if (n.op == Op::Input) at_open = program_.columns[static_cast<std::size_t>(n.n)].at_open;
        if (n.op == Op::Delay) {
            memory += n.n;
            at_open = true;  // an earlier bar
        }
        if (is_window(n.op)) memory += n.n - 1;
        if (n.op == Op::Ema) memory = kForever;
        n.memory = std::min(memory, kForever);
        n.level = level + (is_cross(n.op) ? 1 : 0);
        n.at_open = at_open;
        program_.nodes.push_back(n);
        return it->second;
    }
    int constant(double x) { return add({.op = Op::Const, .value = x}); }

    // The node whose output at step t + shift is the value for row t.
    int delayed(const Value& v, int shift) {
        if (v.constant) return constant(v.number);
        const int n = shift - v.shift;
        if (n == 0) return v.node;
        const Node& x = program_.nodes[static_cast<std::size_t>(v.node)];
        if (x.op == Op::Delay) return add({.op = Op::Delay, .a = x.a, .n = x.n + n});
        return add({.op = Op::Delay, .a = v.node, .n = n});
    }

    static void merge_reads(std::vector<Reads>& into, const std::vector<Reads>& from) {
        for (const Reads& r : from) {
            const auto it = std::find_if(into.begin(), into.end(), [&](const Reads& x) { return x.column == r.column; });
            if (it == into.end()) into.push_back(r);
            else *it = {r.column, std::min(it->first, r.first), std::max(it->last, r.last)};
        }
    }

    Value apply(Op op, const std::vector<const Value*>& args, int n, bool truth) {
        Value out;
        out.truth = truth;
        bool constants = !is_window(op) && !is_cross(op) && op != Op::Ema;
        int shift = std::numeric_limits<int>::min();
        for (const Value* a : args) {
            constants = constants && a->constant;
            if (!a->constant) shift = std::max(shift, a->shift);
            out.known_at = std::max(out.known_at, a->known_at);
            out.from_label = out.from_label || a->from_label;
            merge_reads(out.reads, a->reads);
        }
        const auto number = [&](std::size_t i) { return args[i]->without_data; };
        if (op == Op::IsMissing) out.without_data = true;
        else if (op == Op::Fill) out.without_data = number(0) || number(1);
        else if (op == Op::If) out.without_data = number(0) && (number(1) || number(2));
        else out.without_data = std::all_of(args.begin(), args.end(), [](const Value* a) { return a->without_data; });
        if (constants) {
            out.constant = true;
            out.number = fold(op, args[0]->number, args.size() > 1 ? args[1]->number : 0, args.size() > 2 ? args[2]->number : 0);
            return out;
        }
        if (shift == std::numeric_limits<int>::min()) shift = 0;
        Node node{.op = op, .n = n};
        node.a = delayed(*args[0], shift);
        if (args.size() > 1) node.b = delayed(*args[1], shift);
        if (args.size() > 2) node.c = delayed(*args[2], shift);
        out.node = add(node);
        out.shift = shift;
        if (is_window(op) || op == Op::Ema)
            for (Reads& r : out.reads) r.first = op == Op::Ema ? -kForever : std::max(-kForever, r.first - (n - 1));
        return out;
    }

    static Value shifted(Value v, int n) {  // n > 0: into the future
        if (v.constant) return v;
        v.shift += n;
        v.known_at += 2 * n;
        for (Reads& r : v.reads) {
            r.first = r.first <= -kForever ? -kForever : r.first + n;
            r.last += n;
        }
        return v;
    }

    // ---- adjusted prices

    static Scale mixed(Span where, std::initializer_list<const Scale*> from) {
        for (const Scale* s : from)
            if (s->mixed) return *s;
        Scale out;
        out.mixed = true;
        out.where = where;
        return out;
    }
    static Scale combine(Scale a, const Scale& b, double factor) {
        if (a.power.empty()) a.kind = b.kind;
        for (const auto& [group, p] : b.power)
            if ((a.power[group] += factor * p) == 0) a.power.erase(group);
        return a;
    }
    static Scale times(Scale a, double factor) {
        for (auto& [group, p] : a.power) p *= factor;
        if (factor == 0) a.power.clear();
        return a;
    }
    static bool zero(const Value& v) { return v.constant && v.number == 0; }

    // Both must react alike; a literal zero goes with anything that is multiplied.
    static Scale alike(const Value& a, const Value& b, Span where) {
        if (a.scale.same(b.scale)) return a.scale;
        if (!a.scale.mixed && a.scale.kind == Scale::Times && zero(b)) return a.scale;
        if (!b.scale.mixed && b.scale.kind == Scale::Times && zero(a)) return b.scale;
        return mixed(where, {&a.scale, &b.scale});
    }

    static Scale scale_of(Op op, const std::vector<const Value*>& v, int n, Span where) {
        const Scale& a = v[0]->scale;
        if (op == Op::If) return v[0]->scale.free() ? alike(*v[1], *v[2], where) : mixed(where, {&a});
        if (v.size() == 1) {
            if (a.free()) return {};
            if (a.mixed || is_cross(op)) return mixed(where, {&a});
            const bool plus = a.kind == Scale::Plus;
            switch (op) {
                case Op::Neg: return plus ? times(a, -1) : a;
                case Op::Abs: return plus ? mixed(where, {}) : a;
                case Op::Sign: return plus ? mixed(where, {}) : Scale{};
                case Op::Sqrt: return plus ? mixed(where, {}) : times(a, 0.5);
                case Op::Log: {
                    if (plus) return mixed(where, {});
                    Scale out = a;
                    out.kind = Scale::Plus;
                    return out;
                }
                case Op::Exp: {
                    if (!plus) return mixed(where, {});
                    Scale out = a;
                    out.kind = Scale::Times;
                    return out;
                }
                case Op::IsMissing: case Op::ArgMin: case Op::ArgMax: case Op::Rank: return {};
                case Op::Var: return plus ? Scale{} : times(a, 2);
                case Op::Std: return plus ? Scale{} : a;
                case Op::Sum: return plus ? times(a, n) : a;
                default: return a;  // delays, means, extremes, medians
            }
        }
        const Scale& b = v[1]->scale;
        if (a.free() && b.free()) return {};
        if (a.mixed || b.mixed) return mixed(where, {&a, &b});
        const bool a_plus = a.kind == Scale::Plus && !a.free();
        const bool b_plus = b.kind == Scale::Plus && !b.free();
        switch (op) {
            case Op::Add: case Op::Sub:
                if ((a_plus || a.free()) && (b_plus || b.free())) return combine(a, b, op == Op::Add ? 1 : -1);
                return alike(*v[0], *v[1], where);
            case Op::Mul:
                if (a_plus && v[1]->constant) return times(a, v[1]->number);
                if (b_plus && v[0]->constant) return times(b, v[0]->number);
                return a_plus || b_plus ? mixed(where, {}) : combine(a, b, 1);
            case Op::Div:
                if (a_plus && v[1]->constant) return times(a, 1 / v[1]->number);
                return a_plus || b_plus ? mixed(where, {}) : combine(a, b, -1);
            case Op::Less: case Op::LessEqual: case Op::Equal: {
                const Scale s = alike(*v[0], *v[1], where);
                return s.mixed ? s : Scale{};
            }
            case Op::Cov: return combine(a_plus ? Scale{} : a, b_plus ? Scale{} : b, 1);
            case Op::Corr: return {};
            case Op::Min2: case Op::Max2: case Op::Fill: return alike(*v[0], *v[1], where);
            default: return mixed(where, {});
        }
    }

    // ---- expressions

    Value make(Op op, std::vector<const Value*> args, int n, bool truth, Span where) {
        Value out = apply(op, args, n, truth);
        out.scale = scale_of(op, args, n, where);
        return out;
    }

    Value eval(const Expr& e) {
        Value v = eval_inner(e);
        if (std::abs(v.shift) > kFurthest)
            fail(e.span, "argument", "this moves data by more than " + std::to_string(kFurthest) + " bars");
        values_[&e] = v;
        if (!v.constant) program_.facts.push_back({e.span, v.known_at, v.reads, v.truth});
        return v;
    }

    Value number(const Expr& e) {
        Value v = eval(e);
        if (v.truth) fail(e.span, "type", "'" + text(e.span) + "' is true or false, but a number is needed here",
                          "write (if " + text(e.span) + " then 1 else 0)");
        return v;
    }
    Value truth(const Expr& e) {
        Value v = eval(e);
        if (!v.truth) fail(e.span, "type", "'" + text(e.span) + "' is a number, but something true or false is needed here",
                           "compare it with something, for example " + text(e.span) + " > 0");
        return v;
    }
    static Value literal(double x) {
        Value v;
        v.constant = true;
        v.number = x;
        v.without_data = true;
        return v;
    }

    int count(const Expr& e, const std::string& function, int least) {
        const Value v = number(e);
        if (!v.constant)
            fail(e.span, "argument", "the number of bars has to be fixed when the formula is written", "use a whole number such as 20");
        if (v.number != std::floor(v.number) || std::abs(v.number) > kLongestWindow)
            fail(e.span, "argument", "the number of bars has to be a whole number up to " + std::to_string(kLongestWindow));
        const int n = static_cast<int>(v.number);
        if (n < 0 && (function == "lag" || function == "delta" || function == "returns"))
            fail(e.span, "look-ahead", "a negative number of bars reads " + bars(-n) + " into the future",
                 "to look ahead on purpose, use lead(x, " + std::to_string(-n) + ") on a line that starts with 'label'", std::to_string(-n));
        if (n < least)
            fail(e.span, "argument", function + " needs at least " + bars(least));
        return n;
    }

    Value eval_inner(const Expr& e) {
        switch (e.kind) {
            case Expr::Number: return literal(e.number);
            case Expr::Name: return lookup(e);
            case Expr::Unary: {
                if (e.text == "-") {
                    const Value a = number(*e.args[0]);
                    return make(Op::Neg, {&a}, 0, false, e.span);
                }
                const Value a = truth(*e.args[0]);
                return make(Op::Not, {&a}, 0, true, e.span);
            }
            case Expr::Binary: return binary(e);
            case Expr::IfElse: {
                const Value c = truth(*e.args[0]);
                const Value a = eval(*e.args[1]);
                const Value b = eval(*e.args[2]);
                if (a.truth != b.truth) fail(e.span, "type", "'then' and 'else' must both be numbers or both be true or false");
                return make(Op::If, {&c, &a, &b}, 0, a.truth, e.span);
            }
            case Expr::Call: return call(e);
        }
        throw Failed{};
    }

    Value lookup(const Expr& e) {
        const auto def = definitions_.find(e.text);
        if (def != definitions_.end()) {
            if (def->second.statement->kind == Statement::Label)
                fail(e.span, "look-ahead", "'" + e.text + "' is a label: it contains the future, so nothing else can use it",
                     "labels are only for training and scoring");
            return def->second.value;
        }
        if (broken_.contains(e.text)) throw Failed{};  // already reported
        const auto it = columns_.find(e.text);
        if (it != columns_.end()) {
            Known& k = it->second;
            if (k.index < 0) {
                k.index = static_cast<int>(program_.columns.size());
                program_.columns.push_back(k.column);
            }
            Value v;
            v.node = add({.op = Op::Input, .n = k.index});
            v.shift = k.column.delay;
            v.known_at = 2 * k.column.delay + (k.column.at_open ? 0 : 1);
            v.reads = {{k.index, 0, 0}};
            if (k.group >= 0) v.scale.power[k.group] = 1;
            return v;
        }
        if (functions().contains(e.text)) fail(e.span, "name", "'" + e.text + "' is a function and needs brackets");
        std::string help = "to use a column of your data, declare it first: input " + e.text;
        std::string fix;
        int best = 3;
        const auto consider = [&](const std::string& candidate) {
            const int d = distance(e.text, candidate);
            if (d < best && d < static_cast<int>(e.text.size())) {
                best = d;
                fix = candidate;
                help = "did you mean '" + candidate + "'?";
            }
        };
        for (const auto& [name, unused] : definitions_) consider(name);
        for (const auto& [name, unused] : columns_) consider(name);
        fail(e.span, "name", "'" + e.text + "' is not defined", help, fix);
    }

    Value binary(const Expr& e) {
        const std::string& t = e.text;
        if (t == "and" || t == "or") {
            const Value a = truth(*e.args[0]);
            const Value b = truth(*e.args[1]);
            return make(t == "and" ? Op::And : Op::Or, {&a, &b}, 0, true, e.span);
        }
        const Value a = number(*e.args[0]);
        const Value b = number(*e.args[1]);
        if (t == "+") return make(Op::Add, {&a, &b}, 0, false, e.span);
        if (t == "-") return make(Op::Sub, {&a, &b}, 0, false, e.span);
        if (t == "*") return make(Op::Mul, {&a, &b}, 0, false, e.span);
        if (t == "/") return make(Op::Div, {&a, &b}, 0, false, e.span);
        if (t == "<") return make(Op::Less, {&a, &b}, 0, true, e.span);
        if (t == "<=") return make(Op::LessEqual, {&a, &b}, 0, true, e.span);
        if (t == ">") return make(Op::Less, {&b, &a}, 0, true, e.span);
        if (t == ">=") return make(Op::LessEqual, {&b, &a}, 0, true, e.span);
        const Value same = make(Op::Equal, {&a, &b}, 0, true, e.span);
        return t == "==" ? same : make(Op::Not, {&same}, 0, true, e.span);
    }

    void arity(const Expr& e, std::size_t n, const std::string& usage) {
        if (e.args.size() != n) fail(e.span, "argument", "write it as " + usage);
    }

    Value call(const Expr& e) {
        const auto it = functions().find(e.text);
        if (it == functions().end()) unknown_function(e);
        const Function f = it->second;
        const std::string& name = e.text;
        switch (f.shape) {
            case Function::One: {
                arity(e, 1, name + "(x)");
                const Value a = number(*e.args[0]);
                return make(f.op, {&a}, 0, f.op == Op::IsMissing, e.span);
            }
            case Function::Two: {
                arity(e, 2, name + "(x, y)");
                const Value a = number(*e.args[0]);
                const Value b = number(*e.args[1]);
                return make(f.op, {&a, &b}, 0, false, e.span);
            }
            case Function::Cross: {
                arity(e, 1, name + "(x)");
                const Value a = number(*e.args[0]);
                if (a.without_data)
                    fail(e.args[0]->span, "unlisted",
                         "'" + text(e.args[0]->span) + "' is a number even for a stock without any data, so " + name + " would count stocks that are not listed yet",
                         "leave missing values missing here, and fill them afterwards: fill(" + name + "(x), 0)");
                return make(f.op, {&a}, 0, false, e.span);
            }
            case Function::Window: {
                if (e.args.size() == 1) whole_sample(e);
                arity(e, 2, name + "(x, bars)");
                const bool counts = f.op == Op::Sum || f.op == Op::Mean;
                Value a = counts ? eval(*e.args[0]) : number(*e.args[0]);
                a.truth = false;
                const int n = count(*e.args[1], name, f.op == Op::Var || f.op == Op::Std ? 2 : 1);
                return make(f.op, {&a}, n, false, e.span);
            }
            case Function::PairWindow: {
                if (e.args.size() == 2) whole_sample(e);
                arity(e, 3, name + "(x, y, bars)");
                const Value a = number(*e.args[0]);
                const Value b = number(*e.args[1]);
                const int n = count(*e.args[2], name, 2);
                return make(f.op, {&a, &b}, n, false, e.span);
            }
            case Function::Special: break;
        }
        if (name == "clip") {
            arity(e, 3, "clip(x, lowest, highest)");
            const Value x = number(*e.args[0]);
            const Value low = number(*e.args[1]);
            const Value high = number(*e.args[2]);
            const Value up = make(Op::Max2, {&x, &low}, 0, false, e.span);
            return make(Op::Min2, {&up, &high}, 0, false, e.span);
        }
        if (name == "zscore" && e.args.size() == 1) whole_sample(e);
        arity(e, 2, name == "pow" ? "pow(x, whole number)" : name + "(x, bars)");
        const Value x = name == "lag" || name == "lead" ? eval(*e.args[0]) : number(*e.args[0]);
        if (name == "pow") {
            const Value k = number(*e.args[1]);
            if (!k.constant || k.number != std::floor(k.number) || k.number < 1 || k.number > 16)
                fail(e.args[1]->span, "argument", "pow takes a whole number from 1 to 16", "for other powers write exp(p * log(x))");
            Value out = x;
            for (int i = 1; i < static_cast<int>(k.number); ++i) out = make(Op::Mul, {&out, &x}, 0, false, e.span);
            return out;
        }
        const int n = count(*e.args[1], name, name == "zscore" ? 2 : 0);
        if (name == "lag") return shifted(x, -n);
        if (name == "lead") return shifted(x, n);
        if (name == "zscore") {
            const Value mean = make(Op::Mean, {&x}, n, false, e.span);
            const Value spread = make(Op::Std, {&x}, n, false, e.span);
            const Value top = make(Op::Sub, {&x, &mean}, 0, false, e.span);
            return make(Op::Div, {&top, &spread}, 0, false, e.span);
        }
        const Value before = shifted(x, -n);
        const Value change = make(Op::Sub, {&x, &before}, 0, false, e.span);
        return name == "delta" ? change : make(Op::Div, {&change, &before}, 0, false, e.span);
    }

    [[noreturn]] void whole_sample(const Expr& e) {
        std::string inside;
        for (const auto& a : e.args) inside += std::string(source_.substr(static_cast<std::size_t>(a->span.begin), static_cast<std::size_t>(a->span.end - a->span.begin))) + ", ";
        const std::string fix = e.text + "(" + inside + "20)";
        std::string help = "say how many bars to look back: " + fix;
        if (e.text == "zscore") help += ", or compare the stocks of one bar with cs_zscore(" + text(e.args[0]->span) + ")";
        fail(e.span, "whole-sample",
             "'" + text(e.span) + "' has no window: over the whole history it would include bars after the one being decided", help, fix);
    }

    [[noreturn]] void unknown_function(const Expr& e) {
        static const std::map<std::string, std::string, std::less<>> habits = {
            {"shift", "use lag(x, bars) for earlier bars"},
            {"ref", "use lag(x, bars)"},
            {"delay", "use lag(x, bars)"},
            {"pct_change", "use returns(x, bars)"},
            {"rolling_mean", "use mean(x, bars)"},
            {"ts_mean", "use mean(x, bars)"},
            {"sma", "use mean(x, bars)"},
            {"ts_sum", "use sum(x, bars)"},
            {"stddev", "use std(x, bars)"},
            {"ts_min", "use min(x, bars)"},
            {"ts_max", "use max(x, bars)"},
            {"correlation", "use corr(x, y, bars)"},
            {"covariance", "use cov(x, y, bars)"},
            {"ewm", "use ema(x, bars)"},
            {"cs_rank", "use rank(x)"},
            {"fillna", "use fill(x, value)"},
            {"ffill", "missing values are not carried forward silently; use fill(x, lag(x, 1))"},
        };
        for (const char* backwards : {"bfill", "backfill", "interpolate"})
            if (e.text == backwards)
                fail(e.text_span, "look-ahead", "'" + e.text + "' fills a gap with a later value, which was not known yet",
                     "use fill(x, lag(x, 1)) to take the previous bar's value");
        const auto it = habits.find(e.text);
        std::string help;
        if (it != habits.end()) help = it->second;
        int best = 3;
        if (help.empty())
            for (const auto& [name, unused] : functions()) {
                const int d = distance(e.text, name);
                if (d < best && d < static_cast<int>(e.text.size())) {
                    best = d;
                    help = "did you mean '" + name + "'?";
                }
            }
        fail(e.text_span, "name", "there is no function called '" + e.text + "'", help);
    }

    // ---- after checking

    // Drops nodes that no output needs, keeps the order, and works out the total memory.
    void finish() {
        std::vector<char> used(program_.nodes.size(), 0);
        for (const Output& o : program_.outputs) used[static_cast<std::size_t>(o.node)] = 1;
        for (std::size_t i = program_.nodes.size(); i-- > 0;) {
            if (!used[i]) continue;
            const Node& n = program_.nodes[i];
            for (const int x : {n.a, n.b, n.c})
                if (x >= 0) used[static_cast<std::size_t>(x)] = 1;
        }
        std::vector<int> renamed(program_.nodes.size(), -1);
        std::vector<Node> kept;
        const auto rename = [&](int x) { return x < 0 ? -1 : renamed[static_cast<std::size_t>(x)]; };
        for (std::size_t i = 0; i < program_.nodes.size(); ++i) {
            if (!used[i]) continue;
            Node n = program_.nodes[i];
            n.a = rename(n.a);
            n.b = rename(n.b);
            n.c = rename(n.c);
            renamed[i] = static_cast<int>(kept.size());
            kept.push_back(n);
        }
        program_.nodes = std::move(kept);
        for (Output& o : program_.outputs) {
            o.node = rename(o.node);
            program_.memory = std::max(program_.memory, program_.nodes[static_cast<std::size_t>(o.node)].memory);
        }
    }

    std::string_view source_;
    std::vector<Diagnostic>& errors_;
    Program program_;
    std::map<std::string, Known, std::less<>> columns_;
    std::set<std::string, std::less<>> declared_;
    std::map<std::string, Definition, std::less<>> definitions_;
    std::set<std::string, std::less<>> broken_;
    std::map<int, std::pair<const Statement*, int>> adjusted_lines_;  // first column, number of columns
    std::set<std::pair<const Expr*, int>> blamed_;
    std::unordered_map<const Expr*, Value> values_;
    std::map<std::tuple<Op, int, int, int, int, std::uint64_t>, int> seen_;
};

}  // namespace

const char* op_name(Op op) {
    static constexpr const char* names[] = {
        "input", "const", "neg", "abs", "sign", "sqrt", "log", "exp", "not", "is_missing", "add", "sub", "mul", "div",
        "smaller", "larger", "less", "less_equal", "equal", "and", "or", "fill", "if", "delay", "sum", "mean", "var",
        "std", "wma", "cov", "corr", "min", "max", "argmin", "argmax", "ts_rank", "median", "ema", "rank", "cs_mean",
        "demean", "cs_zscore", "scale"};
    return names[static_cast<std::size_t>(op)];
}

Compiled compile(std::string_view source) {
    Compiled out;
    if (source.size() > 1'000'000) {
        out.errors.push_back({{0, 0}, "syntax", "the source is too long", "", {}});
        return out;
    }
    const std::vector<Statement> statements = parse(source, out.errors);
    out.program = Checker(source, out.errors).run(statements);
    std::stable_sort(out.errors.begin(), out.errors.end(),
                     [](const Diagnostic& a, const Diagnostic& b) { return a.span.begin < b.span.begin; });
    return out;
}

std::string render(std::string_view source, const Diagnostic& d) {
    const auto show = [&](Span span, const std::string& message, bool main) {
        const auto begin = std::min(static_cast<std::size_t>(span.begin), source.size());
        const std::size_t start = begin == 0 ? 0 : source.rfind('\n', begin - 1) + 1;
        std::size_t stop = source.find('\n', begin);
        if (stop == std::string_view::npos) stop = source.size();
        const auto line = 1 + std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(start), '\n');
        const std::string number = std::to_string(line);
        const std::string margin(number.size(), ' ');
        const std::size_t end = std::clamp(static_cast<std::size_t>(span.end), begin, stop);
        std::string out = margin + " |\n" + number + " | " + std::string(source.substr(start, stop - start)) + "\n";
        out += margin + " | " + std::string(begin - start, ' ') + std::string(std::max<std::size_t>(1, end - begin), main ? '^' : '-');
        return out + (message.empty() ? "" : " " + message) + "\n";
    };
    std::string out = "error[" + d.code + "]: " + d.message + "\n" + show(d.span, "", true);
    for (const auto& [span, message] : d.notes) out += show(span, message, false);
    if (!d.help.empty()) out += "help: " + d.help + "\n";
    return out;
}

}  // namespace tminus
