#include "newton.hpp"

#include <algorithm>
#include <cmath>

namespace komvos {

bool Newton::solve(const Terms& base, const std::vector<double>& guess, const std::vector<double>& from, bool help) {
    used = Help::None;
    iterations = 0;
    if (settings_.only == Help::None && iterate(base, guess, from)) return true;
    if (!solution.volts.empty()) asked_ = solution.volts;
    if (devices_.empty() || !help || !settings_.help) return false;
    const auto may_try = [this](Help h) { return settings_.only == Help::None || settings_.only == h; };
    return (may_try(Help::GminStepping) && step_gmin(base, guess)) ||
           (may_try(Help::SourceStepping) && step_sources(base, guess)) ||
           (may_try(Help::Settling) && settle(base, guess));
}

bool Newton::solve_by_settling(const Terms& base, const std::vector<double>& guess) {
    iterations = 0;
    return settle(base, guess);
}

bool Newton::iterate(const Terms& base, const std::vector<double>& guess, std::vector<double> at) {
    terms = base;
    std::vector<double> before;  // node voltages of the previous iteration
    for (int i = 0; i < settings_.max_iterations; ++i) {
        failure = Code::SingularMatrix;
        devices_.linearise(at, terms);
        matrix = mna_.matrix(terms);
        lu = Lu::factor(matrix);
        if (!lu) return false;
        failure = Code::Inaccurate;
        right_side = mna_.right_side(guess, terms);
        change = lu->solve(right_side.values);
        if (!std::all_of(change.begin(), change.end(), [](double v) { return std::isfinite(v); })) return false;
        solution = mna_.unpack(guess, change, terms);
        if (devices_.empty()) return true;  // a linear circuit is solved in one go
        ++iterations;
        failure = Code::NoConvergence;

        bool settled = !before.empty();
        const double allowed = settings_.change_tolerance * largest_magnitude(solution.volts) + 1e-9;
        for (std::size_t n = 0; settled && n < before.size(); ++n)
            settled = std::abs(solution.volts[n] - before[n]) <= allowed;
        before = solution.volts;

        std::vector<double> wanted = devices_.voltages(solution.volts);
        const bool held_back = settings_.limit_junctions && devices_.limit(at, wanted);
        if (settled && !held_back) {
            mismatch = devices_.mismatch(mna_, solution, at, terms, settings_.device_tolerance);
            if (mismatch.within) return true;
        }
        at = std::move(wanted);
    }
    return false;
}

// A resistor from every node to ground makes any circuit easy. Start with
// 100 ohm, then raise it in steps, each starting from the last solution, and
// finally take it away.
bool Newton::step_gmin(const Terms& base, const std::vector<double>& guess) {
    used = Help::GminStepping;
    Terms helped = base;
    std::vector<double> at = devices_.starting_point();
    double shunt = 1e-2, factor = 10.0;
    helped.shunt = shunt;
    if (!iterate(helped, guess, at)) return false;
    at = devices_.voltages(solution.volts);
    while (shunt > 1e-13) {
        helped.shunt = shunt / factor;
        if (iterate(helped, guess, at)) {
            shunt = helped.shunt;
            at = devices_.voltages(solution.volts);
            factor = std::min(10.0, factor * factor);
        } else {
            factor = std::sqrt(factor);
            if (factor < 1.05) return false;
        }
    }
    return iterate(base, guess, at);
}

// With every source at zero the solution is known. Turn them up in steps, each
// starting from the last solution.
bool Newton::step_sources(const Terms& base, const std::vector<double>& guess) {
    used = Help::SourceStepping;
    Terms helped = base;
    std::vector<double> at(devices_.voltages(std::vector<double>(circuit_.nodes.size(), 0.0)));
    double share = 0.0, step = 0.1;
    while (share < 1.0) {
        const double next = std::min(1.0, share + step);
        for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
            if (is_source(circuit_.parts[k])) helped.offset[k] = next * base.offset[k];
        if (iterate(next == 1.0 ? base : helped, guess, at)) {
            share = next;
            at = devices_.voltages(solution.volts);
            step *= 2.0;
        } else {
            step /= 4.0;
            if (step < 1e-6) return false;
        }
    }
    return true;
}

// A real circuit always finds a state, because the charge at its nodes cannot
// jump. Imitate that: tie every node to its last voltage through a conductance
// C / step, as in a backward Euler step for a capacitor to ground, and let the
// steps grow until the conductance no longer matters.
bool Newton::settle(const Terms& base, const std::vector<double>& guess) {
    used = Help::Settling;
    const std::size_t nodes = circuit_.nodes.size() - 1;
    Terms helped = base;
    helped.shunt = 1.0;
    helped.shunt_to.assign(guess.begin(), guess.begin() + static_cast<std::ptrdiff_t>(nodes));
    const auto junctions = [&] {
        std::vector<double> volts{0.0};
        volts.insert(volts.end(), helped.shunt_to.begin(), helped.shunt_to.end());
        return devices_.voltages(volts);
    };
    for (int step = 0; step < 500; ++step) {
        const int before = iterations;
        if (iterate(helped, guess, junctions())) {
            helped.shunt_to.assign(solution.volts.begin() + 1, solution.volts.end());
            if (helped.shunt < 1e-14) return iterate(base, guess, junctions());
            // Slow down while much is happening.
            helped.shunt /= iterations - before <= 10 ? 2.0 : 1.2;
        } else {
            helped.shunt *= 8.0;
            if (helped.shunt > 1e9) return false;
        }
    }
    return false;
}

Diagnostic Newton::explain(const std::string& when) const {
    // A junction that the circuit ties to a source stays far too high however
    // long we iterate.
    std::vector<std::string> parts = devices_.overdriven(asked_);
    std::string names;
    for (const std::string& p : parts) names += (names.empty() ? "" : ", ") + p;
    std::string message = "no solution found" + when;
    message += parts.empty() ? ": the diode and transistor currents did not settle. Check the values, or add resistance in series with the junctions"
                             : ": nothing limits the current through " + names + "; add a resistor in series";
    return {Severity::Error, Code::NoConvergence, std::move(message), 0, std::move(parts), {}};
}

void Newton::add_mismatch(Mna::Checks& checks) const {
    if (devices_.empty()) return;
    for (NodeId n = 1; n < circuit_.nodes.size(); ++n) checks.equation_bound[n - 1] += mismatch.by_node[n];
    checks.kcl_error += *std::max_element(mismatch.by_node.begin(), mismatch.by_node.end());
}

}  // namespace komvos
