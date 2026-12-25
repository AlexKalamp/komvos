#pragma once
// Solving large systems quickly. Most parts touch two nodes, so almost every
// number in a large circuit's matrix is zero. Here only the others are stored.

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "komvos/lu.hpp"

namespace komvos {

// Which numbers of a matrix are stored. Fixed by the circuit, so all matrices
// of one circuit share it.
struct Pattern {
    std::size_t size = 0;
    std::vector<std::size_t> row_start;  // size + 1 entries
    std::vector<std::size_t> column;     // rising within each row
};

template <class T>
class BasicSparseMatrix {
public:
    BasicSparseMatrix() : BasicSparseMatrix(std::make_shared<const Pattern>(Pattern{0, {0}, {}})) {}
    explicit BasicSparseMatrix(std::shared_ptr<const Pattern> pattern)
        : pattern_(std::move(pattern)), values_(pattern_->column.size(), T{}) {}

    std::size_t size() const { return pattern_->size; }
    const Pattern& pattern() const { return *pattern_; }
    std::shared_ptr<const Pattern> shared_pattern() const { return pattern_; }

    // Stored number k, for k from begin(row) up to end(row).
    std::size_t begin(std::size_t row) const { return pattern_->row_start[row]; }
    std::size_t end(std::size_t row) const { return pattern_->row_start[row + 1]; }
    std::size_t column(std::size_t k) const { return pattern_->column[k]; }
    T& value(std::size_t k) { return values_[k]; }
    T value(std::size_t k) const { return values_[k]; }

    BasicMatrix<T> dense() const;

private:
    std::shared_ptr<const Pattern> pattern_;
    std::vector<T> values_;
};

// LU factorisation P A Q = L U that keeps zeros out of the work.
//
// Eliminating an unknown can turn zeros into numbers ("fill"), and the order of
// elimination decides how many. The first factorisation chooses an order:
//   Markowitz: prefer the pivot whose row and column are shortest;
//   threshold: but only among numbers of at least a tenth of the largest in
//              their row, so that rounding errors are not blown up.
// Later matrices with the same pattern reuse the order, which is much faster. If
// their numbers have changed so much that a pivot became too small, a new order
// is chosen.
template <class T>
class BasicSparseLu {
public:
    // Returns false if the matrix is singular or not finite. Nothing else may
    // then be called.
    bool factor(const BasicSparseMatrix<T>& a);

    std::vector<T> solve(const std::vector<T>& b) const;             // A x = b
    std::vector<T> solve_transposed(const std::vector<T>& b) const;  // A^T x = b

    // Numbers stored in L and U together, including fill.
    std::size_t stored() const { return lower_.size() + upper_.size() + pivot_.size(); }
    std::size_t orders_chosen() const { return orders_; }

private:
    bool choose_order(const BasicSparseMatrix<T>& a);
    // Fills in L and U in the present order. least: smallest pivot accepted,
    // relative to the largest number in its row.
    bool compute(const BasicSparseMatrix<T>& a, double least);

    std::shared_ptr<const Pattern> ordered_for_;
    std::size_t orders_ = 0;
    // Step s eliminates unknown column_[s] with equation row_[s]. L and U are
    // stored by rows, in steps. U has ones on its diagonal, L the pivots.
    std::vector<std::size_t> row_, column_, step_of_column_;
    std::vector<std::size_t> lower_start_, lower_step_, upper_start_, upper_step_;
    std::vector<T> lower_, upper_, pivot_;
};

enum class LinearSolver {
    Auto,    // dense for small systems, where it is faster, and sparse for the rest
    Dense,
    Sparse,
};

// The factors of one matrix after another, by either method.
template <class T>
class BasicFactors {
public:
    explicit BasicFactors(LinearSolver solver = LinearSolver::Auto) : solver_(solver) {}

    // Returns false if the matrix is singular; then ready() is false too.
    bool factor(const BasicSparseMatrix<T>& a);
    bool ready() const { return ready_; }

    std::vector<T> solve(const std::vector<T>& b) const;
    std::vector<T> solve_transposed(const std::vector<T>& b) const;
    // Solves, works out what each equation still misses, and solves again for
    // that (iterative refinement). Elimination mixes equations of very different
    // size, and this makes the small ones hold by their own standard too.
    //   a: the matrix last given to factor()
    std::vector<T> solve_refined(const BasicSparseMatrix<T>& a, const std::vector<T>& b) const;
    // The sparse method's freer choice of pivots leaves more rounding.
    bool needs_refinement() const { return !dense_; }
    // See BasicLu::error_bound.
    double error_bound(const std::vector<double>& w, const std::vector<double>& scale) const;

private:
    LinearSolver solver_;
    bool ready_ = false;
    std::optional<BasicLu<T>> dense_;  // empty when sparse_ is in use
    BasicSparseLu<T> sparse_;
};

using SparseMatrix = BasicSparseMatrix<double>;
using ComplexSparseMatrix = BasicSparseMatrix<Complex>;
using SparseLu = BasicSparseLu<double>;
using ComplexSparseLu = BasicSparseLu<Complex>;
using Factors = BasicFactors<double>;
using ComplexFactors = BasicFactors<Complex>;

}  // namespace komvos
