#include "newton.hpp"

#include <algorithm>
#include <cmath>

namespace komvos {
namespace {

bool determinant_is_negative(Matrix a) {
    bool negative = false;
    const std::size_t n = a.size();
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        for (std::size_t i = k + 1; i < n; ++i)
            if (std::abs(a(i, k)) > std::abs(a(pivot, k))) pivot = i;
        if (a(pivot, k) == 0.0) return false;
        if (pivot != k) {
            for (std::size_t j = 0; j < n; ++j) std::swap(a(k, j), a(pivot, j));
            negative = !negative;
        }
        if (a(k, k) < 0.0) negative = !negative;
        for (std::size_t i = k + 1; i < n; ++i) {
            const double factor = a(i, k) / a(k, k);
            for (std::size_t j = k; j < n; ++j) a(i, j) -= factor * a(k, j);
        }
    }
    return negative;
}

}  // namespace


bool Newton::solve(const Terms& base, const std::vector<double>& guess, const std::vector<double>& from, bool help) {
    used = Help::None;
    iterations = 0;
    if (settings_.only == Help::None && converge(base, guess, from)) return true;
    if (!solution.volts.empty()) asked_ = solution.volts;
    if (devices_.empty()) return false;
    const auto may_try = [this](Help h) { return settings_.only == Help::None || settings_.only == h; };
    if (help && settings_.help &&
        ((may_try(Help::GminStepping) && step_gmin(base, guess)) || (may_try(Help::SourceStepping) && step_sources(base, guess)) ||
         (may_try(Help::Settling) && settle(base, guess))))
        return true;
    // Each way so far moves in small steps. A formula that feeds back on itself can have its only solution far away, with
    // nothing on the way there. Large steps may land on it.
    if (help && settings_.help && settings_.only == Help::None && devices_.formulas() > 0) {
        used = Help::None;
        full_steps_ = true;
        const bool found = converge(base, guess, from);
        full_steps_ = false;
        if (found) return true;
    }
    // Volts too many across a junction can overflow the numbers. The junction is what the user can change.
    if (!asked_.empty() && !devices_.overdriven(asked_).empty()) failure = Code::NoConvergence;
    return false;
}

bool Newton::solve_by_settling(const Terms& base, const std::vector<double>& guess) {
    iterations = 0;
    return settle(base, guess);
}

void Newton::refine() {
    change = lu.solve_refined(matrix, right_side.values);
    solution = mna_.unpack(guess_, change, terms);
}

bool Newton::iterate(const Terms& base, const std::vector<double>& guess, std::vector<double> at) {
    terms = base;
    guess_ = guess;
    std::vector<double> before;  // node voltages of the previous iteration
    double last_change = INFINITY;
    Limits limits(at.size());
    limits.full_steps = full_steps_;
    const bool steep = devices_.opamps() > 0 || devices_.formulas() > 0;
    for (int i = 0; i < settings_.max_iterations; ++i) {
        failure = Code::SingularMatrix;
        devices_.linearise(at, terms);
        matrix = mna_.matrix(terms);
        if (!lu.factor(matrix)) return false;
        failure = Code::Inaccurate;
        right_side = mna_.right_side(guess, terms);
        // The gain of an op-amp, or of a formula, puts numbers of very different size into the equations.
        change = lu.needs_refinement() || steep ? lu.solve_refined(matrix, right_side.values) : lu.solve(right_side.values);
        if (!std::all_of(change.begin(), change.end(), [](double v) { return std::isfinite(v); })) return false;
        solution = mna_.unpack(guess, change, terms);
        if (devices_.empty()) return true;  // a linear circuit is solved in one go
        ++iterations;
        failure = Code::NoConvergence;

        double change_now = before.empty() ? INFINITY : 0.0;
        for (std::size_t n = 0; n < before.size(); ++n)
            change_now = std::max(change_now, std::abs(solution.volts[n] - before[n]));
        const bool stalled = change_now >= 0.5 * last_change;
        const double largest = largest_magnitude(solution.volts);
        const bool settled = change_now <= (stalled ? settings_.stalled_tolerance : settings_.change_tolerance) * largest + 1e-9;
        last_change = change_now;
        before = solution.volts;

        std::vector<double> wanted = devices_.voltages(solution.volts);
        const bool held_back = settings_.limit_junctions && devices_.limit(at, wanted, limits, terms);
        if (record) {
            const double gap = devices_.mismatch(mna_, solution, at, terms, settings_.device_tolerance).largest;
            record->push_back({{solution.volts.begin() + 1, solution.volts.end()}, change_now, gap, held_back, used});
        }
        if (settled && !held_back) {
            mismatch = devices_.mismatch(mna_, solution, at, terms, settings_.device_tolerance);
            if (mismatch.within) return true;
        }
        at = std::move(wanted);
    }
    return false;
}

