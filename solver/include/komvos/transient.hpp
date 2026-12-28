#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/dc.hpp"

namespace komvos {

enum class Start {
    // Every capacitor starts at its IC voltage and every inductor at its IC
    // current. Those without an IC start at zero.
    InitialConditions,
    // Start from the DC solution, with sources at their value at time zero. A circuit whose logic never
    // comes to rest, such as an oscillator, has none and starts as above.
    SteadyState,
};

enum class Method { BackwardEuler, Trapezoidal };

// Turns off step-size control. For numerical experiments.
struct FixedStep {
    double step = 0.0;  // seconds
    Method method = Method::Trapezoidal;  // after a first backward Euler step
};

// From some time on: shorter steps, and only a share of every tolerance below. For harmonics, where an error that
// no plot would show looks like distortion.
struct FinePart {
    double from = 0.0;       // seconds
    double max_step = 0.0;   // seconds
    double tolerance = 1.0;  // the share
};

struct TransientSettings {
    double stop = 0.0;      // seconds
    double max_step = 0.0;  // seconds; 0 means stop / 100
    Start start = Start::InitialConditions;
    // Error allowed in one step, in each capacitor voltage and inductor
    // current, relative to the largest value it has reached. Values below 1e-4
    // of the largest voltage or current in the circuit are held to that
    // instead, and errors under 1 nV or 1 pA are always accepted. Without such
    // a floor, a value growing from zero would need endlessly small steps.
    double step_tolerance = 1e-5;
    // The same for circuits with logic chips, or whose diodes or transistors store charge, and for that charge. Such
    // circuits switch fast and often, and every switching time off by a little shifts all the later ones.
    double switching_tolerance = 1e-6;
    // Only for circuits with diodes or transistors: how far a straight line
    // between two points may be from the curve, relative to the largest value
    // that the voltage or current has reached. It is estimated from three
    // points, so at a sharp knee the line can stray up to four times as far.
    // Under 1 nV or 1 pA it is always accepted.
    double curve_tolerance = 5e-4;
    std::size_t max_points = 1'000'000;
    std::size_t max_values = 20'000'000;  // 160 MB of results
    std::optional<FixedStep> fixed;
    std::optional<FinePart> fine;
    std::vector<Change> changes;  // from .change lines, in order of time. Not with a fixed step
    DcSettings checks;  // tolerances for the equations solved at each step
};

// One signal has one value per entry in TransientResult::times.
struct TransientResult {
    Status status = Status::Failed;
    std::vector<Diagnostic> diagnostics;
    std::vector<double> times;                   // seconds, starting at 0
    std::vector<std::string> nodes;              // every node except ground
    std::vector<std::vector<double>> voltages;   // [node][time]
    std::vector<std::string> parts;              // one per current, as in PartCurrent
    std::vector<PartKind> kinds;
    std::vector<std::vector<double>> currents;   // [current][time], sign as in DC
    std::vector<LogicTrace> logic;               // every pin of every chip
    std::size_t rejected_steps = 0;
    double kcl_error = 0.0;        // worst over all steps, as in DcResult
    // Estimated rounding error, worst over all steps. The first two are absolute;
    // the last is relative to the largest voltage or current of the run.
    double voltage_error = 0.0;  // volts
    double current_error = 0.0;  // amperes
    double estimated_error = 0.0;
    // Times at which a transistor circuit flipped to another state in no time at
    // all, as a multivibrator does when no charge is stored in its transistors.
    std::size_t jumps = 0;
    std::size_t iterations = 0;  // Newton iterations; 0 for a linear circuit
};

TransientResult solve_transient(const Circuit& circuit, const TransientSettings& settings);

// Settings from the netlist's .tran line, if it has one.
std::optional<TransientSettings> transient_settings(const ParseResult& parsed);

// A stop time, in seconds, that should show the circuit's behaviour: long
// enough to settle, but not so long that the detail is lost. Falls back to
// 1 ms when the circuit gives no clue.
double suggest_stop_time(const Circuit& circuit);

}  // namespace komvos
