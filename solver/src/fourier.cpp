#include "komvos/fourier.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>

namespace komvos {
namespace {

// The value of a wave of straight lines at a time between its points.
double value_between(const std::vector<double>& times, const std::vector<double>& values, double time) {
    const auto after = std::upper_bound(times.begin(), times.end(), time);
    const auto i = std::clamp<std::ptrdiff_t>(after - times.begin(), 1, static_cast<std::ptrdiff_t>(times.size()) - 1);
    const auto j = static_cast<std::size_t>(i);
    const double length = times[j] - times[j - 1];
    return length > 0.0 ? values[j - 1] + (time - times[j - 1]) / length * (values[j] - values[j - 1]) : values[j];
}

// sin(u) - u cos(u), which loses its digits for small u when worked out as written.
double sine_less_line(double u) {
    if (std::abs(u) > 0.1) return std::sin(u) - u * std::cos(u);
    const double s = u * u;
    return u * s * (1.0 / 3.0 - s * (1.0 / 30.0 - s * (1.0 / 840.0 - s / 45360.0)));
}

double size_of(const std::vector<Complex>& c, std::size_t from) {
    double sum = 0.0;
    for (std::size_t k = from; k < c.size(); ++k) sum += std::norm(c[k]);
    return std::sqrt(sum);
}

std::vector<Complex> difference(const std::vector<Complex>& p, const std::vector<Complex>& q) {
    std::vector<Complex> out;
    for (std::size_t k = 0; k < p.size(); ++k) out.push_back(p[k] - q[k]);
    return out;
}

// The equations themselves are only solved to about this share, so never claim to know a distortion better.
constexpr double least_error = 1e-7;

// What is compared with nothing is noise. unit: the largest voltage, or the largest current, of the circuit.
Spectrum judge(std::vector<Complex> fine, const std::vector<Complex>& coarse, const std::vector<Complex>& before, double unit) {
    Spectrum s;
    for (const Complex& c : difference(fine, coarse)) s.errors.push_back(std::abs(c));
    const std::vector<Complex> changed = difference(fine, before);
    double largest = 0.0;
    for (std::size_t k = 1; k < fine.size(); ++k) largest = std::max(largest, std::abs(fine[k]));
    const double first = std::abs(fine[1]), dust = 1e-9 * unit;
    const double scale = std::max({largest, 1e-6 * unit, std::numeric_limits<double>::min()});
    s.change = size_of(changed, 0) / scale;
    s.error_share = *std::max_element(s.errors.begin(), s.errors.end()) / scale;
    if (first <= std::max({dust, 10.0 * s.errors[1], 1e-6 * largest})) {
        s.distortion = s.distortion_error = std::numeric_limits<double>::quiet_NaN();
    } else {
        s.distortion = size_of(fine, 2) / first;
        s.distortion_error = std::max(least_error, std::hypot(size_of(difference(fine, coarse), 2), size_of(changed, 2)) / first);
    }
    s.harmonics = std::move(fine);
    return s;
}

// Halving stops once no harmonic moved by more than this share of the largest one of its wave, or at this many steps per period.
constexpr double good_enough = 1e-4, most_steps = 16000.0;

double largest_error(const FourierResult& r) {
    double worst = 0.0;
    for (const auto* all : {&r.voltages, &r.currents})
        for (const Spectrum& s : *all) worst = std::max(worst, s.error_share);
    return worst;
}

double largest_change(const FourierResult& r) {
    double worst = 0.0;
    for (const auto* all : {&r.voltages, &r.currents})
        for (const Spectrum& s : *all) worst = std::max(worst, s.change);
    return worst;
}

double largest_of(const std::vector<std::vector<double>>& signals) {
    double largest = 0.0;
    for (const auto& s : signals)
        for (double v : s) largest = std::max(largest, std::abs(v));
    return largest;
}

}  // namespace

// Over a piece from a to b, with middle m and u = w (b - a) / 2, the line v(m) + s (t - m) gives
//   integral of v e^(-j w t) = e^(-j w m) ( v(m) (b - a) sin(u) / u - 2 j s (sin(u) - u cos(u)) / w^2 )
std::vector<Complex> harmonics_of(const std::vector<double>& times, const std::vector<double>& values, double from, double frequency, std::size_t count) {
    std::vector<Complex> out(count + 1);
    if (times.size() < 2) return out;
    const double period = 1.0 / frequency, to = from + period;
    std::vector<double> t{from}, v{value_between(times, values, from)};
    for (std::size_t i = 0; i < times.size(); ++i)
        if (times[i] > from && times[i] < to) {
            t.push_back(times[i]);
            v.push_back(values[i]);
        }
    t.push_back(to);
    v.push_back(value_between(times, values, to));
    for (std::size_t i = 1; i < t.size(); ++i) {
        const double length = t[i] - t[i - 1];
        if (!(length > 0.0)) continue;
        // Counted from the start of the period, so that a late one loses no digits.
        const double middle = t[i - 1] - from + length / 2.0, mean = v[i - 1] / 2.0 + v[i] / 2.0, slope = (v[i] - v[i - 1]) / length;
        out[0] += mean * length / period;
        for (std::size_t k = 1; k <= count; ++k) {
            const double w = 2.0 * std::numbers::pi * static_cast<double>(k) * frequency, u = w * length / 2.0;
            const double even = mean * length * (u > 1e-8 ? std::sin(u) / u : 1.0), odd = -2.0 * slope * sine_less_line(u) / w / w;
            out[k] += 2.0 / period * Complex(even, odd) * std::polar(1.0, -w * middle);
        }
    }
    // Phases count from time zero.
    const double turns = from * frequency;
    for (std::size_t k = 1; k <= count; ++k) out[k] *= std::polar(1.0, -2.0 * std::numbers::pi * std::remainder(static_cast<double>(k) * turns, 1.0));
    return out;
}

namespace {

FourierResult solve_until(const Circuit& circuit, const TransientSettings& transient, const FourierSettings& settings) {
    FourierResult out;
    out.frequency = settings.frequency;
    const auto fail = [&](Code code, const std::string& message) {
        out.diagnostics.push_back({Severity::Error, code, message, 0, {}, {}});
        return out;
    };
    if (!(settings.frequency > 0.0) || !std::isfinite(settings.frequency) || settings.harmonics < 2) return fail(Code::InvalidValue, "the frequency must be greater than zero");
    const double period = 1.0 / settings.frequency, stop = transient.stop;
    if (!(stop * settings.frequency >= 2.0 * (1.0 - 1e-9))) return fail(Code::InvalidTime, "the harmonics need at least two periods of the wave; choose a longer stop time");
    out.to = stop;
    out.from = std::max(0.0, stop - period);
    const double before = std::max(0.0, stop - 2.0 * period);

    // Short steps well before the two periods that count: a tuned circuit remembers the small errors of longer ones,
    // and has to forget them first. Every further run has steps half as long, which leaves about a
    // quarter of the error, so what changes is a cautious measure of the error that remains.
    const auto run = [&](double steps, double tolerance) {
        TransientSettings own = transient;
        own.fine = FinePart{std::min(before, std::max(stop / 2.0, stop - 50.0 * period)), period / steps, tolerance};
        return solve_transient(circuit, own);
    };
    const auto at = [&](const TransientResult& r, const std::vector<std::vector<double>>& signals, double from) {
        std::vector<std::vector<Complex>> all;
        for (const auto& s : signals) all.push_back(harmonics_of(r.times, s, from, settings.frequency, settings.harmonics));
        return all;
    };
    struct Run {
        std::vector<std::vector<Complex>> voltages, currents;
    };
    TransientResult result = run(1000.0, 0.1);
    Run coarse;
    double tolerance = 0.0125;
    for (double steps = 2000.0; result.status != Status::Failed; steps *= 2.0, tolerance /= 8.0) {
        coarse = {at(result, result.voltages, out.from), at(result, result.currents, out.from)};
        const std::size_t points = result.times.size();
        // The first two runs are always made. A finer one than that is worth having only if it can be had.
        if (steps > 2000.0 && points > transient.max_points / 3) break;
        TransientResult finer = run(steps, tolerance);
        if (finer.status == Status::Failed && steps > 2000.0) break;
        result = std::move(finer);
        if (result.status == Status::Failed) break;
        const auto spectra = [&](const std::vector<std::vector<double>>& signals, const std::vector<std::vector<Complex>>& worse) {
            std::vector<Spectrum> all;
            const double unit = largest_of(signals);
            auto last = at(result, signals, out.from);
            const auto earlier = at(result, signals, before);
            for (std::size_t i = 0; i < signals.size(); ++i) all.push_back(judge(std::move(last[i]), worse[i], earlier[i], unit));
            return all;
        };
        out.voltages = spectra(result.voltages, coarse.voltages);
        out.currents = spectra(result.currents, coarse.currents);
        // Finer steps do not help a wave that has not settled.
        const bool settled = largest_change(out) <= settings.settled;
        if (!settled || steps >= most_steps || largest_error(out) <= good_enough) break;
    }
    out.diagnostics = result.diagnostics;
    out.status = result.status;
    if (result.status == Status::Failed) return out;
    out.points = result.times.size();
    out.nodes = result.nodes;
    out.parts = result.parts;

    std::string worst;
    double change = settings.settled;
    const auto note = [&](const std::vector<Spectrum>& all, const std::vector<std::string>& names, const char* open) {
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].change > change) change = all[i].change, worst = open + names[i] + ")";
    };
    note(out.voltages, out.nodes, "V(");
    note(out.currents, out.parts, "I(");
    if (!worst.empty()) {
        char text[32];
        std::snprintf(text, sizeof text, "%.2g", 100.0 * std::min(change, 9.99));
        out.status = Status::Warning;
        out.diagnostics.insert(out.diagnostics.begin(), {Severity::Warning, Code::NotSettled,
                                "the last two periods are not alike: " + worst + " still changes by " + text +
                                    "%. Choose a longer stop time, or check the frequency", 0, {}, {}});
    }
    return out;
}

}  // namespace

FourierResult solve_fourier(const Circuit& circuit, const TransientSettings& transient, const FourierSettings& settings) {
    if (transient.stop != 0.0 || !(settings.frequency > 0.0)) return solve_until(circuit, transient, settings);
    TransientSettings own = transient;
    own.stop = std::max(suggest_stop_time(circuit), 5.0 / settings.frequency);
    FourierResult best = solve_until(circuit, own, settings);
    const auto unsettled = [](const FourierResult& r) { return !r.diagnostics.empty() && r.diagnostics.front().code == Code::NotSettled; };
    for (int longer = 0; longer < 3 && unsettled(best); ++longer) {
        own.stop *= 4.0;
        FourierResult next = solve_until(circuit, own, settings);
        if (next.status == Status::Failed) break;
        best = std::move(next);
    }
    return best;
}

std::optional<FourierSettings> fourier_settings(const ParseResult& parsed) {
    if (!parsed.four) return std::nullopt;
    FourierSettings settings;
    settings.frequency = *parsed.four;
    return settings;
}

}  // namespace komvos
