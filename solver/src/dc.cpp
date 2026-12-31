#include "komvos/dc.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "capture.hpp"
#include "komvos/lu.hpp"
#include "komvos/topology.hpp"
#include "mna.hpp"
#include "newton.hpp"

namespace komvos {

const char* to_string(Status status) {
    switch (status) {
        case Status::Solved: return "solved";
        case Status::Warning: return "warning";
        case Status::Failed: return "failed";
    }
    return "?";
}

const char* to_string(Help help) {
    switch (help) {
        case Help::None: return "none";
        case Help::GminStepping: return "gmin-stepping";
        case Help::SourceStepping: return "source-stepping";
        case Help::Settling: return "settling";
    }
    return "?";
}

const char* to_string(Code code) {
    switch (code) {
        case Code::Syntax: return "syntax";
        case Code::InvalidValue: return "invalid-value";
        case Code::DuplicateName: return "duplicate-name";
        case Code::Unsupported: return "unsupported";
        case Code::UnknownModel: return "unknown-model";
        case Code::UnknownPart: return "unknown-part";
        case Code::EmptyCircuit: return "empty-circuit";
        case Code::NoGround: return "no-ground";
        case Code::FloatingNode: return "floating-node";
        case Code::VoltageSourceLoop: return "voltage-source-loop";
        case Code::TooLarge: return "too-large";
        case Code::InvalidTime: return "invalid-time";
        case Code::InvalidFrequency: return "invalid-frequency";
        case Code::NoAcSource: return "no-ac-source";
        case Code::NoConvergence: return "no-convergence";
        case Code::SingularMatrix: return "singular-matrix";
        case Code::Inaccurate: return "inaccurate";
        case Code::Sensitive: return "sensitive";
        case Code::StepTooSmall: return "step-too-small";
        case Code::TooManySteps: return "too-many-steps";
        case Code::Unrealistic: return "unrealistic";
        case Code::SeveralStates: return "several-states";
        case Code::NotSettled: return "not-settled";
        case Code::NoSteadyState: return "no-steady-state";
    }
    return "?";
}

namespace {

DcResult fail(DcResult result, Code code, std::string message) {
    result.status = Status::Failed;
    result.voltages.clear();
    result.currents.clear();
    result.diagnostics.push_back({Severity::Error, code, std::move(message), 0, {}, {}});
    return result;
}

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1e", value);
    return text;
}

DcResult solve_still(const Circuit& circuit, const DcSettings& settings, Capture* capture, const std::vector<double>& from);

}  // namespace

DcResult solve_dc(const Circuit& circuit, const DcSettings& settings) { return solve_dc(circuit, settings, nullptr); }

DcResult solve_dc(const Circuit& given, const DcSettings& settings, Capture* capture, const std::vector<double>& from, const Logic::State* logic) {
    if (given.chips.empty()) return solve_still(given, settings, capture, from);
    // The outputs decide the voltages, and the voltages the outputs. Try until they agree.
    Circuit circuit = given;
    Logic chips(circuit);
    if (logic) chips.set(*logic, circuit);
    DcResult result;
    Capture working;
    const Logic::Rest rest = chips.settle(circuit, [&]() -> std::optional<std::vector<double>> {
        working = {};
        result = solve_still(circuit, settings, &working, from);
        if (result.status == Status::Failed) return std::nullopt;
        return working.solution.volts;
    });
    if (rest == Logic::Rest::Failed) return result;
    working = {};
    result = solve_still(circuit, settings, &working, from);
    working.logic = chips.state();
    if (capture) *capture = std::move(working);
    if (result.status == Status::Failed) return result;
    if (rest == Logic::Rest::None) {
        DcResult failed;
        failed.unknowns = result.unknowns;
        failed.diagnostics.push_back(no_steady_state(chips.restless()));
        return failed;
    }
    chips.restart_traces();
    result.logic = chips.traces();
    if (rest == Logic::Rest::Several && std::none_of(result.diagnostics.begin(), result.diagnostics.end(), [](const Diagnostic& d) { return d.code == Code::SeveralStates; })) {
        result.status = Status::Warning;
        result.diagnostics.push_back(several_states());
    }
    return result;
}

