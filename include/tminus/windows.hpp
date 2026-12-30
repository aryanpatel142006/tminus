// Sliding windows for the live engine and for generated code: one value in, one value out.
//
// A window that contains a missing value, or that is not full yet, gives a missing value.
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

#include "tminus/exact.hpp"
#include "tminus/scalar.hpp"

namespace tminus {

// From exact numerators to results. Shared by every engine.
namespace finish {
inline double mean(double sum, int n) { return clean(clean(sum) / n); }
inline double var(double deviation, int n) { return clean(clean(deviation) / (static_cast<double>(n) * (n - 1))); }
inline double std(double deviation, int n) { return clean(std::sqrt(var(deviation, n))); }
inline double corr(double xy, double xx, double yy) {
    const double r = clean(clean(xy) / clean(std::sqrt(clean(xx)) * std::sqrt(clean(yy))));
    return r > 1.0 ? 1.0 : r < -1.0 ? -1.0 : r;
}
inline double wma(double sum, int n) { return clean(clean(sum) / (0.5 * n * (n + 1.0))); }
inline double rank(int below, int ties, int n) { return (below + 0.5 * (ties + 1)) / n; }  // ties includes itself
inline double median(double low, double high) {
    TMINUS_NO_FMA
    return clean(0.5 * low + 0.5 * high);
}
}  // namespace finish

// The last n values, starting out as missing.
class Ring {
public:
    explicit Ring(int n) : values_(static_cast<std::size_t>(n), kMissing) {}
    double push(double x) {  // returns the value that drops out
        const double old = values_[at_];
        values_[at_] = x;
        at_ = at_ + 1 == values_.size() ? 0 : at_ + 1;
        return old;
    }
    double oldest() const { return values_[at_]; }
    // 0 is the newest value
    double ago(int k) const {
        const auto n = static_cast<std::ptrdiff_t>(values_.size());
        std::ptrdiff_t i = static_cast<std::ptrdiff_t>(at_) - 1 - k;
        return values_[static_cast<std::size_t>(i < 0 ? i + n : i)];
    }
    int size() const { return static_cast<int>(values_.size()); }
    const std::vector<double>& unordered() const { return values_; }

private:
    std::vector<double> values_;
    std::size_t at_ = 0;
};

class SumWindow {
public:
    explicit SumWindow(int n) : ring_(n), missing_(n) {}
    double push(double x) {
        const double old = ring_.push(x);
        if (present(old)) sum_.remove(old);
        else --missing_;
        if (present(x)) sum_.add(x);
        else ++missing_;
        return missing_ > 0 ? kMissing : clean(sum_.value(kSumBase));
    }

private:
    Ring ring_;
    int missing_;
    SumAcc sum_;
};

class MeanWindow {
public:
    explicit MeanWindow(int n) : sum_(n), n_(n) {}
    double push(double x) { return finish::mean(sum_.push(x), n_); }

private:
    SumWindow sum_;
    int n_;
};

class VarWindow {
public:
    VarWindow(int n, bool root) : ring_(n), missing_(n), root_(root) {}
    double push(double x) {
        const double old = ring_.push(x);
        if (present(old)) {
            x_.remove(old);
            xx_.remove_product(old, old);
        } else {
            --missing_;
        }
        if (present(x)) {
            x_.add(x);
            xx_.add_product(x, x);
        } else {
            ++missing_;
        }
        if (missing_ > 0) return kMissing;
        const double d = cross_deviation(ring_.size(), xx_, x_, x_);
        return root_ ? finish::std(d, ring_.size()) : finish::var(d, ring_.size());
    }

private:
    Ring ring_;
    int missing_;
    bool root_;
    SumAcc x_;
    ProductAcc xx_;
};

class PairWindow {
public:
    PairWindow(int n, bool corr) : a_(n), b_(n), missing_(n), corr_(corr) {}
    double push(double x, double y) {
        const double old_x = a_.push(x);
        const double old_y = b_.push(y);
        if (present(old_x) && present(old_y)) {
            x_.remove(old_x);
            y_.remove(old_y);
            xy_.remove_product(old_x, old_y);
            if (corr_) {
                xx_.remove_product(old_x, old_x);
                yy_.remove_product(old_y, old_y);
            }
        } else {
            --missing_;
        }
        if (present(x) && present(y)) {
            x_.add(x);
            y_.add(y);
            xy_.add_product(x, y);
            if (corr_) {
                xx_.add_product(x, x);
                yy_.add_product(y, y);
            }
        } else {
            ++missing_;
        }
        if (missing_ > 0) return kMissing;
        const int n = a_.size();
        const double xy = cross_deviation(n, xy_, x_, y_);
        if (!corr_) return finish::var(xy, n);
        return finish::corr(xy, cross_deviation(n, xx_, x_, x_), cross_deviation(n, yy_, y_, y_));
    }

private:
    Ring a_, b_;
    int missing_;
    bool corr_;
    SumAcc x_, y_;
    ProductAcc xy_, xx_, yy_;
};

// Weights n, n-1, ..., 1 from the newest value to the oldest.
class WmaWindow {
public:
    explicit WmaWindow(int n) : ring_(n), missing_(n) {}
    double push(double x) {
        const int n = ring_.size();
        const double old = ring_.push(x);
        weighted_.merge(sum_, -1);  // every value loses one weight; the oldest leaves with it
        if (present(old)) sum_.remove(old);
        else --missing_;
        if (present(x)) {
            sum_.add(x);
            weighted_.add_times(x, n);
        } else {
            ++missing_;
        }
        return missing_ > 0 ? kMissing : finish::wma(weighted_.value(kSumBase), n);
    }

private:
    Ring ring_;
    int missing_;
    SumAcc sum_, weighted_;
};

// Smallest or largest value, or how many bars ago it was. Among equals the newest counts.
class ExtremeWindow {
public:
    ExtremeWindow(int n, bool largest, bool where)
        : values_(static_cast<std::size_t>(n)), steps_(static_cast<std::size_t>(n)), n_(n), largest_(largest), where_(where) {}
    double push(double x) {
        ++step_;
        if (!present(x)) {
            last_missing_ = step_;
            head_ = size_ = 0;  // nothing before this can matter any more
            return kMissing;
        }
        if (size_ > 0 && steps_[head_] <= step_ - n_) {
            head_ = next(head_);
            --size_;
        }
        while (size_ > 0) {
            const std::size_t back = wrap(head_ + size_ - 1);
            if (largest_ ? values_[back] > x : values_[back] < x) break;
            --size_;
        }
        const std::size_t at = wrap(head_ + size_);
        values_[at] = x;
        steps_[at] = step_;
        ++size_;
        if (step_ - last_missing_ < n_) return kMissing;
        return where_ ? static_cast<double>(step_ - steps_[head_]) : values_[head_];
    }

private:
    std::size_t wrap(std::size_t i) const { return i >= values_.size() ? i - values_.size() : i; }
    std::size_t next(std::size_t i) const { return wrap(i + 1); }
    std::vector<double> values_;
    std::vector<std::int64_t> steps_;
    std::int64_t n_;
    std::int64_t step_ = 0;
    std::int64_t last_missing_ = 0;
    std::size_t head_ = 0, size_ = 0;
    bool largest_, where_;
};

// Position of the newest value among the window, from 1/n to 1; ties share the average place.
class RankWindow {
public:
    explicit RankWindow(int n) : ring_(n), missing_(n) {}
    double push(double x) {
        missing_ += (present(x) ? 0 : 1) - (present(ring_.push(x)) ? 0 : 1);
        if (missing_ > 0) return kMissing;
        int below = 0;
        int ties = 0;
        for (const double v : ring_.unordered()) {
            below += v < x;
            ties += v == x;
        }
        return finish::rank(below, ties, ring_.size());
    }

private:
    Ring ring_;
    int missing_;
};

class MedianWindow {
public:
    explicit MedianWindow(int n) : ring_(n), missing_(n) { sorted_.reserve(static_cast<std::size_t>(n)); }
    double push(double x) {
        const double old = ring_.push(x);
        if (present(old)) sorted_.erase(std::lower_bound(sorted_.begin(), sorted_.end(), old));
        else --missing_;
        if (present(x)) sorted_.insert(std::upper_bound(sorted_.begin(), sorted_.end(), x), x);
        else ++missing_;
        if (missing_ > 0) return kMissing;
        const std::size_t n = sorted_.size();
        return finish::median(sorted_[(n - 1) / 2], sorted_[n / 2]);
    }

private:
    Ring ring_;
    int missing_;
    std::vector<double> sorted_;
};

// Starts at the first value; a missing value gives a missing result and leaves the average alone.
class Ema {
public:
    explicit Ema(int n) : weight_(2.0 / (n + 1.0)) {}
    double push(double x) {
        TMINUS_NO_FMA
        if (!present(x)) return kMissing;
        state_ = present(state_) ? clean(state_ + weight_ * (x - state_)) : x;
        return state_;
    }

private:
    double weight_;
    double state_ = kMissing;
};

}  // namespace tminus
