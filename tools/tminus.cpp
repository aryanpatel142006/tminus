// tminus check  FORMULA                 compile and explain, or show what is wrong
// tminus run    FORMULA DATA.csv        compute over history; writes CSV to standard output
//               [--engine history|live] [--threads N]
// tminus verify FORMULA DATA.csv        run both engines and compare every bit
// tminus emit   FORMULA [--class NAME]  write a C++ header for live use
//
// DATA.csv is in long form with a header: time,symbol,open,high,... sorted by time. Times are numbers,
// or text whose alphabetical order is the order in time, such as 2026-01-31.
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "tminus/compile.hpp"
#include "tminus/emit.hpp"
#include "tminus/engine.hpp"
#include "tminus/scalar.hpp"

using namespace tminus;

namespace {

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in || std::filesystem::is_directory(path)) throw Failure("cannot read " + path);
    return {std::istreambuf_iterator<char>(in), {}};
}

bool is_number(std::string_view s, double& v) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() && std::isfinite(v);
}

bool earlier(std::string_view a, std::string_view b) {
    double x, y;
    return is_number(a, x) && is_number(b, y) ? x < y : a < b;
}

std::vector<std::string_view> split_line(std::string_view line) {
    std::vector<std::string_view> out;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    for (std::size_t from = 0;;) {
        const std::size_t comma = line.find(',', from);
        out.push_back(line.substr(from, comma == std::string_view::npos ? comma : comma - from));
        if (comma == std::string_view::npos) return out;
        from = comma + 1;
    }
}

struct Data {
    std::vector<std::string> times, symbols;
    std::vector<std::vector<double>> columns;  // as Program::columns: one symbol after the other
    std::vector<const double*> pointers() const {
        std::vector<const double*> p;
        for (const auto& c : columns) p.push_back(c.data());
        return p;
    }
};

