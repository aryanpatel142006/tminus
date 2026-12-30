// One number for the results of 2,000 random formulas from both engines. It must be the same on every
// processor and compiler, and in WebAssembly.
#include <cinttypes>
#include <cstdio>

#include "random.hpp"

int main() {
    std::uint64_t hash = tminus::testing::kDigestStart;
    int formulas = 0;
    int values = 0;
    for (std::uint64_t k = 0; k < 2000; ++k) tminus::testing::digest_formula(k, hash, formulas, values);
    std::printf("%d formulas, %d values, digest %016" PRIx64 "\n", formulas, values, hash);
    return 0;
}
