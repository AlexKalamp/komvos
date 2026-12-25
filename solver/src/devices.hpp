#pragma once
// Diodes, transistors and op-amps: their curves, and the straight lines that stand in
// for them during one Newton iteration. Private to the solver.

#include <algorithm>
#include <string>
#include <vector>

#include "komvos/netlist.hpp"
#include "mna.hpp"

namespace komvos {

// Temperature is fixed at 27 degrees C, the SPICE default. Vt = k T / q.
inline constexpr double thermal_voltage = 1.380649e-23 * 300.15 / 1.602176634e-19;  // 0.02586 V

// A tiny conductance across every junction, as in SPICE. Without it, a node
// between two blocking diodes would have no defined voltage.
inline constexpr double junction_gmin = 1e-12;  // siemens

// Rounding in the currents of a circuit with junctions is compared with at
// least this much. A blocking junction leaks picoamperes, set by the arbitrary
// gmin above, so errors far below that say nothing about the circuit.
inline constexpr double leakage_scale = 1e-9;  // amperes
// Likewise for voltages: with every source at zero, all that is left is dust.
inline constexpr double dust_scale = 1e-6;  // volts

// A share of a current that should be zero is unreachable. This much shifts even
// a node held by gmin alone by less than 1 uV.
inline constexpr double negligible_current = 1e-18;  // amperes

// Diodes and NPN transistors: every current is a sum of junction currents,
//   I(v) = IS (exp(v / (N Vt)) - 1).
//   Diode:  i = I(v) + gmin v
//   Transistor (Ebers-Moll, transport form), with F = I(vbe) and R = I(vbc):
//     ic = F - R - R / BR - gmin vbc
//     ib = F / BF + R / BR + gmin vbe + gmin vbc
//     ie = -(ic + ib)
// MOSFET (square law, SPICE level 1), with x = vgs - VTO and y = vgd - VTO, each zero if negative:
//     id = KP / 2 (x^2 - y^2) (1 + LAMBDA |vds|) + gmin vds,   ig = 0,   is = -id
//   With y = 0 this is saturation, KP / 2 (vgs - VTO)^2. Otherwise x^2 - y^2 is
//   2 (vgs - VTO) vds - vds^2, the linear region. Drain and source are alike, so it also holds
//   for vds < 0. A PMOS is the mirror image: turn the sign of every voltage and current.
//   There is no diode between body and drain, unlike in a real one.
// Op-amp: the output VOLTAGE follows a curve of the input voltage,
//   V(out) = middle + half tanh(GAIN v / half),   v = V(in+) - V(in-)
//   middle = (HIGH + LOW) / 2,   half = (HIGH - LOW) / 2
// so it rises by GAIN volts per volt in the middle and never passes its limits.
// No charge is stored, so nothing here depends on time.
class Devices {
public:
    explicit Devices(const Circuit& circuit);
    bool empty() const { return controls_.empty(); }

    // The voltages that the curves depend on, in netlist order: one per diode
    // (anode to cathode), two per transistor (base to emitter, base to
    // collector; gate to source, gate to drain), one per op-amp (in+ to in-).
    std::vector<double> voltages(const std::vector<double>& node_volts) const;
    // Where to begin when nothing is known: diodes and base-emitter junctions
    // at the knee of their curve, op-amps in the middle of theirs, MOSFETs just saturated.
    std::vector<double> starting_point() const;
    // Junctions as in a working circuit, carrying the given current.
    std::vector<double> conducting(double amperes) const;

    // Replaces each curve by its tangent at these voltages.
    void linearise(const std::vector<double>& at, Terms& terms) const;

    // Moves from `at` towards `wanted`, but not so far that the exponential
    // explodes or an op-amp swings between its limits for ever. Returns true if
    // any was held back.
    //   turned: by voltage; whether an op-amp has already swung over. All false at first.
    bool limit(const std::vector<double>& at, std::vector<double>& wanted, std::vector<char>& turned) const;

    std::size_t opamps() const { return static_cast<std::size_t>(std::count_if(controls_.begin(), controls_.end(), [](const Control& c) { return c.kind == Curve::OpAmp; })); }
    // Moves an op-amp to its upper (+1) or lower (-1) limit.
    void push(std::vector<double>& at, std::size_t part, int side) const;

    struct Mismatch {
        bool within = false;            // every current within the tolerance
        // What the solution leaves over in each of Mna's equations when the real
        // curves take the place of the tangents.
        std::vector<double> by_equation;
        std::vector<double> total;  // current missing at each node, adding magnitudes, in amperes
        double largest = 0.0;       // of all currents, in amperes
    };
    // Compares a solution, which lies on the tangents, with the real curves.
    Mismatch mismatch(const Mna& mna, const Solution& solution, const std::vector<double>& at, const Terms& terms,
                      double tolerance) const;

    // Parts with a junction at more than 2 V forwards. No real one reaches
    // that, so in a failed solution they are the ones to look at.
    std::vector<std::string> overdriven(const std::vector<double>& node_volts) const;

private:
    // An op-amp's output for an input of v volts, all the way or part of it: see Terms.
    static double opamp_output(const Part& p, double v, const Terms& terms);

    enum class Curve { Junction, Gate, OpAmp };
    struct Control {
        std::string part;
        std::size_t index;  // of the part
        Curve kind;
        NodeId plus, minus;
        double scale;             // volts: N Vt for a junction, half / GAIN for an op-amp; +1 or -1 for an NMOS or PMOS
        double saturation = 0.0;  // the rest is for junctions: amperes
        double knee = 0.0;        // volts; where the curve bends most. A MOSFET's threshold
        bool starts_on = false;
    };
    const Circuit& circuit_;
    std::vector<Control> controls_;
};

}  // namespace komvos
