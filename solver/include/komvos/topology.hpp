#pragma once
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

// Finds circuits whose equations have no unique solution, before solving:
//   - nothing is connected to ground
//   - a node has no path to ground through resistors or voltage sources
//   - voltage sources form a loop
// For positive resistors these are the only cases, so a circuit that passes
// always has exactly one DC solution.
std::vector<Diagnostic> check_topology(const Circuit& circuit);

}  // namespace komvos
