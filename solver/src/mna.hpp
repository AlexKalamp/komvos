#pragma once
// The circuit equations, shared by every analysis. Private to the solver.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/sparse.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

// What each part does during one solution, as a straight line. Entries are in
// netlist order. With v = V(a) - V(b) and i flowing from a to b:
//   resistor, capacitor (*), current source, diode, output stage:  i = slope * (v - start) + offset
//   inductor, switch, voltage source, logic output:  v = slope * (i - start) + offset
//   op-amp:                                 V(c) = slope * (v - start) + offset
//   controlled source: its gain as slope, times what it follows; start and offset are 0
// (*) or the second form: see Mna.
// start is where a capacitor or inductor was at the previous time. It is kept
// apart from offset because a short time step makes slope huge: v and start are
// then almost equal, and slope * v - slope * start would lose every digit.
// For a diode or op-amp it is the voltage at which the tangent touches the curve.
//
// The two tangents of a transistor: currents into the collector and base near
// one pair of junction voltages. Slopes are in siemens. For a MOSFET read drain, gate
// and source for collector, base and emitter; its base current only charges the gate.
// For AC the slopes are complex, since charge answers a sine a quarter period early.
template <class T>
struct TransistorLineOf {
    double vbe, vbc;         // where the tangent touches
    double collector, base;  // currents there
    T collector_vbe, collector_vbc, base_vbe, base_vbc;  // slopes
    // Of all slopes together, for judging rounding.
    double steepness() const { return std::abs(collector_vbe) + std::abs(collector_vbc) + std::abs(base_vbe) + std::abs(base_vbc); }
};
using TransistorLine = TransistorLineOf<double>;
using ComplexTransistorLine = TransistorLineOf<Complex>;

// How something that takes time, y, changes over a time step:  dy/dt = rate * (y - before).
// For the charge q(v) of one junction or gate this gives a current
//   i = rate * (q(v) - before)
// Backward Euler has rate = 1 / step, and before is the charge at the start of the step. For the
// second-order method, see Simulation::charging() in transient.cpp.
struct Charging {
    double rate = 0.0;    // per second
    double before = 0.0;  // coulombs, or volts for the output of an op-amp with a GBW
};

// A source that follows a formula:  value + the sum of slope * (v - at) over the voltages it looks at.
struct FormulaLine {
    double value = 0.0;          // where the tangent touches; volts or amperes
    double steepest = 0.0;       // of all slopes, in magnitude
    std::vector<double> at, slopes;
};

struct Terms {
    std::vector<double> slope;
    std::vector<double> start;
    std::vector<double> offset;
    std::vector<TransistorLine> transistors;  // one per transistor, in netlist order
    std::vector<FormulaLine> formulas;        // likewise, for the sources that follow one
    // One per coupling: what the current of either coil adds to the voltage of the other, in
    // ohms, on top of the lines above. For coils 1 and 2:  v1 = ... + mutual * (i2 - start2)
    std::vector<double> mutual;
    // Only used on the way to a solution: a conductance from every node, in
    // siemens, to ground or to a fixed voltage per unknown node.
    double shunt = 0.0;
    std::vector<double> shunt_to;  // volts; empty means ground
    // Likewise: how far an op-amp's output gets from its voltage in shunt_to towards
    // its curve. 1 is all the way.
    double opamp_share = 1.0;  // and of a voltage that follows a formula
    // And how much of its formula every source follows.
    double formula_share = 1.0;
    // By voltage, as in Devices. Empty at DC, where no charge moves.
    std::vector<Charging> charging;
};

struct Solution {
    std::vector<double> volts;    // by node, with ground first
    std::vector<double> amperes;  // see Mna::first_current
    // Largest rounding in a resistor, capacitor or junction current from evaluating the
    // line above, in amperes.
    double line_rounding = 0.0;
};

// Modified Nodal Analysis: A x = b. The unknowns x are the voltage of every
// node but ground, then the current of every voltage source, inductor, switch, logic output, op-amp output,
// controlled voltage and pin of a subcircuit.
//   Node row:    sum of currents leaving the node through its parts = 0, with
//                the known part of each current moved to b.
//   Branch row:  V(a) - V(b) - slope * (i - start) = offset, divided by |slope|
//                when that is above 1. A short time step makes an inductor's
//                slope huge, and elimination would then lose digits elsewhere.
//                A switch is a resistor that has such a row, because a closed one has so little
//                resistance that its current would drown in the rounding of two almost equal voltages.
//                For an op-amp:  V(c) - slope * (V(a) - V(b) - start) = offset,
//                divided in the same way because of its huge gain.
//                For a formula:  V(a) - V(b) - sum of slope * (v - at) = value, divided by the steepest slope.
//                For coupled coils, mutual * (i - start) of the others is added to the drop.
// We solve for the change from a guess: A * change = b - A * guess. The guess is
// zero for DC and the previous time in a transient, where the change is small
// and so is the rounding in it.
class Mna {
public:
    // capacitor_branches: give every capacitor a current unknown, with
    //   v = slope * (i - start) + offset
    // as for an inductor. A short time step makes a capacitor's conductance huge,
    // and in a node row that would drown the picosiemens of blocking junctions,
    // which can be all that sets the voltage of a floating section.
    explicit Mna(const Circuit& circuit, bool capacitor_branches = false);
    std::size_t size() const { return size_; }

    // Terms for DC, with sources at time zero: capacitors carry no current and
    // inductors drop no voltage.
    Terms dc_terms() const;

    // Where the current of part k is in Solution::amperes. A transistor has
    // three entries: collector, base, emitter.
    std::size_t first_current(std::size_t k) const { return first_current_[k]; }

    SparseMatrix matrix(const Terms& terms) const;

