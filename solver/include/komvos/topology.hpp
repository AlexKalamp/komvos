#pragma once
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

enum class Analysis { Dc, Transient };

// Finds circuits whose equations have no unique solution, before solving:
//   - nothing is connected to ground
//   - a node has no path to ground that could set its voltage
//   - parts that fix a voltage form a loop
// In DC a capacitor carries no current, so it is not a path, and an inductor
// is a plain wire, so it fixes a voltage (0 V). In a transient step both
// behave like a resistor with a source, so neither problem arises.
// For positive part values these are the only cases, so a circuit that passes
// always has exactly one solution.
std::vector<Diagnostic> check_topology(const Circuit& circuit, Analysis analysis = Analysis::Dc);

}  // namespace komvos
