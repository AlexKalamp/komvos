#include "komvos/lu.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace komvos {

namespace {

bool is_finite(double v) { return std::isfinite(v); }
bool is_finite(Complex v) { return std::isfinite(v.real()) && std::isfinite(v.imag()); }

// Points the same way as v, with length 1. The conjugate, for complex numbers.
double direction(double v) { return v < 0.0 ? -1.0 : 1.0; }
Complex direction(Complex v) { return v == 0.0 ? 1.0 : std::conj(v) / std::abs(v); }

}  // namespace

template <class T>
std::optional<BasicLu<T>> BasicLu<T>::factor(BasicMatrix<T> a) {
    const std::size_t n = a.size();
    std::vector<std::size_t> perm(n);
    std::iota(perm.begin(), perm.end(), std::size_t{0});

    for (std::size_t k = 0; k < n; ++k) {
        // Partial pivoting: use the largest entry left in this column, so that
        // no multiplier exceeds 1 and rounding errors are not blown up.
        std::size_t pivot = k;
        for (std::size_t i = k; i < n; ++i) {
            if (!is_finite(a(i, k))) return std::nullopt;
            if (std::abs(a(i, k)) > std::abs(a(pivot, k))) pivot = i;
        }
        if (a(pivot, k) == 0.0) return std::nullopt;
        if (pivot != k) {
            for (std::size_t j = 0; j < n; ++j) std::swap(a(k, j), a(pivot, j));
            std::swap(perm[k], perm[pivot]);
        }
        for (std::size_t i = k + 1; i < n; ++i) {
            const T multiplier = a(i, k) / a(k, k);
            a(i, k) = multiplier;  // stored in the space the zero would take
            if (multiplier == 0.0) continue;
            for (std::size_t j = k + 1; j < n; ++j) a(i, j) -= multiplier * a(k, j);
        }
    }
    return BasicLu(std::move(a), std::move(perm));
}

template <class T>
std::vector<T> BasicLu<T>::solve(std::vector<T> b) const {
    const std::size_t n = lu_.size();
    std::vector<T> x(n);
    for (std::size_t i = 0; i < n; ++i) {  // L y = P b, top to bottom
        x[i] = b[perm_[i]];
        for (std::size_t j = 0; j < i; ++j) x[i] -= lu_(i, j) * x[j];
    }
    for (std::size_t i = n; i-- > 0;) {  // U x = y, bottom to top
        for (std::size_t j = i + 1; j < n; ++j) x[i] -= lu_(i, j) * x[j];
        x[i] /= lu_(i, i);
    }
    return x;
}

template <class T>
std::vector<T> BasicLu<T>::solve_transposed(std::vector<T> b) const {
    // A^T = U^T L^T P, so solve with U^T, then L^T, then undo the row swaps.
    const std::size_t n = lu_.size();
    for (std::size_t i = 0; i < n; ++i) {
        b[i] /= lu_(i, i);
        for (std::size_t j = i + 1; j < n; ++j) b[j] -= lu_(i, j) * b[i];
    }
    for (std::size_t i = n; i-- > 0;)
        for (std::size_t j = 0; j < i; ++j) b[j] -= lu_(i, j) * b[i];
    std::vector<T> x(n);
    for (std::size_t i = 0; i < n; ++i) x[perm_[i]] = b[i];
    return x;
}

template <class T>
double BasicLu<T>::error_bound(const std::vector<double>& w, const std::vector<double>& scale) const {
    return estimate_error_bound<T>([this](const std::vector<T>& b) { return solve(b); },
                                   [this](const std::vector<T>& b) { return solve_transposed(b); }, w, scale);
}

template <class T>
double estimate_error_bound(const std::function<std::vector<T>(const std::vector<T>&)>& solve,
                            const std::function<std::vector<T>(const std::vector<T>&)>& solve_transposed,
                            const std::vector<double>& w, const std::vector<double>& scale) {
    // The wanted number is the infinity norm of S A^-1 W, with S and W diagonal,
    // which is the 1-norm of its transpose B = W A^-T S. The 1-norm of B is the
    // largest ||B x||_1 over ||x||_1 = 1. Climb towards it from an even start.
    // Reference: N. J. Higham, "Accuracy and Stability of Numerical Algorithms".
    const std::size_t n = w.size();
    if (n == 0) return 0.0;
    const auto apply = [&](std::vector<T> x) {  // B x
        for (std::size_t i = 0; i < n; ++i) x[i] *= scale[i];
        x = solve_transposed(x);
        for (std::size_t i = 0; i < n; ++i) x[i] *= w[i];
        return x;
    };
    const auto apply_transposed = [&](std::vector<T> x) {  // B^T x
        for (std::size_t i = 0; i < n; ++i) x[i] *= w[i];
        x = solve(x);
        for (std::size_t i = 0; i < n; ++i) x[i] *= scale[i];
        return x;
    };
    const auto norm1 = [](const std::vector<T>& x) {
        double sum = 0.0;
        for (const T& v : x) sum += std::abs(v);
        return sum;
    };

    std::vector<T> x(n, 1.0 / static_cast<double>(n));
    double best = 0.0;
    for (int step = 0; step < 5; ++step) {
        std::vector<T> y = apply(x);
        const double norm = norm1(y);
        if (!std::isfinite(norm)) return norm;
        if (step > 0 && norm <= best) break;
        best = norm;
        for (T& v : y) v = direction(v);
        const std::vector<T> z = apply_transposed(std::move(y));
        const auto largest = std::max_element(z.begin(), z.end(),
                                              [](const T& p, const T& q) { return std::abs(p) < std::abs(q); });
        x.assign(n, 0.0);
        x[static_cast<std::size_t>(largest - z.begin())] = 1.0;
    }

    // A second start with alternating signs catches cases where the climb is
    // fooled by cancellation.
    for (std::size_t i = 0; i < n; ++i) {
        const double ramp = n > 1 ? static_cast<double>(i) / static_cast<double>(n - 1) : 0.0;
        x[i] = (i % 2 == 0 ? 1.0 : -1.0) * (1.0 + ramp);
    }
    const double alternate = 2.0 * norm1(apply(x)) / (3.0 * static_cast<double>(n));
    return std::isfinite(alternate) ? std::max(best, alternate) : alternate;
}

template class BasicLu<double>;
template class BasicLu<Complex>;
template double estimate_error_bound<double>(const std::function<std::vector<double>(const std::vector<double>&)>&,
                                             const std::function<std::vector<double>(const std::vector<double>&)>&,
                                             const std::vector<double>&, const std::vector<double>&);
template double estimate_error_bound<Complex>(const std::function<std::vector<Complex>(const std::vector<Complex>&)>&,
                                              const std::function<std::vector<Complex>(const std::vector<Complex>&)>&,
                                              const std::vector<double>&, const std::vector<double>&);

}  // namespace komvos
