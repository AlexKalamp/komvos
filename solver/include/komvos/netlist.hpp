#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/waveform.hpp"

namespace komvos {

enum class PartKind { Resistor, Capacitor, Inductor, VoltageSource, CurrentSource };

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
    double value = 0.0;  // ohm, farad or henry; not used by sources
    Waveform waveform;   // sources only
    // Capacitor voltage V(a) - V(b), or inductor current from a to b.
    std::optional<double> initial;
    int line = 0;        // netlist line, 1-based
};

struct Circuit {
    std::vector<std::string> nodes{"0"};
    std::vector<Part> parts;
};

// .tran step stop [uic]
struct TranCommand {
    double step = 0.0;  // largest time step, in seconds
    double stop = 0.0;
    bool use_initial_conditions = false;
};

struct ParseResult {
    Circuit circuit;
    std::optional<TranCommand> tran;
    std::vector<Diagnostic> errors;  // every problem found, not just the first
    bool ok() const { return errors.empty(); }
};

// Netlist format, one part per line, ignoring upper/lower case:
//   Rname node node ohms
//   Cname node node farads [IC=volts]
//   Lname node node henries [IC=amperes]
//   Vname plus minus source
//   Iname from to source
// where source is one of
//   [DC] value
//   SIN(offset amplitude frequency)
//   PULSE(low high delay rise fall width period)
// "*" starts a comment line and ";" a comment at the end of a line. Ground is
// "0" or "gnd". ".tran step stop [uic]" asks for a transient analysis, ".op" is
// accepted, and ".end" ends the netlist. Unlike SPICE, the first line is NOT a
// title: it is read like any other. Pulse edges must take some time.
ParseResult parse_netlist(std::string_view text);

}  // namespace komvos
