// Whole-column kernels for the history engine. They reach the same exact numbers as windows.hpp in
// another way: a tile of values is written as integers times one common power of two, and sums are
// then plain integer arithmetic. Values too far apart in size for that fall back to the windows.
#pragma once

#include <vector>

#include "tminus/windows.hpp"

namespace tminus {

struct Scratch {
    std::vector<std::int64_t> small, small2;
    std::vector<i128> wide, wide2;
    std::vector<double> forward, backward;
    std::vector<int> below, ties;
};

// out[i] for i in [0, size): the window of n values that ends at x[i]; missing for i < n - 1.
void tile_sum(const double* x, std::ptrdiff_t size, int n, bool mean, double* out, Scratch& scratch);
void tile_var(const double* x, std::ptrdiff_t size, int n, bool root, double* out, Scratch& scratch);
void tile_pair(const double* x, const double* y, std::ptrdiff_t size, int n, bool corr, double* out, Scratch& scratch);
void tile_extreme(const double* x, std::ptrdiff_t size, int n, bool largest, double* out, Scratch& scratch);
void tile_rank(const double* x, std::ptrdiff_t size, int n, double* out, Scratch& scratch);

}  // namespace tminus
