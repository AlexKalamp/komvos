#include "komvos/ac.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <utility>

#include "capture.hpp"
#include "devices.hpp"
#include "komvos/topology.hpp"
#include "small_signal.hpp"

namespace komvos {
namespace {

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1e", value);
    return text;
}

double largest(const std::vector<Complex>& values) {
    double most = 0.0;
    for (Complex v : values) most = std::max(most, std::abs(v));
    return most;
}

}  // namespace

bool SmallSignal::prepare(const DcSettings& settings, std::vector<Diagnostic>& diagnostics) {
    // Capacitors and inductors both have a finite resistance to a sine, as in a
    // transient step.
    diagnostics = check_topology(circuit_, Analysis::Transient);
    if (!diagnostics.empty()) return false;
    plain_lu_.emplace(settings.linear);
    branches_lu_.emplace(settings.linear);
    if (plain_.size() > settings.max_unknowns) {
        diagnostics.push_back({Severity::Error, Code::TooLarge, "the circuit has " + std::to_string(plain_.size()) +
                                   " unknowns; the limit is " + std::to_string(settings.max_unknowns), 0, {}, {}});
        return false;
    }
    std::vector<std::string> sources;
    bool any = false;
    for (const Part& p : circuit_.parts) {
        if (!is_source(p)) continue;
        sources.push_back(p.name);
        any |= p.ac_amplitude != 0.0;
    }
    if (!any) {
        diagnostics.push_back({Severity::Error, Code::NoAcSource,
                               sources.empty() ? "AC needs a source with an AC amplitude, and this circuit has no source"
                                               : "no source has an AC amplitude; give one to the source that is the input, such as 1 V",
                               0, std::move(sources), {}});
        return false;
    }
    const Devices devices(circuit_);
    if (devices.empty() && circuit_.chips.empty()) return true;  // the DC solution would change nothing
    Capture working;  // has the nodes inside parts too
    DcResult dc = solve_dc(circuit_, settings, &working);
    diagnostics = std::move(dc.diagnostics);
    if (dc.status == Status::Failed) return false;
    if (!circuit_.chips.empty()) {
        Logic(circuit_).set(working.logic, circuit_);
        if (devices.empty()) return true;
    }
    const std::vector<double>& volts = working.solution.volts;
    Terms terms = plain_.dc_terms();
    devices.linearise(devices.voltages(volts), terms);
    curve_slopes_ = std::move(terms.slope);
    lines_ = std::move(terms.transistors);
    formulas_ = std::move(terms.formulas);
    const std::vector<Charge> charges = devices.charges(devices.voltages(volts));
    std::size_t j = 0;
    for (const Part& p : circuit_.parts) {
        diode_capacitances_.push_back(p.kind == PartKind::Diode ? charges[j].farads : 0.0);
        if (is_transistor(p)) gate_capacitances_.insert(gate_capacitances_.end(), {charges[j].farads, charges[j + 1].farads, charges[j].across});
        j += curve_voltages(p);
    }
    return true;
}

Complex SmallSignal::source(std::size_t k) const {
    const Part& p = circuit_.parts[k];
    return std::polar(p.ac_amplitude, p.ac_phase * std::numbers::pi / 180.0);
}

std::vector<ComplexTransistorLine> SmallSignal::transistors(double frequency) const {
    const double w = 2.0 * std::numbers::pi * frequency;
    std::vector<ComplexTransistorLine> out;
    for (std::size_t q = 0; q < lines_.size(); ++q) {
        const TransistorLine& t = lines_[q];
        const Complex be(0.0, w * gate_capacitances_[3 * q]), bc(0.0, w * gate_capacitances_[3 * q + 1]), across(0.0, w * gate_capacitances_[3 * q + 2]);
        out.push_back({t.vbe, t.vbc, t.collector, t.base, t.collector_vbe, t.collector_vbc - bc, t.base_vbe + be, t.base_vbc + bc + across});
    }
    return out;
}

std::vector<Complex> SmallSignal::mutual(double frequency) const {
    std::vector<Complex> out;
    for (const Coupling& c : circuit_.couplings) out.emplace_back(0.0, 2.0 * std::numbers::pi * frequency * c.mutual);
    return out;
}

