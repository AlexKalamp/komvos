#include "komvos/transient.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <utility>

#include "capture.hpp"
#include "coils.hpp"
#include "komvos/live.hpp"
#include "komvos/lu.hpp"
#include "komvos/sweep.hpp"
#include "komvos/topology.hpp"
#include "logic.hpp"
#include "mna.hpp"
#include "newton.hpp"

namespace komvos {
namespace {

// Each capacitor and inductor remembers one number, its state: the voltage of
// a capacitor or the current of an inductor. Both obey the same rule,
//   capacitor:  dv/dt = i / C        inductor:  di/dt = v / L
// so one description serves for both. Coils on one core share theirs: v = L di/dt with a matrix L, see
// CoilGroup. A junction or MOSFET gate that holds charge
// remembers that charge, whose rate of change is simply its current: dq/dt = i. An op-amp with a
// gain-bandwidth remembers its output voltage: see Devices.
struct Memory {
    std::size_t part;     // index in Circuit::parts; for a charge or output, of its voltage in Devices
    double value;         // farads or henries; 1 for a charge or output
    enum Kind { Capacitor, Inductor, Charge, Output } kind;
    double state = 0.0;   // volts, amperes or coulombs
    double rate = 0.0;    // change per second
    bool in_devices() const { return kind == Charge || kind == Output; }
};

struct Point {
    double time;
    std::vector<double> states, rates;
    // Every node voltage, then every current. Only kept for circuits with diodes
    // or transistors, whose curves can bend without any state changing.
    std::vector<double> signals;
};

struct Failure {
    Failure(Code c, std::string m) : code(c), message(std::move(m)) {}
    explicit Failure(Diagnostic d) : code(d.code), message(std::move(d.message)), parts(std::move(d.parts)) {}
    Code code;
    std::string message;
    std::vector<std::string> parts;
};

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1e", value);
    return text;
}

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
    // live: without an end. See live.hpp.
    Simulation(const Circuit& circuit, const TransientSettings& settings, Capture* capture, bool live = false)
        : capture_(capture), live_(live), circuit_(circuit), given_(circuit), settings_(settings), mna_(circuit_, has_curves(circuit)), terms_(mna_.dc_terms()), logic_(circuit), guess_(mna_.size(), 0.0),
          newton_(circuit_, mna_, settings_.checks), shown_(circuit), cores_(coupled_coils(circuit)), nonlinear_(!newton_.devices().empty()), lu_(settings.checks.linear) {
        for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
            const Part& p = circuit.parts[k];
            if (p.kind == PartKind::Capacitor || p.kind == PartKind::Inductor)
                memories_.push_back({k, p.value, p.kind == PartKind::Capacitor ? Memory::Capacitor : Memory::Inductor, p.initial.value_or(0.0)});
        }
        // Charge follows the voltage, so without a starting value it is that of 0 V: none.
        for (std::size_t i = 0; i < newton_.devices().size(); ++i)
            if (newton_.devices().stores(i)) memories_.push_back({i, 1.0, Memory::Charge});
        // An output starts at 0 V too, or as near to it as its limits allow.
        std::size_t control = 0;
        for (const Part& p : circuit.parts) {
            if (!is_curved(p)) continue;
            if (newton_.devices().lags(control)) memories_.push_back({control, 1.0, Memory::Output, std::clamp(0.0, p.model.low, p.model.high)});
            control += curve_voltages(p);
        }
        if (std::any_of(memories_.begin(), memories_.end(), [](const Memory& m) { return m.in_devices(); }))
            terms_.charging.resize(newton_.devices().size());
        // Known before the first step, and needed there: a sine starts at zero.
        for (const Part& p : circuit.parts)
            if (p.initial) {
                double& expected = p.kind == PartKind::Capacitor ? expected_voltage_ : expected_current_;
                expected = std::max(expected, std::abs(*p.initial));
            }
        expect_sources();
        result_.nodes = shown_.node_names;
        for (const CurrentName& c : shown_.current_names) {
            result_.parts.push_back(c.part);
            result_.kinds.push_back(c.kind);
        }
        result_.voltages.resize(result_.nodes.size());
        result_.currents.resize(result_.parts.size());
        if (capture_) newton_.record = &capture_->iterations;
        volts_across_.assign(circuit.parts.size(), 0.0);
        current_peaks_.assign(current_names(circuit).size(), 0.0);
    }

    TransientResult run() {
        if (auto failure = prepare()) return fail(*failure);
        if (auto failure = settings_.fixed ? run_fixed() : run_adaptive()) return fail(*failure);
        if (auto failure = judge_rounding()) return fail(*failure);
        result_.logic = logic_.traces();
        add_warnings(result_);
        return std::move(result_);
    }

    // The next three are for live runs: see LiveRun.
    TransientResult advance(double until, std::size_t tries) {
        if (stopped_) return *stopped_;
        MaybeFailure failure = std::exchange(change_failed_, std::nullopt);
        if (!failure) failure = begin_live();
        for (std::size_t i = 0; i < tries && time_ < until && !failure; ++i) failure = step();
        bool too_early = false;
        if (!failure) {
            // In the beginning everything can still be tiny, and there is nothing to compare with yet.
            failure = judge_rounding();
            too_early = failure && time_ < settings_.stop;
        }
        if (failure && !too_early) {
            stopped_ = fail(*failure);
            return *stopped_;
        }
        TransientResult piece = result_;
        piece.logic = logic_.traces();
        add_warnings(piece);
        result_.times.clear();
        for (auto& signal : result_.voltages) signal.clear();
        for (auto& signal : result_.currents) signal.clear();
        logic_.restart_traces();
        return piece;
    }

    bool change(const Circuit& next) {
        if (!differs_in_values_only(given_, next)) return false;
        if (stopped_) return true;
        if (auto failure = begin_live()) {
            change_failed_ = failure;
            return true;
        }
        bool any = false;
        for (std::size_t k = 0; k < next.parts.size(); ++k) {
            const Part &was = given_.parts[k], &now = next.parts[k];
            if (was.value == now.value && was.flipped_value == now.flipped_value && was.flips_at == now.flips_at && was.waveform == now.waveform) continue;
            Part& part = circuit_.parts[k];
            part.value = now.value;
            part.flipped_value = now.flipped_value;
            part.flips_at = now.flips_at;
            part.waveform = now.waveform;
            any = true;
        }
        given_ = next;
        if (any) change_failed_ = start_anew(true);
        return true;
    }

    void set_span(double seconds) {
        settings_.stop = seconds;
        choose_max_step();
        renew_at_ = std::min(renew_at_, time_ + seconds);
    }

    double time() const { return time_; }
    bool stopped() const { return stopped_.has_value(); }

