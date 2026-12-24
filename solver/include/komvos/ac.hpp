#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/lu.hpp"

namespace komvos {

// AC analysis: how large and how delayed every voltage and current is when the
// sources with an AC value swing as a small sine, at one frequency after another.
struct AcSettings {
    AcCommand sweep;
    // Also solve between those frequencies wherever a straight line, on the plot
    // of decibels and degrees, would miss the curve by more than this share of the
    // value (0.001 is 0.009 dB). 0 solves only the frequencies asked for.
    double curve_tolerance = 0.0;
    std::size_t max_points = 20'000;
    DcSettings checks;  // tolerances, also for the DC solution that comes first
};

// Every value is a complex number: its length is the amplitude, and its angle is
// how far it leads a cosine, in radians. The time factor is exp(+i 2 pi f t).
struct AcResult {
    Status status = Status::Failed;
    std::vector<Diagnostic> diagnostics;
    std::vector<double> frequencies;              // hertz, rising
    std::vector<std::string> nodes;               // every node except ground
    std::vector<std::vector<Complex>> voltages;   // [node][frequency]
    std::vector<std::string> parts;               // one per current, as in PartCurrent
    std::vector<PartKind> kinds;
    std::vector<std::vector<Complex>> currents;   // [current][frequency], sign as in DC
    double kcl_error = 0.0;        // worst over all frequencies, as in DcResult
    double estimated_error = 0.0;  // likewise
};

AcResult solve_ac(const Circuit& circuit, const AcSettings& settings);

// Settings from the netlist's .ac line, if it has one.
std::optional<AcSettings> ac_settings(const ParseResult& parsed);

}  // namespace komvos
