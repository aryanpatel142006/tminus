// One row, all symbols. Missing symbols stay missing and do not count.
#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <vector>

#include "tminus/windows.hpp"

namespace tminus {

template <std::size_t N>
std::array<double, N> filled(double x) {
    std::array<double, N> a;
    a.fill(x);
    return a;
}

class CrossSection {
public:
    // Position among the symbols, from 1/n to 1; ties share the average place.
    void rank(std::span<const double> x, std::span<double> out) {
        order_.clear();
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (present(x[i])) order_.emplace_back(x[i], i);
            else out[i] = kMissing;
        }
        std::sort(order_.begin(), order_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        const int n = static_cast<int>(order_.size());
        for (int i = 0; i < n;) {
            int j = i;
            while (j < n && order_[static_cast<std::size_t>(j)].first == order_[static_cast<std::size_t>(i)].first) ++j;
            const double place = finish::rank(i, j - i, n);
            for (; i < j; ++i) out[order_[static_cast<std::size_t>(i)].second] = place;
        }
    }
    void mean(std::span<const double> x, std::span<double> out) {
        const double m = finish::mean(total(x, false), count_);
        for (std::size_t i = 0; i < x.size(); ++i) out[i] = present(x[i]) ? m : kMissing;
    }
    void demean(std::span<const double> x, std::span<double> out) {
        const double m = finish::mean(total(x, false), count_);
        for (std::size_t i = 0; i < x.size(); ++i) out[i] = clean(x[i] - m);
    }
    void zscore(std::span<const double> x, std::span<double> out) {
        const double m = finish::mean(total(x, false), count_);
        squares_.clear();
        for (const double v : x)
            if (present(v)) squares_.add_product(v, v);
        const double s = count_ < 2 ? kMissing : finish::std(cross_deviation(count_, squares_, sum_, sum_), count_);
        for (std::size_t i = 0; i < x.size(); ++i) out[i] = clean((x[i] - m) / s);
    }
    // Divides by the sum of sizes, so that the sizes add up to one.
    void scale(std::span<const double> x, std::span<double> out) {
        const double s = clean(total(x, true));
        for (std::size_t i = 0; i < x.size(); ++i) out[i] = clean(x[i] / s);
    }

private:
    double total(std::span<const double> x, bool sizes) {
        sum_.clear();
        count_ = 0;
        for (const double v : x) {
            if (!present(v)) continue;
            sum_.add(sizes ? std::abs(v) : v);
            ++count_;
        }
        return count_ == 0 ? kMissing : sum_.value(kSumBase);
    }
    std::vector<std::pair<double, std::size_t>> order_;
    SumAcc sum_;
    ProductAcc squares_;
    int count_ = 0;
};

}  // namespace tminus