std::vector<Complex> SmallSignal::slopes(double frequency, bool capacitor_branches) const {
    const double w = 2.0 * std::numbers::pi * frequency;
    std::vector<Complex> out;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        switch (p.kind) {
            case PartKind::Resistor: out.emplace_back(1.0 / p.value); break;
            case PartKind::Switch:
            case PartKind::LogicOutput: out.emplace_back(p.value); break;
            case PartKind::Capacitor: out.push_back(capacitor_branches ? Complex(0.0, -1.0 / (w * p.value)) : Complex(0.0, w * p.value)); break;
            case PartKind::Inductor: out.emplace_back(0.0, w * p.value); break;
            case PartKind::Diode: out.emplace_back(curve_slopes_[k], w * diode_capacitances_[k]); break;
            case PartKind::OpAmp: {
                // Its output lags behind: see Devices.
                const double lag = p.model.bandwidth > 0.0 ? frequency / p.model.bandwidth : 0.0;
                out.push_back(curve_slopes_[k] / Complex(1.0, curve_slopes_[k] * lag));
                break;
            }
            case PartKind::OutputStage: out.emplace_back(curve_slopes_[k]); break;
            case PartKind::VoltageByVoltage:
            case PartKind::CurrentByVoltage:
            case PartKind::CurrentByCurrent:
            case PartKind::VoltageByCurrent: out.emplace_back(p.value); break;
            default: out.emplace_back(0.0);
        }
    }
    return out;
}

std::optional<SmallSignal::Point> SmallSignal::solve(double frequency, const DcSettings& settings) {
    auto point = solve(frequency, settings, false);
    if (point && point->estimated_error <= settings.warn_error) return point;
    auto better = solve(frequency, settings, true);
    if (better && point && point->estimated_error < better->estimated_error) return point;
    return better;
}

