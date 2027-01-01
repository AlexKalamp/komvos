#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "komvos/diagnostics.hpp"
#include "komvos/waveform.hpp"

namespace komvos {

class Formula;  // see formula.hpp

// How many subcircuits may be inside each other. Reading them takes stack, of which a browser has little.
inline constexpr std::size_t most_levels = 16;

enum class PartKind { Resistor, Capacitor, Inductor, VoltageSource, CurrentSource, Diode, Npn, OpAmp, Nmos, Pmos, Pnp, Switch, LogicOutput, OutputStage,
                      VoltageByVoltage, CurrentByVoltage, CurrentByCurrent, VoltageByCurrent, Pin, VoltageByFormula, CurrentByFormula };

// Index into Circuit::nodes. Ground is always node 0.
using NodeId = std::size_t;
inline constexpr NodeId ground = 0;

// The capacitance of a junction that blocks. It shrinks as the voltage across it grows:
//   C(v) = capacitance / (1 - v / potential)^grading,   v counted forwards.
// From a share of the potential on, SPICE and we continue along the tangent, since the formula
// would run off to infinity. The charge is the area under this curve.
struct Depletion {
    double capacitance = 0.0;  // CJO, CJE or CJC, in farads at 0 V; 0 means none
    double potential = 1.0;    // VJ, VJE or VJC, in volts
    double grading = 0.5;      // M, MJE or MJC, from 0 to 0.9
    double corner = 0.5;       // FC, that share, from 0 to 0.95
    bool operator==(const Depletion&) const = default;
};

// The numbers behind a diode, transistor or op-amp. The defaults are those of SPICE, except
// for op-amps, which it does not have.
struct Model {
    double saturation = 1e-14;   // IS, in amperes; 1e-16 by default for a transistor
    double emission = 1.0;       // N; diodes only
    // Backwards, a diode breaks down: at -BV it carries IBV, and more beyond. Zener diodes are made for this.
    double breakdown = 0.0;           // BV, in volts; 0 means that it never does
    double breakdown_current = 1e-3;  // IBV, in amperes
    double forward_gain = 100.0; // BF; transistors only
    double reverse_gain = 1.0;   // BR; transistors only
    // What a real transistor does beyond Ebers and Moll: see Devices. 0 means that it does not.
    double forward_emission = 1.0;   // NF
    double reverse_emission = 1.0;   // NR
    double forward_early = 0.0;      // VAF, in volts
    double reverse_early = 0.0;      // VAR, in volts
    double forward_knee = 0.0;       // IKF, in amperes
    double reverse_knee = 0.0;       // IKR, in amperes
    double emitter_leak = 0.0;       // ISE, in amperes
    double emitter_leak_emission = 1.5;    // NE
    double collector_leak = 0.0;     // ISC, in amperes
    double collector_leak_emission = 2.0;  // NC
    double transit_growth = 0.0;     // XTF: how much TF grows with the current,
    double transit_voltage = 0.0;    // VTF, in volts: less so with a voltage across the collector junction; 0 means no matter which
    double transit_current = 0.0;    // ITF, in amperes: from about this current on; 0 means from the start
    double gain = 1e6;           // GAIN, in volts per volt; op-amps only, as are the output's limits:
    double low = -15.0;          // LOW, in volts
    double high = 15.0;          // HIGH, in volts
    // What a real op-amp falls short of. 0 means ideal. See Devices.
    double offset = 0.0;         // VOS, in volts, added to V(in+) - V(in-)
    double bandwidth = 0.0;      // GBW, in hertz: gain times bandwidth
    double slew = 0.0;           // SR, in volts per second; only with GBW
    double most_current = 0.0;   // IMAX, in amperes either way; belongs to the OutputStage, which has ROUT ohms
    // MOSFETs only. The threshold is negative for an ordinary PMOS, as in SPICE.
    double threshold = 0.0;           // VTO, in volts
    double transconductance = 2e-5;   // KP, in amperes per volt squared
    double modulation = 0.0;          // LAMBDA, per volt
    // Stored charge, none by default. A junction that conducts holds a charge of transit
    // time times its current, on top of that of its capacitance.
    double transit = 0.0;          // TT of a diode, TF of a transistor, in seconds
    double reverse_transit = 0.0;  // TR of a transistor, likewise, for its collector junction
    Depletion junction;            // of a diode, or a transistor's emitter junction
    Depletion collector_junction;  // transistors only
    double gate_source = 0.0;      // CGS of a MOSFET, in farads, whatever the voltage
    double gate_drain = 0.0;       // CGD, likewise
    bool operator==(const Model&) const = default;
};

// Sign convention, the same as SPICE, for every two-terminal part:
//   voltage = V(a) - V(b)
//   current is positive when it flows from a, THROUGH the part, to b.
// So a battery that powers a circuit has a negative current, and a current
// source "I1 0 out 1m" pushes 1 mA into node "out".
// A diode's a is its anode, so its current is positive when it conducts.
// A transistor has a = collector, b = base, c = emitter, and three currents,
// each positive INTO its terminal, so they add up to zero.
// This holds for NPN and PNP alike, so a conducting PNP has a negative collector current.
// A MOSFET likewise has a = drain, b = gate, c = source. Its gate only carries the current that
// charges it.
// Its body is joined to the source.
// An op-amp has a = non-inverting input (+), b = inverting input (-), c = output.
// The inputs carry no current. Its one current is positive INTO the output, and
// returns through ground: no supply pins are drawn.
// The output of a logic chip has a = the output, b = ground: a voltage, high or low, behind a small
// resistance. Its current is positive INTO the output too. The parser adds it: see Chip.
// An output stage is what lies between an op-amp's inner voltage and its output, if its current has a
// limit: a resistor at first, of "value" ohms, that never carries more than so many amperes. The parser adds it too.
// Controlled sources have a gain as their value and follow something elsewhere in the circuit without disturbing it:
//   VoltageByVoltage (E):  V(a) - V(b) = value (V(c) - V(d))     CurrentByVoltage (G):  i = value (V(c) - V(d))
//   VoltageByCurrent (H):  V(a) - V(b) = value i(control)        CurrentByCurrent (F):  i = value i(control)
// Others (B) follow a formula of any voltages, V(a) - V(b) = formula or i = formula. The parser turns a current in it into
// the voltage of a node of its own, by way of a VoltageByCurrent of 1 ohm.
// A pin is where the inside of a subcircuit meets the outside: a source of 0 V from a, outside, to b. So its
// current is positive INTO the subcircuit, as for a transistor. The parser adds it.
struct Part {
    PartKind kind = PartKind::Resistor;
    std::string name;
    NodeId a = ground;   // first node in the netlist ("+" for a voltage source)
    NodeId b = ground;   // second node ("-" for a voltage source)
    NodeId c = ground;   // transistors, op-amps and sources controlled by a voltage only
    NodeId d = ground;   // the last of these only
    std::size_t control = 0;  // sources controlled by a current: the voltage source that it flows through, as an index in Circuit::parts
    struct Between {
        NodeId plus, minus;
    };
    std::shared_ptr<const Formula> formula;  // sources that follow one only,
    std::vector<Between> follows;            // and the voltages it looks at: one for each of its inputs
    double value = 0.0;  // ohm, farad or henry, or the gain of a controlled source. Also of switches, logic outputs and output stages
    // Switches only: a switch is a resistor of "value" ohms that may change to another once, at this time in
    // a transient analysis. DC and AC take the starting position.
    std::optional<double> flips_at;  // seconds
    double flipped_value = 0.0;      // ohms
    Waveform waveform;   // sources, and the present voltage of a logic output
    // Sources only: size and phase of the sine used in AC analysis, which has
    // nothing to do with the waveform. The phase is in degrees.
    double ac_amplitude = 0.0;
    double ac_phase = 0.0;
    // Capacitor voltage V(a) - V(b), or inductor current from a to b.
    std::optional<double> initial;
    Model model;         // diodes, transistors and op-amps only
    int line = 0;        // netlist line, 1-based
};

inline bool is_mosfet(const Part& p) { return p.kind == PartKind::Nmos || p.kind == PartKind::Pmos; }
// Parts with three terminals and a current into each.
inline bool is_bipolar(const Part& p) { return p.kind == PartKind::Npn || p.kind == PartKind::Pnp; }
inline bool is_transistor(const Part& p) { return is_bipolar(p) || is_mosfet(p); }

// Sources that follow something else.
inline bool follows_voltage(const Part& p) { return p.kind == PartKind::VoltageByVoltage || p.kind == PartKind::CurrentByVoltage; }
inline bool follows_current(const Part& p) { return p.kind == PartKind::CurrentByCurrent || p.kind == PartKind::VoltageByCurrent; }
inline bool follows_formula(const Part& p) { return p.kind == PartKind::VoltageByFormula || p.kind == PartKind::CurrentByFormula; }
// By a gain.
inline bool is_controlled(const Part& p) { return follows_voltage(p) || follows_current(p); }

// The nodes a part is connected to: two, or three for a transistor or op-amp.
inline std::vector<NodeId> terminals(const Part& p) {
    if (is_transistor(p) || p.kind == PartKind::OpAmp) return {p.a, p.b, p.c};
    return {p.a, p.b};
}

// The nodes between which a part's current flows, positive from the first to the
// second. Not for transistors, which have three currents.
struct CurrentPath {
    NodeId from, to;
};
inline CurrentPath current_path(const Part& p) {
    if (p.kind == PartKind::OpAmp) return {p.c, ground};
    return {p.a, p.b};
}

// Two coils on one core. A changing current in either makes a voltage in the other:
//   v1 = L1 di1/dt + M di2/dt,   v2 = M di1/dt + L2 di2/dt,   M = k sqrt(L1 L2)
// with the signs of Part, so the dot of a transformer is at the first node of each coil.
struct Coupling {
    std::string name;
    std::size_t first, second;  // the inductors, as indices in Circuit::parts
    double mutual;              // M, in henries
    int line = 0;
};

// Two-input gates, an inverter, one whose input remembers (a Schmitt trigger), flip-flops and a 4-bit counter that
// act on the rising edge of their clock, and the 555 timer.
enum class ChipKind { Not, Schmitt, And, Or, Nand, Nor, Xor, DFlipFlop, JkFlipFlop, Counter, Timer };

// A logic chip. It has no equations of its own. It reads voltages as 0 or 1, and one delay after its answer
// changes it switches some parts, which the parser added to the circuit under names such as "U1.q". So
// between two moments of switching the circuit is an ordinary one. See logic.hpp.
struct Chip {
    // Reads 1 from the moment that V(plus) - V(minus) rises through "up", until it falls through "down".
    // Draws no current.
    struct Input {
        std::string pin;
        NodeId plus = ground, minus = ground;
        double up = 0.0, down = 0.0;  // volts
        bool operator==(const Input&) const = default;
    };
    // What an output is made of: a logic output of so many volts, or a switch of so many ohms.
    struct Drive {
        std::size_t part;  // index in Circuit::parts
        double when_high, when_low;
        bool operator==(const Drive&) const = default;
    };
    struct Output {
        std::string pin;
        std::vector<Drive> drives;
        bool operator==(const Output&) const = default;
    };
    std::string name;
    ChipKind kind = ChipKind::Not;
    double delay = 10e-9;   // seconds, from an input that crosses to the output that jumps
    double supply = 5.0;    // volts; for a timer 0, since that has supply pins
    std::vector<Input> inputs;
    std::vector<Output> outputs;
    std::vector<NodeId> pins;  // all of them
    int line = 0;
    bool operator==(const Chip&) const = default;
};

struct Circuit {
    std::vector<std::string> nodes{"0"};
    std::vector<Part> parts;
    std::vector<Coupling> couplings;
    std::vector<Chip> chips;
};

// The series resistance of a diode or coil D1, or the output resistance of an op-amp, is a part "D1.rs" behind a node of the same name. Names
// in a netlist cannot have a dot, so this tells what the user did not draw. It is left out of results. The parts
// inside a 555 timer are called "U1.top" and so on. A logic output "U1.q" is a pin that the user did draw.
inline bool is_internal(const std::string& name) { return name.find('.') != name.npos; }
// Nor are the parts and nodes of a subcircuit X1 shown, called "X1.R1" and so on, but the current into each of its
// pins is: "X1.in".
inline bool is_internal(const Part& p) { return is_internal(p.name) && p.kind != PartKind::LogicOutput && p.kind != PartKind::Pin; }

// .tran step stop [uic]
struct TranCommand {
    double step = 0.0;  // largest time step, in seconds
    double stop = 0.0;
    bool use_initial_conditions = false;
};

// .ac dec|oct|lin points start stop
struct AcCommand {
    enum class Spacing { Decade, Octave, Linear };
    Spacing spacing = Spacing::Decade;
    std::size_t points = 0;  // per decade, per octave, or in all
    double start = 0.0;      // hertz
    double stop = 0.0;
};

// What a sweep changes: the ohms, farads or henries of a part, or the steady value of a source, in
// volts or amperes. Or, with two resistors, the slider of a potentiometer that they form: the share
// of their total that the second one has, in percent.
struct SweepTarget {
    std::string name;  // as in the circuit, or "POT(first,second)"
    std::size_t part = 0;               // index in Circuit::parts
    std::optional<std::size_t> second;  // of a potentiometer
};

// .dc name start stop step: solve DC for one value after another.
struct DcCommand {
    SweepTarget target;
    double start = 0.0, stop = 0.0;
    double step = 0.0;  // negative if stop is below start
};

// .step name list value value ...: the whole analysis again for each value.
struct StepCommand {
    SweepTarget target;
    std::vector<double> values;
};

// .mc runs seed name=percent ...: the whole analysis again and again, with these parts anywhere within
// their tolerance.
struct ToleranceCommand {
    struct Loose {
        SweepTarget target;
        double share;  // 0.05 for 5%
    };
    std::size_t runs = 0;    // besides the one with every part exactly as given
    std::uint32_t seed = 0;  // the same seed gives the same parts
    std::vector<Loose> parts;
};

// .change time name=value: at this time in a transient analysis, a switch is clicked, a slider or knob
// is turned or a source is set to something else. Capacitors keep their voltage and coils their flux.
struct Change {
    double time = 0.0;   // seconds, above 0
    SweepTarget target;  // a resistor, potentiometer, switch or source
    double value = 0.0;  // ohms, or percent for a potentiometer
    // Of a switch. From then on it is in your hands: a flip time still ahead is forgotten.
    bool closed = false;
    Waveform waveform;   // of a source. Its time still counts from 0, not from the change
};

struct ParseResult {
    Circuit circuit;
    std::optional<TranCommand> tran;  // at most one of these three
    std::optional<AcCommand> ac;
    std::optional<DcCommand> dc;
    std::optional<double> four;       // hertz; only with tran
    std::optional<StepCommand> step;  // at most one of these two, with any analysis
    std::optional<ToleranceCommand> tolerance;
    std::vector<Change> changes;  // only with tran, and in order of time
    std::vector<Diagnostic> errors;  // every problem found, not just the first
    bool ok() const { return errors.empty(); }
};

// Netlist format, one part per line, ignoring upper/lower case:
//   Rname node node ohms
//   Cname node node farads [IC=volts]
//   Lname node node henries [IC=amperes] [RS=ohms]
//   Kname Lname Lname number                  (coupling, between 0 and 1)
//   Sname node node OPEN|CLOSED [AT=seconds] [RON=ohms] [ROFF=ohms]
//                                             (a switch, flipped at that time; 10 mohm and 1 Tohm by default)
//   Vname plus minus source
//   Iname from to source
//   Dname anode cathode model
//   Qname collector base emitter model
//   Mname drain gate source [body] model     (body must be the source's node)
//   Xname in+ in- out model
//   Uname pins model                         (a logic chip; its pins depend on the model: see below)
//   Ename plus minus node node gain          (a voltage that follows that between two nodes)
//   Gname from to node node siemens          (a current that does)
//   Fname from to Vname gain                 (a current that follows that through a voltage source)
//   Hname plus minus Vname ohms              (a voltage that does)
//   Bname plus minus V=formula               (a voltage that follows a formula of others: see formula.hpp)
//   Bname from to I=formula                  (a current that does)
//   Xname nodes subcircuit                   (one node for each of its pins)
// where source is one of
//   [DC] value
//   SIN(offset amplitude frequency)
//   PULSE(low high delay rise fall width period)
// with or without "AC amplitude [degrees]" after it. "AC ..." alone means 0 at DC,
// Models, which may come before or after the parts that use them, are
//   .model name D(IS=amperes N=number RS=ohms BV=volts IBV=amperes TT=seconds CJO=farads VJ=volts M=number FC=number)
//   .model name NPN(IS=amperes BF=number BR=number NF=number NR=number VAF=volts VAR=volts IKF=amperes IKR=amperes
//                   ISE=amperes NE=number ISC=amperes NC=number RB=ohms RC=ohms RE=ohms
//                   TF=seconds TR=seconds XTF=number VTF=volts ITF=amperes FC=number
//                   CJE=farads VJE=volts MJE=number CJC=farads VJC=volts MJC=number), or PNP
//   .model name NMOS(VTO=volts KP=amperes/volt^2 LAMBDA=1/volts CGS=farads CGD=farads), or PMOS
//   .model name OPAMP(GAIN=number LOW=volts HIGH=volts GBW=hertz SR=volts/second ROUT=ohms IMAX=amperes VOS=volts)
//   .model name NOT(VDD=volts ROUT=ohms TD=seconds)  Uname a q
//   and likewise SCHMITT                             Uname a q
//                AND, OR, NAND, NOR, XOR             Uname a b q
//                DFF                                 Uname d clk r q nq
//                JKFF                                Uname j k clk r q nq
//                COUNTER                             Uname clk r q0 q1 q2 q3
//   .model name TIMER(ROUT=ohms TD=seconds)          Uname gnd trig out reset ctrl thr dis vcc
// where r is a reset that acts at once when high. Inputs switch at half of VDD, and those of SCHMITT at two thirds
// going up and one third going down.
// Other model parameters are refused rather than ignored. To read a manufacturer's file, see import.hpp.
// A subcircuit is a circuit to be used as a part. It has parts, models and subcircuits of its own, whose names mean
// nothing outside. Only ground is the same node everywhere.
//   .subckt name pins
//   ...
//   .ends [name]
// "*" starts a comment line and ";" a comment at the end of a line. Ground is
// "0" or "gnd". ".tran step stop [uic]" asks for a transient analysis,
// ".ac dec|oct|lin points start stop" for a frequency sweep, ".op" is
// accepted, ".dc name start stop step" solves DC for a row of values,
// ".step name list value value ..." repeats any analysis for each value, and
// ".mc runs seed name=percent ..." for parts within a tolerance: see sweep.hpp. ".change time name=value" changes
// a part during a transient analysis: value is OPEN or CLOSED for a switch, a source as above for a source,
// a percentage for POT(resistor,resistor). ".four frequency" asks for the harmonics of every wave of a transient
// analysis: see fourier.hpp. SPICE wants the names of the waves as well. .mc and .change are ours, and ".end" ends the netlist. CGS and CGD are ours: SPICE has CGSO and CGDO, per metre of
// channel width.  Unlike SPICE, the first line is NOT a
// title: it is read like any other. Pulse edges must take some time. SPICE writes a
// switch differently, with nodes that control it, and its coils have no RS. It has no
// OPAMP model; there, X calls a subcircuit, which can be written to do the same.
ParseResult parse_netlist(std::string_view text);

}  // namespace komvos
