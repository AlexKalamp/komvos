#include "mna.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace komvos {
namespace {

bool has_branch(const Part& p) { return p.kind == PartKind::VoltageSource || p.kind == PartKind::Inductor; }

double row_scale(double slope) { return 1.0 / std::max(1.0, std::abs(slope)); }

}  // namespace

double largest_magnitude(const std::vector<double>& values) {
    double largest = 0.0;
    for (double v : values) largest = std::max(largest, std::abs(v));
    return largest;
}

Mna::Mna(const Circuit& circuit) : circuit_(circuit), voltages_(circuit.nodes.size() - 1), size_(voltages_) {
    for (const Part& p : circuit.parts) branch_row_.push_back(has_branch(p) ? size_++ : 0);
}

Terms Mna::dc_terms() const {
    Terms terms;
    for (const Part& p : circuit_.parts) {
        const bool source = p.kind == PartKind::VoltageSource || p.kind == PartKind::CurrentSource;
        terms.slope.push_back(p.kind == PartKind::Resistor ? 1.0 / p.value : 0.0);
        terms.offset.push_back(source ? value_at(p.waveform, 0.0) : 0.0);
    }
    return terms;
}

Matrix Mna::matrix(const std::vector<double>& slope) const {
    Matrix a(size_);
    // Ground has no row or column: its voltage is 0 by definition and its
    // current balance follows from all the others.
    const auto add = [&](NodeId row, NodeId col, double value) {
        if (row != ground && col != ground) a(row - 1, col - 1) += value;
    };
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (has_branch(p)) {
            // The current leaves a and enters b.
            const std::size_t row = branch_row_[k];
            const double scale = row_scale(slope[k]);
            if (p.a != ground) {
                a(p.a - 1, row) += 1.0;
                a(row, p.a - 1) += scale;
            }
            if (p.b != ground) {
                a(p.b - 1, row) -= 1.0;
                a(row, p.b - 1) -= scale;
            }
            a(row, row) -= slope[k] * scale;
        } else if (p.kind != PartKind::CurrentSource) {
            // Current leaving a is slope * (Va - Vb); leaving b, the opposite.
            add(p.a, p.a, slope[k]);
            add(p.b, p.b, slope[k]);
            add(p.a, p.b, -slope[k]);
            add(p.b, p.a, -slope[k]);
        }
    }
    return a;
}

std::vector<double> Mna::right_side(const Terms& terms) const {
    const std::vector<double>& offset = terms.offset;
    std::vector<double> b(size_, 0.0);
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (has_branch(p)) {
            b[branch_row_[k]] = offset[k] * row_scale(terms.slope[k]);
        } else {
            if (p.a != ground) b[p.a - 1] -= offset[k];
            if (p.b != ground) b[p.b - 1] += offset[k];
        }
    }
    return b;
}

Solution Mna::unpack(const std::vector<double>& x, const Terms& terms) const {
    Solution s;
    s.volts.assign(circuit_.nodes.size(), 0.0);
    std::copy_n(x.begin(), voltages_, s.volts.begin() + 1);
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const double v = s.volts[p.a] - s.volts[p.b];
        s.amperes.push_back(has_branch(p)                      ? x[branch_row_[k]]
                            : p.kind == PartKind::Resistor     ? v / p.value
                                                               : terms.slope[k] * v + terms.offset[k]);
    }
    return s;
}

Mna::Checks Mna::check(const Matrix& a, const std::vector<double>& b, const std::vector<double>& x,
                       const Solution& solution, const Terms& terms, double tolerance,
                       double largest_voltage, double largest_current) const {
    Checks checks;
    checks.passed = true;
    const double rounding = static_cast<double>(size_ + 1) * std::numeric_limits<double>::epsilon();

    // Kirchhoff's current law, part by part.
    const std::size_t nodes = circuit_.nodes.size();
    std::vector<double> net(nodes, 0.0);        // current leaving each node
    std::vector<double> term_size(nodes, 0.0);  // size of the terms behind it
    std::vector<double> noise(nodes, 0.0);      // size of rounding, at most
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const double size = has_branch(p) ? std::abs(solution.amperes[k])
                                          : terms.slope[k] * (std::abs(solution.volts[p.a]) + std::abs(solution.volts[p.b])) +
                                                std::abs(terms.offset[k]);
        net[p.a] += solution.amperes[k];
        net[p.b] -= solution.amperes[k];
        term_size[p.a] += size;
        term_size[p.b] += size;
        const double part_noise = rounding * (has_branch(p) ? largest_current : std::abs(terms.slope[k]) * largest_voltage);
        noise[p.a] += part_noise;
        noise[p.b] += part_noise;
    }
    // Ground has no equation of its own: its imbalance is the sum of the
    // rounding left at all the other nodes, so its allowance is the sum of theirs.
    for (NodeId node = 1; node < nodes; ++node) {
        term_size[ground] += term_size[node];
        noise[ground] += noise[node];
    }
    for (NodeId node = 0; node < nodes; ++node) {
        checks.kcl_error = std::max(checks.kcl_error, std::abs(net[node]));
        // Written so that a NaN fails the check.
        if (!(std::abs(net[node]) <= std::max(tolerance * term_size[node], noise[node]))) checks.passed = false;
    }

    // The mismatch left in each equation, relative to its terms.
    checks.equation_bound.resize(size_);
    for (std::size_t i = 0; i < size_; ++i) {
        double mismatch = -b[i], size = std::abs(b[i]), row_noise = 0.0;
        for (std::size_t j = 0; j < size_; ++j) {
            mismatch += a(i, j) * x[j];
            size += std::abs(a(i, j) * x[j]);
            row_noise += rounding * std::abs(a(i, j)) * (j < voltages_ ? largest_voltage : largest_current);
        }
        if (size > 0.0) checks.equation_error = std::max(checks.equation_error, std::abs(mismatch) / size);
        if (!(std::abs(mismatch) <= std::max(tolerance * size, row_noise))) checks.passed = false;
        checks.equation_bound[i] = std::abs(mismatch) + rounding * size;
    }
    return checks;
}

double Mna::rounding_error(const Lu& lu, const std::vector<double>& equation_bound, double largest_voltage,
                           double largest_current) const {
    std::vector<double> scale(size_);
    for (std::size_t i = 0; i < size_; ++i) {
        const double largest = i < voltages_ ? largest_voltage : largest_current;
        scale[i] = largest > 0.0 ? 1.0 / largest : 1.0;
    }
    return lu.error_bound(equation_bound, scale);
}

}  // namespace komvos
