#include "komvos/transient.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <utility>

#include "komvos/lu.hpp"
#include "komvos/topology.hpp"
#include "mna.hpp"

namespace komvos {
namespace {

// Each capacitor and inductor remembers one number, its state: the voltage of
// a capacitor or the current of an inductor. Both obey the same rule,
//   capacitor:  dv/dt = i / C        inductor:  di/dt = v / L
// so one description serves for both.
struct Memory {
    std::size_t part;     // index in Circuit::parts
    double value;         // farads or henries
    bool capacitor;
    double state = 0.0;   // volts or amperes
    double rate = 0.0;    // change per second
};

struct Point {
    double time;
    std::vector<double> states, rates;
};

struct Failure {
    Code code;
    std::string message;
};

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1e", value);
    return text;
}

bool is_source(const Part& p) { return p.kind == PartKind::VoltageSource || p.kind == PartKind::CurrentSource; }

double largest_value(const Waveform& waveform) {
    if (const auto* w = std::get_if<Sine>(&waveform)) return std::abs(w->offset) + std::abs(w->amplitude);
    if (const auto* w = std::get_if<Pulse>(&waveform)) return std::max(std::abs(w->low), std::abs(w->high));
    return std::abs(std::get<Dc>(waveform).value);
}

// Second divided difference: half the second derivative.
double second_difference(double t0, double y0, double t1, double y1, double t2, double y2) {
    return ((y2 - y1) / (t2 - t1) - (y1 - y0) / (t1 - t0)) / (t2 - t0);
}

class Simulation {
public:
    Simulation(const Circuit& circuit, const TransientSettings& settings)
        : circuit_(circuit), settings_(settings), mna_(circuit), terms_(mna_.dc_terms()), guess_(mna_.size(), 0.0) {
        for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
            const Part& p = circuit.parts[k];
            if (p.kind == PartKind::Capacitor || p.kind == PartKind::Inductor)
                memories_.push_back({k, p.value, p.kind == PartKind::Capacitor, p.initial.value_or(0.0)});
        }
        // Known before the first step, and needed there: a sine starts at zero.
        for (const Part& p : circuit.parts) {
            double& expected = p.kind == PartKind::VoltageSource || p.kind == PartKind::Capacitor ? expected_voltage_ : expected_current_;
            if (is_source(p)) expected = std::max(expected, largest_value(p.waveform));
            else expected = std::max(expected, std::abs(p.initial.value_or(0.0)));
        }
        result_.nodes.assign(circuit.nodes.begin() + 1, circuit.nodes.end());
        for (const Part& p : circuit.parts) {
            result_.parts.push_back(p.name);
            result_.kinds.push_back(p.kind);
        }
        result_.voltages.resize(result_.nodes.size());
        result_.currents.resize(result_.parts.size());
    }

    TransientResult run() {
        const double stop = settings_.stop;
        if (!std::isfinite(stop) || stop <= 0.0 || !(settings_.max_step >= 0.0))
            return fail({Code::InvalidTime, "the stop time must be greater than zero"});
        if (mna_.size() > settings_.checks.max_unknowns)
            return fail({Code::TooLarge, "the circuit has " + std::to_string(mna_.size()) + " unknowns; the limit is " +
                                             std::to_string(settings_.checks.max_unknowns)});
        if (auto problems = check_topology(circuit_, Analysis::Transient); !problems.empty()) {
            result_.diagnostics = std::move(problems);
            return fail({});
        }
        if (settings_.start == Start::SteadyState) {
            DcResult dc = solve_dc(circuit_, settings_.checks);
            if (dc.status == Status::Failed) {
                result_.diagnostics = std::move(dc.diagnostics);
                return fail({});
            }
            start_from(dc);
        } else if (auto failure = start_from_initial_conditions()) {
            return fail(*failure);
        }
        if (auto failure = settings_.fixed ? run_fixed() : run_adaptive()) return fail(*failure);

        if (auto failure = judge_rounding()) return fail(*failure);
        result_.status = Status::Solved;
        if (result_.estimated_error > settings_.checks.warn_error) {
            result_.status = Status::Warning;
            result_.diagnostics.push_back({Severity::Warning, Code::Sensitive,
                                           "numerically sensitive circuit: estimated relative rounding error " +
                                               number(result_.estimated_error), 0, {}, {}});
        }
        return std::move(result_);
    }

private:
    using MaybeFailure = std::optional<Failure>;

