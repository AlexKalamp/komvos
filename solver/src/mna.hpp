#pragma once
// The circuit equations, shared by every analysis. Private to the solver.

#include <cstddef>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/lu.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

// What each part does during one solution, as a straight line. Entries are in
// netlist order. With v = V(a) - V(b) and i flowing from a to b:
//   resistor, capacitor, current source:  i = slope * v + offset
//   inductor, voltage source:             v = slope * i + offset
struct Terms {
    std::vector<double> slope;
    std::vector<double> offset;
};

struct Solution {
    std::vector<double> volts;    // by node, with ground first
    std::vector<double> amperes;  // by part
};

// Modified Nodal Analysis: A x = b. The unknowns x are the voltage of every
// node but ground, then the current of every voltage source and inductor.
//   Node row:    sum of currents leaving the node through its parts = 0, with
//                the known part of each current moved to b.
//   Branch row:  V(a) - V(b) - slope * i = offset, divided by |slope| when
//                that is above 1. A short time step makes an inductor's slope
//                huge, and the elimination would then lose digits elsewhere.
class Mna {
public:
    explicit Mna(const Circuit& circuit);
    std::size_t size() const { return size_; }

    // Terms for DC, with sources at time zero: capacitors carry no current and
    // inductors drop no voltage.
    Terms dc_terms() const;

    Matrix matrix(const std::vector<double>& slope) const;
    std::vector<double> right_side(const Terms& terms) const;
    Solution unpack(const std::vector<double>& x, const Terms& terms) const;

    struct Checks {
        bool passed = false;
        double equation_error = 0.0;  // see DcResult
        double kcl_error = 0.0;
        // Bound on the error in each equation: its mismatch plus rounding.
        std::vector<double> equation_bound;
    };
    // Confirms that a solution satisfies the equations and, separately from
    // the matrix, Kirchhoff's current law at every node. The mismatch allowed is
    // tolerance times the size of the terms, or, where the terms should cancel
    // to zero, what rounding the largest voltage and current would cause.
    Checks check(const Matrix& a, const std::vector<double>& b, const std::vector<double>& x, const Solution& solution,
                 const Terms& terms, double tolerance, double largest_voltage, double largest_current) const;

    // Estimated error from rounding, in voltages relative to largest_voltage
    // and in currents relative to largest_current.
    double rounding_error(const Lu& lu, const std::vector<double>& equation_bound, double largest_voltage,
                          double largest_current) const;

private:
    const Circuit& circuit_;
    std::size_t voltages_ = 0;             // node-voltage unknowns
    std::size_t size_ = 0;
    std::vector<std::size_t> branch_row_;  // by part; used by sources and inductors
};

double largest_magnitude(const std::vector<double>& values);

}  // namespace komvos
