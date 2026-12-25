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
// Diodes and transistors join all their nodes, thanks to the tiny conductance
// across each junction. An op-amp is a voltage source from its output to ground,
// and its inputs are no path to anything. For positive part values these are the only cases, so a
// linear circuit that passes always has exactly one solution. One with
// transistors or op-amps can have several, as in a latch.
std::vector<Diagnostic> check_topology(const Circuit& circuit, Analysis analysis = Analysis::Dc);

}  // namespace komvos