    // With an empty message, the diagnostics are already in place.
    TransientResult fail(const Failure& failure) {
        TransientResult out;
        out.diagnostics = std::move(result_.diagnostics);
        if (!failure.message.empty()) out.diagnostics.push_back({Severity::Error, failure.code, failure.message, 0, {}, {}});
        return out;
    }

    // Solves for the time t + h, given the states at t. Over the step each
    // capacitor and inductor becomes a straight-line part:
    //   backward Euler:  state' = state + h * rate'
    //   trapezoidal:     state' = state + h * (rate + rate') / 2
    // where ' marks the new time. trial: the solution itself will be thrown away.
    MaybeFailure solve_step(double time, double h, Method method, bool trial = false) {
        const bool trapezoidal = method == Method::Trapezoidal;
        for (const Memory& m : memories_) {
            const double slope = (trapezoidal ? 2.0 : 1.0) * m.value / h;
            terms_.slope[m.part] = slope;
            terms_.start[m.part] = m.state;
            terms_.offset[m.part] = trapezoidal ? -m.value * m.rate : 0.0;
        }
        for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
            if (is_source(circuit_.parts[k])) terms_.offset[k] = value_at(circuit_.parts[k].waveform, time);

        // The matrix depends only on the step size and method, so reuse it.
        const bool refactor = !lu_ || h != factored_step_ || method != factored_method_;
        if (refactor) {
            matrix_ = mna_.matrix(terms_.slope);
            lu_ = Lu::factor(matrix_);
            factored_step_ = h;
            factored_method_ = method;
            rounding_known_ = false;
            if (!lu_) return Failure{Code::SingularMatrix, "the equations are singular to working precision at " + at(time)};
        }
        const Mna::RightSide b = mna_.right_side(guess_, terms_);
        const std::vector<double> change = lu_->solve(b.values);
        if (!std::all_of(change.begin(), change.end(), [](double v) { return std::isfinite(v); }))
            return Failure{Code::Inaccurate, "the solution overflowed at " + at(time)};
        solution_ = mna_.unpack(guess_, change, terms_);
        largest_voltage_ = std::max(largest_voltage_, largest_magnitude(solution_.volts));
        largest_current_ = std::max(largest_current_, largest_magnitude(solution_.amperes));
        const Mna::Checks checks = mna_.check(matrix_, b, change, solution_, terms_, settings_.checks.equation_tolerance,
                                              std::max(largest_voltage_, expected_voltage_),
                                              std::max(largest_current_, expected_current_));
        if (!checks.passed)
            return Failure{Code::Inaccurate, "the solution does not satisfy the circuit equations closely enough at " + at(time)};
        if (!trial) result_.kcl_error = std::max(result_.kcl_error, checks.kcl_error);
        // One estimate per matrix: it depends mostly on the matrix.
        if (!trial && !rounding_known_) {
            const Mna::Rounding rounding = mna_.rounding(*lu_, checks.equation_bound, solution_);
            // Written so that a NaN is kept, and fails later.
            if (!(rounding.volts <= result_.voltage_error)) result_.voltage_error = rounding.volts;
            if (!(rounding.amperes <= result_.current_error)) result_.current_error = rounding.amperes;
            rounding_known_ = true;
        }

        next_.time = time;
        next_.states.clear();
        next_.rates.clear();
        for (const Memory& m : memories_) {
            const Part& p = circuit_.parts[m.part];
            const double volts = solution_.volts[p.a] - solution_.volts[p.b];
            const double amperes = solution_.amperes[m.part];
            next_.states.push_back(m.capacitor ? volts : amperes);
            next_.rates.push_back((m.capacitor ? amperes : volts) / m.value);
        }
        return std::nullopt;
    }