private:
    using MaybeFailure = std::optional<Failure>;

    // Checks the circuit and finds the solution at time zero.
    MaybeFailure prepare() {
        const double stop = settings_.stop;
        if (!std::isfinite(stop) || stop <= 0.0 || !(settings_.max_step >= 0.0))
            return Failure{Code::InvalidTime, "the stop time must be greater than zero"};
        if (mna_.size() > settings_.checks.max_unknowns)
            return Failure{Code::TooLarge, "the circuit has " + std::to_string(mna_.size()) + " unknowns; the limit is " +
                                               std::to_string(settings_.checks.max_unknowns)};
        if (auto problems = check_topology(circuit_, Analysis::Transient); !problems.empty()) {
            result_.diagnostics = std::move(problems);
            return Failure{Code::Inaccurate, ""};
        }
        if (settings_.fixed && !logic_.empty()) return Failure{Code::Unsupported, "fixed time steps cannot follow a logic chip"};
        if (settings_.start == Start::InitialConditions) return start_from_initial_conditions();
        Capture working;  // has the nodes inside parts too
        DcResult dc = solve_dc(circuit_, settings_.checks, &working);
        if (dc.status == Status::Failed && dc.diagnostics[0].code == Code::NoSteadyState) return start_from_initial_conditions();
        if (dc.status == Status::Failed) {
            result_.diagnostics = std::move(dc.diagnostics);
            return Failure{Code::Inaccurate, ""};
        }
        logic_.set(std::move(working.logic), circuit_);
        start_from(dc, working.solution);
        for (Diagnostic& d : dc.diagnostics)
            if (d.code == Code::SeveralStates) result_.diagnostics.push_back(std::move(d));
        return std::nullopt;
    }

    MaybeFailure begin_live() {
        if (begun_) return std::nullopt;
        begun_ = true;
        if (auto failure = prepare()) return failure;
        return begin();
    }

    // Sets the status too.
    void add_warnings(TransientResult& r) const {
        if (nonlinear_)
            for (Diagnostic& d : unrealistic_junctions(circuit_, current_peaks_, volts_across_)) r.diagnostics.push_back(std::move(d));
        r.status = r.diagnostics.empty() ? Status::Solved : Status::Warning;
        if (r.estimated_error > settings_.checks.warn_error) {
            r.status = Status::Warning;
            r.diagnostics.push_back({Severity::Warning, Code::Sensitive,
                                     "numerically sensitive circuit: estimated relative rounding error " + number(r.estimated_error), 0, {}, {}});
        }
    }

    // The largest voltage and current that the sources can ask for.
    void expect_sources() {
        for (const Part& p : circuit_.parts) {
            if (is_source(p)) {
                double& expected = p.kind == PartKind::VoltageSource ? expected_voltage_ : expected_current_;
                expected = std::max(expected, largest_value(p.waveform));
            }
            if (p.kind == PartKind::LogicOutput) expected_voltage_ = std::max(expected_voltage_, logic_.supply(p));
            if (p.kind == PartKind::OpAmp) expected_voltage_ = std::max({expected_voltage_, std::abs(p.model.low), std::abs(p.model.high)});
        }
    }

    // Whether a run can go on from one circuit to the other: nothing that has a memory or a curve is different.
    static bool differs_in_values_only(const Circuit& from, const Circuit& to) {
        const auto same_part = [](const Part& p, const Part& q) {
            const bool may_change = p.kind == PartKind::Resistor || p.kind == PartKind::Switch || is_source(p);
            return p.kind == q.kind && p.name == q.name && p.a == q.a && p.b == q.b && p.c == q.c && p.model == q.model &&
                   p.initial == q.initial && !p.formula == !q.formula && (!p.formula || p.formula->same(*q.formula)) &&
                   std::equal(p.follows.begin(), p.follows.end(), q.follows.begin(), q.follows.end(), [](const Part::Between& x, const Part::Between& y) { return x.plus == y.plus && x.minus == y.minus; }) &&
                   (may_change || p.value == q.value);
        };
        const auto same_coupling = [](const Coupling& p, const Coupling& q) {
            return p.name == q.name && p.first == q.first && p.second == q.second && p.mutual == q.mutual;
        };
        return from.nodes == to.nodes && from.chips == to.chips && std::equal(from.parts.begin(), from.parts.end(), to.parts.begin(), to.parts.end(), same_part) &&
               std::equal(from.couplings.begin(), from.couplings.end(), to.couplings.begin(), to.couplings.end(), same_coupling);
    }

    // With an empty message, the diagnostics are already in place.
    TransientResult fail(const Failure& failure) {
        TransientResult out;
        out.diagnostics = std::move(result_.diagnostics);
        if (!failure.message.empty()) out.diagnostics.push_back({Severity::Error, failure.code, failure.message, 0, failure.parts, {}});
        return out;
    }

    // A junction's charge can settle in picoseconds, while the step is a microsecond. The
    // trapezoidal method then makes its current swing from + to - at every step for ever. So where
    // capacitors use that method, charges and the outputs of op-amps use BDF2 (Gear's second-order method), under which such a swing dies out.
    // It puts a parabola through the last two charges and the new one, and takes its slope at the
    // new time. With r = h / previous step:
    //   h dq/dt = (1 + 2r) / (1 + r) q' - (1 + r) q + r^2 / (1 + r) q_previous
    Charging charging(std::size_t i, double h, Method method) const {
        const double q = memories_[i].state;
        if (method == Method::BackwardEuler || history_.size() < 2) return {1.0 / h, q};
        const Point& previous = history_[history_.size() - 2];
        const double r = h / (history_.back().time - previous.time);
        // Written with the change of q, which rounding disturbs less.
        return {(1.0 + 2.0 * r) / ((1.0 + r) * h), q + r * r / (1.0 + 2.0 * r) * (q - previous.states[i])};
    }

    // Solves for the time t + h, given the states at t. Over the step each
    // capacitor and inductor becomes a straight-line part:
    //   backward Euler:  state' = state + h * rate'
    //   trapezoidal:     state' = state + h * (rate + rate') / 2
    // where ' marks the new time. trial: the solution itself will be thrown away.
    // settle: the last accepted time is no guide, so find the state that the
    // circuit falls into from there.
    MaybeFailure solve_step(double time, double h, Method method, bool trial = false, bool settle = false) {
        solved_step_ = h;
        solved_method_ = method;
        if (capture_) capture_->iterations.clear();
        const bool trapezoidal = method == Method::Trapezoidal;
        for (std::size_t i = 0; i < memories_.size(); ++i) {
            const Memory& m = memories_[i];
            if (m.in_devices()) {
                terms_.charging[m.part] = charging(i, h, method);
                continue;
            }
            const double slope = (trapezoidal ? 2.0 : 1.0) * m.value / h;
            if (nonlinear_ && m.kind == Memory::Capacitor) {
                // The same line, solved for the voltage: see Mna.
                terms_.slope[m.part] = 1.0 / slope;
                terms_.start[m.part] = trapezoidal ? -m.value * m.rate : 0.0;
                terms_.offset[m.part] = m.state;
                continue;
            }
            terms_.slope[m.part] = slope;
            terms_.start[m.part] = m.state;
            terms_.offset[m.part] = trapezoidal ? -m.value * m.rate : 0.0;
        }
        for (std::size_t c = 0; c < circuit_.couplings.size(); ++c) {
            // The same line again, now with what each coil adds to the voltage of the other.
            const Coupling& pair = circuit_.couplings[c];
            terms_.mutual[c] = (trapezoidal ? 2.0 : 1.0) * pair.mutual / h;
            if (!trapezoidal) continue;
            terms_.offset[pair.first] -= pair.mutual * memories_[memory_of(pair.second)].rate;
            terms_.offset[pair.second] -= pair.mutual * memories_[memory_of(pair.first)].rate;
        }
        bool flipped = false;
        for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
            const Part& p = circuit_.parts[k];
            if (is_driven(p)) terms_.offset[k] = value_at(p.waveform, time);
            if (p.kind != PartKind::Switch) continue;
            const double ohms = p.flips_at && time > *p.flips_at ? p.flipped_value : p.value;
            flipped |= ohms != terms_.slope[k];
            terms_.slope[k] = ohms;
        }

        if (nonlinear_) {
            // Start from the junction voltages of the last accepted time. At the
            // very first solution there is none, so allow extra help.
            const bool first = history_.empty();
            const std::vector<double> from =
                first ? newton_.devices().starting_point() : newton_.devices().voltages(node_volts(guess_));
            const bool solved = settle ? newton_.solve_by_settling(terms_, guess_) : newton_.solve(terms_, guess_, from, first);
            result_.iterations += static_cast<std::size_t>(newton_.iterations);
            if (!solved)
                return newton_.failure == Code::NoConvergence
                           ? Failure{newton_.explain(" at " + at(time))}
                           : Failure{newton_.failure, "the equations have no usable solution at " + at(time) +
                                                          "; the part values are too extreme"};
            // An oscillator or latch may start on either side. Like a real one at power-up, take one.
            if (first) newton_.leave_balance(terms_, guess_);
            solution_ = newton_.solution;
            return finish_step(time, newton_.matrix, newton_.lu, newton_.right_side, newton_.change, newton_.terms, trial);
        }

        // The matrix depends only on the step size, the method and the switches, so reuse it.
        const bool refactor = !lu_.ready() || flipped || h != factored_step_ || method != factored_method_;
        if (refactor) {
            matrix_ = mna_.matrix(terms_);
            lu_.factor(matrix_);
            factored_step_ = h;
            factored_method_ = method;
            rounding_known_ = false;
            if (!lu_.ready()) return Failure{Code::SingularMatrix, "the equations are singular to working precision at " + at(time)};
        }
        const Mna::RightSide b = mna_.right_side(guess_, terms_);
        const std::vector<double> change = lu_.needs_refinement() ? lu_.solve_refined(matrix_, b.values) : lu_.solve(b.values);
        if (!std::all_of(change.begin(), change.end(), [](double v) { return std::isfinite(v); }))
            return Failure{Code::Inaccurate, "the solution overflowed at " + at(time)};
        solution_ = mna_.unpack(guess_, change, terms_);
        return finish_step(time, matrix_, lu_, b, change, terms_, trial);
    }

    std::vector<double> node_volts(const std::vector<double>& unknowns) const {
        std::vector<double> volts{0.0};
        volts.insert(volts.end(), unknowns.begin(), unknowns.begin() + static_cast<std::ptrdiff_t>(circuit_.nodes.size() - 1));
        return volts;
    }

    // Checks solution_, then works out the new states and rates.
    MaybeFailure finish_step(double time, const SparseMatrix& matrix, const Factors& lu, const Mna::RightSide& b,
                             const std::vector<double>& change, const Terms& terms, bool trial) {
        largest_voltage_ = std::max(largest_voltage_, largest_magnitude(solution_.volts));
        largest_current_ = std::max(largest_current_, largest_magnitude(solution_.amperes));
        Mna::Checks checks = mna_.check(matrix, b, change, solution_, terms, settings_.checks.equation_tolerance,
                                              std::max(largest_voltage_, expected_voltage_),
                                              std::max(largest_current_, expected_current_));
        if (!checks.passed)
            return Failure{Code::Inaccurate, "the solution does not satisfy the circuit equations closely enough at " + at(time)};
        if (nonlinear_) checks.kcl_error += largest_magnitude(newton_.mismatch.total);
        if (!trial) result_.kcl_error = std::max(result_.kcl_error, checks.kcl_error);
        // One estimate per matrix: it depends mostly on the matrix.
        if (!trial && (nonlinear_ || !rounding_known_)) {
            Mna::Rounding rounding = mna_.rounding(lu, checks.equation_bound, solution_);
            if (nonlinear_) {
                const Mna::Rounding more = newton_.left_over();
                rounding.volts += more.volts;
                rounding.amperes += more.amperes;
            }
            // Written so that a NaN is kept, and fails later.
            if (!(rounding.volts <= result_.voltage_error)) result_.voltage_error = rounding.volts;
            if (!(rounding.amperes <= result_.current_error)) result_.current_error = rounding.amperes;
            rounding_known_ = true;
        }

        next_.time = time;
        note_signals();
        note_states();
        next_.rates.clear();
        for (std::size_t i = 0; i < memories_.size(); ++i) {
            const Memory& m = memories_[i];
            if (m.in_devices()) {
                const Charging& c = terms_.charging[m.part];
                next_.rates.push_back(c.rate * (next_.states[i] - c.before));
                continue;
            }
            const Part& p = circuit_.parts[m.part];
            next_.rates.push_back((m.kind == Memory::Capacitor ? solution_.amperes[mna_.first_current(m.part)] : solution_.volts[p.a] - solution_.volts[p.b]) / m.value);
        }
        for (const CoilGroup& core : cores_) {
            std::vector<double> volts;
            for (std::size_t k : core.coils) volts.push_back(solution_.volts[circuit_.parts[k].a] - solution_.volts[circuit_.parts[k].b]);
            const std::vector<double> rates = core.rates(std::move(volts));
            for (std::size_t i = 0; i < rates.size(); ++i) next_.rates[memory_of(core.coils[i])] = rates[i];
        }
        return std::nullopt;
    }

    // Where the memory of a capacitor or coil is.
    std::size_t memory_of(std::size_t part) const {
        const auto it = std::find_if(memories_.begin(), memories_.end(), [&](const Memory& m) { return !m.in_devices() && m.part == part; });
        return static_cast<std::size_t>(it - memories_.begin());
    }

    void note_states() {
        if (!terms_.charging.empty()) {
            controls_ = newton_.devices().voltages(solution_.volts);
            charges_ = newton_.devices().charges(controls_);
        }
        next_.states.clear();
        for (const Memory& m : memories_) {
            if (m.kind == Memory::Charge) {
                next_.states.push_back(charges_[m.part].coulombs);
                continue;
            }
            if (m.kind == Memory::Output) {
                next_.states.push_back(solution_.volts[newton_.devices().output(m.part)]);
                continue;
            }
            const Part& p = circuit_.parts[m.part];
            next_.states.push_back(m.kind == Memory::Capacitor ? solution_.volts[p.a] - solution_.volts[p.b] : solution_.amperes[mna_.first_current(m.part)]);
        }
    }

    void note_signals() {
        if (!nonlinear_) return;
        next_.signals = solution_.volts;
        next_.signals.insert(next_.signals.end(), solution_.amperes.begin(), solution_.amperes.end());
    }

    // Compares the rounding with the largest voltage and current of the run.
    // That has to wait until the end: early on, both can still be tiny.
    MaybeFailure judge_rounding() {
        const double most_volts = nonlinear_ ? std::max(largest_voltage_, dust_scale) : largest_voltage_;
        const double most_amperes = nonlinear_ ? std::max(largest_current_, leakage_scale(largest_voltage_)) : largest_current_;
        const Sizes sizes = sizes_that_matter(circuit_, most_volts, most_amperes, result_.voltage_error, result_.current_error);
        const auto share = [](double error, double size) { return error == 0.0 ? 0.0 : error / size; };
        const double v = share(result_.voltage_error, sizes.volts), i = share(result_.current_error, sizes.amperes);
        result_.estimated_error = v > i ? v : i;
        if (v <= settings_.checks.fail_error && i <= settings_.checks.fail_error) return std::nullopt;
        return Failure{Code::Inaccurate, "estimated rounding error " + number(result_.estimated_error) +
                                             " is too large; the part values are too far apart for a reliable answer"};
    }

    static std::string at(double time) { return "t = " + number(time) + " s"; }

    void save(double time) {
        if (!capture_ || captured_ || time < capture_->time) return;
        captured_ = true;
        *capture_ = {nonlinear_ ? newton_.terms : terms_, solution_, capture_->iterations, time, solved_step_, solved_method_, has_curves(circuit_), {}};
    }

    // Makes the last solution the new starting point.
    MaybeFailure accept(double time) {
        save(time);
        logic_.observe(time, solution_.volts);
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
        if (nonlinear_) {
            const std::vector<double> volts = volts_across(circuit_, solution_.volts);
            for (std::size_t k = 0; k < volts.size(); ++k) volts_across_[k] = std::max(volts_across_[k], volts[k]);
            for (std::size_t k = 0; k < current_peaks_.size(); ++k)
                current_peaks_[k] = std::max(current_peaks_[k], std::abs(solution_.amperes[k]));
        }
        for (std::size_t n = 0; n < result_.voltages.size(); ++n) result_.voltages[n].push_back(solution_.volts[shown_.nodes[n]]);
        for (std::size_t k = 0; k < result_.currents.size(); ++k) result_.currents[k].push_back(solution_.amperes[shown_.currents[k]]);
        return std::nullopt;
    }

    void start_from(const DcResult& dc, const Solution& solution) {
        solution_ = solution;
        largest_voltage_ = largest_magnitude(solution_.volts);
        largest_current_ = largest_magnitude(solution_.amperes);
        result_.kcl_error = dc.kcl_error;
        result_.voltage_error = dc.estimated_error * largest_voltage_;
        result_.current_error = dc.estimated_error * largest_current_;
        next_ = {0.0, {}, {}, {}};
        note_signals();
        note_states();
        next_.rates.assign(memories_.size(), 0.0);
        logic_.begin(0.0, solution_.volts);
        accept(0.0);
    }

    // The starting values give the states but not the other voltages and
    // currents at time zero. Find those with two backward Euler steps too short
    // to change anything. The first absorbs a jump, such as a capacitor wired
    // straight across a source; the second then gives clean currents.
    MaybeFailure start_from_initial_conditions() {
        const std::vector<Memory> given = memories_;
        const std::vector<double> nothing = guess_;
        std::vector<double> states;
        const auto start = [&](double h, bool trial) -> MaybeFailure {
            memories_ = given;
            guess_ = nothing;
            if (auto failure = solve_step(0.0, h, Method::BackwardEuler, true)) return failure;
            if (nonlinear_ && !trial) note_instant_changes(0.0, h);
            for (std::size_t m = 0; m < memories_.size(); ++m) memories_[m].state = next_.states[m];
            guess_ = mna_.next_guess(solution_);
            states = next_.states;
            largest_current_ = 0.0;  // the first step's currents may be a huge spike
            return solve_step(h, h, Method::BackwardEuler, trial);
        };
        if (!logic_.empty()) {
            // The logic belongs to these voltages. If it finds no rest it starts as it is, and goes on from there.
            std::optional<Failure> failed;
            logic_.settle(circuit_, [&]() -> std::optional<std::vector<double>> {
                failed = start(instant(0.0), true);
                return failed ? std::nullopt : std::optional(solution_.volts);
            });
            if (failed) return failed;
        }
        double h = instant(0.0);
        // A junction may need so little charge that it fills even in this time. Then shorten it
        // until the voltages no longer depend on it, or rounding begins to show.
        if (!terms_.charging.empty()) {
            if (auto failure = start(h, true)) return failure;
            for (int attempt = 0; attempt < 6; ++attempt) {
                const std::vector<double> before = solution_.volts;
                if (start(h / 100.0, true) || solution_.line_rounding > 1e-6 * largest_current_) break;
                double change = 0.0;
                for (std::size_t n = 0; n < before.size(); ++n) change = std::max(change, std::abs(solution_.volts[n] - before[n]));
                if (change <= 1e-5 * largest_voltage_) break;
                h /= 100.0;
            }
        }
        if (auto failure = start(h, false)) return failure;
        next_.states = states;  // those at zero, not an instant later
        logic_.begin(0.0, solution_.volts);
        return accept(0.0);
    }

    // See FinePart.
    bool in_fine_part() const { return settings_.fine && time_ >= settings_.fine->from - gap(time_); }
    double share() const { return in_fine_part() ? settings_.fine->tolerance : 1.0; }

    // How far apart two numbers of this size can be.
    static double resolution(double time) { return std::numeric_limits<double>::epsilon() * time; }

    // Times closer together than this count as one. Late in a live run, that is what a number can still tell apart.
    double gap(double time) const { return std::max(1e-12 * settings_.stop, 4.0 * resolution(time)); }

    // The first corner or change after a time, or the end.
    double corner_after(double time) const {
        const double end = live_ ? INFINITY : settings_.stop, near = gap(time);
        double next = end;
        for (const Part& p : circuit_.parts) {
            if (is_source(p))
                if (const auto corner = next_corner(p.waveform, time, near)) next = std::min(next, *corner);
            if (p.flips_at && *p.flips_at > time + near) next = std::min(next, *p.flips_at);
        }
        for (std::size_t i = changes_made_; i < changes().size(); ++i)
            if (changes()[i].time > time + near) next = std::min(next, changes()[i].time);
        next = std::min(next, logic_.next_change());
        // Avoid a sliver of a step just before the end.
        return next > end - near ? end : next;
    }

    // A time too short for anything to change, even on a fast pulse edge.
    double instant(double time) const { return std::max(std::min(1e-9 * settings_.stop, 1e-3 * (corner_after(time) - time)), 4.0 * resolution(time)); }

    const std::vector<Change>& changes() const { return settings_.changes; }

    // Makes the changes planned for this time. Returns whether there were any.
    bool make_changes(double time) {
        const std::size_t before = changes_made_;
        for (; changes_made_ < changes().size() && changes()[changes_made_].time <= time + gap(time); ++changes_made_) {
            const Change& c = changes()[changes_made_];
            Part& part = circuit_.parts[c.target.part];
            if (part.kind == PartKind::Switch) {
                const auto [on, off] = std::minmax({part.value, part.flipped_value});
                part.value = c.closed ? on : off;
                part.flipped_value = c.closed ? off : on;
                part.flips_at.reset();
            } else if (is_source(part)) {
                part.waveform = c.waveform;
            } else {
                if (c.target.second) {
                    // At its very ends, a slider leaves a little more than the total. That must not add up.
                    part.value = given_.parts[c.target.part].value;
                    circuit_.parts[*c.target.second].value = given_.parts[*c.target.second].value;
                }
                set_value(circuit_, c.target, c.value);
                if (!c.target.second) given_.parts[c.target.part].value = c.value;
            }
        }
        return changes_made_ > before;
    }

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
        for (std::size_t i = 1; i <= steps && !captured_; ++i) {
            const double time = i == steps ? settings_.stop : static_cast<double>(i) * h;
            const Method method = i == 1 ? Method::BackwardEuler : settings_.fixed->method;
            if (auto failure = solve_step(time, h, method)) return failure;
            if (auto failure = accept(time)) return failure;
        }
        return std::nullopt;
    }

    // A switch that flips, a logic output that jumps, or a part that is changed, starts the circuit anew: only capacitor voltages and the flux in the
    // coils go on as they were. As at time zero, take backward Euler steps that are too short to
    // change anything else. The first absorbs what jumps, such as the current of a coil that is cut off. More
    // follow until the voltages stay as they are, since a coil in series with an open switch turns
    // even a nanoampere that is left into a thousand volts. The last gives clean currents. Does
    // nothing if nothing flips, jumps or changes now.
    //   changed: something was changed by hand just before.
    MaybeFailure settle_changes(double& time, bool changed) {
        changed |= make_changes(time);
        const bool switched = logic_.make_changes(time + gap(time), circuit_);
        if (!changed && !switched && std::none_of(circuit_.parts.begin(), circuit_.parts.end(), [&](const Part& p) { return p.flips_at && std::abs(*p.flips_at - time) <= gap(time); }))
            return std::nullopt;
        if (changed) {
            for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
                if (circuit_.parts[k].kind == PartKind::Resistor) terms_.slope[k] = 1.0 / circuit_.parts[k].value;
            factored_step_ = 0.0;  // the matrix in lu_ is out of date
            expect_sources();
            choose_max_step();
        }
        const double h = instant(time), volts = largest_voltage_, amperes = largest_current_;
        bool settling = true;
        std::vector<double> before;  // node voltages
        constexpr int most = 30;
        for (int step = 0; step <= most; ++step) {
            const bool trial = settling && step < most;
            auto failure = solve_step(time + h, h, Method::BackwardEuler, trial);
            // Far from the last solution the tangents may not lead anywhere.
            if (failure && failure->code == Code::NoConvergence) failure = solve_step(time + h, h, Method::BackwardEuler, trial, true);
            if (failure) return failure;
            time += h;
            if (!trial) break;
            if (step == 0) note_instant_changes(time - h, h);
            double change = before.empty() ? INFINITY : 0.0;
            for (std::size_t n = 0; n < before.size(); ++n) change = std::max(change, std::abs(solution_.volts[n] - before[n]));
            settling = !(change <= 1e-6 * volts);
            before = solution_.volts;
            guess_ = mna_.next_guess(solution_);
            for (std::size_t m = 0; m < memories_.size(); ++m) {
                memories_[m].state = next_.states[m];
                memories_[m].rate = next_.rates[m];
            }
            history_ = {history_.back()};  // see charging()
            largest_voltage_ = volts;  // the spike has no meaningful height
            largest_current_ = amperes;
        }
        return accept(time);
    }

    // The error allowed in a charge. What matters is the voltage or current that goes with it. Where
    // a junction blocks, an error in q is one of q / C in its voltage, so compare with what its largest
    // voltage would hold. Where it conducts, its current follows q. After that, 1e-3 of the most
    // it ever held stands for "empty", or the end of a slow diode's charge would need endless steps.
    double charge_allowance(std::size_t i) const {
        const std::size_t control = memories_[i].part;
        const double volts = std::max({control_peaks_[control], std::abs(controls_[control]), 1e-4 * largest_voltage_});
        const double size = std::max({std::abs(next_.states[i]), std::abs(memories_[i].state), charges_[control].fixed * volts, 1e-3 * peaks_[i]});
        return share() * settings_.switching_tolerance * size + charges_[control].farads * 1e-9;
    }

    // Error made by the step just solved, as a fraction of what is allowed.
    // Taking the exact curve to be smooth, one step of size h is wrong by
    //   backward Euler:  h^2 / 2 * (second derivative of the state)
    //   trapezoidal:     h^3 / 12 * (third derivative)
    //   BDF2:            the same times 2 (1 + r)^2 / (r (1 + 2r)), with r as in charging()
    // The derivatives are estimated from recent points since the last corner.
    double step_error(double h, Method method) const {
        double worst = 0.0;
        const double tolerance = share() * (terms_.charging.empty() && logic_.empty() ? settings_.step_tolerance : settings_.switching_tolerance);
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
            if (memories_[i].in_devices()) {
                if (method == Method::Trapezoidal && history_.size() >= 2) {
                    const double r = h / (last.time - history_[history_.size() - 2].time);
                    error *= 2.0 * (1.0 + r) * (1.0 + r) / (r * (1.0 + 2.0 * r));
                }
            }
            if (memories_[i].kind == Memory::Charge) {
                worst = std::max(worst, error / charge_allowance(i));
                continue;
            }
            const bool capacitor = memories_[i].kind != Memory::Inductor;  // or an output: volts
            const double floor = 1e-4 * (capacitor ? largest_voltage_ : largest_current_);
            const double size = std::max({peaks_[i], std::abs(next_.states[i]), floor});
            worst = std::max(worst, error / (tolerance * size + (capacitor ? 1e-9 : 1e-12)));
        }
        return worst;
    }

    // Bends under 1 nV or 1 pA are always accepted, as in step_error. While a circuit
    // waits with every current at zero, there is only rounding noise to compare with.
    double curve_allowance(std::size_t signal, double size) const {
        return share() * settings_.curve_tolerance * size + (signal < circuit_.nodes.size() ? 1e-9 : 1e-12);
    }

    // How far the drawn line, straight between points, may be from the true curve,
    // as a fraction of what is allowed. A parabola through the last three points
    // strays from its chord by h^2 / 4 times the second difference.
    double curve_error(double h) const {
        if (!nonlinear_ || history_.size() < 2) return 0.0;
        const Point &p0 = history_[history_.size() - 2], &p1 = history_.back();
        double worst = 0.0;
        for (std::size_t i = 0; i < next_.signals.size(); ++i) {
            const double bend = std::abs(second_difference(p0.time, p0.signals[i], p1.time, p1.signals[i], next_.time, next_.signals[i]));
            const double floor = 1e-3 * (i < circuit_.nodes.size() ? largest_voltage_ : largest_current_);
            const double size = std::max({signal_peaks_[i], std::abs(next_.signals[i]), floor});
            worst = std::max(worst, h * h / 4.0 * bend / curve_allowance(i, size));
        }
        return worst;
    }

    // The same for the first step after a corner, which has no point before it to
    // draw the parabola through: solve half way there as well. Solves that
    // step only, so solve the whole step after it.
    MaybeFailure first_curve_error(double time, double h, double end, Method method, double& error) {
        if (auto failure = solve_step(time + h / 2.0, h / 2.0, method, true)) return failure;
        const std::vector<double> middle = next_.signals;
        if (auto failure = solve_step(end, h, method)) return failure;
        const std::vector<double>& start = history_.back().signals;
        error = 0.0;
        for (std::size_t i = 0; i < middle.size(); ++i) {
            const double floor = 1e-3 * (i < circuit_.nodes.size() ? largest_voltage_ : largest_current_);
            const double size = std::max({signal_peaks_[i], std::abs(next_.signals[i]), floor});
            error = std::max(error, std::abs((start[i] + next_.signals[i]) / 2.0 - middle[i]) / curve_allowance(i, size));
        }
        return std::nullopt;
    }

    void note_peaks() {
        for (std::size_t i = 0; i < memories_.size(); ++i) peaks_[i] = std::max(peaks_[i], std::abs(memories_[i].state));
        control_peaks_.resize(controls_.size(), 0.0);
        for (std::size_t i = 0; i < controls_.size(); ++i) control_peaks_[i] = std::max(control_peaks_[i], std::abs(controls_[i]));
        const std::vector<double>& signals = history_.back().signals;
        for (std::size_t i = 0; i < signals.size(); ++i) signal_peaks_[i] = std::max(signal_peaks_[i], std::abs(signals[i]));
        if (!live_) return;
        const auto keep = [](std::vector<double>& most, const std::vector<double>& now) {
            most.resize(now.size(), 0.0);
            for (std::size_t i = 0; i < now.size(); ++i) most[i] = std::max(most[i], std::abs(now[i]));
        };
        std::vector<double> states;
        for (const Memory& m : memories_) states.push_back(m.state);
        keep(recent_.states, states);
        keep(recent_.controls, controls_);
        keep(recent_.signals, signals);
        recent_.volts = std::max(recent_.volts, largest_magnitude(solution_.volts));
        recent_.amperes = std::max(recent_.amperes, largest_magnitude(solution_.amperes));
        if (nonlinear_) {
            keep(recent_.across, volts_across(circuit_, solution_.volts));
            keep(recent_.currents, solution_.amperes);
        }
        if (time_ >= renew_at_) renew_due_ = true;
    }

    // Once per span of a live run: forgets how large everything was before the last span.
    MaybeFailure renew() {
        if (auto failure = judge_rounding()) return failure;
        peaks_ = recent_.states;
        control_peaks_ = recent_.controls;
        signal_peaks_ = recent_.signals;
        volts_across_ = recent_.across;
        current_peaks_ = recent_.currents;
        largest_voltage_ = recent_.volts;
        largest_current_ = recent_.amperes;
        recent_ = {};
        expected_voltage_ = expected_current_ = 0.0;
        expect_sources();
        result_.voltage_error = result_.current_error = result_.kcl_error = 0.0;
        rounding_known_ = false;
        factored_step_ = 0.0;  // so that the next step estimates its rounding
        result_.jumps = 0;
        renew_due_ = false;
        renew_at_ = time_ + settings_.stop;
        return std::nullopt;
    }

    // How much the step just solved changed each state. What cannot jump in coupled coils is the flux through
    // each, but the current may move from one to another, as in a flyback converter. So count the
    // current that would explain the change of flux.
    std::vector<double> state_jumps() const {
        std::vector<double> jumps;
        for (std::size_t i = 0; i < memories_.size(); ++i) jumps.push_back(std::abs(next_.states[i] - memories_[i].state));
        for (const CoilGroup& core : cores_) {
            std::vector<double> amperes;
            for (std::size_t k : core.coils) amperes.push_back(next_.states[memory_of(k)] - memories_[memory_of(k)].state);
            const std::vector<double> flux = core.flux(amperes);
            for (std::size_t i = 0; i < flux.size(); ++i) jumps[memory_of(core.coils[i])] = std::abs(flux[i]) / circuit_.parts[core.coils[i]].value;
        }
        return jumps;
    }

    // A capacitor voltage or coil current that changes in no time at all needs a
    // huge current or voltage. Junctions can do that, since they conduct without
    // limit forwards and block almost perfectly backwards, and so can switches and op-amps. Backward Euler finds
    // where the change ends, since the way there is soon forgotten, but the
    // spike itself has no meaningful height. Say so, once per part.
    void note_instant_changes(double time, double h) {
        const std::vector<double> jumps = state_jumps();
        // A capacitor that shares a little of its charge with the junctions around it, which start
        // empty, is no cause for alarm.
        double shared = 0.0;
        for (std::size_t i = 0; i < memories_.size(); ++i)
            if (memories_[i].kind == Memory::Charge) shared += jumps[i];
        for (std::size_t i = 0; i < memories_.size(); ++i) {
            const Memory& m = memories_[i];
            if (m.in_devices()) continue;  // too small to matter, or unable to jump
            const bool capacitor = m.kind == Memory::Capacitor;
            const double size = std::max(peaks_.empty() ? std::abs(m.state) : peaks_[i], 1e-3 * (capacitor ? largest_voltage_ : largest_current_));
            const double dust = capacitor ? dust_scale : 1e-9;
            if (jumps[i] <= std::max(0.01 * size, dust)) continue;
            if (capacitor && jumps[i] * m.value <= 1.01 * shared) continue;
            const Part& p = circuit_.parts[m.part];
            // Nor is a coil that only does what the sources ask of it.
            if (!capacitor && jumps[i] * m.value <= 10.0 * expected_voltage_ * h) continue;
            // Straight across a source or an op-amp's output is different: it simply takes that voltage.
            const bool across_source = std::any_of(circuit_.parts.begin(), circuit_.parts.end(), [&](const Part& s) {
                const auto [from, to] = current_path(s);
                return (s.kind == PartKind::VoltageSource || s.kind == PartKind::OpAmp || s.kind == PartKind::VoltageByVoltage || s.kind == PartKind::VoltageByCurrent || s.kind == PartKind::VoltageByFormula) &&
                       ((from == p.a && to == p.b) || (from == p.b && to == p.a));
            });
            if (capacitor && across_source) continue;
            const auto same = [&](const Diagnostic& d) { return d.parts == std::vector<std::string>{p.name}; };
            if (std::any_of(result_.diagnostics.begin(), result_.diagnostics.end(), same)) continue;
            result_.diagnostics.push_back(
                {Severity::Warning, Code::Unrealistic,
                 capacitor ? p.name + " charges or discharges instantly at " + at(time) +
                                   ", because no resistance limits its current through a diode, transistor, switch or op-amp; add a resistor in series"
                             : "the current of " + p.name + " is cut off instantly at " + at(time) +
                                   ", which would make a large voltage spike; give it another path, such as a diode across the coil",
                 p.line, {p.name}, {}});
        }
    }

    // Circuits with feedback, such as a multivibrator, reach a point where the
    // state they were in no longer exists. Where the transistors store no charge, they
    // then change over instantly. Capacitor voltages and inductor currents
    // cannot jump, so solve again an instant later with those as they are,
    // letting everything else settle to a new value.
    MaybeFailure jump(double& time) {
        constexpr std::size_t most = 20'000;
        for (int attempt = 0;; ++attempt) {
            const double h = instant(time);
            if (auto failure = solve_step(time + h, h, Method::BackwardEuler, false, true)) return failure;
            note_instant_changes(time, h);
            time += h;
            if (auto failure = accept(time)) return failure;
            note_peaks();
            auto failure = find_rates_after_corner(time);
            if (!failure) break;
            // A hair before the tipping point the old state may still have been
            // there, and be gone now.
            if (failure->code != Code::NoConvergence || attempt == 5) return failure;
        }
        if (++result_.jumps > most)
            return Failure{Code::TooManySteps, "the circuit switches state more than " + std::to_string(most) +
                                                   " times, reached at " + at(time) + "; choose a shorter stop time"};
        return std::nullopt;
    }

    void choose_max_step() {
        max_step_ = settings_.max_step > 0.0 ? settings_.max_step : settings_.stop / 100.0;
        // Without this, a sine feeding only resistors would look angular.
        for (const Part& p : circuit_.parts)
            if (const auto* sine = std::get_if<Sine>(&p.waveform); is_source(p) && sine)
                max_step_ = std::min(max_step_, 1.0 / (40.0 * sine->frequency));
    }

    MaybeFailure run_adaptive() {
        if (auto failure = begin()) return failure;
        while (time_ < settings_.stop && !captured_)
            if (auto failure = step()) return failure;
        return std::nullopt;
    }

    // From time zero to just after it.
    MaybeFailure begin() {
        choose_max_step();
        if (!live_ && settings_.stop / max_step_ > static_cast<double>(settings_.max_points))
            return Failure{Code::TooManySteps, "this needs more than " + std::to_string(settings_.max_points) +
                                                   " time steps; choose a shorter stop time"};

        renew_at_ = settings_.stop;
        peaks_.assign(memories_.size(), 0.0);
        signal_peaks_.assign(history_.back().signals.size(), 0.0);
        note_peaks();

        target_ = corner_after(0.0);
        h_ = std::min(max_step_ / 1000.0, target_ / 10.0);
        if (auto failure = settle_changes(time_, false)) return failure;
        return find_rates_after_corner(time_);
    }

    // After a corner, where the smooth curves of before end.
    MaybeFailure start_anew(bool changed) {
        if (auto failure = settle_changes(time_, changed)) return failure;
        target_ = corner_after(time_);
        after_corner_ = true;
        if (auto failure = find_rates_after_corner(time_)) return failure;
        h_ = std::min({h_, (target_ - time_) / 10.0, max_step_ / 100.0});
        return std::nullopt;
    }

    // Tries one step, and shortens the next try if it is not good enough.
    MaybeFailure step() {
        if (renew_due_)
            if (auto failure = renew()) return failure;
        const double shortest = std::max(1e-14 * settings_.stop, 4.0 * resolution(time_));
        // Below this, a bend is a jump as far as any plot can show.
        const double shortest_for_curves = 1e-5 * max_step_;
        // A crossing seen in the last step may have led to a change before the corner.
        target_ = std::min(target_, logic_.next_change());
        const double left = target_ - time_;
        if (logic_.next_change() <= time_ + gap(time_)) return start_anew(false);
        h_ = std::min(h_, max_step_);
        if (in_fine_part()) h_ = std::min(h_, settings_.fine->max_step);
        else if (settings_.fine) h_ = std::min(h_, std::max(settings_.fine->from - time_, settings_.fine->max_step));
        // Land exactly on the corner, without leaving a sliver before it.
        const bool lands = h_ >= left * (1.0 - 1e-9);
        if (lands) h_ = left;
        else if (h_ > left / 2.0) h_ = left / 2.0;
        const double next_time = lands ? target_ : time_ + h_;

        // After a corner, backward Euler damps the false ringing that the
        // trapezoidal method would start. Elsewhere trapezoidal is more
        // accurate.
        const Method method = after_corner_ || ringing_ ? Method::BackwardEuler : Method::Trapezoidal;
        double bend = 0.0;
        const bool first = nonlinear_ && history_.size() < 2;
        if (auto failure = first ? first_curve_error(time_, h_, next_time, method, bend) : solve_step(next_time, h_, method)) {
            // Nearer to the last solution, the tangents fit better.
            if (failure->code != Code::NoConvergence) return failure;
            ++result_.rejected_steps;
            h_ /= 8.0;
            if (h_ < instant(time_)) {
                if (++jumps_in_a_row_ > 100) return failure;
                if (auto stuck = jump(time_)) return stuck;
                after_corner_ = true;
                h_ = max_step_ / 1000.0;
            }
            return std::nullopt;
        }
        const double error = step_error(h_, method);
        const double order = method == Method::BackwardEuler ? 2.0 : 3.0;
        double factor = error > 0.0 ? 0.9 * std::pow(error, -1.0 / order) : 3.0;
        if (!first) bend = curve_error(h_);
        if (error <= 1.0 && bend > 1.0 && h_ > shortest_for_curves) {
            ++result_.rejected_steps;
            h_ = std::max(shortest_for_curves, h_ * std::clamp(0.9 / std::sqrt(bend), 0.1, 0.5));
            return std::nullopt;
        }
        if (bend > 0.0) factor = std::min(factor, std::max(0.9 / std::sqrt(bend), shortest_for_curves / h_));
        if (!(error <= 1.0)) {
            ++result_.rejected_steps;
            h_ *= std::isfinite(error) ? std::clamp(factor, 0.1, 0.5) : 0.1;
            if (nonlinear_ && h_ < instant(time_) && jumps_in_a_row_ < 100) {
                ++jumps_in_a_row_;
                if (auto stuck = jump(time_)) return stuck;
                after_corner_ = true;
                h_ = max_step_ / 1000.0;
            } else if (h_ < shortest)
                return Failure{Code::StepTooSmall, "the time step became too small at " + at(time_) +
                                                       "; the circuit changes too fast to follow"};
            return std::nullopt;
        }
        // What a chip does follows from when its inputs cross, so end the step where the first one does. A straight line
        // to the end of a long step is only a guess at that moment, but each try makes the step shorter and the line better.
        if (const auto crossing = logic_.crossing(next_time, solution_.volts)) {
            const double near = std::max(0.01 * crossing->delay, 2.0 * gap(next_time));
            if (next_time - crossing->time > near) {
                ++result_.rejected_steps;
                h_ = std::max(crossing->time - time_, 0.0) + 0.5 * near;
                return std::nullopt;
            }
        }
        time_ = next_time;
        jumps_in_a_row_ = 0;
        if (auto failure = accept(time_)) return failure;
        note_peaks();
        // Still bending at the shortest step: either a jump, or the
        // trapezoidal method ringing, which backward Euler damps.
        ringing_ = bend > 1.0;
        // BDF2 stays stable as long as steps grow by less than 1 + sqrt(2).
        h_ *= std::clamp(factor, 0.3, terms_.charging.empty() ? 3.0 : 2.0);
        after_corner_ = false;
        return lands && (live_ || time_ < settings_.stop) ? start_anew(false) : std::nullopt;
    }

    Capture* const capture_;  // usually null
    bool captured_ = false;
    double solved_step_ = 0.0;  // of the last call to solve_step
    Method solved_method_ = Method::BackwardEuler;
    const bool live_;
    Circuit circuit_;  // as it is now
    Circuit given_;    // as it was given: without what flipped or was changed according to plan
    TransientSettings settings_;
    std::size_t changes_made_ = 0;  // of the planned ones
    Mna mna_;
    Terms terms_;
    Logic logic_;
    std::vector<double> guess_;  // starting point for the next solution
    std::vector<Memory> memories_;
    std::vector<double> peaks_, signal_peaks_;  // largest magnitudes so far
    std::vector<double> volts_across_, current_peaks_;  // largest magnitudes, by part and by current
    std::vector<Point> history_;  // up to 3 accepted points since the last corner
    std::vector<double> controls_, control_peaks_;  // the voltages in Devices, now and at most
    std::vector<Charge> charges_;                   // and the charges that go with them
    Point next_;                  // the step being tried
    Solution solution_;
    Newton newton_;
    const Shown shown_;
    const std::vector<CoilGroup> cores_;  // the coupled coils
    const bool nonlinear_;
    SparseMatrix matrix_;  // this and lu_: linear circuits only
    Factors lu_;
    bool rounding_known_ = false;  // for the matrix in lu_
    double factored_step_ = 0.0;
    Method factored_method_ = Method::BackwardEuler;
    double largest_voltage_ = 0.0, largest_current_ = 0.0;    // seen so far
    double expected_voltage_ = 0.0, expected_current_ = 0.0;  // from sources and starting values
    TransientResult result_;

    // Step-size control, between steps.
    double time_ = 0.0;      // of the last accepted point
    double target_ = 0.0;    // the next corner
    double h_ = 0.0;         // the step to try
    double max_step_ = 0.0;
    bool after_corner_ = true;
    bool ringing_ = false;
    int jumps_in_a_row_ = 0;

    // Live runs only. What the peaks above would be if this span were the first.
    struct Recent {
        std::vector<double> states, controls, signals, across, currents;
        double volts = 0.0, amperes = 0.0;
    };
    Recent recent_;
    double renew_at_ = 0.0;
    bool renew_due_ = false;
    bool begun_ = false;
    std::optional<Failure> change_failed_;  // for the next call to advance
    std::optional<TransientResult> stopped_;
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
    // Diodes and transistors count as conducting 1 mA, a typical working point.
    Terms dc = mna.dc_terms();
    const Devices devices(circuit);
    devices.linearise(devices.conducting(1e-3), dc);
    const SparseMatrix a = mna.matrix(dc);
    Factors lu;
    if (!lu.factor(a)) return 0.0;
    Terms storage = dc;
    for (std::size_t k = 0; k < circuit.parts.size(); ++k)
        if (circuit.parts[k].kind == PartKind::Capacitor || circuit.parts[k].kind == PartKind::Inductor)
            storage.slope[k] = circuit.parts[k].value;
    devices.add_capacitance(devices.conducting(1e-3), storage);
    const SparseMatrix with_storage = mna.matrix(storage);
    const std::size_t n = mna.size();
    const auto multiply = [&](const std::vector<double>& y) {
        std::vector<double> out(n, 0.0);
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t k = a.begin(i); k < a.end(i); ++k) out[i] -= (with_storage.value(k) - a.value(k)) * y[a.column(k)];
        // Not for coils: Mna divides their rows by a large slope. Theirs is v - L di/dt = 0.
        for (std::size_t k = 0; k < circuit.parts.size(); ++k)
            if (circuit.parts[k].kind == PartKind::Inductor) out[*mna.branch_row(k)] = circuit.parts[k].value * y[*mna.branch_row(k)];
        for (const Coupling& c : circuit.couplings) {
            const std::size_t first = *mna.branch_row(c.first), second = *mna.branch_row(c.second);
            out[first] += c.mutual * y[second];
            out[second] += c.mutual * y[first];
        }
        return lu.solve(out);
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
    return solve_transient(circuit, settings, nullptr);
}

