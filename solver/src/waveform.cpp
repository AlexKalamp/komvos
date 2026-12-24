#include "komvos/waveform.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace komvos {
namespace {

double value(const Dc& w, double) { return w.value; }

double value(const Sine& w, double t) {
    return w.offset + w.amplitude * std::sin(2.0 * std::numbers::pi * w.frequency * t);
}

double value(const Pulse& w, double t) {
    if (t <= w.delay) return w.low;
    double phase = std::fmod(t - w.delay, w.period);
    if (phase < w.rise) return w.low + (w.high - w.low) * phase / w.rise;
    phase -= w.rise;
    if (phase <= w.width) return w.high;
    phase -= w.width;
    if (phase < w.fall) return w.high + (w.low - w.high) * phase / w.fall;
    return w.low;
}

}  // namespace

double value_at(const Waveform& waveform, double time) {
    return std::visit([time](const auto& w) { return value(w, time); }, waveform);
}

std::optional<double> next_corner(const Waveform& waveform, double time, double gap) {
    const auto* w = std::get_if<Pulse>(&waveform);
    if (!w) return std::nullopt;
    // Start one period early in case rounding put us just past a boundary.
    const double period = std::max(0.0, std::floor((time - w->delay) / w->period) - 1.0);
    for (double k = period;; ++k) {
        const double start = w->delay + k * w->period;
        for (double offset : {0.0, w->rise, w->rise + w->width, w->rise + w->width + w->fall})
            if (start + offset > time + gap) return start + offset;
    }
}

}  // namespace komvos