// With positive feedback the equations can have a solution that no real circuit
// stays in, like a pencil standing on its tip: a Schmitt trigger with its output
// half way. A real output takes a moment to follow its input, so call the lag of
// each T and see whether a small error grows. With s_i the slope of op-amp i and
// B_ij how much output j moves the input of i,
//     T_i dy_i/dt = -y_i + s_i sum_j B_ij y_j.
// If det(I - s B) is negative, this has an odd number of growing solutions exp(+a t),
// whatever the lags are. Two such circuits side by side would make it positive
// again, so look at every group of op-amps that affect each other separately.
std::vector<std::size_t> Newton::unstable() const {
    std::vector<std::size_t> active;  // the others are at a limit, where nothing moves them
    std::vector<const FormulaLine*> line;     // of each, or null for an op-amp
    for (std::size_t k = 0, formula = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const FormulaLine* f = follows_formula(p) ? &terms.formulas[formula++] : nullptr;
        if (!(p.kind == PartKind::OpAmp && terms.slope[k] > 1e-9) && !(p.kind == PartKind::VoltageByFormula && f->steepest > 1e-9)) continue;
        active.push_back(k);
        line.push_back(f);
    }
    const std::size_t n = active.size();
    if (n == 0) return {};

    // Everything else in the circuit, with the outputs held by fixed sources.
    Terms held = terms;
    for (std::size_t k : active) held.slope[k] = 0.0;
    for (std::size_t k = 0, formula = 0; k < circuit_.parts.size(); ++k)
        if (follows_formula(circuit_.parts[k])) {
            FormulaLine& f = held.formulas[formula++];
            if (circuit_.parts[k].kind != PartKind::VoltageByFormula) continue;
            std::fill(f.slopes.begin(), f.slopes.end(), 0.0);
            f.steepest = 0.0;
        }
    const SparseMatrix a = mna_.matrix(held);
    Factors factors(solver_);
    if (!factors.factor(a)) return {};
    Matrix loop(n);  // I - s B
    std::vector<char> reaches(n * n, false);
    for (std::size_t j = 0; j < n; ++j) {
        std::vector<double> one(mna_.size(), 0.0);
        one[*mna_.branch_row(active[j])] = 1.0;
        const std::vector<double> moved = factors.solve(one);
        const auto volts = [&](NodeId node) { return node == ground ? 0.0 : moved[node - 1]; };
        for (std::size_t i = 0; i < n; ++i) {
            const Part& p = circuit_.parts[active[i]];
            double gain = 0.0;
            if (!line[i]) gain = terms.slope[active[i]] * (volts(p.a) - volts(p.b));
            else
                for (std::size_t m = 0; m < p.follows.size(); ++m) gain += line[i]->slopes[m] * (volts(p.follows[m].plus) - volts(p.follows[m].minus));
            loop(i, j) = (i == j ? 1.0 : 0.0) - gain;
            reaches[i * n + j] = i == j || std::abs(gain) > 1e-6;  // less is rounding
        }
    }
    for (std::size_t m = 0; m < n; ++m)
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n && reaches[i * n + m]; ++j) reaches[i * n + j] |= reaches[m * n + j];

    std::vector<char> seen(n, false);
    for (std::size_t first = 0; first < n; ++first) {
        if (seen[first]) continue;
        std::vector<std::size_t> group;
        for (std::size_t i = 0; i < n; ++i)
            if (reaches[first * n + i] && reaches[i * n + first]) group.push_back(i);
        Matrix part(group.size());
        for (std::size_t i = 0; i < group.size(); ++i) {
            seen[group[i]] = true;
            for (std::size_t j = 0; j < group.size(); ++j) part(i, j) = loop(group[i], group[j]);
        }
        if (!determinant_is_negative(std::move(part))) continue;
        std::vector<std::size_t> out;
        for (std::size_t i : group) out.push_back(active[i]);
        return out;
    }
    return {};
}

// The outputs of op-amps are limited, so where such a solution exists there are always at
// least two others that last. Find one by giving an op-amp a push. A formula may have no limits. If nothing else
// is found then, the solution stays.
bool Newton::converge(const Terms& base, const std::vector<double>& guess, const std::vector<double>& at) {
    if (!iterate(base, guess, at)) return false;
    for (std::size_t round = 0; round <= devices_.opamps() + devices_.formulas(); ++round) {
        const std::vector<std::size_t> group = unstable();
        if (group.empty()) return true;
        const std::vector<double> balanced = devices_.voltages(solution.volts);
        const auto push = [&](int side) {
            std::vector<double> pushed = balanced;
            devices_.push(pushed, group.front(), side, base);
            return iterate(base, guess, pushed) && unstable() != group;
        };
        if (push(+1) || push(-1)) continue;
        if (std::any_of(group.begin(), group.end(), [&](std::size_t k) { return follows_formula(circuit_.parts[k]); })) return iterate(base, guess, balanced);
        break;
    }
    failure = Code::NoConvergence;
    return false;
}

