#include "komvos/sparse.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace komvos {
namespace {

// A new pivot must be at least this share of the largest number in its row, and
// a reused one at least the second.
constexpr double new_pivot = 0.1, reused_pivot = 1e-3;

// Up to this many unknowns the dense method is used. See bench/.
constexpr std::size_t dense_limit = 40;

bool is_finite(double v) { return std::isfinite(v); }
bool is_finite(Complex v) { return std::isfinite(v.real()) && std::isfinite(v.imag()); }

}  // namespace

template <class T>
BasicMatrix<T> BasicSparseMatrix<T>::dense() const {
    BasicMatrix<T> out(size());
    for (std::size_t i = 0; i < size(); ++i)
        for (std::size_t k = begin(i); k < end(i); ++k) out(i, column(k)) = value(k);
    return out;
}

template <class T>
bool BasicSparseLu<T>::factor(const BasicSparseMatrix<T>& a) {
    if (ordered_for_.get() == &a.pattern() && compute(a, reused_pivot)) return true;
    ordered_for_.reset();
    if (!choose_order(a) || !compute(a, 0.0)) return false;
    ordered_for_ = a.shared_pattern();
    return true;
}

// Goes through the whole elimination to find a good order, and where L and U
// will have numbers. The numbers themselves are worked out again in compute().
template <class T>
bool BasicSparseLu<T>::choose_order(const BasicSparseMatrix<T>& a) {
    ++orders_;
    const std::size_t n = a.size();
    struct Entry {
        std::size_t column;
        T value;
    };
    std::vector<std::vector<Entry>> rows(n);         // what is left of the matrix
    std::vector<std::vector<std::size_t>> columns(n);  // the rows with a number in each column
    std::vector<double> largest(n, 0.0);               // in each row
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t k = a.begin(i); k < a.end(i); ++k) {
            if (!is_finite(a.value(k))) return false;
            rows[i].push_back({a.column(k), a.value(k)});
            columns[a.column(k)].push_back(i);
            largest[i] = std::max(largest[i], std::abs(a.value(k)));
        }
    // Rows and columns that are left, shortest first.
    using Queue = std::set<std::pair<std::size_t, std::size_t>>;  // length, index
    Queue row_queue, column_queue;
    for (std::size_t i = 0; i < n; ++i) {
        row_queue.emplace(rows[i].size(), i);
        column_queue.emplace(columns[i].size(), i);
    }

    row_.clear();
    column_.clear();
    std::vector<std::vector<std::size_t>> lower(n), upper(n);  // by row: steps, and columns
    constexpr std::size_t none = static_cast<std::size_t>(-1);
    std::vector<std::size_t> place(n, none);  // of each column in the row being changed

    for (std::size_t step = 0; step < n; ++step) {
        std::size_t best_row = none, best_column = none, best_cost = 0;
        double best_share = 0.0;
        const auto consider = [&](std::size_t i, const Entry& e) {
            const double share = std::abs(e.value) / largest[i];
            if (!(share >= new_pivot)) return;  // also skips a row of zeros
            // At most this many zeros can fill in.
            const std::size_t cost = (rows[i].size() - 1) * (columns[e.column].size() - 1);
            if (best_row != none && (cost > best_cost || (cost == best_cost && share <= best_share))) return;
            best_row = i;
            best_column = e.column;
            best_cost = cost;
            best_share = share;
        };
        // Look through the shortest rows and columns. A few are enough: looking
        // through all of them would take longer than it saves.
        auto next_row = row_queue.begin();
        auto next_column = column_queue.begin();
        int searched = 0;
        while (next_row != row_queue.end() || next_column != column_queue.end()) {
            const bool by_column = next_row == row_queue.end() || (next_column != column_queue.end() && next_column->first <= next_row->first);
            const auto [length, index] = by_column ? *next_column++ : *next_row++;
            if (best_row != none && (searched >= 4 || best_cost <= (length - 1) * (length - 1))) break;
            if (by_column) {
                for (std::size_t i : columns[index])
                    consider(i, *std::find_if(rows[i].begin(), rows[i].end(), [&](const Entry& e) { return e.column == index; }));
            } else {
                for (const Entry& e : rows[index]) consider(index, e);
            }
            if (best_row != none) ++searched;
        }
        if (best_row == none) return false;  // singular

        const std::size_t p = best_row, q = best_column;
        row_.push_back(p);
        column_.push_back(q);
        row_queue.erase({rows[p].size(), p});
        column_queue.erase({columns[q].size(), q});
        T pivot{};
        std::vector<Entry> pivot_row;
        for (const Entry& e : rows[p]) {
            if (e.column == q) {
                pivot = e.value;
                continue;
            }
            pivot_row.push_back(e);
            upper[p].push_back(e.column);
            column_queue.erase({columns[e.column].size(), e.column});
            std::erase(columns[e.column], p);
        }
        for (Entry& e : pivot_row) e.value /= pivot;
        for (std::size_t i : columns[q]) {
            if (i == p) continue;
            std::vector<Entry>& row = rows[i];
            row_queue.erase({row.size(), i});
            const auto eliminated = std::find_if(row.begin(), row.end(), [&](const Entry& e) { return e.column == q; });
            const T multiplier = eliminated->value;
            *eliminated = row.back();
            row.pop_back();
            lower[i].push_back(step);
            for (std::size_t k = 0; k < row.size(); ++k) place[row[k].column] = k;
            for (const Entry& e : pivot_row) {
                if (place[e.column] == none) {
                    row.push_back({e.column, -multiplier * e.value});
                    columns[e.column].push_back(i);
                } else {
                    row[place[e.column]].value -= multiplier * e.value;
                }
            }
            largest[i] = 0.0;
            for (const Entry& e : row) {
                place[e.column] = none;
                largest[i] = std::max(largest[i], std::abs(e.value));
            }
            row_queue.emplace(row.size(), i);
        }
        for (const Entry& e : pivot_row) column_queue.emplace(columns[e.column].size(), e.column);
        columns[q].clear();
    }

    step_of_column_.assign(n, 0);
    for (std::size_t s = 0; s < n; ++s) step_of_column_[column_[s]] = s;
    lower_start_.assign(1, 0);
    upper_start_.assign(1, 0);
    lower_step_.clear();
    upper_step_.clear();
    for (std::size_t s = 0; s < n; ++s) {
        lower_step_.insert(lower_step_.end(), lower[row_[s]].begin(), lower[row_[s]].end());
        lower_start_.push_back(lower_step_.size());
        for (std::size_t c : upper[row_[s]]) upper_step_.push_back(step_of_column_[c]);
        std::sort(upper_step_.begin() + static_cast<std::ptrdiff_t>(upper_start_.back()), upper_step_.end());
        upper_start_.push_back(upper_step_.size());
    }
    return true;
}

