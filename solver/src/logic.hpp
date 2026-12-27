#pragma once
// The chips of a circuit at work. Private to the solver.
//
// The equations know nothing of logic. This reads the voltages they give, remembers what each chip has
// stored, and decides when which output switches. An output switches by changing its parts in the circuit:
// a voltage from low to high, or a switch from open to closed.

#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/netlist.hpp"

namespace komvos {

class Logic {
public:
    explicit Logic(const Circuit& circuit);
    bool empty() const { return chips_.empty(); }

    // Everything that decides what happens next, apart from changes on their way.
    struct State {
        std::vector<std::vector<char>> inputs, outputs;  // [chip][pin]
        // What each chip has stored: Q of a flip-flop, the count of a counter, the output of a timer.
        std::vector<unsigned> stored;
        bool operator==(const State&) const = default;
    };
    const State& state() const { return state_; }
    void set(State state, Circuit& circuit);

    // Finds a state in which nothing wants to change. solve gives the node voltages for the outputs as they are
    // in the circuit, or nothing if it fails. Clocks do not tick meanwhile.
    enum class Rest {
        Found,
        // Two ways to begin led to two states, as in a latch without an input. Not after set(), which says where
        // to begin.
        Several,
        // Round and round, as in a ring of three inverters. As few chips as possible still want to change.
        None,
        Failed,  // solve did
    };
    Rest settle(Circuit& circuit, const std::function<std::optional<std::vector<double>>()>& solve);
    // Only after None: the chips that keep switching.
    std::vector<std::string> restless() const;

    // The highest voltage that a logic output can have.
    double supply(const Part& output) const;

    // The rest is for a transient. begin: starts from the state, with these voltages at this time.
    void begin(double time, const std::vector<double>& volts);
    // The first moment between the last observed time and this one when an input is seen to cross, taking
    // voltages to change evenly. Nothing if none does.
    struct Crossing {
        double time;
        double delay;  // the shortest of the chips concerned
    };
    std::optional<Crossing> crossing(double time, const std::vector<double>& volts) const;
    // Goes on to this time: notes which inputs crossed, and plans what follows from that. If an input goes back before the
    // delay is over, its chip never answers.
    void observe(double time, const std::vector<double>& volts);
    // When the next planned change is due, or infinity.
    double next_change() const;
    // Makes the changes due at this time or before. Returns whether there were any.
    bool make_changes(double until, Circuit& circuit);

    // Every pin at the start, and when it changed since. take_traces starts new ones.
    const std::vector<LogicTrace>& traces() const { return traces_; }
    void restart_traces();

private:
    struct Planned {
        double time = std::numeric_limits<double>::infinity();
        bool high = false;
    };
    double difference(const Chip::Input& input, const std::vector<double>& volts) const { return volts[input.plus] - volts[input.minus]; }
    // Reads an input, given what it was. A tiny dead zone keeps rounding from toggling an input that rests exactly
    // on its threshold.
    bool read(std::size_t chip, std::size_t pin, bool was, const std::vector<double>& volts) const;
    double dead_zone(const Chip::Input& input, const std::vector<double>& volts) const;
    // When the input got to this voltage, between the last observed time and this one.
    double reached(std::size_t chip, std::size_t pin, double level, double time, const std::vector<double>& volts) const;
    // What reset pins and comparators do to the store, whatever the clock does.
    void update_store(std::size_t chip);
    std::vector<char> wanted(std::size_t chip) const;
    void drive(std::size_t chip, Circuit& circuit) const;
    void plan(std::size_t chip, double time);
    Rest settle_from(bool high, Circuit& circuit, const std::function<std::optional<std::vector<double>>()>& solve);

    std::vector<Chip> chips_;
    State state_;
    std::vector<std::vector<Planned>> planned_;       // [chip][output]
    std::vector<std::vector<double>> last_;           // [chip][input]: the voltage when last observed
    double last_time_ = 0.0;
    std::vector<std::string> restless_;
    bool given_ = false;  // the state was set
    std::vector<LogicTrace> traces_;  // chip after chip, inputs first
    std::vector<std::size_t> first_trace_;            // of each chip
};

// The error for a circuit whose logic never comes to rest.
Diagnostic no_steady_state(const std::vector<std::string>& chips);

}  // namespace komvos
