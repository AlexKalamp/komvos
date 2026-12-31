#include "komvos/sweep.hpp"
#include "komvos/explain.hpp"

#include <algorithm>
#include <utility>

#include "capture.hpp"
#include "small_signal.hpp"

namespace komvos {
namespace {

std::vector<Equations::Unknown> unknowns(const Circuit& circuit, const Mna& mna) {
    std::vector<Equations::Unknown> out;
    for (std::size_t n = 1; n < circuit.nodes.size(); ++n) out.push_back({circuit.nodes[n], true});
    for (std::size_t k = 0; k < circuit.parts.size(); ++k)
        if (mna.branch_row(k)) out.push_back({circuit.parts[k].name, false});
    return out;
}

void add_matrix(Equations& out, const Mna& mna, const std::vector<Complex>& slope,
                const std::vector<ComplexTransistorLine>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<Complex>& mutual) {
    for (const Mna::Entry& e : mna.entries(slope, transistors, formulas, mutual)) out.entries.push_back({e.part, e.row, e.col, e.value});
}

// The known side, one part at a time. A line i = slope (v - start) + offset has
// the known part "offset - slope start". In a node's equation it leaves the node,
// and moves to the other side of the equals sign.
void add_known(Equations& out, const Circuit& circuit, const Mna& mna, const Terms& terms) {
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
        const Part& p = circuit.parts[k];
        const auto add = [&](std::size_t row, double value) {
            if (value != 0.0) out.entries.push_back({p.name, row, mna.size(), value});
        };
        const auto leaves = [&](NodeId node, double amperes) {
            if (node != ground) add(node - 1, -amperes);
        };
        if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[transistor++];
            const double collector = t.collector - t.collector_vbe * t.vbe - t.collector_vbc * t.vbc;
            const double base = t.base - t.base_vbe * t.vbe - t.base_vbc * t.vbc;
            leaves(p.a, collector);
            leaves(p.b, base);
            leaves(p.c, -collector - base);
            continue;
        }
        double known = terms.offset[k] - terms.slope[k] * terms.start[k];
        if (follows_formula(p)) {
            const FormulaLine& f = terms.formulas[formula++];
            known = f.value;
            for (std::size_t j = 0; j < f.at.size(); ++j) known -= f.slopes[j] * f.at[j];
        }
        for (std::size_t c = 0; c < circuit.couplings.size(); ++c) {
            const Coupling& pair = circuit.couplings[c];
            if (pair.first == k) known -= terms.mutual[c] * terms.start[pair.second];
            if (pair.second == k) known -= terms.mutual[c] * terms.start[pair.first];
        }
        if (const auto row = mna.branch_row(k)) {
            add(*row, known);
        } else {
            leaves(p.a, known);
            leaves(p.b, -known);
        }
    }
}

Equations from_capture(const Circuit& circuit, const Capture& capture, Status status, std::vector<Diagnostic> diagnostics) {
    Equations out;
    out.status = status;
    out.diagnostics = std::move(diagnostics);
    if (status == Status::Failed) return out;
    const Mna mna(circuit, capture.capacitor_branches);
    out.unknowns = unknowns(circuit, mna);
    std::vector<ComplexTransistorLine> transistors;
    for (const TransistorLine& t : capture.terms.transistors)
        transistors.push_back({t.vbe, t.vbc, t.collector, t.base, t.collector_vbe, t.collector_vbc, t.base_vbe, t.base_vbc});
    add_matrix(out, mna, {capture.terms.slope.begin(), capture.terms.slope.end()}, transistors, capture.terms.formulas, {capture.terms.mutual.begin(), capture.terms.mutual.end()});
    add_known(out, circuit, mna, capture.terms);
    out.solution.assign(capture.solution.volts.begin() + 1, capture.solution.volts.end());
    for (std::size_t k = 0; k < circuit.parts.size(); ++k)
        if (mna.branch_row(k)) out.solution.emplace_back(capture.solution.amperes[mna.first_current(k)]);
    out.iterations = capture.iterations;
    out.time = capture.time;
    out.step = capture.step;
    out.method = capture.method;
    return out;
}

}  // namespace

Equations explain_dc(const Circuit& circuit, const DcSettings& settings) {
    Capture capture;
    DcResult r = solve_dc(circuit, settings, &capture);
    return from_capture(circuit, capture, r.status, std::move(r.diagnostics));
}

Equations explain_dc_sweep(const Circuit& circuit, const DcCommand& sweep, double value, const DcSettings& settings) {
    const std::vector<double> values = sweep_values(sweep, DcSweepSettings{}.max_points);
    std::vector<double> volts;  // of the last answer
    Logic::State logic;
    double nearest = INFINITY;
    for (double v : values) nearest = std::min(nearest, std::abs(v - value));
    for (double v : values) {
        Circuit now = circuit;
        set_value(now, sweep.target, v);
        Capture capture;
        DcResult r = solve_dc(now, settings, &capture, volts, volts.empty() ? nullptr : &logic);
        if (std::abs(v - value) == nearest) return from_capture(now, capture, r.status, std::move(r.diagnostics));
        volts = capture.solution.volts;
        logic = capture.logic;
    }
    return {};
}

Equations explain_transient(const Circuit& circuit, const TransientSettings& settings, double time) {
    Capture capture;
    capture.time = std::min(time, settings.stop);
    // At time zero, a run from the DC solution has nothing else to show.
    if (settings.start == Start::SteadyState && time <= 0.0) return explain_dc(circuit, settings.checks);
    TransientResult r = solve_transient(circuit, settings, &capture);
    return from_capture(circuit, capture, r.status, std::move(r.diagnostics));
}

Equations explain_ac(const Circuit& circuit, double frequency, const DcSettings& settings) {
    Equations out;
    SmallSignal signal(circuit);
    if (!signal.prepare(settings, out.diagnostics)) return out;
    const auto point = signal.solve(frequency, settings);
    if (!point) {
        out.diagnostics = {*signal.failure};
        return out;
    }
    out.status = out.diagnostics.empty() ? Status::Solved : Status::Warning;
    const Mna& mna = signal.mna(point->capacitor_branches);
    out.unknowns = unknowns(circuit, mna);
    add_matrix(out, mna, signal.slopes(frequency, point->capacitor_branches), signal.transistors(frequency), signal.formulas(), signal.mutual(frequency));
    for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
        const Part& p = circuit.parts[k];
        if (!is_source(p) || p.ac_amplitude == 0.0) continue;
        if (const auto row = mna.branch_row(k)) {
            out.entries.push_back({p.name, *row, mna.size(), signal.source(k)});
            continue;
        }
        if (p.a != ground) out.entries.push_back({p.name, p.a - 1, mna.size(), -signal.source(k)});
        if (p.b != ground) out.entries.push_back({p.name, p.b - 1, mna.size(), signal.source(k)});
    }
    out.solution = point->unknowns;
    return out;
}

}  // namespace komvos
