#pragma once
// Diodes, transistors and op-amps: their curves, and the straight lines that stand in
// for them during one Newton iteration. Private to the solver.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "komvos/formula.hpp"
#include "komvos/netlist.hpp"
#include "mna.hpp"

namespace komvos {

// Temperature is fixed at 27 degrees C, the SPICE default. Vt = k T / q.
inline constexpr double thermal_voltage = 1.380649e-23 * 300.15 / 1.602176634e-19;  // 0.02586 V

// A tiny conductance across every junction, as in SPICE. Without it, a node
// between two blocking diodes would have no defined voltage.
inline constexpr double junction_gmin = 1e-12;  // siemens

// A blocking junction leaks by the arbitrary gmin above, so an error in a current that is
// smaller than that leak says nothing about the circuit. Errors are judged as a share of the largest
// current, and a millionth of it is worth a warning, so take that to be at least a million leaks.
inline double leakage_scale(double largest_voltage) { return 1e6 * junction_gmin * std::max(1e-3, largest_voltage); }  // amperes
// Likewise for voltages: with every source at zero, all that is left is dust.
inline constexpr double dust_scale = 1e-6;  // volts

// A share of a current that should be zero is unreachable. This much shifts even
// a node held by gmin alone by less than 1 uV.
inline constexpr double negligible_current = 1e-18;  // amperes

// Diodes, NPN and PNP transistors: every current is a sum of junction currents,
//   I(v) = IS (exp(v / (N Vt)) - 1).
//   Diode:  i = I(v) + gmin v, and with a breakdown voltage also
//           -IBV (exp(-(BV + v) / (N Vt)) - exp(-BV / (N Vt))), which is -IBV at v = -BV and zero at 0 V
//   Transistor (Gummel and Poon, as in SPICE), with F = I(vbe), R = I(vbc) and N = NF and NR in them:
//     ic = (F - R) / qb - R / BR - Lc - gmin vbc
//     ib = F / BF + Le + R / BR + Lc + gmin vbe + gmin vbc
//     ie = -(ic + ib)
//   Le = ISE (exp(vbe / (NE Vt)) - 1) and Lc = ISC (exp(vbc / (NC Vt)) - 1) are lost in the junctions. They matter at low current.
//   qb is the charge of the base, compared with that at 0 V:
//     qb = q1 / 2 (1 + sqrt(1 + 4 q2)),   q1 = 1 / (1 - vbc / VAF - vbe / VAR),   q2 = F / IKF + R / IKR
//   q1 is the Early effect: a wider junction leaves a thinner base. q2 is the crowd of carriers at high current.
//   Without any of these qb = 1, and this is the model of Ebers and Moll. RB, RC and RE are resistors around it.
//   A PNP is the mirror image: turn the sign of every voltage and current. Its junctions are
//   counted from emitter and collector to base, so that here too a positive voltage conducts.
// MOSFET (square law, SPICE level 1), with x = vgs - VTO and y = vgd - VTO, each zero if negative:
//     id = KP / 2 (x^2 - y^2) (1 + LAMBDA |vds|) + gmin vds,   ig = 0,   is = -id
//   With y = 0 this is saturation, KP / 2 (vgs - VTO)^2. Otherwise x^2 - y^2 is
//   2 (vgs - VTO) vds - vds^2, the linear region. Drain and source are alike, so it also holds
//   for vds < 0. A PMOS is the mirror image: turn the sign of every voltage and current.
//   There is no diode between body and drain, unlike in a real one.
// Op-amp: the output VOLTAGE follows a curve of the input voltage,
//   V(out) = middle + half tanh(GAIN v / half),   v = V(in+) - V(in-)
//   middle = (HIGH + LOW) / 2,   half = (HIGH - LOW) / 2
// so it rises by GAIN volts per volt in the middle and never passes its limits. An offset voltage VOS adds to v.
// With a gain-bandwidth GBW the output takes time. It moves at a speed that depends on how far the input is
// from u(y), the input that would hold the output y at rest on the curve above:
//   dy/dt = S(2 pi GBW (v - u(y))),   S(x) = SR tanh(x / SR), or S(x) = x without a slew rate SR
// For small signals this gives the gain GAIN / (1 + j f GAIN / GBW), and far from rest it moves at SR. At rest
// it is the curve again, so a DC answer never depends on GBW or SR. Over one time step
// dy/dt = rate (y - before), see Charging. For given v that leaves one equation in y, whose solution is
// again an S-shaped curve of v. So an iteration treats a fast and a slow op-amp alike: see OpAmpCurve.
// Output stage: a resistor ROUT whose current never passes IMAX,
//   i = IMAX tanh(v / (ROUT IMAX)) + gmin v
//
// Sources that follow a formula: whatever it gives, of any number of voltages. Nothing is known about its shape.
//
// Charge. Each junction, gate-to-source and gate-to-drain pair holds a charge q(v) that depends on
// the voltage across it, and the current dq/dt flows between those two terminals:
//   Junction:  q = transit I(v) + the area under C(v) from 0 to v: see Depletion
//   Emitter junction of a transistor, while it conducts: its first term depends on the collector junction as well,
//              q = TF F (1 + XTF (F / (F + ITF))^2 exp(vbc / (1.44 VTF))) / qb + the same area
//   Gate:      q = CGS vgs, and q = CGD vgd
// Working with q rather than with C(v) dv/dt means that charge is never lost or made, however long the step.
struct Charge {
    double coulombs = 0.0;
    double farads = 0.0;  // its slope, never negative
    double fixed = 0.0;   // the part of farads that is there without any current: see Depletion
    double across = 0.0;  // of an emitter junction: its slope with the voltage of the collector junction. May be negative
};

// What limiting has to remember from one iteration to the next.
struct Limits {
    bool full_steps = false;  // for formulas: go wherever the tangents point
    explicit Limits(std::size_t voltages) : turned(voltages, false), step(voltages, 0.0), most(voltages, INFINITY), clipped(voltages, 0), held(voltages, 0) {}
    std::vector<char> turned;  // by voltage; whether an op-amp has already swung over
    // For the voltages that a formula looks at:
    std::vector<double> step;  // the last change
    std::vector<double> most;  // the largest to allow, once it has turned round
    std::vector<int> clipped;  // how often in a row it was larger
    std::vector<int> held;     // by the first voltage of each formula: how often in a row it would have run away
};

class Devices {
public:
    explicit Devices(const Circuit& circuit);
    bool empty() const { return controls_.empty(); }
    std::size_t size() const { return controls_.size(); }  // how many voltages

