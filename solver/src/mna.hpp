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
//   resistor, capacitor, current source:  i = slope * (v - start) + offset
//   inductor, voltage source:             v = slope * (i - start) + offset
// start is where a capacitor or inductor was at the previous time. It is kept
// apart from offset because a short time step makes slope huge: v and start are
// then almost equal, and slope * v - slope * start would lose every digit.
struct Terms {
    std::vector<double> slope;
    std::vector<double> start;
    std::vector<double> offset;
};

struct Solution {
    std::vector<double> volts;    // by node, with ground first
    std::vector<double> amperes;  // by part
    // Largest rounding in a resistor or capacitor current from evaluating the
    // line above, in amperes.
    double line_rounding = 0.0;
};

// Modified Nodal Analysis: A x = b. The unknowns x are the voltage of every
// node but ground, then the current of every voltage source and inductor.
//   Node row:    sum of currents leaving the node through its parts = 0, with
//                the known part of each current moved to b.
//   Branch row:  V(a) - V(b) - slope * (i - start) = offset, divided by |slope|
//                when that is above 1. A short time step makes an inductor's
//                slope huge, and elimination would then lose digits elsewhere.
// We solve for the change from a guess: A * change = b - A * guess. The guess is
// zero for DC and the previous time in a transient, where the change is small
// and so is the rounding in it.
class Mna {
public:
    explicit Mna(const Circuit& circuit);
    std::size_t size() const { return size_; }

    // Terms for DC, with sources at time zero: capacitors carry no current and
    // inductors drop no voltage.
    Terms dc_terms() const;

    Matrix matrix(const std::vector<double>& slope) const;

    struct RightSide {
        std::vector<double> values;  // b - A * guess
        // Size of the results that were rounded on the way to each value. The
        // guess itself is exact: it is simply where we start from.
        std::vector<double> size;
    };
    RightSide right_side(const std::vector<double>& guess, const Terms& terms) const;
    Solution unpack(const std::vector<double>& guess, const std::vector<double>& change, const Terms& terms) const;
    // The guess for the time after this solution. The current of a voltage source
    // is guessed as zero: unlike voltages and inductor currents it can jump, and
    // a guess far larger than the answer would add rounding.
    std::vector<double> next_guess(const Solution& solution) const;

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
    // to zero, what rounding would cause: about 1e-16 of the peak voltage or
    // current, which are the largest to be expected anywhere in the circuit.
    Checks check(const Matrix& a, const RightSide& b, const std::vector<double>& change, const Solution& solution,
                 const Terms& terms, double tolerance, double peak_voltage, double peak_current) const;

    // Estimated error from rounding, in voltages relative to largest_voltage
    // and in currents relative to largest_current.
    double rounding_error(const Lu& lu, const std::vector<double>& equation_bound, double largest_voltage,
                          double largest_current) const;

    // The same, in volts and in amperes, including line_rounding.
    struct Rounding {
        double volts = 0.0;
        double amperes = 0.0;
    };
    Rounding rounding(const Lu& lu, const std::vector<double>& equation_bound, const Solution& solution) const;

private:
    const Circuit& circuit_;
    std::size_t voltages_ = 0;             // node-voltage unknowns
    std::size_t size_ = 0;
    std::vector<std::size_t> branch_row_;  // by part; used by sources and inductors
};

double largest_magnitude(const std::vector<double>& values);

}  // namespace komvos
