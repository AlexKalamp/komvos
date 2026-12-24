#include "komvos/dc.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "komvos/lu.hpp"
#include "komvos/topology.hpp"
#include "mna.hpp"

namespace komvos {

const char* to_string(Status status) {
    switch (status) {
        case Status::Solved: return "solved";
        case Status::Warning: return "warning";
        case Status::Failed: return "failed";
    }
    return "?";
}

const char* to_string(Code code) {
    switch (code) {
        case Code::Syntax: return "syntax";
        case Code::InvalidValue: return "invalid-value";
        case Code::DuplicateName: return "duplicate-name";
        case Code::Unsupported: return "unsupported";
        case Code::EmptyCircuit: return "empty-circuit";
        case Code::NoGround: return "no-ground";
        case Code::FloatingNode: return "floating-node";
        case Code::VoltageSourceLoop: return "voltage-source-loop";
        case Code::TooLarge: return "too-large";
        case Code::InvalidTime: return "invalid-time";
        case Code::SingularMatrix: return "singular-matrix";
        case Code::Inaccurate: return "inaccurate";
        case Code::Sensitive: return "sensitive";
        case Code::StepTooSmall: return "step-too-small";
        case Code::TooManySteps: return "too-many-steps";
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

}  // namespace

DcResult solve_dc(const Circuit& circuit, const DcSettings& settings) {
    DcResult result;
    result.diagnostics = check_topology(circuit, Analysis::Dc);
    if (!result.diagnostics.empty()) return result;

    const Mna mna(circuit);
    result.unknowns = mna.size();
    if (mna.size() > settings.max_unknowns)
        return fail(std::move(result), Code::TooLarge,
                    "the circuit has " + std::to_string(mna.size()) + " unknowns; the limit is " +
                        std::to_string(settings.max_unknowns));

    const Terms terms = mna.dc_terms();
    const Matrix a = mna.matrix(terms.slope);
    const std::vector<double> zero(mna.size(), 0.0);
    const Mna::RightSide b = mna.right_side(zero, terms);
    const auto lu = Lu::factor(a);
    if (!lu)
        return fail(std::move(result), Code::SingularMatrix,
                    "the equations are singular to working precision; the part values are too far apart");
    const std::vector<double> x = lu->solve(b.values);
    if (!std::all_of(x.begin(), x.end(), [](double v) { return std::isfinite(v); }))
        return fail(std::move(result), Code::Inaccurate, "the solution overflowed; the part values are too extreme");

    const Solution solution = mna.unpack(zero, x, terms);
    const double largest_voltage = largest_magnitude(solution.volts);
    const double largest_current = largest_magnitude(solution.amperes);
    const Mna::Checks checks = mna.check(a, b, x, solution, terms, settings.equation_tolerance, largest_voltage, largest_current);
    result.equation_error = checks.equation_error;
    result.kcl_error = checks.kcl_error;
    if (!checks.passed)
        return fail(std::move(result), Code::Inaccurate,
                    "the solution does not satisfy the circuit equations closely enough");

    // Small mismatches can still hide a large error when the circuit is
    // sensitive, so estimate that too.
    result.estimated_error = mna.rounding_error(*lu, checks.equation_bound, largest_voltage, largest_current);
    if (!(result.estimated_error <= settings.fail_error))
        return fail(result, Code::Inaccurate,
                    "estimated rounding error " + number(result.estimated_error) +
                        " is too large; the part values are too far apart for a reliable answer");

    for (NodeId node = 1; node < circuit.nodes.size(); ++node)
        result.voltages.push_back({circuit.nodes[node], solution.volts[node]});
    for (std::size_t k = 0; k < circuit.parts.size(); ++k)
        result.currents.push_back({circuit.parts[k].name, circuit.parts[k].kind, solution.amperes[k]});
    result.status = Status::Solved;
    if (result.estimated_error > settings.warn_error) {
        result.status = Status::Warning;
        result.diagnostics.push_back({Severity::Warning, Code::Sensitive,
                                      "numerically sensitive circuit: estimated relative error " +
                                          number(result.estimated_error),
                                      0, {}, {}});
    }
    return result;
}

DcResult solve_dc(std::string_view netlist, const DcSettings& settings) {
    ParseResult parsed = parse_netlist(netlist);
    if (parsed.ok()) return solve_dc(parsed.circuit, settings);
    DcResult result;
    result.diagnostics = std::move(parsed.errors);
    return result;
}

}  // namespace komvos
