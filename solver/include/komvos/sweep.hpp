#pragma once
// Sweeps: the same circuit solved for one value after another.
//
// A DC sweep (.dc) moves one value along the horizontal axis and starts each point from the answer to the
// one before, as if the value were turned slowly by hand. That is quick, and a circuit with a memory, such
// as a Schmitt trigger, stays in its state until it has to leave it.
//
// Runs (.step and .mc) repeat a whole analysis with other part values. They know nothing of each other.
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "komvos/dc.hpp"

namespace komvos {

// One repeat of the analysis: the values that differ from the netlist, by the name of their target.
struct Run {
    std::vector<std::pair<SweepTarget, double>> values;
};

// All repeats that a netlist asks for. Without .step or .mc there is one, with no changes. With .mc the
// first has no changes either: every part exactly as given.
//
// A tolerance picks a part's value evenly from its range. The pick depends on the seed, the number of the
// run and the part's name only, so it is the same on every computer, and neither more runs nor another
// part in the circuit changes it.
std::vector<Run> runs(const ParseResult& parsed);

void set_value(Circuit& circuit, const SweepTarget& target, double value);
Circuit with_run(const Circuit& circuit, const Run& run);

struct DcSweepSettings {
    DcSettings checks;
    std::size_t max_points = 20'000;
    std::size_t max_values = 20'000'000;  // 160 MB of results
};

// A point without a valid answer has NaN for every voltage and current.
struct DcSweepResult {
    // Solved: every point is. Warning: some points failed or have a warning. Failed: there is no answer at all.
    Status status = Status::Failed;
    // The first problem of each kind, and where it was.
    std::vector<Diagnostic> diagnostics;
    std::vector<double> values;  // of what is swept, in the order solved
    std::size_t failed = 0;      // points without an answer
    std::vector<std::string> nodes;             // every node except ground
    std::vector<std::vector<double>> voltages;  // [node][point]
    std::vector<std::string> parts;             // one per current, as in PartCurrent
    std::vector<PartKind> kinds;
    std::vector<std::vector<double>> currents;  // [current][point], sign as in DC
    double kcl_error = 0.0;        // worst over all points, as in DcResult
    double estimated_error = 0.0;  // likewise
};

DcSweepResult solve_dc_sweep(const Circuit& circuit, const DcCommand& sweep, const DcSweepSettings& settings = {});

// The values of a DC sweep. The last is exactly "stop" if a whole number of steps leads there.
std::vector<double> sweep_values(const DcCommand& sweep, std::size_t most);

// A stop time that suits every run, so that their curves can share an axis.
double suggest_stop_time(const Circuit& circuit, const std::vector<Run>& runs);

}  // namespace komvos