std::optional<SmallSignal::Point> SmallSignal::solve(double frequency, const DcSettings& settings, bool capacitor_branches) {
    const Mna& mna = this->mna(capacitor_branches);
    const auto fail = [&](Code code, const std::string& message) {
        failure = Diagnostic{Severity::Error, code, message, 0, {}, {}};
        return std::nullopt;
    };
    const std::string at = " at " + number(frequency) + " Hz";
    const std::string advice = "; a coil and capacitor without resistance resonate without limit, and part values can be too far apart";
    const std::size_t size = mna.size(), voltages = circuit_.nodes.size() - 1;
    const std::vector<Complex> slope = slopes(frequency, capacitor_branches);
    const std::vector<ComplexTransistorLine> lines = transistors(frequency);
    const ComplexSparseMatrix a = mna.ac_matrix(slope, lines, formulas_, mutual(frequency));
    std::vector<Complex> b(size);
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::VoltageSource) b[*mna.branch_row(k)] = source(k);
        if (p.kind != PartKind::CurrentSource) continue;
        if (p.a != ground) b[p.a - 1] -= source(k);
        if (p.b != ground) b[p.b - 1] += source(k);
    }
    ComplexFactors& lu = capacitor_branches ? *branches_lu_ : *plain_lu_;
    if (!lu.factor(a)) return fail(Code::SingularMatrix, "the equations have no usable solution" + at + advice);

    Point point;
    point.capacitor_branches = capacitor_branches;
    // Always refined: a wide sweep meets part values at every ratio.
    const std::vector<Complex>& x = point.unknowns = lu.solve_refined(a, b);
    if (!std::all_of(x.begin(), x.end(), [](Complex v) { return std::isfinite(std::abs(v)); }))
        return fail(Code::Inaccurate, "the solution overflowed" + at + advice);
    point.volts.assign(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(voltages));
    point.volts.insert(point.volts.begin(), Complex{});
    const std::vector<Complex>& v = point.volts;
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (is_transistor(p)) {
            const ComplexTransistorLine& t = lines[transistor++];
            const Complex vbe = v[p.b] - v[p.c], vbc = v[p.b] - v[p.a];
            const Complex collector = t.collector_vbe * vbe + t.collector_vbc * vbc, base = t.base_vbe * vbe + t.base_vbc * vbc;
            point.amperes.insert(point.amperes.end(), {collector, base, -collector - base});
        } else if (p.kind == PartKind::CurrentByFormula) {
            const FormulaLine& f = formulas_[formula++];
            Complex amperes;
            for (std::size_t j = 0; j < p.follows.size(); ++j) amperes += f.slopes[j] * (v[p.follows[j].plus] - v[p.follows[j].minus]);
            point.amperes.push_back(amperes);
        } else if (const auto row = mna.branch_row(k)) {
            formula += follows_formula(p);
            point.amperes.push_back(x[*row]);
        } else if (is_controlled(p)) {
            point.amperes.push_back(slope[k] * (p.kind == PartKind::CurrentByVoltage ? v[p.c] - v[p.d] : x[*mna.branch_row(p.control)]));
        } else {
            point.amperes.push_back(p.kind == PartKind::CurrentSource ? source(k) : slope[k] * (v[p.a] - v[p.b]));
        }
    }

    // The same checks as for DC: every equation, and separately Kirchhoff's
    // current law, may miss by a small share of their terms or by rounding.
    const double epsilon = static_cast<double>(size + 1) * std::numeric_limits<double>::epsilon();
    const double most_volts = largest(point.volts), most_amperes = largest(point.amperes);
    bool passed = true;
    std::vector<Complex> net(circuit_.nodes.size());
    std::vector<double> terms(circuit_.nodes.size(), most_amperes);
    const auto leave = [&](NodeId node, Complex amperes, double term) {
        net[node] += amperes;
        terms[node] += term;
    };
    transistor = formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const std::size_t first = mna.first_current(k);
        if (is_transistor(p)) {
            const ComplexTransistorLine& t = lines[transistor++];
            const double conductance = t.steepness();
            const NodeId nodes[] = {p.a, p.b, p.c};
            for (std::size_t i = 0; i < 3; ++i) leave(nodes[i], point.amperes[first + i], conductance * most_volts);
        } else {
            double steepest = 0.0;
            if (follows_formula(p))
                for (double s : formulas_[formula++].slopes) steepest += std::abs(s);
            const double term = mna.branch_row(k) ? 0.0 : p.kind == PartKind::CurrentByFormula ? steepest * most_volts : std::abs(slope[k]) * (p.kind == PartKind::CurrentByCurrent ? most_amperes : most_volts);
            const auto [from, to] = current_path(p);
            leave(from, point.amperes[first], term);
            leave(to, -point.amperes[first], term);
        }
    }
    double all = 0.0;
    for (double t : terms) all += t;
    terms[ground] = all;  // its imbalance is the sum of all the others
    for (std::size_t n = 0; n < net.size(); ++n) {
        point.kcl_error = std::max(point.kcl_error, std::abs(net[n]));
        // Written so that a NaN fails.
        if (!(std::abs(net[n]) <= 16.0 * epsilon * terms[n])) passed = false;
    }
    std::vector<double> bound(size), scale(size);
    for (std::size_t i = 0; i < size; ++i) {
        Complex mismatch = -b[i];
        double term = std::abs(b[i]), rounding = 0.0;
        for (std::size_t k = a.begin(i); k < a.end(i); ++k) {
            const std::size_t j = a.column(k);
            mismatch += a.value(k) * x[j];
            term += std::abs(a.value(k) * x[j]);
            rounding += std::abs(a.value(k)) * (j < voltages ? most_volts : most_amperes);
        }
        if (!(std::abs(mismatch) <= std::max(settings.equation_tolerance * term, 16.0 * epsilon * rounding))) passed = false;
        bound[i] = std::abs(mismatch) + epsilon * term;
        const double size_of_kind = i < voltages ? most_volts : most_amperes;
        scale[i] = size_of_kind > 0.0 ? 1.0 / size_of_kind : 1.0;
    }
    if (!passed) return fail(Code::Inaccurate, "the solution does not satisfy the circuit equations closely enough" + at + advice);
    point.estimated_error = lu.error_bound(bound, scale);
    if (!(point.estimated_error <= settings.fail_error)) {
        const auto error = [&](bool of_volts) {
            for (std::size_t i = 0; i < size; ++i) scale[i] = (i < voltages) == of_volts ? 1.0 : 0.0;
            return lu.error_bound(bound, scale);
        };
        const double volts = error(true);
        double amperes = error(false);
        for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
            if (circuit_.parts[k].kind == PartKind::Resistor) amperes = std::max(amperes, std::abs(slope[k]) * volts);
        const Sizes sizes = sizes_that_matter(circuit_, most_volts, most_amperes, volts, amperes);
        if (sizes.no_volts || sizes.no_amperes) {
            point.estimated_error = std::max(volts / sizes.volts, amperes / sizes.amperes);
            // As for DC: what is lost in the rounding is reported as zero.
            if (sizes.no_volts) std::fill(point.volts.begin(), point.volts.end(), Complex{});
            if (sizes.no_amperes) std::fill(point.amperes.begin(), point.amperes.end(), Complex{});
        }
    }
    if (!(point.estimated_error <= settings.fail_error))
        return fail(Code::Inaccurate, "estimated rounding error " + number(point.estimated_error) + " is too large" + at + advice);
    point.volt_error = point.estimated_error * most_volts;
    transistor = formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        if (is_transistor(circuit_.parts[k])) {
            const ComplexTransistorLine& t = lines[transistor++];
            const double conductance = t.steepness();
            point.ampere_errors.insert(point.ampere_errors.end(), 3, conductance * point.volt_error);
        } else if (circuit_.parts[k].kind == PartKind::CurrentByFormula) {
            double steepness = 0.0;
            for (double s : formulas_[formula++].slopes) steepness += std::abs(s);
            point.ampere_errors.push_back(steepness * point.volt_error);
        } else {
            formula += follows_formula(circuit_.parts[k]);
            point.ampere_errors.push_back(mna.branch_row(k) ? point.estimated_error * most_amperes : std::abs(slope[k]) * (circuit_.parts[k].kind == PartKind::CurrentByCurrent ? point.estimated_error * most_amperes : point.volt_error));
        }
    }
    return point;
}

