#pragma once
#include <optional>
#include <variant>

namespace komvos {

// Source waveforms, as functions of time in seconds. Values are in volts or
// amperes, depending on the source.

struct Dc {
    double value = 0.0;
    bool operator==(const Dc&) const = default;
};

// offset + amplitude * sin(2 pi frequency t)
struct Sine {
    double offset = 0.0;
    double amplitude = 0.0;
    double frequency = 0.0;  // hertz
    bool operator==(const Sine&) const = default;
};

// Stays at "low" for the delay, then repeats every period: a straight rise to
// "high", which is held for the width, then a straight fall back.
struct Pulse {
    double low = 0.0;
    double high = 0.0;
    double delay = 0.0;
    double rise = 0.0;
    double fall = 0.0;
    double width = 0.0;
    double period = 0.0;
    bool operator==(const Pulse&) const = default;
};

using Waveform = std::variant<Dc, Sine, Pulse>;

double value_at(const Waveform& waveform, double time);

// The first sharp corner more than "gap" after the given time, if there is
// one. A time step must end there: a corner inside a step would be missed.
std::optional<double> next_corner(const Waveform& waveform, double time, double gap);

}  // namespace komvos
