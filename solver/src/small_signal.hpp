#pragma once
// The circuit as small sine waves see it. Private to the solver.

#include <optional>
#include <vector>

#include "komvos/ac.hpp"
#include "mna.hpp"

namespace komvos {

// Around its DC solution a circuit answers a small signal in proportion, so
// every part becomes a straight line through zero:
//   resistor, diode, transistor, op-amp:  the slope of its curve at the DC solution
//   the charge of a junction or gate:  j w C on top, with C the slope of its charge there
//   capacitor:  i = (j w C) v      inductor:  v = (j w L) i      w = 2 pi f
//   coupling:   v1 = ... + (j w M) i2, and the same for the other coil
//   logic output:  its resistance, since a small sine does not make a chip switch
//   source:     its AC value, which is zero for a plain DC supply
class SmallSignal {
public:
    explicit SmallSignal(const Circuit& circuit) : circuit_(circuit), plain_(circuit_), branches_(circuit_, true) {}

    // Checks the circuit and, if it has diodes, transistors, op-amps or logic chips, finds the DC
    // solution. Returns false if that fails. Either way, adds to diagnostics.
    bool prepare(const DcSettings& settings, std::vector<Diagnostic>& diagnostics);

    // The equations come in two forms. In the plain one a capacitor is a
    // conductance j w C. The other gives it a current unknown, v = i / (j w C),
    // which is larger but stays accurate when j w C dwarfs everything around it.
    const Mna& mna(bool capacitor_branches) const { return capacitor_branches ? branches_ : plain_; }
    std::vector<Complex> slopes(double frequency, bool capacitor_branches) const;
    // The AC value of source k as a complex number.
    Complex source(std::size_t k) const;

    struct Point {
        std::vector<Complex> unknowns;
        std::vector<Complex> volts;    // by node, with ground first
        std::vector<Complex> amperes;  // laid out as in Solution
        double kcl_error = 0.0;
        double estimated_error = 0.0;
        double volt_error = 0.0;            // the same, in volts, for any node
        std::vector<double> ampere_errors;  // and in amperes, for each current
        bool capacitor_branches = false;    // the form used
    };
    // Uses the second form only if rounding shows in the first. On failure returns nothing and sets failure.
    std::optional<Point> solve(double frequency, const DcSettings& settings);
    std::optional<Diagnostic> failure;

    // The slopes of every transistor, in netlist order, with j w C for its charge.
    std::vector<ComplexTransistorLine> transistors(double frequency) const;

    // Those of every formula. It answers at once.
    const std::vector<FormulaLine>& formulas() const { return formulas_; }

    // And j w M of every coupling.
    std::vector<Complex> mutual(double frequency) const;

private:
    std::optional<Point> solve(double frequency, const DcSettings& settings, bool capacitor_branches);

    Circuit circuit_;  // with its logic outputs as they are in the DC solution
    const Mna plain_, branches_;
    // One for each form. They remember a good order from one frequency to the next.
    std::optional<ComplexFactors> plain_lu_, branches_lu_;
    std::vector<FormulaLine> formulas_;       // likewise
    std::vector<TransistorLine> lines_;       // of the transistors, at the DC solution
    std::vector<double> diode_capacitances_;  // by part
    std::vector<double> gate_capacitances_;   // three per transistor: base-emitter and base-collector, or gate-source and gate-drain, and Charge::across
    std::vector<double> curve_slopes_;  // by part, for diodes and op-amps; empty for a linear circuit
};

}  // namespace komvos
