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
        terms.start.push_back(0.0);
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

Mna::RightSide Mna::right_side(const std::vector<double>& guess, const Terms& terms) const {
    RightSide b{std::vector<double>(size_, 0.0), std::vector<double>(size_, 0.0)};
    const auto volts = [&](NodeId node) { return node == ground ? 0.0 : guess[node - 1]; };
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const double slope = terms.slope[k], v = volts(p.a) - volts(p.b);
        double leaving = 0.0, size = 0.0;  // current from a to b that the guess gives
        if (has_branch(p)) {
            const std::size_t row = branch_row_[k];
            const double i = guess[row], drop = slope * (i - terms.start[k]);
            b.values[row] = (terms.offset[k] - (v - drop)) * row_scale(slope);
            const bool subtracted = p.a != ground && p.b != ground;
            b.size[row] = ((subtracted ? std::abs(v) : 0.0) + std::abs(drop)) * row_scale(slope);
            leaving = i;
            size = std::abs(i);
        } else {
            const double line = slope * (v - terms.start[k]);
            leaving = line + terms.offset[k];
            size = std::abs(line);
        }
        if (p.a != ground) {
            b.values[p.a - 1] -= leaving;
            b.size[p.a - 1] += size;
        }
        if (p.b != ground) {
            b.values[p.b - 1] += leaving;
            b.size[p.b - 1] += size;
        }
    }
    return b;
}

Solution Mna::unpack(const std::vector<double>& guess, const std::vector<double>& change, const Terms& terms) const {
    Solution s;
    s.volts.assign(circuit_.nodes.size(), 0.0);
    for (std::size_t i = 0; i < voltages_; ++i) s.volts[i + 1] = guess[i] + change[i];
    const auto in = [](const std::vector<double>& x, NodeId node) { return node == ground ? 0.0 : x[node - 1]; };
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        double amperes = terms.offset[k];  // all there is for a current source
        if (has_branch(p)) {
            amperes = guess[branch_row_[k]] + change[branch_row_[k]];
        } else if (p.kind == PartKind::Resistor) {
            amperes = (s.volts[p.a] - s.volts[p.b]) / p.value;
            const double size = std::abs(s.volts[p.a]) + std::abs(s.volts[p.b]);
            s.line_rounding = std::max(s.line_rounding, size / p.value * std::numeric_limits<double>::epsilon());
        } else if (p.kind == PartKind::Capacitor) {
            // From the change itself, not from the new voltages.
            const double before = in(guess, p.a) - in(guess, p.b) - terms.start[k];
            amperes += terms.slope[k] * (before + (in(change, p.a) - in(change, p.b)));
            const double size = std::abs(before) + std::abs(in(change, p.a)) + std::abs(in(change, p.b));
            s.line_rounding = std::max(s.line_rounding, terms.slope[k] * size * std::numeric_limits<double>::epsilon());
        }
        s.amperes.push_back(amperes);
    }
    return s;
}

std::vector<double> Mna::next_guess(const Solution& solution) const {
    std::vector<double> x(solution.volts.begin() + 1, solution.volts.end());
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
        if (has_branch(circuit_.parts[k]))
            x.push_back(circuit_.parts[k].kind == PartKind::Inductor ? solution.amperes[k] : 0.0);
    return x;
}

Mna::Checks Mna::check(const Matrix& a, const RightSide& b, const std::vector<double>& change,
                       const Solution& solution, const Terms& terms, double tolerance,
                       double peak_voltage, double peak_current) const {
    Checks checks;
    checks.passed = true;
    const double rounding = static_cast<double>(size_ + 1) * std::numeric_limits<double>::epsilon();
    const double floor = 16.0 * rounding;  // elimination adds a little to each operation's rounding
    double volts_change = 0.0;
    for (std::size_t i = 0; i < voltages_; ++i) volts_change = std::max(volts_change, std::abs(change[i]));

    // Kirchhoff's current law, part by part.
    const std::size_t nodes = circuit_.nodes.size();
    std::vector<double> net(nodes, 0.0);        // current leaving each node
    std::vector<double> term_size(nodes, 0.0);  // size of the terms behind it
    std::vector<double> noise(nodes, floor * peak_current);      // size of rounding, at most
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        double size = std::abs(solution.amperes[k]), part_noise = peak_current;
        if (p.kind == PartKind::Resistor) {
            size = terms.slope[k] * (std::abs(solution.volts[p.a]) + std::abs(solution.volts[p.b]));
            part_noise = terms.slope[k] * peak_voltage;
        } else if (p.kind == PartKind::Capacitor) {
            size += std::abs(terms.offset[k]);
            part_noise = terms.slope[k] * volts_change;
        }
        net[p.a] += solution.amperes[k];
        net[p.b] -= solution.amperes[k];
        term_size[p.a] += size;
        term_size[p.b] += size;
        noise[p.a] += floor * part_noise;
        noise[p.b] += floor * part_noise;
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
        double mismatch = -b.values[i], size = std::abs(b.values[i]), row_noise = i < voltages_ ? floor * peak_current : 0.0;
        for (std::size_t j = 0; j < size_; ++j) {
            mismatch += a(i, j) * change[j];
            size += std::abs(a(i, j) * change[j]);
            // A node row holds C / step, which acts only on the change.
            const double largest = j >= voltages_ ? peak_current : i < voltages_ ? volts_change : peak_voltage;
            row_noise += floor * std::abs(a(i, j)) * largest;
        }
        if (size > 0.0) checks.equation_error = std::max(checks.equation_error, std::abs(mismatch) / size);
        if (!(std::abs(mismatch) <= std::max(tolerance * size, row_noise))) checks.passed = false;
        checks.equation_bound[i] = std::abs(mismatch) + rounding * (size + b.size[i]);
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

Mna::Rounding Mna::rounding(const Lu& lu, const std::vector<double>& equation_bound, const Solution& solution) const {
    // Weighing one kind of unknown by zero leaves the largest error of the other.
    std::vector<double> scale(size_, 0.0);
    Rounding out;
    std::fill_n(scale.begin(), voltages_, 1.0);
    if (voltages_ > 0) out.volts = lu.error_bound(equation_bound, scale);
    std::fill(scale.begin(), scale.end(), 1.0);
    std::fill_n(scale.begin(), voltages_, 0.0);
    if (size_ > voltages_) out.amperes = lu.error_bound(equation_bound, scale);
    out.amperes = std::max(out.amperes, solution.line_rounding);
    return out;
}

}  // namespace komvos
