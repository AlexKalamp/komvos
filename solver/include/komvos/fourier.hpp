#pragma once
// Which sines a wave that repeats is made of, and how much it is distorted.
#include <cstddef>
#include <string>
#include <vector>

#include "komvos/sparse.hpp"
#include "komvos/transient.hpp"

namespace komvos {

// A wave that repeats f times a second is a sum of harmonics:
//   v(t) = Re( c[0] + c[1] e^(j w t) + c[2] e^(2 j w t) + ... ),   w = 2 pi f
// so |c[k]| is the amplitude at k f, from the middle to the peak, and c[0] the average. Phases count from
// time zero, and a cosine has phase zero.
struct Spectrum {
    std::vector<Complex> harmonics;  // c[0] to c[FourierSettings::harmonics]
    // How far each may be off: how much it changed when everything was solved again with steps half as long.
    std::vector<double> errors;
    double error_share = 0.0;  // the largest of them, as a share of the largest harmonic
    // Total harmonic distortion: the harmonics from the second on, added as powers, relative to the first.
    //   sqrt(|c[2]|^2 + |c[3]|^2 + ...) / |c[1]|
    // NaN if there is nothing at the basic frequency to compare with.
    double distortion = 0.0;
    // How far that may be off, from the solver's own error and from what still changes between periods. A
    // distortion below this only says that the real one is no larger.
    double distortion_error = 0.0;
    // How much the last period differs from the one before, as a share of the largest harmonic.
    double change = 0.0;
};

struct FourierSettings {
    double frequency = 0.0;       // hertz
    std::size_t harmonics = 20;
    // More change than this from one period to the next, and the wave has not settled.
    double settled = 1e-3;
};

// Of the last whole period before the stop time.
struct FourierResult {
    Status status = Status::Failed;
    std::vector<Diagnostic> diagnostics;
    double frequency = 0.0;         // hertz
    double from = 0.0, to = 0.0;    // seconds
    std::vector<std::string> nodes;  // as in TransientResult
    std::vector<Spectrum> voltages;
    std::vector<std::string> parts;
    std::vector<Spectrum> currents;
    // Of the most accurate of the runs behind it.
    std::size_t points = 0;
};

// Runs the transient analysis twice or more, with short steps over its second half, or the last 50 periods if that is
// less. Each run has steps half as long as the one before, until the harmonics hold still.
// A stop time of 0 lets the solver choose: it makes the run longer while the wave still changes from period to period.
FourierResult solve_fourier(const Circuit& circuit, const TransientSettings& transient, const FourierSettings& settings);

// From the netlist's .four line, if it has one.
std::optional<FourierSettings> fourier_settings(const ParseResult& parsed);

// The harmonics of a wave of straight lines between points, over one period from a given time. Exact.
std::vector<Complex> harmonics_of(const std::vector<double>& times, const std::vector<double>& values, double from, double frequency, std::size_t count);

}  // namespace komvos