// Transistors can balance too: a latch with both outputs half way is a solution. A
// real node holds some charge, so give every node the same capacitance C to ground
// and see whether a small disturbance w would grow:  C dw/dt = -G w, with G the
// tangents at the solution. A step of backward Euler, with g = C / step, is
//     w_next = (G + g)^-1 g w.
// If w grows as exp(s t), the step multiplies it by g / (g - s C). That is 2 or more for
// g between s C and 2 s C, so trying every power of 2 cannot miss it. A disturbance that
// fades is always multiplied by less than 1. Repeating the step leaves the one that
// grows fastest. In a chain of amplifiers a disturbance grows for some steps before it
// fades, so only believe one that keeps its shape, or nearly so if it still grows at the
// end: two latches of almost the same speed take long to part. One that swings as it grows, as in a
// ring oscillator, does not, and leads to no other state in any case.
std::optional<Newton::Growth> Newton::growing() {
    const std::size_t nodes = circuit_.nodes.size() - 1;
    Terms helped = terms;
    helped.shunt_to.clear();
    Factors factors(solver_);
    for (double shunt = 1.0; shunt > 1e-12; shunt /= 2.0) {
        helped.shunt = shunt;
        if (!factors.factor(mna_.matrix(helped))) continue;
        std::vector<double> w(mna_.size(), 0.0);
        for (std::size_t i = 0; i < nodes; ++i) w[i] = std::cos(1.0 + 2.4 * static_cast<double>(i));  // no pattern in particular
        const std::size_t most = std::min<std::size_t>(40 + nodes, 300);
        for (std::size_t round = 0; round < most; ++round) {
            for (std::size_t i = 0; i < w.size(); ++i) w[i] = i < nodes ? shunt * w[i] : 0.0;
            std::vector<double> next = factors.solve(w);
            double both = 0.0, before = 0.0, largest = 0.0;
            for (std::size_t i = 0; i < nodes; ++i) {
                w[i] /= shunt;
                both += next[i] * w[i];
                before += w[i] * w[i];
                if (std::abs(next[i]) > std::abs(largest)) largest = next[i];
            }
            const double factor = both / before;
            if (!std::isfinite(factor) || largest == 0.0) break;
            double changed = 0.0;
            for (std::size_t i = 0; i < nodes; ++i) changed = std::max(changed, std::abs(next[i] - factor * w[i]));
            for (std::size_t i = 0; i < nodes; ++i) w[i] = next[i] / largest;
            if (changed > (round + 1 == most ? 0.3 : 1e-3) * std::abs(largest)) continue;
            if (factor < 1.5) break;
            w.resize(nodes);
            return Growth{std::move(w), shunt};
        }
    }
    return std::nullopt;
}

// Lets the disturbance grow, step by step, until nothing moves any more. Once the
// movement slows down, the steps get longer.
bool Newton::follow(const Terms& base, const std::vector<double>& guess, const Growth& growth, int side) {
    const std::vector<double> balanced = solution.volts;
    const double size = std::max(1.0, largest_magnitude(balanced));
    Terms helped = base;
    helped.shunt = growth.shunt;
    helped.shunt_to.clear();
    for (std::size_t i = 0; i < growth.volts.size(); ++i) helped.shunt_to.push_back(balanced[i + 1] + side * 1e-3 * size * growth.volts[i]);
    const auto controls = [&] {
        std::vector<double> volts{0.0};
        volts.insert(volts.end(), helped.shunt_to.begin(), helped.shunt_to.end());
        return devices_.voltages(volts);
    };
    double last_moved = 0.0;
    for (int step = 0; step < 300; ++step) {
        if (!iterate(helped, guess, controls())) {
            helped.shunt *= 4.0;
            if (helped.shunt > 1e9) return false;
            continue;
        }
        double moved = 0.0, away = 0.0;
        for (std::size_t i = 0; i < helped.shunt_to.size(); ++i) {
            moved = std::max(moved, std::abs(solution.volts[i + 1] - helped.shunt_to[i]));
            away = std::max(away, std::abs(solution.volts[i + 1] - balanced[i + 1]));
        }
        helped.shunt_to.assign(solution.volts.begin() + 1, solution.volts.end());
        if (moved <= 1e-6 * size) return away > 1e-2 * size && converge(base, guess, controls());
        if (away > 1e-2 * size && moved < last_moved) helped.shunt /= 2.0;
        last_moved = moved;
    }
    return false;
}