// One row after another: take the row of A, subtract the finished rows of U
// that it needs, and divide what is left by the pivot.
template <class T>
bool BasicSparseLu<T>::compute(const BasicSparseMatrix<T>& a, double least) {
    const std::size_t n = a.size();
    lower_.resize(lower_step_.size());
    upper_.resize(upper_step_.size());
    pivot_.resize(n);
    std::vector<T> work(n, T{});  // one row, by step
    for (std::size_t s = 0; s < n; ++s) {
        for (std::size_t k = a.begin(row_[s]); k < a.end(row_[s]); ++k) work[step_of_column_[a.column(k)]] = a.value(k);
        for (std::size_t k = lower_start_[s]; k < lower_start_[s + 1]; ++k) {
            const std::size_t earlier = lower_step_[k];
            const T multiplier = lower_[k] = work[earlier];
            work[earlier] = T{};
            if (multiplier == 0.0) continue;
            for (std::size_t u = upper_start_[earlier]; u < upper_start_[earlier + 1]; ++u) work[upper_step_[u]] -= multiplier * upper_[u];
        }
        const T pivot = pivot_[s] = work[s];
        work[s] = T{};
        double largest = std::abs(pivot);
        for (std::size_t u = upper_start_[s]; u < upper_start_[s + 1]; ++u) {
            const T value = work[upper_step_[u]];
            work[upper_step_[u]] = T{};
            largest = std::max(largest, std::abs(value));
            upper_[u] = value / pivot;
        }
        if (pivot == 0.0 || !is_finite(pivot) || !(std::abs(pivot) >= least * largest)) return false;
    }
    return true;
}

