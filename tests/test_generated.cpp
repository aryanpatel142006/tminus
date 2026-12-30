// The generated classes against the history engine, bit for bit.
#include <fstream>
#include <iterator>

#include "check.hpp"
#include "earnings.hpp"
#include "many.hpp"
#include "momentum.hpp"
#include "overnight.hpp"
#include "random.hpp"

using namespace tminus;
using namespace tminus::testing;

constexpr std::size_t N = 6;
constexpr std::ptrdiff_t kRows = 400;

struct Case {
    Program program;
    Table table;
    Result expected;
    std::vector<std::vector<double>> now;

    Case(const std::string& name, int kind) {
        std::ifstream in(FORMULAS + name + ".tm");
        const Compiled c = compile(std::string(std::istreambuf_iterator<char>(in), {}));
        CHECK(c.ok());
        program = c.program;
        table = random_table(program, N, kRows, kind, 9 + static_cast<std::uint64_t>(kind));
        expected = batch(program, table);
        now.assign(program.columns.size(), std::vector<double>(N));
    }
    // Column by name, as it has arrived at this step.
    const double* at(const std::string& name, std::ptrdiff_t step) {
        for (std::size_t c = 0; c < program.columns.size(); ++c) {
            if (program.columns[c].name != name) continue;
            const std::ptrdiff_t row = step - program.columns[c].delay;
            for (std::size_t s = 0; s < N; ++s)
                now[c][s] = row < 0 ? kMissing : table.columns[c][s * kRows + static_cast<std::size_t>(row)];
            return now[c].data();
        }
        CHECK(!"no such column");
        return nullptr;
    }
    void compare(std::size_t output, std::ptrdiff_t step, const std::array<double, N>& got) {
        const std::ptrdiff_t row = step - program.outputs[output].late;
        if (row < 0) return;
        for (std::size_t s = 0; s < N; ++s)
            CHECK(std::bit_cast<std::uint64_t>(got[s]) == std::bit_cast<std::uint64_t>(expected[output][s * kRows + static_cast<std::size_t>(row)]));
    }
};

int main() {
    for (int kind = 0; kind < 4 && failures == 0; ++kind) {
        Case m("momentum", kind), o("overnight", kind), e("earnings", kind), a("many", kind);
        momentum<N> gm;
        overnight<N> go;
        earnings<N> ge;
        many<N> ga;
        for (std::ptrdiff_t t = 0; t < kRows && failures == 0; ++t) {
            gm.open();
            gm.close(m.at("close", t));
            m.compare(0, t, gm.get_momentum());
            m.compare(1, t, gm.get_next_week());
            go.open(o.at("open", t));
            o.compare(0, t, go.get_fade_gap());
            go.close(o.at("close", t));
            ge.open();
            ge.close(e.at("eps", t), e.at("close", t));
            e.compare(0, t, ge.get_drift());
            ga.open();
            ga.close(a.at("close", t), a.at("volume", t), a.at("high", t), a.at("low", t));
            a.compare(0, t, ga.get_a());
            a.compare(1, t, ga.get_b());
            a.compare(2, t, ga.get_c());
        }
    }
    return finish_tests("test_generated");
}
