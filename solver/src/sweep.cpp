#include "komvos/sweep.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#include "capture.hpp"
#include "komvos/topology.hpp"
#include "komvos/transient.hpp"

namespace komvos {
namespace {

// A number from 0 to 1 that depends on the seed, run and name only. First mixes the name in (FNV-1a), then
// stirs all bits (the end of SplitMix64). Written out here because C++ libraries differ in their random
// distributions, and a shared link has to show the same circuits everywhere.
double pick(std::uint32_t seed, std::uint64_t run, const std::string& name) {
    std::uint64_t x = 0xcbf29ce484222325u;
    for (char c : name) {
        const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        x = (x ^ static_cast<unsigned char>(lower)) * 0x100000001b3u;
    }
    for (std::uint64_t more : {std::uint64_t{seed}, run}) {
        x += 0x9e3779b97f4a7c15u * (more + 1);
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9u;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebu;
        x ^= x >> 31;
    }
    return static_cast<double>(x >> 11) * 0x1p-53;
}

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", value);
    return text;
}

double value_of(const Circuit& circuit, const SweepTarget& target) {
    const Part& p = circuit.parts[target.part];
    return p.kind == PartKind::VoltageSource || p.kind == PartKind::CurrentSource ? value_at(p.waveform, 0.0) : p.value;
}

}  // namespace

void set_value(Circuit& circuit, const SweepTarget& target, double value) {
    Part& part = circuit.parts[target.part];
    if (target.second) {
        Part& other = circuit.parts[*target.second];
        const double total = part.value + other.value;
        // As in a real one, a little is left at the very ends.
        part.value = total * std::max(1.0 - value / 100.0, 1e-4);
        other.value = total * std::max(value / 100.0, 1e-4);
    } else if (part.kind == PartKind::VoltageSource || part.kind == PartKind::CurrentSource) {
        part.waveform = Dc{value};
    } else {
        // M = k sqrt(L1 L2), and k is a matter of how the coils are placed.
        if (part.kind == PartKind::Inductor)
            for (Coupling& c : circuit.couplings)
                if (c.first == target.part || c.second == target.part) c.mutual *= std::sqrt(value / part.value);
        part.value = value;
    }
}

Circuit with_run(const Circuit& circuit, const Run& run) {
    Circuit out = circuit;
    for (const auto& [target, value] : run.values) set_value(out, target, value);
    return out;
}

std::vector<Run> runs(const ParseResult& parsed) {
    std::vector<Run> out;
    if (parsed.step)
        for (double v : parsed.step->values) out.push_back({{{parsed.step->target, v}}});
    else
        out.emplace_back();
    if (parsed.tolerance)
        for (std::size_t run = 1; run <= parsed.tolerance->runs; ++run) {
            Run one;
            for (const auto& [target, share] : parsed.tolerance->parts)
                one.values.emplace_back(target, value_of(parsed.circuit, target) *
                                                    (1.0 + share * (2.0 * pick(parsed.tolerance->seed, run, target.name) - 1.0)));
            out.push_back(std::move(one));
        }
    return out;
}

double suggest_stop_time(const Circuit& circuit, const std::vector<Run>& runs) {
    double longest = 0.0;
    for (const Run& run : runs) longest = std::max(longest, suggest_stop_time(with_run(circuit, run)));
    return longest;
}

std::vector<double> sweep_values(const DcCommand& sweep, std::size_t most) {
    const double steps = sweep.stop == sweep.start ? 0.0 : (sweep.stop - sweep.start) / sweep.step;
    if (!(steps >= 0.0) || !(steps < static_cast<double>(most))) return {};
    // A hair under a whole number of steps is rounding.
    const double whole = std::floor(steps + 1e-6);
    std::vector<double> out;
    for (double i = 0.0; i <= whole; ++i) {
        const double value = sweep.start + i * sweep.step;
        // 0.3 - 3 * 0.1 is not quite zero, and would look odd in a table.
        out.push_back(std::abs(value) < 1e-12 * std::abs(sweep.step) ? 0.0 : value);
    }
    if (std::abs(steps - whole) <= 1e-6) out.back() = sweep.stop;
    return out;
}

DcSweepResult solve_dc_sweep(const Circuit& original, const DcCommand& sweep, const DcSweepSettings& settings) {
    DcSweepResult result;
    result.diagnostics = check_topology(original, Analysis::Dc);
    if (!result.diagnostics.empty()) return result;
    const Shown shown(original);
    const std::size_t signals = shown.nodes.size() + shown.currents.size();
    const std::size_t most = std::min(settings.max_points, settings.max_values / std::max<std::size_t>(1, signals));
    result.values = sweep_values(sweep, most);
    if (result.values.empty()) {
        result.diagnostics.push_back({Severity::Error, Code::TooManySteps, "this sweep needs more than " + std::to_string(most) +
                                          " points; choose larger steps", 0, {}, {}});
        return result;
    }
    const std::size_t points = result.values.size();
    const double gap = std::numeric_limits<double>::quiet_NaN();
    result.voltages.assign(shown.nodes.size(), std::vector<double>(points, gap));
    result.currents.assign(shown.currents.size(), std::vector<double>(points, gap));
    result.nodes = shown.node_names;
    for (const CurrentName& c : shown.current_names) {
        result.parts.push_back(c.part);
        result.kinds.push_back(c.kind);
    }

    // The unit of what is swept, for messages.
    const PartKind kind = original.parts[sweep.target.part].kind;
    const std::string unit = sweep.target.second ? "%" : kind == PartKind::VoltageSource ? " V" : kind == PartKind::CurrentSource ? " A"
                             : kind == PartKind::Resistor ? " ohm" : kind == PartKind::Capacitor ? " F" : " H";
    Capture last;  // the latest answer; empty at first, and after a failure
    std::vector<Diagnostic> found;
    for (std::size_t i = 0; i < points; ++i) {
        Circuit circuit = original;  // afresh, because a slider's end changes the total a little
        set_value(circuit, sweep.target, result.values[i]);
        Capture now;
        const DcResult dc = solve_dc(circuit, settings.checks, &now, last.solution.volts, last.solution.volts.empty() ? nullptr : &last.logic);
        for (const Diagnostic& d : dc.diagnostics) {
            // The same problem at a hundred points is one problem.
            if (std::any_of(found.begin(), found.end(), [&](const Diagnostic& f) { return f.code == d.code && f.severity == d.severity; })) continue;
            found.push_back(d);
            // At a sensitive or failing point, say which one.
            found.back().message = "at " + sweep.target.name + " = " + number(result.values[i]) + unit + ": " + d.message;
        }
        if (dc.status == Status::Failed) {
            ++result.failed;
            last = {};
            continue;
        }
        for (std::size_t n = 0; n < dc.voltages.size(); ++n) result.voltages[n][i] = dc.voltages[n].volts;
        for (std::size_t k = 0; k < dc.currents.size(); ++k) result.currents[k][i] = dc.currents[k].amperes;
        result.kcl_error = std::max(result.kcl_error, dc.kcl_error);
        result.estimated_error = std::max(result.estimated_error, dc.estimated_error);
        last = std::move(now);
    }
    result.diagnostics = std::move(found);
    if (result.failed == points) {
        DcSweepResult failed;
        failed.diagnostics = std::move(result.diagnostics);
        return failed;
    }
    result.status = result.diagnostics.empty() ? Status::Solved : Status::Warning;
    return result;
}

}  // namespace komvos
