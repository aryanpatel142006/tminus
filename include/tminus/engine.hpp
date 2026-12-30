#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

#include "tminus/compile.hpp"

namespace tminus {

// The live engine. Each bar arrives in two parts, and only what has arrived can be used:
//
//     live.open(columns);    // columns known at the open; signals "at open" are now ready
//     live.close(columns);   // the other columns; all other outputs are now ready
//
// columns[c][s] is column c of program.columns for symbol s. A column declared "delay d" delivers
// the value of d bars ago. Labels come out `late` bars after the row they belong to.
class Live {
public:
    Live(Program program, int symbols);
    ~Live();
    Live(Live&&) noexcept;
    void open(std::span<const double* const> columns);
    void close(std::span<const double* const> columns);
    std::span<const double> output(std::size_t index) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

struct BatchOptions {
    int threads = 0;       // 0: one per processor core
    std::ptrdiff_t tile = 0;  // rows per piece of history; 0: chosen from the formula
};

// The history engine. columns[c] and outputs[o] hold symbols * rows values, one symbol after the
// other, indexed by the row a value describes (delays are applied here). Row t of an output holds
// the value for row t. Rows after the last one count as missing data, like rows before the first.
void run_batch(const Program& program, int symbols, std::ptrdiff_t rows, std::span<const double* const> columns,
               std::span<double* const> outputs, BatchOptions options = {});

// Rows of missing data that both engines run before the first bar.
int warmup(const Program& program);

}  // namespace tminus