namespace {

// The frequencies asked for, as SPICE chooses them: for decades and octaves the
// last one can fall short of "stop".
std::vector<double> grid(const AcCommand& sweep) {
    std::vector<double> out;
    const double points = static_cast<double>(sweep.points);
    if (sweep.spacing == AcCommand::Spacing::Linear) {
        const double step = sweep.points > 1 ? (sweep.stop - sweep.start) / (points - 1.0) : 0.0;
        for (std::size_t i = 0; i < sweep.points; ++i)
            out.push_back(i > 0 && i + 1 == sweep.points ? sweep.stop : sweep.start + static_cast<double>(i) * step);
        return out;
    }
    const double base = sweep.spacing == AcCommand::Spacing::Decade ? 10.0 : 2.0;
    const double steps = std::floor(points * std::log(sweep.stop / sweep.start) / std::log(base) + 1e-6);
    for (double i = 0.0; i <= steps; ++i) out.push_back(sweep.start * std::pow(base, i / points));
    return out;
}

// How far the middle of a straight line between two points on the plot, in
// decibels and degrees, is from the value there: a share of the largest of the three.
double bend(Complex a, Complex middle, Complex b) {
    const double sizes[] = {std::abs(a), std::abs(middle), std::abs(b)};
    if (sizes[0] == 0.0 || sizes[2] == 0.0) return sizes[1] == 0.0 ? 0.0 : 1.0;
    const Complex turn = b / a;
    const Complex line = a * std::sqrt(std::abs(turn)) * std::polar(1.0, std::arg(turn) / 2.0);
    return std::abs(middle - line) / *std::max_element(sizes, sizes + 3);
}

}  // namespace