    // Compares the rounding with the largest voltage and current of the run.
    // That has to wait until the end: early on, both can still be tiny.
    MaybeFailure judge_rounding() {
        double volts = largest_voltage_, amperes = largest_current_;
        // If every current is smaller than its own rounding error, then none
        // flows, or it is lost in the rounding. Compare with the current that the
        // largest voltage would drive through the largest resistor, which is the
        // smallest that could matter. Likewise for voltages.
        double least = INFINITY, most = 0.0;
        for (const Part& p : circuit_.parts)
            if (p.kind == PartKind::Resistor) {
                least = std::min(least, p.value);
                most = std::max(most, p.value);
            }
        if (most == 0.0) least = most = 1e6;  // no resistors: a cautious guess
        if (amperes <= result_.current_error) amperes = volts / most;
        else if (volts <= result_.voltage_error) volts = amperes * least;
        const auto share = [](double error, double size) { return error == 0.0 ? 0.0 : error / size; };
        const double v = share(result_.voltage_error, volts), i = share(result_.current_error, amperes);
        result_.estimated_error = v > i ? v : i;
        if (v <= settings_.checks.fail_error && i <= settings_.checks.fail_error) return std::nullopt;
        return Failure{Code::Inaccurate, "estimated rounding error " + number(result_.estimated_error) +
                                             " is too large; the part values are too far apart for a reliable answer"};
    }

    static std::string at(double time) { return "t = " + number(time) + " s"; }

    // Makes the last solution the new starting point.
    MaybeFailure accept(double time) {
        guess_ = mna_.next_guess(solution_);
        for (std::size_t i = 0; i < memories_.size(); ++i) {
            memories_[i].state = next_.states[i];
            memories_[i].rate = next_.rates[i];
        }
        next_.time = time;
        history_.push_back(next_);
        if (history_.size() > 3) history_.erase(history_.begin());
        return record(time);
    }

    MaybeFailure record(double time) {
        const std::size_t signals = result_.voltages.size() + result_.currents.size();
        if (result_.times.size() >= settings_.max_points ||
            (result_.times.size() + 1) * signals > settings_.max_values)
            return Failure{Code::TooManySteps, "this needs more than " + std::to_string(result_.times.size()) +
                                                   " time steps, reached at " + at(time) + "; choose a shorter stop time"};
        result_.times.push_back(time);
        for (std::size_t n = 0; n < result_.voltages.size(); ++n) result_.voltages[n].push_back(solution_.volts[n + 1]);
        for (std::size_t k = 0; k < result_.currents.size(); ++k) result_.currents[k].push_back(solution_.amperes[k]);
        return std::nullopt;
    }

    void start_from(const DcResult& dc) {
        solution_.volts = {0.0};
        for (const auto& v : dc.voltages) solution_.volts.push_back(v.volts);
        solution_.amperes.clear();
        for (const auto& c : dc.currents) solution_.amperes.push_back(c.amperes);
        largest_voltage_ = largest_magnitude(solution_.volts);
        largest_current_ = largest_magnitude(solution_.amperes);
        result_.kcl_error = dc.kcl_error;
        result_.voltage_error = dc.estimated_error * largest_voltage_;
        result_.current_error = dc.estimated_error * largest_current_;
        next_ = {0.0, {}, {}};
        for (const Memory& m : memories_) {
            const Part& p = circuit_.parts[m.part];
            next_.states.push_back(m.capacitor ? solution_.volts[p.a] - solution_.volts[p.b] : solution_.amperes[m.part]);
            next_.rates.push_back(0.0);
        }
        accept(0.0);
    }

    // The starting values give the states but not the other voltages and
    // currents at time zero. Find those with two backward Euler steps too short
    // to change anything. The first absorbs a jump, such as a capacitor wired
    // straight across a source; the second then gives clean currents.
    MaybeFailure start_from_initial_conditions() {
        const double h = instant(0.0);
        if (auto failure = solve_step(0.0, h, Method::BackwardEuler, true)) return failure;
        for (std::size_t m = 0; m < memories_.size(); ++m) memories_[m].state = next_.states[m];
        guess_ = mna_.next_guess(solution_);
        const std::vector<double> states = next_.states;
        largest_current_ = 0.0;  // the first step's currents may be a huge spike
        if (auto failure = solve_step(h, h, Method::BackwardEuler)) return failure;
        next_.states = states;  // those at zero, not an instant later
        return accept(0.0);
    }