TransientResult solve_transient(const Circuit& circuit, const TransientSettings& settings, Capture* capture) {
    return Simulation(circuit, settings, capture).run();
}

struct LiveRun::Inside {
    Simulation simulation;
};

LiveRun::LiveRun(const Circuit& circuit, const TransientSettings& settings) {
    TransientSettings own = settings;
    own.changes.clear();
    own.fixed.reset();
    inside_.reset(new Inside{Simulation(circuit, own, nullptr, true)});
}
LiveRun::~LiveRun() = default;
LiveRun::LiveRun(LiveRun&&) noexcept = default;
LiveRun& LiveRun::operator=(LiveRun&&) noexcept = default;
TransientResult LiveRun::advance(double until, std::size_t tries) { return inside_->simulation.advance(until, tries); }
bool LiveRun::change(const Circuit& circuit) { return inside_->simulation.change(circuit); }
void LiveRun::set_span(double seconds) { inside_->simulation.set_span(seconds); }
double LiveRun::time() const { return inside_->simulation.time(); }
bool LiveRun::failed() const { return inside_->simulation.stopped(); }

std::optional<TransientSettings> transient_settings(const ParseResult& parsed) {
    if (!parsed.tran) return std::nullopt;
    TransientSettings settings;
    settings.stop = parsed.tran->stop;
    settings.max_step = std::min(parsed.tran->step, parsed.tran->stop / 50.0);
    settings.changes = parsed.changes;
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