AcResult solve_ac(const Circuit& circuit, const AcSettings& settings) {
    AcResult result;
    const auto fail = [](Diagnostic d) {
        AcResult out;
        out.diagnostics = {std::move(d)};
        return out;
    };
    const AcCommand& sweep = settings.sweep;
    if (!(sweep.start > 0.0) || !(sweep.stop >= sweep.start) || !std::isfinite(sweep.stop) || sweep.points == 0)
        return fail({Severity::Error, Code::InvalidFrequency, "the frequencies must be greater than zero, and the last no lower than the first", 0, {}, {}});
    const auto too_many = [&] {
        return fail({Severity::Error, Code::TooManySteps, "this needs more than " + std::to_string(settings.max_points) +
                         " frequencies; choose a narrower range", 0, {}, {}});
    };
    const double decades = std::log10(sweep.stop / sweep.start);
    if (static_cast<double>(sweep.points) * (sweep.spacing == AcCommand::Spacing::Linear ? 1.0 : 4.0 * decades) > 4.0 * static_cast<double>(settings.max_points))
        return too_many();

    SmallSignal signal(circuit);
    if (!signal.prepare(settings.checks, result.diagnostics)) return result;

    struct Sample {
        double frequency;
        SmallSignal::Point point;
    };
    std::vector<Sample> samples;
    std::vector<double> frequencies = grid(sweep);
    if (settings.curve_tolerance > 0.0 && frequencies.back() < sweep.stop * (1.0 - 1e-9)) frequencies.push_back(sweep.stop);
    if (frequencies.size() > settings.max_points) return too_many();
    for (double f : frequencies) {
        auto point = signal.solve(f, settings.checks);
        if (!point) return fail(std::move(*signal.failure));
        samples.push_back({f, std::move(*point)});
    }
    if (settings.curve_tolerance > 0.0) {
        // Below a millionth of a signal's own peak (120 dB down) its shape is of no
        // interest: an exact null would otherwise need endless points.
        const std::size_t volts = circuit.nodes.size(), signals = volts + samples[0].point.amperes.size();
        const auto noise = [&](const SmallSignal::Point& p, std::size_t i) { return i < volts ? p.volt_error : p.ampere_errors[i - volts]; };
        const auto value = [&](const SmallSignal::Point& p, std::size_t i) { return i < volts ? p.volts[i] : p.amperes[i - volts]; };
        std::vector<double> peaks(signals, 0.0);
        const auto note_peaks = [&](const SmallSignal::Point& p) {
            for (std::size_t i = 0; i < signals; ++i) peaks[i] = std::max(peaks[i], std::abs(value(p, i)));
        };
        for (const Sample& s : samples) note_peaks(s.point);
        std::vector<Sample> done;
        // Work from left to right. "ahead" holds what lies to the right, nearest last.
        std::vector<Sample> ahead(std::make_move_iterator(samples.rbegin()), std::make_move_iterator(samples.rend()));
        done.push_back(std::move(ahead.back()));
        ahead.pop_back();
        while (!ahead.empty()) {
            const Sample &left = done.back(), &right = ahead.back();
            const double f = std::sqrt(left.frequency * right.frequency);
            bool bends = false;
            if (right.frequency > left.frequency * (1.0 + 1e-9)) {
                if (done.size() + ahead.size() >= settings.max_points) return too_many();
                auto middle = signal.solve(f, settings.checks);
                if (!middle) return fail(std::move(*signal.failure));
                note_peaks(*middle);
                for (std::size_t i = 0; i < signals && !bends; ++i) {
                    const Complex a = value(left.point, i), m = value(*middle, i), b = value(right.point, i);
                    const double size = std::max({std::abs(a), std::abs(m), std::abs(b)});
                    // Nor is there any point in following rounding.
                    const double floor = std::max(1e-6 * peaks[i], 2.0 * noise(*middle, i) / settings.curve_tolerance);
                    bends = size > floor && bend(a, m, b) > settings.curve_tolerance;
                }
                if (bends) {
                    ahead.push_back({f, std::move(*middle)});
                    continue;
                }
                done.push_back({f, std::move(*middle)});
            }
            done.push_back(std::move(ahead.back()));
            ahead.pop_back();
        }
        samples = std::move(done);
    }

    const Shown shown(circuit);
    result.nodes = shown.node_names;
    for (const CurrentName& c : shown.current_names) {
        result.parts.push_back(c.part);
        result.kinds.push_back(c.kind);
    }
    result.voltages.resize(result.nodes.size());
    result.currents.resize(result.parts.size());
    for (const Sample& s : samples) {
        result.frequencies.push_back(s.frequency);
        for (std::size_t n = 0; n < result.nodes.size(); ++n) result.voltages[n].push_back(s.point.volts[shown.nodes[n]]);
        for (std::size_t k = 0; k < result.parts.size(); ++k) result.currents[k].push_back(s.point.amperes[shown.currents[k]]);
        result.kcl_error = std::max(result.kcl_error, s.point.kcl_error);
        result.estimated_error = std::max(result.estimated_error, s.point.estimated_error);
    }
    if (result.estimated_error > settings.checks.warn_error)
        result.diagnostics.push_back({Severity::Warning, Code::Sensitive, "numerically sensitive circuit: estimated relative error " +
                                          number(result.estimated_error), 0, {}, {}});
    result.status = result.diagnostics.empty() ? Status::Solved : Status::Warning;
    return result;
}

std::optional<AcSettings> ac_settings(const ParseResult& parsed) {
    if (!parsed.ac) return std::nullopt;
    AcSettings settings;
    settings.sweep = *parsed.ac;
    return settings;
}

}  // namespace komvos
