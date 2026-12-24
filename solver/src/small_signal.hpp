#pragma once
// The circuit as small sine waves see it. Private to the solver.

#include <optional>
#include <vector>

#include "komvos/ac.hpp"
#include "mna.hpp"

namespace komvos {

// Around its DC solution a circuit answers a small signal in proportion, so
// every part becomes a straight line through zero:
//   resistor, diode, transistor:  the slope of its curve at the DC solution
//   capacitor:  i = (j w C) v      inductor:  v = (j w L) i      w = 2 pi f
//   source:     its AC value, which is zero for a plain DC supply
class SmallSignal {
public:
    explicit SmallSignal(const Circuit& circuit) : mna(circuit), circuit_(circuit) {}

    // Checks the circuit and, if it has diodes or transistors, finds the DC
    // solution. Returns false if that fails. Either way, adds to diagnostics.
    bool prepare(const DcSettings& settings, std::vector<Diagnostic>& diagnostics);

    std::vector<Complex> slopes(double frequency) const;
    // The AC value of source k as a complex number.
    Complex source(std::size_t k) const;

    struct Point {
        std::vector<Complex> unknowns;
        std::vector<Complex> volts;    // by node, with ground first
        std::vector<Complex> amperes;  // laid out as in Solution
        double kcl_error = 0.0;
        double estimated_error = 0.0;
    };
    // On failure returns nothing and sets failure.
    std::optional<Point> solve(double frequency, const DcSettings& settings);
    std::optional<Diagnostic> failure;

    const Mna mna;
    std::vector<TransistorLine> transistors;

private:
    const Circuit& circuit_;
    std::vector<double> diode_slopes_;  // by part; empty for a linear circuit
};

}  // namespace komvos
