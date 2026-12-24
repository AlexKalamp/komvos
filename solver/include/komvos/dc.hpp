#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

enum class Status {
    Solved,
    Warning,  // usable, but numerically sensitive: see the diagnostics
    Failed,   // no valid result: voltages and currents are left empty
};

const char* to_string(Status status);

struct DcSettings {
    // Largest mismatch allowed in any equation, relative to the size of the
    // terms in that equation.
    double equation_tolerance = 1e-10;
    // Estimated rounding error, relative to the largest voltage or current.
    double warn_error = 1e-6;
    double fail_error = 1e-3;  // 0.1%, the project's DC accuracy target
    // Unknowns allowed. The dense matrix needs 8 n^2 bytes: 32 MB at 2000.
    std::size_t max_unknowns = 2000;
};

struct NodeVoltage {
    std::string node;
    double volts = 0.0;  // relative to ground
};

struct PartCurrent {
    std::string part;
    PartKind kind = PartKind::Resistor;
    double amperes = 0.0;  // positive from the part's first node to its second
};

struct DcResult {
    Status status = Status::Failed;
    std::vector<Diagnostic> diagnostics;
    std::vector<NodeVoltage> voltages;  // every node except ground
    std::vector<PartCurrent> currents;  // every part, in netlist order
    std::size_t unknowns = 0;
    // Largest relative mismatch in any matrix equation.
    double equation_error = 0.0;
    // Largest net current into any node, in amperes, summed part by part
    // rather than taken from the matrix (Kirchhoff's current law).
    double kcl_error = 0.0;
    // Estimated relative rounding error in the solution.
    double estimated_error = 0.0;
};

DcResult solve_dc(const Circuit& circuit, const DcSettings& settings = {});

// Reads and solves a netlist. Reading errors give a Failed result.
DcResult solve_dc(std::string_view netlist, const DcSettings& settings = {});

}  // namespace komvos
