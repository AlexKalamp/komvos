#pragma once
#include <complex>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

namespace komvos {

// Everything here works for real numbers (double) and complex ones. AC analysis
// needs the second: there a voltage has a size and a phase.
using Complex = std::complex<double>;

// Square dense matrix, stored row by row.
template <class T>
class BasicMatrix {
public:
    explicit BasicMatrix(std::size_t n) : n_(n), data_(n * n, T{}) {}
    std::size_t size() const { return n_; }
    T& operator()(std::size_t row, std::size_t col) { return data_[row * n_ + col]; }
    T operator()(std::size_t row, std::size_t col) const { return data_[row * n_ + col]; }

private:
    std::size_t n_;
    std::vector<T> data_;
};

// Estimates max_i scale[i] * (|A^-1| w)[i] for non-negative w, given functions
// that solve A x = b and A^T x = b. See BasicLu::error_bound.
template <class T>
double estimate_error_bound(const std::function<std::vector<T>(const std::vector<T>&)>& solve,
                            const std::function<std::vector<T>(const std::vector<T>&)>& solve_transposed,
                            const std::vector<double>& w, const std::vector<double>& scale);

// LU factorisation with partial pivoting: P A = L U.
template <class T>
class BasicLu {
public:
    // Returns nullopt if a pivot is exactly zero or not finite. A matrix that
    // is only close to singular is accepted: use error_bound() to judge it.
    static std::optional<BasicLu> factor(BasicMatrix<T> a);

    std::vector<T> solve(std::vector<T> b) const;            // A x = b
    std::vector<T> solve_transposed(std::vector<T> b) const;  // A^T x = b

    // Estimates max_i scale[i] * (|A^-1| w)[i] for non-negative w.
    //
    // If w bounds the error in each equation, this estimates the worst error
    // in the solution. Uses Higham's 1-norm estimator (as LAPACK does), which
    // needs a few solves instead of the full inverse. It can underestimate,
    // but in practice stays within a small factor.
    double error_bound(const std::vector<double>& w, const std::vector<double>& scale) const;

private:
    BasicLu(BasicMatrix<T> lu, std::vector<std::size_t> perm) : lu_(std::move(lu)), perm_(std::move(perm)) {}
    BasicMatrix<T> lu_;                      // L below the diagonal (its 1s are implied), U on and above
    std::vector<std::size_t> perm_;  // row i of P A is row perm_[i] of A
};

using Matrix = BasicMatrix<double>;
using Lu = BasicLu<double>;
using ComplexMatrix = BasicMatrix<Complex>;
using ComplexLu = BasicLu<Complex>;

}  // namespace komvos