    // The same equations for AC, where voltages and currents are complex and a
    // capacitor or inductor is also a straight line, with an imaginary slope.
    ComplexSparseMatrix ac_matrix(const std::vector<Complex>& slope, const std::vector<ComplexTransistorLine>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<Complex>& mutual) const;

    // What each part adds to the matrix, one by one, for showing to people.
    // Here branch rows are not divided by their slope.
    struct Entry {
        std::string part;  // or coupling
        std::size_t row, col;
        Complex value;
    };
    std::vector<Entry> entries(const std::vector<Complex>& slope, const std::vector<ComplexTransistorLine>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<Complex>& mutual) const;

    // The unknown that is the current of this part, if it has one.
    std::optional<std::size_t> branch_row(std::size_t part) const {
        return has_branch(circuit_.parts[part]) ? std::optional(branch_row_[part]) : std::nullopt;
    }
    // What a branch row is divided by, inverted.
    template <class T>
    static double row_scale(T slope);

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
    Checks check(const SparseMatrix& a, const RightSide& b, const std::vector<double>& change, const Solution& solution,
                 const Terms& terms, double tolerance, double peak_voltage, double peak_current) const;

    // Estimated error from rounding, in voltages relative to largest_voltage
    // and in currents relative to largest_current.
    double rounding_error(const Factors& lu, const std::vector<double>& equation_bound, double largest_voltage,
                          double largest_current) const;

    // The same, in volts and in amperes, including line_rounding.
    struct Rounding {
        double volts = 0.0;
        double amperes = 0.0;
    };
    Rounding rounding(const Factors& lu, const std::vector<double>& equation_bound, const Solution& solution) const;

private:
    // Calls add(part, row, column, value) for everything that the parts put in the matrix. Couplings
    // come after the parts, and are numbered on from them.
    template <class T, class Add>
    void stamp(const std::vector<T>& slope, const std::vector<TransistorLineOf<T>>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<T>& mutual, bool scaled, Add&& add) const;

    bool has_branch(const Part& p) const {
        return p.kind == PartKind::VoltageSource || p.kind == PartKind::Inductor || p.kind == PartKind::Switch || p.kind == PartKind::LogicOutput || p.kind == PartKind::OpAmp ||
               p.kind == PartKind::VoltageByVoltage || p.kind == PartKind::VoltageByCurrent || p.kind == PartKind::VoltageByFormula || p.kind == PartKind::Pin || (capacitor_branches_ && p.kind == PartKind::Capacitor);
    }

    const Circuit& circuit_;
    const bool capacitor_branches_;
    std::size_t voltages_ = 0;             // node-voltage unknowns
    std::size_t size_ = 0;
    std::vector<std::size_t> branch_row_;  // by part; used where has_branch
    std::vector<std::size_t> first_current_;
    // Where the matrix has numbers. Every node has one on the diagonal, for shunts.
    std::shared_ptr<const Pattern> pattern_;
    std::vector<std::size_t> diagonal_;  // of each node, among the stored numbers
    std::vector<std::size_t> places_;    // of each call to add in stamp(), likewise
};

// Parts that follow a curve, so that the circuit needs Newton's method.
inline bool is_curved(const Part& p) { return p.kind == PartKind::Diode || is_transistor(p) || p.kind == PartKind::OpAmp || p.kind == PartKind::OutputStage || follows_formula(p); }
// How many voltages its curves depend on.
inline std::size_t curve_voltages(const Part& p) { return is_transistor(p) ? 2 : follows_formula(p) ? p.follows.size() : is_curved(p) ? 1 : 0; }
inline bool has_curves(const Circuit& circuit) { return std::any_of(circuit.parts.begin(), circuit.parts.end(), is_curved); }

inline bool is_source(const Part& p) { return p.kind == PartKind::VoltageSource || p.kind == PartKind::CurrentSource; }

// Sources, and logic outputs, whose voltage a chip sets.
inline bool is_driven(const Part& p) { return is_source(p) || p.kind == PartKind::LogicOutput; }

struct CurrentName {
    std::string part;
    PartKind kind;
};
// What each entry of Solution::amperes is called.
std::vector<CurrentName> current_names(const Circuit& circuit);

// What a result shows: every node but ground and every current, except for those that the
// parser added inside a part. See is_internal.
struct Shown {
    explicit Shown(const Circuit& circuit);
    std::vector<std::string> node_names;
    std::vector<NodeId> nodes;  // places in Solution::volts
    std::vector<CurrentName> current_names;
    std::vector<std::size_t> currents;  // places in Solution::amperes
};

// Warnings for diodes and transistors with a current or voltage that no real one
// could survive, other than a diode that is told where it breaks down. The equations have a solution there, so it is still shown.
//   amperes: largest magnitudes, laid out as in Solution
//   volts:   largest magnitude between any two terminals, by part
std::vector<Diagnostic> unrealistic_junctions(const Circuit& circuit, const std::vector<double>& amperes,
                                              const std::vector<double>& volts);
// The volts for the above at one instant.
std::vector<double> volts_across(const Circuit& circuit, const std::vector<double>& node_volts);

double largest_magnitude(const std::vector<double>& values);

// The sizes against which rounding errors are judged: normally the largest voltage and
// current. If every current is smaller than its own rounding error, then none flows, or
// it is lost in the rounding. The size is then the current that the largest voltage would
// drive through the largest resistor, which is the smallest that could matter. Likewise
// for voltages, with the smallest resistor.
struct Sizes {
    double volts, amperes;
    bool no_volts = false, no_amperes = false;  // lost in the rounding
};
Sizes sizes_that_matter(const Circuit& circuit, double largest_voltage, double largest_current, double volt_error, double ampere_error);

}  // namespace komvos
