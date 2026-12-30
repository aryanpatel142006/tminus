// What the page can call. One program and one made-up data set at a time.
#include <emscripten/emscripten.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

#include "random.hpp"
#include "tminus/compile.hpp"
#include "tminus/emit.hpp"
#include "tminus/engine.hpp"

using namespace tminus;

namespace {

struct Session {
    Program program;
    testing::Table table;
    testing::Result history, live;
    std::unique_ptr<Live> engine;
    std::vector<std::vector<double>> now;
    std::ptrdiff_t step = 0;
    int late = 0;
} session;

std::string text;  // the last string handed to the page

std::string quoted(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string reads_json(const Program& p, const std::vector<Reads>& reads) {
    std::string out = "[";
    for (const Reads& r : reads) {
        const Column& c = p.columns[static_cast<std::size_t>(r.column)];
        out += (out.size() > 1 ? "," : "") + std::string("{\"column\":") + quoted(c.name) + ",\"first\":" + std::to_string(r.first) +
               ",\"last\":" + std::to_string(r.last) + ",\"delay\":" + std::to_string(c.delay) + ",\"atOpen\":" + (c.at_open ? "true" : "false") + "}";
    }
    return out + "]";
}

std::uint64_t next(std::uint64_t& s) {  // splitmix64
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
double uniform(std::uint64_t& s) { return static_cast<double>(next(s) >> 11) * 0x1p-53; }
double bell(std::uint64_t& s) {
    double sum = -6;
    for (int i = 0; i < 12; ++i) sum += uniform(s);
    return sum;
}
double cents(double x) { return std::round(x * 100) / 100; }

// Daily bars of made-up stocks: trends that come and go, changing volatility, prices in cents.
testing::Table made_up(const Program& p, int symbols, std::ptrdiff_t rows, std::uint64_t seed) {
    testing::Table t{symbols, rows, {}};
    const auto cells = static_cast<std::size_t>(symbols * rows);
    std::vector<double> open(cells), high(cells), low(cells), close(cells), volume(cells), slow(cells);
    for (int s = 0; s < symbols; ++s) {
        std::uint64_t r = seed * 7919 + static_cast<std::uint64_t>(s) * 104729 + 11;
        double price = 30 + 140 * uniform(r), trend = 0, spread = 0.012 + 0.012 * uniform(r), report = 1 + 2 * uniform(r);
        for (std::ptrdiff_t i = 0; i < rows; ++i) {
            const auto at = static_cast<std::size_t>(s * rows + i);
            trend = 0.97 * trend + 0.0007 * bell(r);
            spread = 0.95 * spread + 0.05 * (0.010 + 0.012 * uniform(r)) + (uniform(r) < 0.01 ? 0.015 : 0);
            const double from = price * (1 + 0.35 * spread * bell(r));
            const double to = std::max(1.0, from * (1 + trend + 0.8 * spread * bell(r)));
            open[at] = cents(from);
            close[at] = cents(to);
            high[at] = cents(std::max(from, to) * (1 + 0.4 * spread * uniform(r)));
            low[at] = cents(std::min(from, to) * (1 - 0.4 * spread * uniform(r)));
            volume[at] = std::round(1e6 * (0.6 + 0.8 * uniform(r)) * (1 + 40 * std::abs(to / from - 1)));
            if (i % 63 == 0) report = cents(std::max(0.05, report * (1 + 0.12 * bell(r))));
            slow[at] = report;
            price = to;
        }
    }
    for (const Column& c : p.columns)
        t.columns.push_back(c.name == "open" ? open : c.name == "high" ? high : c.name == "low" ? low : c.name == "close" ? close
                            : c.name == "volume" ? volume : slow);
    return t;
}

void load(std::ptrdiff_t step, bool at_open) {
    const Program& p = session.program;
    const testing::Table& t = session.table;
    for (std::size_t c = 0; c < session.now.size(); ++c) {
        if (p.columns[c].at_open != at_open) continue;
        const std::ptrdiff_t row = step - p.columns[c].delay;
        for (int s = 0; s < t.symbols; ++s)
            session.now[c][static_cast<std::size_t>(s)] = row >= 0 && row < t.rows ? t.columns[c][static_cast<std::size_t>(s * t.rows + row)] : kMissing;
    }
}

}  // namespace

extern "C" {

// JSON with errors, or with what the program computes. Keeps the program if it is fine.
EMSCRIPTEN_KEEPALIVE const char* tm_compile(const char* source) {
    const Compiled c = compile(source);
    text = "{\"errors\":[";
    for (std::size_t i = 0; i < c.errors.size(); ++i) {
        const Diagnostic& e = c.errors[i];
        text += (i > 0 ? "," : "") + std::string("{\"from\":") + std::to_string(e.span.begin) + ",\"to\":" + std::to_string(e.span.end) +
                ",\"code\":" + quoted(e.code) + ",\"message\":" + quoted(e.message) + ",\"help\":" + quoted(e.help) + ",\"fix\":" + quoted(e.fix) + "}";
    }
    text += "],\"outputs\":[";
    if (c.ok()) {
        for (std::size_t i = 0; i < c.program.outputs.size(); ++i) {
            const Output& o = c.program.outputs[i];
            const int memory = c.program.nodes[static_cast<std::size_t>(o.node)].memory;
            text += (i > 0 ? "," : "") + std::string("{\"name\":") + quoted(o.name) + ",\"label\":" + (o.label ? "true" : "false") +
                    ",\"atOpen\":" + (o.at_open ? "true" : "false") + ",\"late\":" + std::to_string(o.late) +
                    ",\"memory\":" + std::to_string(memory >= kForever ? -1 : memory) + ",\"reads\":" + reads_json(c.program, o.reads) + "}";
        }
    }
    text += "],\"facts\":[";
    for (std::size_t i = 0; i < c.program.facts.size(); ++i) {
        const Fact& f = c.program.facts[i];
        text += (i > 0 ? "," : "") + std::string("{\"from\":") + std::to_string(f.span.begin) + ",\"to\":" + std::to_string(f.span.end) +
                ",\"known\":" + std::to_string(f.known_at) + ",\"reads\":" + reads_json(c.program, f.reads) + "}";
    }
    text += "],\"steps\":" + std::to_string(c.program.nodes.size()) + "}";
    if (c.ok()) session.program = c.program;
    return text.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* tm_cpp() {
    text = emit_cpp(session.program, "Signal");
    return text.c_str();
}

EMSCRIPTEN_KEEPALIVE void tm_prepare(int symbols, int rows, int seed) {
    session.table = made_up(session.program, symbols, rows, static_cast<std::uint64_t>(seed));
    const std::vector<double> empty(static_cast<std::size_t>(symbols * rows), kMissing);
    session.history.assign(session.program.outputs.size(), empty);
    session.live = session.history;
    session.now.assign(session.program.columns.size(), std::vector<double>(static_cast<std::size_t>(symbols), kMissing));
    session.engine = std::make_unique<Live>(session.program, symbols);
    session.step = 0;
    session.late = 0;
    for (const Output& o : session.program.outputs) session.late = std::max(session.late, o.late);
}

EMSCRIPTEN_KEEPALIVE void tm_history() {
    std::vector<double*> to;
    for (auto& o : session.history) to.push_back(o.data());
    run_batch(session.program, session.table.symbols, session.table.rows, session.table.pointers(), to);
}

// Runs the live engine for more bars. Returns the number of bars it has seen.
EMSCRIPTEN_KEEPALIVE int tm_live(int bars) {
    std::vector<const double*> columns;
    for (const auto& c : session.now) columns.push_back(c.data());
    const std::ptrdiff_t rows = session.table.rows;
    for (; bars > 0 && session.step < rows; --bars, ++session.step) {
        for (const bool at_open : {true, false}) {
            load(session.step, at_open);
            if (at_open) session.engine->open(columns);
            else session.engine->close(columns);
            for (std::size_t o = 0; o < session.live.size(); ++o) {
                const Output& output = session.program.outputs[o];
                const std::ptrdiff_t row = session.step - output.late;
                if (output.at_open != at_open || row < 0) continue;
                for (int s = 0; s < session.table.symbols; ++s)
                    session.live[o][static_cast<std::size_t>(s * rows + row)] = session.engine->output(o)[static_cast<std::size_t>(s)];
            }
        }
    }
    return static_cast<int>(session.step);
}

// Values whose bits differ between the engines, over the rows that the live engine has finished.
EMSCRIPTEN_KEEPALIVE int tm_different() {
    int n = 0;
    for (std::size_t o = 0; o < session.live.size(); ++o)
        for (int s = 0; s < session.table.symbols; ++s)
            for (std::ptrdiff_t r = 0; r < session.step - session.program.outputs[o].late; ++r) {
                const auto at = static_cast<std::size_t>(s * session.table.rows + r);
                n += std::bit_cast<std::uint64_t>(session.live[o][at]) != std::bit_cast<std::uint64_t>(session.history[o][at]);
            }
    return n;
}

// Replaces every value that is not known at the close of row `cut`, and computes history again.
// Returns how many signal values up to that row changed; labels are not counted.
EMSCRIPTEN_KEEPALIVE int tm_scramble(int cut, int seed) {
    const testing::Result before = session.history;
    const testing::Table other = made_up(session.program, session.table.symbols, session.table.rows, static_cast<std::uint64_t>(seed) + 1000);
    const std::ptrdiff_t rows = session.table.rows;
    for (std::size_t c = 0; c < session.table.columns.size(); ++c)
        for (int s = 0; s < session.table.symbols; ++s) {
            const auto base = static_cast<std::size_t>(s * rows);
            for (std::ptrdiff_t r = std::max<std::ptrdiff_t>(0, cut + 1 - session.program.columns[c].delay); r < rows; ++r)
                session.table.columns[c][base + static_cast<std::size_t>(r)] = other.columns[c][base + static_cast<std::size_t>(r)];
        }
    tm_history();
    int changed = 0;
    for (std::size_t o = 0; o < before.size(); ++o) {
        if (session.program.outputs[o].label) continue;
        for (int s = 0; s < session.table.symbols; ++s)
            for (std::ptrdiff_t r = 0; r <= cut; ++r) {
                const auto at = static_cast<std::size_t>(s * rows + r);
                changed += std::bit_cast<std::uint64_t>(before[o][at]) != std::bit_cast<std::uint64_t>(session.history[o][at]);
            }
    }
    return changed;
}

EMSCRIPTEN_KEEPALIVE const double* tm_output(int index, int live) {
    return (live != 0 ? session.live : session.history)[static_cast<std::size_t>(index)].data();
}

// The digest of tests/digest.cpp, a few formulas at a time.
EMSCRIPTEN_KEEPALIVE const char* tm_digest(int from, int to) {
    static std::uint64_t hash;
    static int formulas, values;
    if (from == 0) {
        hash = testing::kDigestStart;
        formulas = values = 0;
    }
    for (int k = from; k < to; ++k) testing::digest_formula(static_cast<std::uint64_t>(k), hash, formulas, values);
    char line[96];
    std::snprintf(line, sizeof line, "{\"digest\":\"%016llx\",\"formulas\":%d,\"values\":%d}", static_cast<unsigned long long>(hash), formulas, values);
    text = line;
    return text.c_str();
}
}