template <class T>
std::vector<T> BasicSparseLu<T>::solve(const std::vector<T>& b) const {
    const std::size_t n = pivot_.size();
    std::vector<T> y(n), x(n);
    for (std::size_t s = 0; s < n; ++s) {
        T sum = b[row_[s]];
        for (std::size_t k = lower_start_[s]; k < lower_start_[s + 1]; ++k) sum -= lower_[k] * y[lower_step_[k]];
        y[s] = sum / pivot_[s];
    }
    for (std::size_t s = n; s-- > 0;) {
        for (std::size_t u = upper_start_[s]; u < upper_start_[s + 1]; ++u) y[s] -= upper_[u] * y[upper_step_[u]];
        x[column_[s]] = y[s];
    }
    return x;
}

template <class T>
std::vector<T> BasicSparseLu<T>::solve_transposed(const std::vector<T>& b) const {
    // The same factors in the opposite order: first U^T, then L^T.
    const std::size_t n = pivot_.size();
    std::vector<T> y(n), x(n);
    for (std::size_t s = 0; s < n; ++s) y[s] = b[column_[s]];
    for (std::size_t s = 0; s < n; ++s)
        for (std::size_t u = upper_start_[s]; u < upper_start_[s + 1]; ++u) y[upper_step_[u]] -= upper_[u] * y[s];
    for (std::size_t s = n; s-- > 0;) {
        const T value = y[s] / pivot_[s];
        for (std::size_t k = lower_start_[s]; k < lower_start_[s + 1]; ++k) y[lower_step_[k]] -= lower_[k] * value;
        x[row_[s]] = value;
    }
    return x;
}

template <class T>
bool BasicFactors<T>::factor(const BasicSparseMatrix<T>& a) {
    dense_.reset();
    if (solver_ == LinearSolver::Dense || (solver_ == LinearSolver::Auto && a.size() <= dense_limit)) {
        dense_ = BasicLu<T>::factor(a.dense());
        return ready_ = dense_.has_value();
    }
    return ready_ = sparse_.factor(a);
}

template <class T>
std::vector<T> BasicFactors<T>::solve(const std::vector<T>& b) const {
    return dense_ ? dense_->solve(b) : sparse_.solve(b);
}

template <class T>
std::vector<T> BasicFactors<T>::solve_transposed(const std::vector<T>& b) const {
    return dense_ ? dense_->solve_transposed(b) : sparse_.solve_transposed(b);
}

template <class T>
std::vector<T> BasicFactors<T>::solve_refined(const BasicSparseMatrix<T>& a, const std::vector<T>& b) const {
    std::vector<T> x = solve(b), missing = b;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t k = a.begin(i); k < a.end(i); ++k) missing[i] -= a.value(k) * x[a.column(k)];
    const std::vector<T> correction = solve(missing);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] += correction[i];
    return x;
}

template <class T>
double BasicFactors<T>::error_bound(const std::vector<double>& w, const std::vector<double>& scale) const {
    return estimate_error_bound<T>([this](const std::vector<T>& b) { return solve(b); },
                                   [this](const std::vector<T>& b) { return solve_transposed(b); }, w, scale);
}

template class BasicSparseMatrix<double>;
template class BasicSparseMatrix<Complex>;
template class BasicSparseLu<double>;
template class BasicSparseLu<Complex>;
template class BasicFactors<double>;
template class BasicFactors<Complex>;

}  // namespace komvos