bool Newton::leave_balance(const Terms& base, const std::vector<double>& guess) {
    // It takes two to hold each other.
    const auto active = std::count_if(circuit_.parts.begin(), circuit_.parts.end(), [](const Part& p) { return is_transistor(p) || p.kind == PartKind::OpAmp || follows_formula(p); });
    if (active < 2 || std::none_of(circuit_.parts.begin(), circuit_.parts.end(), [](const Part& p) { return is_transistor(p) || p.kind == PartKind::CurrentByFormula; })) return false;
    const Help help = used;
    bool moved = false;
    // Each round frees at least one pair. If nothing else lasts either, keep what we have.
    for (std::ptrdiff_t round = 0; round < active; ++round) {
        const auto growth = growing();
        if (!growth) break;
        const std::vector<double> balanced = solution.volts;
        const auto restore = [&] { return iterate(base, guess, devices_.voltages(balanced)); };
        if (follow(base, guess, *growth, +1) || (restore() && follow(base, guess, *growth, -1))) {
            moved = true;
            continue;
        }
        restore();
        break;
    }
    used = help;
    return moved;
}

Diagnostic several_states() {
    return {Severity::Warning, Code::SeveralStates,
            "this circuit can rest in more than one state, as a latch does, and this is one of them; "
            "to choose one, give it an input or starting values", 0, {}, {}};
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
    return converge(base, guess, at);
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
            if (is_driven(circuit_.parts[k])) helped.offset[k] = next * base.offset[k];
        helped.formula_share = next;
        if (iterate(next == 1.0 ? base : helped, guess, at)) {
            share = next;
            at = devices_.voltages(solution.volts);
            step *= 2.0;
        } else {
            step /= 4.0;
            if (step < 1e-6) return false;
        }
    }
    return converge(base, guess, at);
}

// A real circuit always finds a state, because the charge at its nodes cannot
// jump. Imitate that: tie every node to its last voltage through a conductance
// C / step, as in a backward Euler step for a capacitor to ground, and let the
// steps grow until the conductance no longer matters. An op-amp's output has no
// use for charge at its node. It follows its curve f with a lag T instead, for which
// the same Euler step gives  y = (y_before + (step / T) f) / (1 + step / T).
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
    // The conductance at which the step is as long as the lag. With it, op-amps come
    // to life when the shunts are already weaker than any ordinary resistor.
    constexpr double lag = 1e-9;
    for (int step = 0; step < 500; ++step) {
        const int before = iterations;
        helped.opamp_share = lag / (lag + helped.shunt);
        if (iterate(helped, guess, junctions())) {
            helped.shunt_to.assign(solution.volts.begin() + 1, solution.volts.end());
            if (helped.shunt < 1e-14) return converge(base, guess, junctions());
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
    std::vector<std::string> parts;
    if (!asked_.empty()) parts = devices_.overdriven(asked_);  // empty if no attempt had even one answer
    std::string names;
    for (const std::string& p : parts) names += (names.empty() ? "" : ", ") + p;
    std::string message = "no solution found" + when;
    if (parts.empty() && !asked_.empty()) {
        for (const std::string& p : devices_.undefined(asked_)) {
            names += (names.empty() ? "" : ", ") + p;
            parts.push_back(p);
        }
        if (!parts.empty()) {
            message += ": the formula of " + names + " has no value there, because it divides by zero or takes a root or logarithm of a negative number";
            return {Severity::Error, Code::NoConvergence, std::move(message), 0, std::move(parts), {}};
        }
    }
    const auto any = [&](auto is) { return std::any_of(circuit_.parts.begin(), circuit_.parts.end(), is); };
    const bool only_opamps = !any([](const Part& p) { return p.kind == PartKind::Diode || is_transistor(p); });
    message += only_opamps && any(follows_formula)
                               ? ": the sources that follow a formula did not settle. A formula that jumps from one value to another may have no solution between them"
               : only_opamps   ? ": the op-amp outputs did not settle. Check the feedback around them"
               : parts.empty() ? ": the diode and transistor currents did not settle. Check the values, or add resistance in series with the junctions"
                             : ": nothing limits the current through " + names + "; add a resistor in series";
    return {Severity::Error, Code::NoConvergence, std::move(message), 0, std::move(parts), {}};
}

Mna::Rounding Newton::left_over() const {
    if (devices_.empty()) return {};
    const std::size_t voltages = circuit_.nodes.size() - 1;
    const std::vector<double> error = lu.solve(mismatch.by_equation);
    Mna::Rounding out{0.0, mismatch.largest};
    for (std::size_t i = 0; i < error.size(); ++i) {
        double& worst = i < voltages ? out.volts : out.amperes;
        // Written so that a NaN is kept.
        if (!(std::abs(error[i]) <= worst)) worst = std::abs(error[i]);
    }
    return out;
}

}  // namespace komvos
