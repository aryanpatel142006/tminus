// Random formulas on unpleasant data:
//   1. the live engine and the history engine agree in every bit, for any tile size and thread count;
//   2. history may start anywhere: with enough earlier rows the results keep their bits;
//   3. nothing accepted as a signal changes when everything after the decision is replaced;
//   4. a stock that has no data yet changes nothing for the others;
//   5. formulas on adjusted prices keep their bits when a later 4-for-1 split rescales the past.
//     test_random [formulas] [seed]
#include <cstring>

#include "check.hpp"
#include "random.hpp"

using namespace tminus;
using namespace tminus::testing;

int main(int argc, char** argv) {
    const int formulas = argc > 1 ? std::atoi(argv[1]) : 3000;
    const std::uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    int accepted = 0, rejected = 0, truly = 0, unlisted = 0, splits = 0, restarts = 0;
    std::ptrdiff_t values = 0, not_missing = 0;

    for (int k = 0; k < formulas && failures < 5; ++k) {
        const std::uint64_t s = seed * 1000003 + static_cast<std::uint64_t>(k);
        Formulas f(s, k % 2 == 0);
        const bool at_open = f.pick(4) == 0;
        const int kind = static_cast<int>(f.pick(4));
        const int symbols = 1 + static_cast<int>(f.pick(5));
        const auto rows = static_cast<std::ptrdiff_t>(40 + f.pick(160));
        const std::string expression = f.number(1 + static_cast<int>(f.pick(4)));
        const std::string head = "input eps delay 2\n";
        const std::string source = head + (at_open ? "signal at open s = " : "signal s = ") + expression;
        const auto wrong = [&](const char* what) {
            ++failures;
            std::printf("%s\n%s\nformula %d, data kind %d, %d symbols, %td rows\n", what, source.c_str(), k, kind, symbols, rows);
        };

        Compiled c = compile(source);
        const bool signal = c.ok();
        const auto is_unlisted = [](const Compiled& x) {
            return std::any_of(x.errors.begin(), x.errors.end(), [](const Diagnostic& e) { return e.code == "unlisted"; });
        };
        if (is_unlisted(c)) {
            ++unlisted;
            continue;
        }
        if (!signal) {
            bool ahead = true;
            for (const auto& e : c.errors) ahead = ahead && e.code == "look-ahead";
            if (!ahead) {
                wrong("rejected for the wrong reason");
                std::printf("%s", render(source, c.errors[0]).c_str());
                continue;
            }
            ++rejected;
            c = compile(head + "label s = " + expression);  // fine as a label
            if (is_unlisted(c)) {
                --rejected;
                ++unlisted;
                continue;
            }
            if (!c.ok()) {
                wrong("rejected as a label");
                continue;
            }
        }
        const Table t = random_table(c.program, symbols, rows, kind, s);
        const Result a = batch(c.program, t, {.threads = 1});
        const Result b = live(c.program, t);
        if (different_bits(a[0], b[0]) != 0) wrong("live and history differ");
        const Result d = batch(c.program, t, {.threads = 3, .tile = 1 + static_cast<std::ptrdiff_t>(f.pick(50))});
        if (different_bits(a[0], d[0]) != 0) wrong("tiles differ");
        values += static_cast<std::ptrdiff_t>(a[0].size());
        for (const double v : a[0]) not_missing += present(v);

        // One more stock, without any data.
        Table more = t;
        ++more.symbols;
        for (auto& column : more.columns) column.insert(column.end(), static_cast<std::size_t>(rows), kMissing);
        Result m = batch(c.program, more, {.threads = 1});
        m[0].resize(a[0].size());
        if (different_bits(a[0], m[0]) != 0) wrong("a stock without data matters");

        // Replace everything that is not known when row `cut` is decided. A rejected formula gets
        // several tries to show that it really uses the future.
        bool moved = false;
        for (std::uint64_t attempt = 0; attempt < (signal ? 1 : 40) && !moved; ++attempt) {
            const auto cut = static_cast<std::ptrdiff_t>(f.pick(static_cast<std::uint64_t>(rows)));
            Table changed = t;
            const Table other = random_table(c.program, symbols, rows, attempt % 2 == 0 ? 3 : kind, s + 77 + attempt);
            for (std::size_t col = 0; col < t.columns.size(); ++col) {
                const Column& column = c.program.columns[col];
                for (int y = 0; y < symbols; ++y)
                    for (std::ptrdiff_t r = 0; r < rows; ++r) {
                        const std::ptrdiff_t known = 2 * (r + column.delay) + (column.at_open ? 0 : 1);
                        const auto at = static_cast<std::size_t>(y * rows + r);
                        if (known > 2 * cut + (at_open ? 0 : 1)) changed.columns[col][at] = other.columns[col][at];
                    }
            }
            const Result e = batch(c.program, changed, {.threads = 1});
            for (int y = 0; y < symbols; ++y)
                for (std::ptrdiff_t r = 0; r <= cut; ++r) {
                    const auto at = static_cast<std::size_t>(y * rows + r);
                    moved = moved || std::bit_cast<std::uint64_t>(a[0][at]) != std::bit_cast<std::uint64_t>(e[0][at]);
                }
        }
        if (signal) ++accepted;
        if (signal && moved) wrong("an accepted signal changed when the future changed");
        if (!signal) truly += moved;

        // Start later: rows after the memory of the formula must not change.
        if (c.program.memory < kForever && rows > c.program.memory + 20) {
            ++restarts;
            const std::ptrdiff_t from = 7;
            Table tail{symbols, rows - from, {}};
            for (const auto& column : t.columns) {
                auto& x = tail.columns.emplace_back();
                for (int y = 0; y < symbols; ++y) x.insert(x.end(), column.begin() + y * rows + from, column.begin() + (y + 1) * rows);
            }
            const Result g = live(c.program, tail);
            int delay = 0;
            for (const Column& column : c.program.columns) delay = std::max(delay, column.delay);
            std::ptrdiff_t off = 0;
            for (int y = 0; y < symbols; ++y)
                for (std::ptrdiff_t r = c.program.memory + delay; r < rows - from; ++r)
                    off += std::bit_cast<std::uint64_t>(g[0][static_cast<std::size_t>(y * (rows - from) + r)]) !=
                           std::bit_cast<std::uint64_t>(a[0][static_cast<std::size_t>(y * rows + r + from)]);
            if (off != 0) wrong("the starting point matters");
        }

        // Adjusted prices: the four price columns share one factor. A factor of 1/4 keeps every bit, also
        // through a square root; logarithms round differently, so they are left out here.
        const Compiled adjusted = compile("input open, high, low, close adjusted\n" + source);
        if (signal && adjusted.ok() && kind <= 1 && source.find("log") == std::string::npos && source.find("exp") == std::string::npos) {
            bool uses = false;
            Table halved = t;
            for (std::size_t col = 0; col < t.columns.size(); ++col) {
                const std::string& name = adjusted.program.columns[col].name;
                if (name == "volume" || name == "eps") continue;
                uses = true;
                for (double& v : halved.columns[col]) v *= 0.25;
            }
            if (uses) {
                ++splits;
                const Result h = batch(adjusted.program, halved, {.threads = 1});
                if (different_bits(a[0], h[0]) != 0) wrong("a later split changes the signal");
            }
        }
    }
    std::printf("%d signals accepted, %d rejected (%d of those were shown to change with the future), %d counted unlisted stocks\n", accepted, rejected, truly, unlisted);
    std::printf("%td values compared, %td of them not missing; %d restarts, %d splits\n", values, not_missing, restarts, splits);
    return finish_tests("test_random");
}