    // The voltages that the curves depend on, in netlist order: one per diode
    // (anode to cathode), two per transistor (base to emitter, base to
    // collector, for a PNP the other way round; gate to source, gate to drain), one per op-amp (in+ to in-),
    // one per output stage (inside to outside) and those that each formula looks at.
    std::vector<double> voltages(const std::vector<double>& node_volts) const;
    // Where to begin when nothing is known: diodes and base-emitter junctions
    // at the knee of their curve, op-amps in the middle of theirs, MOSFETs just saturated.
    std::vector<double> starting_point() const;
    // Junctions as in a working circuit, carrying the given current.
    std::vector<double> conducting(double amperes) const;

    // The charge that belongs to each of these voltages. Always zero for op-amps.
    std::vector<Charge> charges(const std::vector<double>& at) const;
    // Whether voltage i has any charge to go with it.
    bool stores(std::size_t i) const;
    // Whether voltage i is the input of an op-amp that takes time, and the node of its output.
    bool lags(std::size_t i) const { return controls_[i].kind == Curve::OpAmp && circuit_.parts[controls_[i].index].model.bandwidth > 0.0; }
    NodeId output(std::size_t i) const { return circuit_.parts[controls_[i].index].c; }
    // Adds every capacitance at these voltages to the slopes in terms, in farads.
    void add_capacitance(const std::vector<double>& at, Terms& terms) const;

    // Replaces each curve by its tangent at these voltages.
    void linearise(const std::vector<double>& at, Terms& terms) const;

    // Moves from `at` towards `wanted`, but not so far that the exponential
    // explodes or an op-amp swings between its limits for ever. Returns true if
    // any was held back.
    bool limit(const std::vector<double>& at, std::vector<double>& wanted, Limits& limits, const Terms& terms) const;

    std::size_t opamps() const { return static_cast<std::size_t>(std::count_if(controls_.begin(), controls_.end(), [](const Control& c) { return c.kind == Curve::OpAmp; })); }
    std::size_t formulas() const { return static_cast<std::size_t>(std::count_if(circuit_.parts.begin(), circuit_.parts.end(), follows_formula)); }
    // Moves an op-amp, or a voltage that follows a formula, to its upper (+1) or lower (-1) limit.
    void push(std::vector<double>& at, std::size_t part, int side, const Terms& terms) const;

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
    // Parts whose formula has no value at these voltages.
    std::vector<std::string> undefined(const std::vector<double>& node_volts) const;

private:
    // An op-amp's output for an input of v volts, all the way or part of it: see Terms.
    static double opamp_output(const Part& p, double curve, const Terms& terms);
    // What a source gives if its formula gives this.
    static double followed(const Part& p, double formula, const Terms& terms);
    // Where a step for the formula of part k would run away, or swing to and fro, shortens it. i: its first voltage.
    bool limit_formula(std::size_t k, std::size_t i, const std::vector<double>& at, std::vector<double>& wanted, Limits& limits) const;
    // How far op-amp i is through a time step, or null at rest.
    const Charging* lag(std::size_t i, const Terms& terms) const { return !terms.charging.empty() && lags(i) ? &terms.charging[i] : nullptr; }

    // The current that charges voltage i when it is v, with its slope and possible rounding.
    struct ChargingCurrent {
        double amperes = 0.0, slope = 0.0, across = 0.0, rounding = 0.0;
    };
    // other: voltage i + 1, for the first of the two of a transistor.
    ChargingCurrent charging(std::size_t i, double v, double other, const Terms& terms) const;
    Charge charge(std::size_t i, double v, double other) const;

    enum class Curve { Junction, Gate, OpAmp, Stage, Formula };
    struct Control {
        std::string part;
        std::size_t index;  // of the part
        Curve kind;
        NodeId plus, minus;
        double scale;             // volts: N Vt for a junction, with NF or NR for N in a transistor, half / GAIN for an op-amp, ROUT IMAX for an output stage; +1 or -1 for an NMOS or PMOS
        double saturation = 0.0;  // the rest is for junctions: amperes
        double knee = 0.0;        // volts; where the curve bends most. A MOSFET's threshold. The middle of an op-amp's curve
        bool starts_on = false;
        double transit = 0.0;  // charge: see Model. A gate has a capacitance that never changes
        Depletion depletion{};
        double breakdown = 0.0, breakdown_knee = 0.0;  // volts, counted backwards: BV, and the knee beyond it
    };
    const Circuit& circuit_;
    std::vector<Control> controls_;
};

}  // namespace komvos
