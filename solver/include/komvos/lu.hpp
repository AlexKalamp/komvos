#pragma once
#include <cstddef>
#include <optional>
#include <vector>

namespace komvos {

// Square dense matrix, stored row by row.
class Matrix {
public:
    explicit Matrix(std::size_t n) : n_(n), data_(n * n, 0.0) {}
    std::size_t size() const { return n_; }
    double& operator()(std::size_t row, std::size_t col) { return data_[row * n_ + col]; }
    double operator()(std::size_t row, std::size_t col) const { return data_[row * n_ + col]; }

private:
    std::size_t n_;
    std::vector<double> data_;
};

// LU factorisation with partial pivoting: P A = L U.
class Lu {
public:
    // Returns nullopt if a pivot is exactly zero or not finite. A matrix that
    // is only close to singular is accepted: use error_bound() to judge it.
    static std::optional<Lu> factor(Matrix a);

    std::vector<double> solve(std::vector<double> b) const;            // A x = b
    std::vector<double> solve_transposed(std::vector<double> b) const;  // A^T x = b

    // Estimates max_i scale[i] * (|A^-1| w)[i] for non-negative w.
    //
    // If w bounds the error in each equation, this estimates the worst error
    // in the solution. Uses Higham's 1-norm estimator (as LAPACK does), which
    // needs a few solves instead of the full inverse. It can underestimate,
    // but in practice stays within a small factor.
    double error_bound(const std::vector<double>& w, const std::vector<double>& scale) const;

private:
    Lu(Matrix lu, std::vector<std::size_t> perm) : lu_(std::move(lu)), perm_(std::move(perm)) {}
    Matrix lu_;                      // L below the diagonal (its 1s are implied), U on and above
    std::vector<std::size_t> perm_;  // row i of P A is row perm_[i] of A
};

}  // namespace komvos
