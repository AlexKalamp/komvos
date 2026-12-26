#pragma once
// "Show the maths": the equations behind an answer, taken apart for people.

#include <string>
#include <vector>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/transient.hpp"

namespace komvos {

// One round of Newton's method.
struct Iteration {
    std::vector<double> volts;   // every node except ground
    double change = 0.0;         // largest change of a node voltage since the last round; infinite in the first
    double current_error = 0.0;  // largest gap between a junction's straight line and its curve, in amperes
    bool limited = false;        // a junction voltage was held back before the next round
    Help help = Help::None;      // solving an easier circuit on the way
};

// The system A x = b. Equation i belongs to unknown i:
//   a node: the currents leaving it, together, are zero
//   a part (voltage source, inductor, sometimes a capacitor): what it demands of
//   the voltage across it
struct Equations {
    struct Unknown {
        std::string name;
        bool voltage;  // of a node; otherwise the current of a part
    };
    // What one part adds to one place. Column unknowns.size() is b.
    struct Entry {
        std::string part;
        std::size_t row, column;
        Complex value;  // real except for AC
    };
    Status status = Status::Failed;  // Failed: everything but diagnostics is empty
    std::vector<Diagnostic> diagnostics;
    std::vector<Unknown> unknowns;
    std::vector<Entry> entries;
    std::vector<Complex> solution;      // one per unknown
    std::vector<Iteration> iterations;  // empty for a linear circuit
    // Transient only: the step that ends at time, starting "step" earlier.
    double time = 0.0;
    double step = 0.0;
    Method method = Method::BackwardEuler;
};

Equations explain_dc(const Circuit& circuit, const DcSettings& settings = {});
// The point of a DC sweep nearest to the value, reached through the points before it. So the iterations
// start from the last answer, and a circuit with a memory is in the same state as in the sweep.
Equations explain_dc_sweep(const Circuit& circuit, const DcCommand& sweep, double value, const DcSettings& settings = {});
Equations explain_ac(const Circuit& circuit, double frequency, const DcSettings& settings = {});
// The first step that ends at the given time or later, found by running again.
Equations explain_transient(const Circuit& circuit, const TransientSettings& settings, double time);

}  // namespace komvos
