#pragma once
// A transient analysis without an end, whose parts can be changed while it runs.
//
// It is the same simulation as solve_transient, step for step, handed out in pieces. Two things differ:
//   - It keeps no results. Each call to advance returns the new points only.
//   - Accuracy is judged against the largest voltages and currents of the last one to two spans instead of the
//     whole run, or a large signal long ago would excuse errors in a small one now.
#include <cstddef>
#include <memory>

#include "komvos/transient.hpp"

namespace komvos {

class LiveRun {
public:
    // settings.stop is the span: the time that a screen shows at once. It sets how finely time is divided, not
    // where the run ends. settings.changes and settings.fixed are ignored.
    LiveRun(const Circuit& circuit, const TransientSettings& settings);
    ~LiveRun();
    LiveRun(LiveRun&&) noexcept;
    LiveRun& operator=(LiveRun&&) noexcept;

    // Goes on until this time, in seconds from the start, or for this many tries at a step. The last
    // step may end a little later. After a failure the run is over, and every call returns that failure.
    TransientResult advance(double until, std::size_t tries);

    // Goes on with this circuit from now on. It may differ from the last one in the ohms of its resistors, its
    // switches and the waveforms of its sources. Returns false, and changes nothing, if more is different.
    // A switch that has flipped by itself stays as it is unless its own line changed.
    bool change(const Circuit& circuit);

    void set_span(double seconds);

    double time() const;  // of the last point, in seconds
    bool failed() const;

private:
    struct Inside;
    std::unique_ptr<Inside> inside_;
};

}  // namespace komvos