    // The first corner after a time, or the stop time.
    double corner_after(double time) const {
        // Avoid a sliver of a step just before the end.
        const double gap = 1e-12 * settings_.stop;
        double next = settings_.stop;
        for (const Part& p : circuit_.parts)
            if (is_source(p))
                if (const auto corner = next_corner(p.waveform, time, gap)) next = std::min(next, *corner);
        return next > settings_.stop - gap ? settings_.stop : next;
    }

    // A time too short for anything to change, even on a fast pulse edge.
    double instant(double time) const { return std::min(1e-9 * settings_.stop, 1e-3 * (corner_after(time) - time)); }

    // At a corner a rate can jump: a capacitor across a source follows the
    // source's slope. Find the rates just after it, so that the error of the
    // next step can be judged against them.
    MaybeFailure find_rates_after_corner(double time) {
        const double h = instant(time);
        if (auto failure = solve_step(time + h, h, Method::BackwardEuler, true)) return failure;
        history_ = {history_.back()};
        history_.back().rates = next_.rates;
        for (std::size_t i = 0; i < memories_.size(); ++i) memories_[i].rate = next_.rates[i];
        return std::nullopt;
    }

    MaybeFailure run_fixed() {
        const auto steps = static_cast<std::size_t>(std::llround(settings_.stop / settings_.fixed->step));
        if (steps == 0 || steps > settings_.max_points) return Failure{Code::InvalidTime, "the fixed step does not suit the stop time"};
        const double h = settings_.stop / static_cast<double>(steps);
        for (std::size_t i = 1; i <= steps; ++i) {
            const double time = i == steps ? settings_.stop : static_cast<double>(i) * h;
            const Method method = i == 1 ? Method::BackwardEuler : settings_.fixed->method;
            if (auto failure = solve_step(time, h, method)) return failure;
            if (auto failure = accept(time)) return failure;
        }
        return std::nullopt;
    }

    // Error made by the step just solved, as a fraction of what is allowed.
    // Taking the exact curve to be smooth, one step of size h is wrong by
    //   backward Euler:  h^2 / 2 * (second derivative of the state)
    //   trapezoidal:     h^3 / 12 * (third derivative)
    // The derivatives are estimated from recent points since the last corner.
    double step_error(double h, Method method) const {
        double worst = 0.0;
        for (std::size_t i = 0; i < memories_.size(); ++i) {
            const Point& last = history_.back();
            double error = 0.0;
            if (method == Method::BackwardEuler) {
                error = h / 2.0 * std::abs(next_.rates[i] - last.rates[i]);
            } else if (history_.size() >= 3) {
                // From the states themselves, which rounding disturbs less.
                const Point &p0 = history_[history_.size() - 3], &p1 = history_[history_.size() - 2];
                const double d0 = second_difference(p0.time, p0.states[i], p1.time, p1.states[i], last.time, last.states[i]);
                const double d1 = second_difference(p1.time, p1.states[i], last.time, last.states[i], next_.time, next_.states[i]);
                error = h * h * h / 2.0 * std::abs((d1 - d0) / (next_.time - p0.time));
            } else {
                const Point& p1 = history_[history_.size() - 2];
                error = h * h * h / 6.0 * std::abs(second_difference(p1.time, p1.rates[i], last.time, last.rates[i], next_.time, next_.rates[i]));
            }
            // See TransientSettings::step_tolerance.
            const bool capacitor = memories_[i].capacitor;
            const double floor = 1e-4 * (capacitor ? largest_voltage_ : largest_current_);
            const double size = std::max({peaks_[i], std::abs(next_.states[i]), floor});
            worst = std::max(worst, error / (settings_.step_tolerance * size + (capacitor ? 1e-9 : 1e-12)));
        }
        return worst;
    }