Data read_data(const std::string& path, const Program& program) {
    const std::string text = read_file(path);
    std::vector<std::string_view> lines;
    for (std::size_t from = 0; from < text.size();) {
        std::size_t to = text.find('\n', from);
        if (to == std::string::npos) to = text.size();
        if (to > from) lines.push_back(std::string_view(text).substr(from, to - from));
        from = to + 1;
    }
    if (lines.empty()) throw Failure(path + " is empty");
    if (lines[0].starts_with("\xef\xbb\xbf")) lines[0].remove_prefix(3);  // written by some spreadsheets
    if (lines[0].find('"') != std::string_view::npos) throw Failure(path + ": names in quotes are not supported");
    if (lines.size() == 1) throw Failure(path + " has a header but no rows");
    const auto header = split_line(lines[0]);
    for (std::size_t i = 0; i < header.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (header[i] == header[j]) throw Failure(path + " has two columns called '" + std::string(header[i]) + "'");
    const auto position = [&](std::string_view name) {
        for (std::size_t i = 0; i < header.size(); ++i)
            if (header[i] == name) return i;
        throw Failure(path + " has no column '" + std::string(name) + "'");
    };
    const std::size_t time_at = position("time");
    const std::size_t symbol_at = position("symbol");
    std::vector<std::size_t> at;
    for (const Column& c : program.columns) at.push_back(position(c.name));

    Data d;
    std::map<std::string_view, std::size_t> symbol_index;
    struct Cell {
        std::size_t row, symbol;
        std::vector<double> values;
    };
    std::vector<Cell> cells;
    for (std::size_t l = 1; l < lines.size(); ++l) {
        const auto f = split_line(lines[l]);
        const std::string where = path + " line " + std::to_string(l + 1);
        if (f.size() != header.size()) throw Failure(where + ": wrong number of fields");
        if (d.times.empty() || d.times.back() != f[time_at]) {
            if (!d.times.empty() && earlier(f[time_at], d.times.back())) throw Failure(where + ": times go backwards");
            d.times.emplace_back(f[time_at]);
        }
        const auto [it, fresh] = symbol_index.try_emplace(f[symbol_at], d.symbols.size());
        if (fresh) d.symbols.emplace_back(f[symbol_at]);
        Cell cell{d.times.size() - 1, it->second, {}};
        for (const std::size_t a : at) {
            double v = kMissing;
            if (!f[a].empty() && f[a] != "nan" && f[a] != "NaN") {
                const auto r = std::from_chars(f[a].data(), f[a].data() + f[a].size(), v);
                if (r.ec != std::errc() || r.ptr != f[a].data() + f[a].size())
                    throw Failure(where + ": '" + std::string(f[a]) + "' is not a number");
            }
            cell.values.push_back(v);
        }
        cells.push_back(std::move(cell));
    }
    d.columns.assign(program.columns.size(), std::vector<double>(d.times.size() * d.symbols.size(), kMissing));
    std::vector<char> seen(d.times.size() * d.symbols.size(), 0);
    for (const Cell& c : cells) {
        const std::size_t k = c.symbol * d.times.size() + c.row;
        if (seen[k]++ != 0) throw Failure(path + ": two rows for " + d.symbols[c.symbol] + " at " + d.times[c.row]);
        for (std::size_t i = 0; i < c.values.size(); ++i) d.columns[i][k] = c.values[i];
    }
    return d;
}

using Result = std::vector<std::vector<double>>;

Result run_history(const Program& p, const Data& d, int threads) {
    Result out(p.outputs.size(), std::vector<double>(d.times.size() * d.symbols.size()));
    std::vector<double*> to;
    for (auto& o : out) to.push_back(o.data());
    run_batch(p, static_cast<int>(d.symbols.size()), static_cast<std::ptrdiff_t>(d.times.size()), d.pointers(), to, {.threads = threads});
    return out;
}

Result run_live(const Program& p, const Data& d) {
    const std::size_t symbols = d.symbols.size();
    const auto rows = static_cast<std::ptrdiff_t>(d.times.size());
    Result out(p.outputs.size(), std::vector<double>(d.times.size() * symbols, kMissing));
    Live engine(p, static_cast<int>(symbols));
    int late = 0;
    for (const Output& o : p.outputs) late = std::max(late, o.late);
    std::vector<std::vector<double>> now(p.columns.size(), std::vector<double>(symbols, kMissing));
    std::vector<const double*> columns;
    for (const auto& c : now) columns.push_back(c.data());
    for (std::ptrdiff_t step = 0; step < rows + late; ++step) {
        for (const bool at_open : {true, false}) {
            for (std::size_t c = 0; c < now.size(); ++c) {
                const std::ptrdiff_t row = step - p.columns[c].delay;
                if (p.columns[c].at_open != at_open) continue;
                for (std::size_t s = 0; s < symbols; ++s)
                    now[c][s] = row >= 0 && row < rows ? d.columns[c][s * d.times.size() + static_cast<std::size_t>(row)] : kMissing;
            }
            if (at_open) engine.open(columns);
            else engine.close(columns);
            for (std::size_t o = 0; o < out.size(); ++o) {
                const std::ptrdiff_t row = step - p.outputs[o].late;
                if (p.outputs[o].at_open != at_open || row < 0 || row >= rows) continue;
                for (std::size_t s = 0; s < symbols; ++s)
                    out[o][s * d.times.size() + static_cast<std::size_t>(row)] = engine.output(o)[s];
            }
        }
    }
    return out;
}

void print_result(const Program& p, const Data& d, const Result& r) {
    std::string line = "time,symbol";
    for (const Output& o : p.outputs) line += "," + o.name;
    std::puts(line.c_str());
    for (std::size_t t = 0; t < d.times.size(); ++t)
        for (std::size_t s = 0; s < d.symbols.size(); ++s) {
            line = d.times[t] + "," + d.symbols[s];
            for (const auto& o : r) {
                line += ',';
                const double v = o[s * d.times.size() + t];
                if (!present(v)) continue;
                char text[32];
                line.append(text, std::to_chars(text, text + sizeof text, v).ptr);  // reads back exactly
            }
            std::puts(line.c_str());
        }
}

void explain(const Program& p) {
    for (const Output& o : p.outputs) {
        const Node& node = p.nodes[static_cast<std::size_t>(o.node)];
        std::printf("%s %s: ", o.label ? "label " : "signal", o.name.c_str());
        if (o.label) std::printf("known %d %s after its bar\n", o.late, o.late == 1 ? "bar" : "bars");
        else std::printf("decided at the %s\n", o.at_open ? "open" : "close");
        for (const Reads& r : o.reads) {
            const std::string first = r.first <= -kForever ? "the start" : r.first == 0 ? "t" : "t" + std::string(r.first > 0 ? "+" : "") + std::to_string(r.first);
            const std::string last = r.last == 0 ? "t" : "t" + std::string(r.last > 0 ? "+" : "") + std::to_string(r.last);
            std::printf("  reads %s %s%s\n", p.columns[static_cast<std::size_t>(r.column)].name.c_str(), first.c_str(),
                        r.first == r.last ? "" : (" to " + last).c_str());
        }
        if (node.memory >= kForever) std::printf("  needs all earlier bars (it uses ema)\n");
        else std::printf("  needs %d earlier %s; more history cannot change it\n", node.memory, node.memory == 1 ? "bar" : "bars");
    }
}

int main_(int argc, char** argv) {
    std::vector<std::string> positional;
    std::map<std::string, std::string> options;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.starts_with("--")) {
            if (a != "--engine" && a != "--threads" && a != "--class") throw Failure("there is no option " + a);
            if (i + 1 == argc) throw Failure(a + " needs a value");
            options[a.substr(2)] = argv[++i];
        } else {
            positional.push_back(a);
        }
    }
    const std::string command = positional.empty() ? "" : positional[0];
    const bool data = command == "run" || command == "verify";
    if ((!data && command != "check" && command != "emit") || positional.size() != (data ? 3U : 2U)) {
        std::fprintf(stderr, "usage: tminus check FORMULA\n       tminus run FORMULA DATA.csv [--engine history|live] [--threads N]\n"
                             "       tminus verify FORMULA DATA.csv\n       tminus emit FORMULA [--class NAME]\n");
        return 2;
    }
    if (options.contains("engine") && options["engine"] != "live" && options["engine"] != "history")
        throw Failure("--engine is history or live");
    double threads = 0;
    if (options.contains("threads") && (!is_number(options["threads"], threads) || threads < 1 || threads > 1024 || threads != std::floor(threads)))
        throw Failure("--threads is a whole number from 1 to 1024");
    const std::string class_name = options.contains("class") ? options["class"] : "Signal";
    for (std::size_t i = 0; i < class_name.size() || i == 0; ++i) {
        const unsigned char ch = i < class_name.size() ? static_cast<unsigned char>(class_name[i]) : ' ';
        if (ch != '_' && !(i == 0 ? std::isalpha(ch) : std::isalnum(ch))) throw Failure("--class needs a C++ name");
    }
    const std::string source = read_file(positional[1]);
    const Compiled c = compile(source);
    for (const Diagnostic& e : c.errors) std::fprintf(stderr, "%s\n", render(source, e).c_str());
    if (!c.ok()) return 1;

    if (command == "check") {
        explain(c.program);
    } else if (command == "emit") {
        std::fputs(emit_cpp(c.program, class_name).c_str(), stdout);
    } else if (command == "run") {
        const Data d = read_data(positional[2], c.program);
        print_result(c.program, d, options["engine"] == "live" ? run_live(c.program, d) : run_history(c.program, d, static_cast<int>(threads)));
    } else {
        const Data d = read_data(positional[2], c.program);
        const Result a = run_history(c.program, d, static_cast<int>(threads));
        const Result b = run_live(c.program, d);
        std::size_t values = 0, different = 0;
        for (std::size_t o = 0; o < a.size(); ++o)
            for (std::size_t i = 0; i < a[o].size(); ++i, ++values)
                different += std::bit_cast<std::uint64_t>(a[o][i]) != std::bit_cast<std::uint64_t>(b[o][i]);
        std::printf("%zu values, %zu different\n", values, different);
        return different == 0 ? 0 : 1;
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return main_(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tminus: %s\n", e.what());
        return 2;
    }
}
