#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/netlist.hpp"
#include "komvos/sparse.hpp"

namespace komvos {

enum class Status {
    Solved,
    Warning,  // usable, but numerically sensitive: see the diagnostics
    Failed,   // no valid result: voltages and currents are left empty
};

const char* to_string(Status status);

// What it took to solve a circuit with diodes or transistors.
enum class Help {
    None,
    GminStepping,    // first solved with a resistor from every node to ground
    SourceStepping,  // first solved with the sources turned down
    Settling,        // given a little charge at every node, and left to settle
};

const char* to_string(Help help);

struct NewtonSettings {
    int max_iterations = 100;  // for each attempt
    // Converged when, in one iteration, no node voltage changed by more than this
    // share of the largest voltage (or 1 nV), and ...
    double change_tolerance = 1e-6;
    // If the changes stop shrinking, they are rounding, which is estimated and
    // judged separately (see estimated_error). Then this much is accepted.
    double stalled_tolerance = 1e-4;
    // ... the straight line used for each junction gives the current of the
    // real curve to within this share.
    double device_tolerance = 1e-9;
    // For experiments:
    bool limit_junctions = true;
    bool help = true;           // try gmin stepping, source stepping, then settling
    Help only = Help::None;     // skip straight to one of them
};

struct DcSettings {
    // Largest mismatch allowed in any equation, relative to the size of the
    // terms in that equation.
    double equation_tolerance = 1e-10;
    // Estimated rounding error, relative to the largest voltage or current.
    double warn_error = 1e-6;
    double fail_error = 1e-3;  // 0.1%, the project's DC accuracy target
    // Unknowns allowed. Beyond this a transient would take minutes.
    std::size_t max_unknowns = 20'000;
    NewtonSettings newton;
    LinearSolver linear = LinearSolver::Auto;  // the others are for tests and measurements
};

struct NodeVoltage {
    std::string node;
    double volts = 0.0;  // relative to ground
};

struct PartCurrent {
    std::string part;  // for a transistor "Q1.c", "Q1.b" and "Q1.e"
    PartKind kind = PartKind::Resistor;
    double amperes = 0.0;  // positive from first node to second; see Part
};

// A pin of a logic chip, as 0 or 1: an input as the chip reads it, an output as the chip drives it.
struct LogicTrace {
    std::string part;  // "U1"
    std::string pin;   // "a", "q", "clk", as in the netlist format; the analogue pins of a timer are left out
    bool first = false;           // at the start
    std::vector<double> changes;  // in a transient: the times, in seconds, at which it turned over
};

struct DcResult {
    Status status = Status::Failed;
    std::vector<Diagnostic> diagnostics;
    // Without what the parser added inside a part: see is_internal.
    std::vector<NodeVoltage> voltages;  // every node except ground
    std::vector<PartCurrent> currents;  // every part, in netlist order
    std::vector<LogicTrace> logic;      // every pin of every chip. Flip-flops and counters start at 0
    std::size_t unknowns = 0;
    // Largest relative mismatch in any matrix equation.
    double equation_error = 0.0;
    // Largest net current into any node, in amperes, summed part by part
    // rather than taken from the matrix (Kirchhoff's current law).
    double kcl_error = 0.0;
    // Estimated relative error in the solution, from rounding and from
    // stopping the iterations.
    double estimated_error = 0.0;
    int iterations = 0;  // Newton iterations; 0 for a linear circuit
    Help help = Help::None;
};

DcResult solve_dc(const Circuit& circuit, const DcSettings& settings = {});

// Reads and solves a netlist. Reading errors give a Failed result.
DcResult solve_dc(std::string_view netlist, const DcSettings& settings = {});

}  // namespace komvos