namespace {

// With every logic output held as it is in the circuit.
DcResult solve_still(const Circuit& circuit, const DcSettings& settings, Capture* capture, const std::vector<double>& from) {
    DcResult result;
    result.diagnostics = check_topology(circuit, Analysis::Dc);
    if (!result.diagnostics.empty()) return result;

    const Mna mna(circuit);
    result.unknowns = mna.size();
    if (mna.size() > settings.max_unknowns)
        return fail(std::move(result), Code::TooLarge,
                    "the circuit has " + std::to_string(mna.size()) + " unknowns; the limit is " +
                        std::to_string(settings.max_unknowns));

    const std::vector<double> zero(mna.size(), 0.0);
    Newton newton(circuit, mna, settings);
    if (capture) newton.record = &capture->iterations;
    const auto from_last = [&] {
        if (from.empty() || newton.devices().empty()) return false;
        if (newton.solve(mna.dc_terms(), zero, newton.devices().voltages(from), false)) return true;
        // The state is gone, or far away. Let the circuit find its own way from there, as a real one does.
        std::vector<double> charged(mna.size(), 0.0);
        std::copy(from.begin() + 1, from.end(), charged.begin());
        return newton.solve_by_settling(mna.dc_terms(), charged);
    };
    const bool solved = from_last() || newton.solve(mna.dc_terms(), zero, newton.devices().starting_point(), true);
    const bool several = solved && newton.leave_balance(mna.dc_terms(), zero);
    result.iterations = newton.iterations;
    result.help = newton.used;
    if (!solved && newton.failure == Code::NoConvergence) {
        result.diagnostics.push_back(newton.explain());
        return result;
    }
    if (!solved && newton.failure == Code::SingularMatrix)
        return fail(std::move(result), Code::SingularMatrix,
                    std::string("the equations are singular to working precision: the part values are too far apart") +
                        (std::any_of(circuit.parts.begin(), circuit.parts.end(), [](const Part& p) { return follows_formula(p) || follows_voltage(p) || follows_current(p); })
                             ? ", or a controlled source leaves a voltage undecided" : ""));
    if (!solved)
        return fail(std::move(result), Code::Inaccurate, "the solution overflowed; the part values are too extreme");

    Solution solution = newton.solution;
    const double largest_voltage = largest_magnitude(solution.volts);
    const double largest_current = largest_magnitude(solution.amperes);
    const auto check = [&] {
        return mna.check(newton.matrix, newton.right_side, newton.change, solution, newton.terms,
                         settings.equation_tolerance, largest_voltage, largest_current);
    };
    Mna::Checks checks = check();
    if (!checks.passed) {
        newton.refine();
        checks = check();
    }
    if (!newton.devices().empty()) checks.kcl_error += largest_magnitude(newton.mismatch.total);
    result.equation_error = checks.equation_error;
    result.kcl_error = checks.kcl_error;
    if (!checks.passed)
        return fail(std::move(result), Code::Inaccurate,
                    "the solution does not satisfy the circuit equations closely enough");

    // Small mismatches can still hide a large error when the circuit is
    // sensitive, so estimate that too.
    const bool junctions = !newton.devices().empty();
    const double volts = junctions ? std::max(largest_voltage, dust_scale) : largest_voltage;
    const double amperes = junctions ? std::max(largest_current, leakage_scale(largest_voltage)) : largest_current;
    result.estimated_error = mna.rounding_error(newton.lu, checks.equation_bound, volts, amperes);
    if (junctions) {
        const Mna::Rounding more = newton.left_over();
        result.estimated_error += std::max(more.volts / volts, more.amperes / amperes);
    }
    if (!junctions && !(result.estimated_error <= settings.fail_error)) {
        const Mna::Rounding error = mna.rounding(newton.lu, checks.equation_bound, solution);
        const Sizes sizes = sizes_that_matter(circuit, volts, amperes, error.volts, error.amperes);
        if (sizes.no_volts || sizes.no_amperes) {
            result.estimated_error = std::max(error.volts / sizes.volts, error.amperes / sizes.amperes);
            // What is lost in the rounding is reported as the zero it stands for.
            if (sizes.no_volts) std::fill(solution.volts.begin(), solution.volts.end(), 0.0);
            if (sizes.no_amperes) std::fill(solution.amperes.begin(), solution.amperes.end(), 0.0);
        }
    }
    if (!(result.estimated_error <= settings.fail_error))
        return fail(result, Code::Inaccurate,
                    "estimated rounding error " + number(result.estimated_error) +
                        " is too large; the part values are too far apart for a reliable answer");

    const Shown shown(circuit);
    for (std::size_t n = 0; n < shown.nodes.size(); ++n) result.voltages.push_back({shown.node_names[n], solution.volts[shown.nodes[n]]});
    for (std::size_t k = 0; k < shown.currents.size(); ++k)
        result.currents.push_back({shown.current_names[k].part, shown.current_names[k].kind, solution.amperes[shown.currents[k]]});
    if (capture) {
        capture->terms = newton.terms;
        capture->solution = solution;
    }
    result.status = Status::Solved;
    if (result.estimated_error > settings.warn_error) {
        result.status = Status::Warning;
        result.diagnostics.push_back({Severity::Warning, Code::Sensitive,
                                      "numerically sensitive circuit: estimated relative error " +
                                          number(result.estimated_error),
                                      0, {}, {}});
    }
    if (several) {
        result.status = Status::Warning;
        result.diagnostics.push_back(several_states());
    }
    for (Diagnostic& d : unrealistic_junctions(circuit, solution.amperes, volts_across(circuit, solution.volts))) {
        result.status = Status::Warning;
        result.diagnostics.push_back(std::move(d));
    }
    return result;
}

}  // namespace

DcResult solve_dc(std::string_view netlist, const DcSettings& settings) {
    ParseResult parsed = parse_netlist(netlist);
    if (parsed.ok()) return solve_dc(parsed.circuit, settings);
    DcResult result;
    result.diagnostics = std::move(parsed.errors);
    return result;
}

}  // namespace komvos