    MaybeFailure run_adaptive() {
        const double stop = settings_.stop;
        double max_step = settings_.max_step > 0.0 ? settings_.max_step : stop / 100.0;
        // Without this, a sine feeding only resistors would look angular.
        for (const Part& p : circuit_.parts)
            if (const auto* sine = std::get_if<Sine>(&p.waveform); is_source(p) && sine)
                max_step = std::min(max_step, 1.0 / (40.0 * sine->frequency));
        if (stop / max_step > static_cast<double>(settings_.max_points))
            return Failure{Code::TooManySteps, "this needs more than " + std::to_string(settings_.max_points) +
                                                   " time steps; choose a shorter stop time"};

        const double shortest = 1e-14 * stop;
        peaks_.assign(memories_.size(), 0.0);
        for (std::size_t i = 0; i < memories_.size(); ++i) peaks_[i] = std::abs(memories_[i].state);

        double time = 0.0;
        double target = corner_after(0.0);
        double h = std::min(max_step / 1000.0, target / 10.0);
        bool after_corner = true;
        if (auto failure = find_rates_after_corner(0.0)) return failure;
        while (time < stop) {
            const double left = target - time;
            h = std::min(h, max_step);
            // Land exactly on the corner, without leaving a sliver before it.
            const bool lands = h >= left * (1.0 - 1e-9);
            if (lands) h = left;
            else if (h > left / 2.0) h = left / 2.0;
            const double next_time = lands ? target : time + h;

            // After a corner, backward Euler damps the false ringing that the
            // trapezoidal method would start. Elsewhere trapezoidal is more
            // accurate.
            const Method method = after_corner ? Method::BackwardEuler : Method::Trapezoidal;
            if (auto failure = solve_step(next_time, h, method)) return failure;
            const double error = step_error(h, method);
            const double order = method == Method::BackwardEuler ? 2.0 : 3.0;
            const double factor = error > 0.0 ? 0.9 * std::pow(error, -1.0 / order) : 3.0;
            if (!(error <= 1.0)) {
                ++result_.rejected_steps;
                h *= std::isfinite(error) ? std::clamp(factor, 0.1, 0.5) : 0.1;
                if (h < shortest)
                    return Failure{Code::StepTooSmall, "the time step became too small at " + at(time) +
                                                           "; the circuit changes too fast to follow"};
                continue;
            }
            time = next_time;
            if (auto failure = accept(time)) return failure;
            for (std::size_t i = 0; i < memories_.size(); ++i) peaks_[i] = std::max(peaks_[i], std::abs(memories_[i].state));
            h *= std::clamp(factor, 0.3, 3.0);
            after_corner = false;
            if (lands && time < stop) {
                target = corner_after(time);
                after_corner = true;
                if (auto failure = find_rates_after_corner(time)) return failure;
                h = std::min({h, (target - time) / 10.0, max_step / 100.0});
            }
        }
        return std::nullopt;
    }

    const Circuit& circuit_;
    const TransientSettings& settings_;
    Mna mna_;
    Terms terms_;
    std::vector<double> guess_;  // starting point for the next solution
    std::vector<Memory> memories_;
    std::vector<double> peaks_;
    std::vector<Point> history_;  // up to 3 accepted points since the last corner
    Point next_;                  // the step being tried
    Solution solution_;
    Matrix matrix_{0};
    std::optional<Lu> lu_;
    bool rounding_known_ = false;  // for the matrix in lu_
    double factored_step_ = 0.0;
    Method factored_method_ = Method::BackwardEuler;
    double largest_voltage_ = 0.0, largest_current_ = 0.0;    // seen so far
    double expected_voltage_ = 0.0, expected_current_ = 0.0;  // from sources and starting values
    TransientResult result_;
};

