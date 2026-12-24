#include "komvos/dc.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

#include "komvos/lu.hpp"
#include "komvos/topology.hpp"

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
        case Code::SingularMatrix: return "singular-matrix";
        case Code::Inaccurate: return "inaccurate";
        case Code::Sensitive: return "sensitive";
    }
    return "?";
}

namespace {

// The MNA equations A x = b. The unknowns x are the voltage of every node but
// ground, then the current through every voltage source.
//   Node row:   sum of currents leaving the node through its parts = 0, with
//               the known currents of current sources moved to b.
//   Source row: V(a) - V(b) = source voltage.
struct System {
    Matrix a;
    std::vector<double> b;
    std::size_t voltages;  // number of node-voltage unknowns
};

std::size_t count_unknowns(const Circuit& circuit) {
    const auto sources = std::count_if(circuit.parts.begin(), circuit.parts.end(),
                                       [](const Part& p) { return p.kind == PartKind::VoltageSource; });
    return circuit.nodes.size() - 1 + static_cast<std::size_t>(sources);
}

System build(const Circuit& circuit) {
    const std::size_t voltages = circuit.nodes.size() - 1;
    const std::size_t n = count_unknowns(circuit);
    System s{Matrix(n), std::vector<double>(n, 0.0), voltages};

    // Ground has no row or column: its voltage is 0 by definition and its
    // current balance follows from all the others.
    const auto add = [&](NodeId row, NodeId col, double value) {
        if (row != ground && col != ground) s.a(row - 1, col - 1) += value;
    };
    std::size_t source_row = voltages;
    for (const Part& p : circuit.parts) {
        switch (p.kind) {
            case PartKind::Resistor: {
                // Current leaving a is g (Va - Vb); leaving b is the opposite.
                const double g = 1.0 / p.value;
                add(p.a, p.a, g);
                add(p.b, p.b, g);
                add(p.a, p.b, -g);
                add(p.b, p.a, -g);
                break;
            }
            case PartKind::CurrentSource:
                if (p.a != ground) s.b[p.a - 1] -= p.value;
                if (p.b != ground) s.b[p.b - 1] += p.value;
                break;
            case PartKind::VoltageSource:
                // Its current leaves a and enters b; its row fixes Va - Vb.
                if (p.a != ground) {
                    s.a(p.a - 1, source_row) += 1.0;
                    s.a(source_row, p.a - 1) += 1.0;
                }
                if (p.b != ground) {
                    s.a(p.b - 1, source_row) -= 1.0;
                    s.a(source_row, p.b - 1) -= 1.0;
                }
                s.b[source_row++] = p.value;
                break;
        }
    }
    return s;
}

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
    result.diagnostics = check_topology(circuit);
    if (!result.diagnostics.empty()) return result;

    result.unknowns = count_unknowns(circuit);
    if (result.unknowns > settings.max_unknowns)
        return fail(std::move(result), Code::TooLarge,
                    "the circuit has " + std::to_string(count_unknowns(circuit)) +
                        " unknowns; the limit is " + std::to_string(settings.max_unknowns));

    const System s = build(circuit);
    const std::size_t n = result.unknowns;
    const auto lu = Lu::factor(s.a);
    if (!lu)
        return fail(std::move(result), Code::SingularMatrix,
                    "the equations are singular to working precision; the part values are too far apart");
    const std::vector<double> x = lu->solve(s.b);
    if (!std::all_of(x.begin(), x.end(), [](double v) { return std::isfinite(v); }))
        return fail(std::move(result), Code::Inaccurate, "the solution overflowed; the part values are too extreme");

    // Published numbers, worked out from the solution part by part.
    const auto volts = [&](NodeId node) { return node == ground ? 0.0 : x[node - 1]; };
    for (NodeId node = 1; node < circuit.nodes.size(); ++node)
        result.voltages.push_back({circuit.nodes[node], volts(node)});
    std::vector<double> net(circuit.nodes.size(), 0.0);         // current leaving each node
    std::vector<double> term_size(circuit.nodes.size(), 0.0);  // size of the terms behind it
    double largest_current = 0.0;
    std::size_t source = s.voltages;
    for (const Part& p : circuit.parts) {
        double current = p.value;
        double size = std::abs(p.value);
        if (p.kind == PartKind::Resistor) {
            current = (volts(p.a) - volts(p.b)) / p.value;
            size = (std::abs(volts(p.a)) + std::abs(volts(p.b))) / p.value;
        } else if (p.kind == PartKind::VoltageSource) {
            current = x[source++];
            size = std::abs(current);
        }
        result.currents.push_back({p.name, p.kind, current});
        largest_current = std::max(largest_current, std::abs(current));
        net[p.a] += current;
        net[p.b] -= current;
        term_size[p.a] += size;
        term_size[p.b] += size;
    }

    // Check 1: Kirchhoff's current law, independent of the matrix. Ground has no
    // equation of its own: its imbalance is the sum of the rounding left at all
    // the other nodes, so its allowance is the sum of theirs.
    for (NodeId node = 1; node < circuit.nodes.size(); ++node) term_size[ground] += term_size[node];
    bool kcl_ok = true;
    for (NodeId node = 0; node < circuit.nodes.size(); ++node) {
        result.kcl_error = std::max(result.kcl_error, std::abs(net[node]));
        // Written so that a NaN fails the check.
        if (!(std::abs(net[node]) <= settings.equation_tolerance * term_size[node])) kcl_ok = false;
    }

    // Check 2: the mismatch left in each equation, relative to its terms.
    // Check 3 needs, for each equation, a bound on the rounding error in it.
    const double rounding = static_cast<double>(n + 1) * std::numeric_limits<double>::epsilon();
    std::vector<double> equation_bound(n);
    bool equations_ok = true;
    for (std::size_t i = 0; i < n; ++i) {
        double mismatch = -s.b[i], size = std::abs(s.b[i]);
        for (std::size_t j = 0; j < n; ++j) {
            mismatch += s.a(i, j) * x[j];
            size += std::abs(s.a(i, j) * x[j]);
        }
        if (size > 0.0) result.equation_error = std::max(result.equation_error, std::abs(mismatch) / size);
        if (!(std::abs(mismatch) <= settings.equation_tolerance * size)) equations_ok = false;
        equation_bound[i] = std::abs(mismatch) + rounding * size;
    }
    if (!kcl_ok || !equations_ok)
        return fail(std::move(result), Code::Inaccurate,
                    "the solution does not satisfy the circuit equations closely enough");

    // Check 3: small mismatches can still hide a large error in x when the
    // circuit is sensitive. Estimate that error, comparing voltages with the
    // largest voltage and currents with the largest current.
    double largest_voltage = 0.0;
    for (const NodeVoltage& v : result.voltages) largest_voltage = std::max(largest_voltage, std::abs(v.volts));
    std::vector<double> scale(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double largest = i < s.voltages ? largest_voltage : largest_current;
        scale[i] = largest > 0.0 ? 1.0 / largest : 1.0;
    }
    result.estimated_error = lu->error_bound(equation_bound, scale);

    if (!(result.estimated_error <= settings.fail_error))
        return fail(result, Code::Inaccurate,
                    "estimated rounding error " + number(result.estimated_error) + " is too large; the part values are too far apart for a reliable answer");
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
