#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/diagnostics.hpp"

namespace komvos {

enum class PartKind { Resistor, VoltageSource, CurrentSource };

// Index into Circuit::nodes. Ground is always node 0.
using NodeId = std::size_t;
inline constexpr NodeId ground = 0;

// Sign convention, the same as SPICE, for every two-terminal part:
//   voltage = V(a) - V(b)
//   current is positive when it flows from a, THROUGH the part, to b.
// So a battery that powers a circuit has a negative current, and a current
// source "I1 0 out 1m" pushes 1 mA into node "out".
struct Part {
    PartKind kind = PartKind::Resistor;
    std::string name;
    NodeId a = ground;   // first node in the netlist ("+" for a voltage source)
    NodeId b = ground;   // second node ("-" for a voltage source)
    double value = 0.0;  // ohm, volt or ampere
    int line = 0;        // netlist line, 1-based
};

struct Circuit {
    std::vector<std::string> nodes{"0"};
    std::vector<Part> parts;
};

struct ParseResult {
    Circuit circuit;
    std::vector<Diagnostic> errors;  // every problem found, not just the first
    bool ok() const { return errors.empty(); }
};

// Netlist format, one part per line, ignoring upper/lower case:
//   Rname node node ohms
//   Vname plus minus [DC] volts
//   Iname from to   [DC] amperes
// "*" starts a comment line and ";" a comment at the end of a line. Ground is
// "0" or "gnd". ".op" is accepted and ".end" ends the netlist. Unlike SPICE,
// the first line is NOT a title: it is read like any other.
ParseResult parse_netlist(std::string_view text);

}  // namespace komvos