// How long the circuit takes to settle by itself, or 0 if that is unknown.
//
// Without sources the equations are (A + s E) y = 0, where E holds the
// capacitors and inductors. Each solution s is a natural behaviour exp(s t).
// The slowest has the largest 1/s, which is an eigenvalue of K = -A^-1 E, and
// multiplying by K again and again leaves only that one.
double settling_time(const Circuit& circuit) {
    if (!check_topology(circuit, Analysis::Dc).empty()) return 0.0;
    const Mna mna(circuit);
    if (mna.size() == 0 || mna.size() > DcSettings{}.max_unknowns) return 0.0;
    const Terms dc = mna.dc_terms();
    const Matrix a = mna.matrix(dc.slope);
    const auto lu = Lu::factor(a);
    if (!lu) return 0.0;
    std::vector<double> storage = dc.slope;
    for (std::size_t k = 0; k < circuit.parts.size(); ++k)
        if (circuit.parts[k].kind == PartKind::Capacitor || circuit.parts[k].kind == PartKind::Inductor)
            storage[k] = circuit.parts[k].value;
    const Matrix with_storage = mna.matrix(storage);
    const std::size_t n = mna.size();
    const auto multiply = [&](const std::vector<double>& y) {
        std::vector<double> out(n, 0.0);
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j) out[i] -= (with_storage(i, j) - a(i, j)) * y[j];
        return lu->solve(std::move(out));
    };
    const auto dot = [](const std::vector<double>& p, const std::vector<double>& q) {
        double sum = 0.0;
        for (std::size_t i = 0; i < p.size(); ++i) sum += p[i] * q[i];
        return sum;
    };

    std::vector<double> y0(n);
    for (std::size_t i = 0; i < n; ++i) y0[i] = 1.0 + 0.37 * static_cast<double>(i % 7);
    for (int i = 0; i < 60; ++i) {
        y0 = multiply(y0);
        const double size = std::sqrt(dot(y0, y0));
        if (!(size > 0.0) || !std::isfinite(size)) return 0.0;
        for (double& v : y0) v /= size;
    }
    const std::vector<double> y1 = multiply(y0), y2 = multiply(y1);

    // A lone slow behaviour gives y1 = mu y0. A ringing one is a pair, for
    // which y2 = p y1 + q y0; fit p and q, then solve mu^2 = p mu + q.
    const double s00 = dot(y0, y0), s01 = dot(y0, y1), s11 = dot(y1, y1), s02 = dot(y0, y2), s12 = dot(y1, y2);
    const double determinant = s11 * s00 - s01 * s01;
    if (!(s11 > 0.0)) return 0.0;
    if (determinant <= 1e-9 * s11 * s00) return 5.0 * std::sqrt(s11 / s00);
    const double p = (s12 * s00 - s02 * s01) / determinant, q = (s02 * s11 - s12 * s01) / determinant;
    const double discriminant = p * p / 4.0 + q;
    if (discriminant >= 0.0) return 5.0 * (std::abs(p) / 2.0 + std::sqrt(discriminant));
    // mu = p/2 +- i w, so s = 1/mu fades at |p/2| / |mu|^2 and swings at w / |mu|^2.
    const double magnitude = -q;
    const double swing = 2.0 * std::numbers::pi * magnitude / std::sqrt(-discriminant);
    const double fade = p != 0.0 ? magnitude / std::abs(p / 2.0) : INFINITY;
    return std::clamp(5.0 * fade, 3.0 * swing, 12.0 * swing);
}

// Rounds up to 1, 2 or 5 times a power of ten.
double round_up(double value) {
    const double power = std::pow(10.0, std::floor(std::log10(value)));
    for (double digit : {1.0, 2.0, 5.0})
        if (value <= 1.01 * digit * power) return digit * power;
    return 10.0 * power;
}

}  // namespace

TransientResult solve_transient(const Circuit& circuit, const TransientSettings& settings) {
    return Simulation(circuit, settings).run();
}

std::optional<TransientSettings> transient_settings(const ParseResult& parsed) {
    if (!parsed.tran) return std::nullopt;
    TransientSettings settings;
    settings.stop = parsed.tran->stop;
    settings.max_step = std::min(parsed.tran->step, parsed.tran->stop / 50.0);
    settings.start = parsed.tran->use_initial_conditions ? Start::InitialConditions : Start::SteadyState;
    return settings;
}

double suggest_stop_time(const Circuit& circuit) {
    double time = settling_time(circuit);
    double longest = 0.0, shortest = INFINITY, delay = 0.0;
    for (const Part& p : circuit.parts) {
        if (!is_source(p)) continue;
        double period = 0.0;
        if (const auto* sine = std::get_if<Sine>(&p.waveform)) period = 1.0 / sine->frequency;
        if (const auto* pulse = std::get_if<Pulse>(&p.waveform)) {
            period = pulse->period;
            delay = std::max(delay, pulse->delay);
        }
        if (period > 0.0) {
            longest = std::max(longest, period);
            shortest = std::min(shortest, period);
        }
    }
    // Show at least 3 of the longest period, and no more than about 20 of the
    // shortest unless that is needed.
    if (longest > 0.0) time = delay + std::clamp(time, 3.0 * longest, std::max(3.0 * longest, 20.0 * shortest));
    if (!(time > 0.0) || !std::isfinite(time)) return 1e-3;
    return round_up(time);
}

}  // namespace komvos
