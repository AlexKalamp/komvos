#include "devices.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

namespace komvos {
namespace {

struct TransistorCurrents {
    double collector, base;
};

// A quantity that depends on both junction voltages, with its two slopes.
struct Sloped {
    double value = 0.0, vbe = 0.0, vbc = 0.0;
};

// The current through a junction. Its slope goes to the voltage it belongs to.
struct JunctionCurrent {
    double amperes, slope;
};
JunctionCurrent junction(double saturation, double scale, double v) {
    if (saturation == 0.0) return {0.0, 0.0};
    return {saturation * std::expm1(v / scale), saturation / scale * std::exp(v / scale)};
}

// What a transistor's currents and charge are made of: see Devices.
struct Bipolar {
    JunctionCurrent f, r;
    Sloped base_charge{1.0, 0.0, 0.0};  // qb

    Bipolar(const Model& m, double vbe, double vbc)
        : f(junction(m.saturation, m.forward_emission * thermal_voltage, vbe)), r(junction(m.saturation, m.reverse_emission * thermal_voltage, vbc)) {
        const auto inverse = [](double x) { return x > 0.0 ? 1.0 / x : 0.0; };
        const double by_vaf = inverse(m.forward_early), by_var = inverse(m.reverse_early), by_ikf = inverse(m.forward_knee), by_ikr = inverse(m.reverse_knee);
        if (by_vaf == 0.0 && by_var == 0.0 && by_ikf == 0.0 && by_ikr == 0.0) return;
        // Beyond VAF or VAR forwards the formula has no meaning, and only a guess on the way to a solution gets there.
        const double left = 1.0 - vbc * by_vaf - vbe * by_var, q1 = 1.0 / std::max(left, 1e-2);
        const double q1_vbe = left > 1e-2 ? q1 * q1 * by_var : 0.0, q1_vbc = left > 1e-2 ? q1 * q1 * by_vaf : 0.0;
        const double root = std::sqrt(std::max(0.0, 1.0 + 4.0 * (f.amperes * by_ikf + r.amperes * by_ikr)));
        const double half_sum = (1.0 + root) / 2.0, by_root = root > 0.0 ? q1 / root : 0.0;
        base_charge = {q1 * half_sum, q1_vbe * half_sum + by_root * f.slope * by_ikf, q1_vbc * half_sum + by_root * r.slope * by_ikr};
    }
};

struct TransistorCurve {
    Sloped collector, base;  // without charge
};

TransistorCurve transistor(const Model& m, double vbe, double vbc) {
    const Bipolar b(m, vbe, vbc);
    const JunctionCurrent lost_e = junction(m.emitter_leak, m.emitter_leak_emission * thermal_voltage, vbe);
    const JunctionCurrent lost_c = junction(m.collector_leak, m.collector_leak_emission * thermal_voltage, vbc);
    const auto [qb, qb_vbe, qb_vbc] = b.base_charge;
    const double across = (b.f.amperes - b.r.amperes) / qb;
    const double back = b.r.amperes / m.reverse_gain + lost_c.amperes + junction_gmin * vbc;
    const double back_slope = b.r.slope / m.reverse_gain + lost_c.slope + junction_gmin;
    return {{across - back, (b.f.slope - across * qb_vbe) / qb, (-b.r.slope - across * qb_vbc) / qb - back_slope},
            {b.f.amperes / m.forward_gain + lost_e.amperes + junction_gmin * vbe + back, b.f.slope / m.forward_gain + lost_e.slope + junction_gmin, back_slope}};
}

// The charge that crosses the base, in coulombs. Backwards there is next to none, and SPICE leaves out what makes it grow.
Sloped crossing(const Model& m, double vbe, double vbc) {
    const Bipolar b(m, vbe, vbc);
    const double f = b.f.amperes;
    if (vbe <= 0.0) return {m.transit * f, m.transit * b.f.slope, 0.0};
    double growth = m.transit_growth, by_vbe = 0.0, by_vbc = 0.0;
    if (growth > 0.0) {
        if (m.transit_voltage > 0.0) {
            growth *= std::exp(vbc / (1.44 * m.transit_voltage));
            by_vbc = 1.0 / (1.44 * m.transit_voltage);
        }
        if (m.transit_current > 0.0) {
            const double share = f / (f + m.transit_current);
            by_vbe = growth * 2.0 * share * (1.0 - share) / (f + m.transit_current) * b.f.slope;
            growth *= share * share;
        }
        by_vbc *= growth;
    }
    const auto [qb, qb_vbe, qb_vbc] = b.base_charge;
    const double q = f * (1.0 + growth) / qb;
    return {m.transit * q, m.transit * (b.f.slope * (1.0 + growth) + f * by_vbe - q * qb_vbe) / qb, m.transit * (f * by_vbc - q * qb_vbc) / qb};
}

struct DiodeCurrent {
    double amperes, slope;  // and its slope, in siemens
};

DiodeCurrent diode(const Model& m, double v) {
    const double scale = m.emission * thermal_voltage;
    DiodeCurrent out{m.saturation * std::expm1(v / scale) + junction_gmin * v, m.saturation / scale * std::exp(v / scale) + junction_gmin};
    if (m.breakdown > 0.0) {
        const double back = m.breakdown_current * std::exp(-(m.breakdown + v) / scale);
        out.amperes -= back - m.breakdown_current * std::exp(-m.breakdown / scale);
        out.slope += back / scale;
    }
    return out;
}

// See Devices: the sign that turns a PNP into an NPN.
double mirror(const Part& p) { return p.kind == PartKind::Pnp ? -1.0 : 1.0; }

// The rule used in SPICE since the 1970s (Nagel). Above the knee, a tangent
// overshoots wildly: it asks for a voltage at which the real current would be
// astronomical. Take the voltage where the CURVE gives the current that the
// tangent predicted, which grows with the logarithm instead.
bool limit_junction(double at, double& wanted, double knee, double scale) {
    const double step = wanted - at;
    if (!(wanted > knee && std::abs(step) > 2.0 * scale)) return false;
    if (at > 0.0) wanted = step > -scale ? at + scale * std::log1p(step / scale) : knee;
    else wanted = scale * std::log(std::max(wanted / scale, 1.0));
    return true;
}

// The voltage at which an exponential curve bends most.
double knee_of(double saturation, double scale) { return std::max(0.0, scale * std::log(scale / (std::numbers::sqrt2 * saturation))); }

// With both voltages counted from the source or drain up to the gate.
struct DrainCurrent {
    double amperes, by_vgs, by_vgd;  // and its slopes, in siemens
};

DrainCurrent mosfet(const Part& p, double vgs, double vgd) {
    const Model& m = p.model;
    const double sign = p.kind == PartKind::Pmos ? -1.0 : 1.0;
    const double x = std::max(0.0, sign * (vgs - m.threshold)), y = std::max(0.0, sign * (vgd - m.threshold));
    const double vds = sign * (vgs - vgd);
    const double longer = 1.0 + m.modulation * std::abs(vds);
    const double square = m.transconductance / 2.0 * (x - y) * (x + y);
    const double bend = square * std::copysign(m.modulation, vds);
    // Turning the sign of voltages and current leaves the slopes as they are.
    return {sign * (square * longer + junction_gmin * vds), m.transconductance * x * longer + bend + junction_gmin,
            -m.transconductance * y * longer - bend - junction_gmin};
}

// The area under C(v) from 0 to v. See Depletion.
Charge depletion(const Depletion& d, double v) {
    const double m = d.grading, corner = d.potential * d.corner;
    if (d.capacitance == 0.0) return {};
    // With x = 1 - v / VJ:  q = CJO VJ (1 - x^(1 - M)) / (1 - M). Written this way it is exact near 0 V.
    const auto area = [&](double log_x) { return -d.capacitance * d.potential * std::expm1((1.0 - m) * log_x) / (1.0 - m); };
    if (v < corner) {
        const double log_x = std::log1p(-v / d.potential);
        return {area(log_x), d.capacitance * std::exp(-m * log_x)};
    }
    const double at_corner = d.capacitance * std::pow(1.0 - d.corner, -m), rise = m * at_corner / (d.potential - corner), over = v - corner;
    return {area(std::log1p(-d.corner)) + over * (at_corner + rise * over / 2.0), at_corner + rise * over};
}

double middle(const Model& m) { return m.high / 2.0 + m.low / 2.0; }
double half(const Model& m) { return m.high / 2.0 - m.low / 2.0; }

// How fast tanh rises. It reaches zero far from the middle.
double tanh_slope(double x) {
    const double c = std::cosh(x);
    return 1.0 / c / c;
}

// A curve that rises from "low" to "high" and is steepest in the middle.
struct Bounded {
    double low, high;
    double center;  // the input for the output half way
    double scale;   // the input that would take a straight line from there to a limit
};

// An op-amp's output y as a curve of its input v, in volts: at rest, or at the end of a time step. See Devices.
class OpAmpCurve {
public:
    OpAmpCurve(const Model& m, const Charging* lag)
        : middle_(middle(m)), half_(half(m)), gain_(m.gain), offset_(m.offset), speed_(2.0 * std::numbers::pi * m.bandwidth), slew_(m.slew) {
        if (lag && lag->rate > 0.0) lag_ = *lag;
    }

    double output(double v) const { return middle_ + half_ * std::tanh(bend(v + offset_)); }

    double slope(double v) const {
        const double x = bend(v + offset_), at_rest = gain_ * tanh_slope(x);
        if (lag_.rate == 0.0) return at_rest;
        // 1 / slope = 1 / (slope at rest) + 1 / (slope of a step too short to come near it)
        const double pull = speed_ * (v + offset_ - half_ / gain_ * x);
        const double quick = speed_ / lag_.rate * (slew_ > 0.0 ? tanh_slope(pull / slew_) : 1.0);
        return at_rest > 0.0 && quick > 0.0 ? 1.0 / (1.0 / at_rest + 1.0 / quick) : 0.0;
    }

    // The input that gives this output, which must lie between the limits of range().
    double input(double y) const {
        const double at_rest = half_ / gain_ * inverse((y - middle_) / half_) - offset_;
        if (lag_.rate == 0.0) return at_rest;
        const double wanted = lag_.rate * (y - lag_.before);
        return at_rest + (slew_ > 0.0 ? slew_ * inverse(wanted / slew_) : wanted) / speed_;
    }

    // Empty if rounding leaves nothing between the limits.
    std::optional<Bounded> range() const {
        if (lag_.rate == 0.0) return Bounded{middle_ - half_, middle_ + half_, -offset_, half_ / gain_};
        const double reach = slew_ > 0.0 ? slew_ / lag_.rate : INFINITY;
        const double low = std::max(middle_ - half_, lag_.before - reach), high = std::min(middle_ + half_, lag_.before + reach);
        if (!(low < high)) return std::nullopt;
        const double center = input(low / 2.0 + high / 2.0), steepest = slope(center);
        if (!(steepest > 0.0) || !std::isfinite(center)) return std::nullopt;
        return Bounded{low, high, center, (high - low) / 2.0 / steepest};
    }

private:
    // Rounding can bring an output between the limits to one of them, where atanh is infinite.
    static double inverse(double share) { return std::atanh(std::clamp(share, -1.0 + 1e-16, 1.0 - 1e-16)); }

    // x, where the output is middle + half tanh(x), for an input u that includes the offset.
    double bend(double u) const {
        const double at_rest = gain_ * u / half_;
        if (lag_.rate == 0.0) return at_rest;
        // The output that x stands for, less the one that its speed leads to. It rises with x.
        const auto missing = [&](double x) {
            const double pull = speed_ * (u - half_ / gain_ * x);
            return middle_ + half_ * std::tanh(x) - lag_.before - (slew_ > 0.0 ? slew_ * std::tanh(pull / slew_) : pull) / lag_.rate;
        };
        // Between where the output was and where it would rest. Beyond +-20 the output is at its limit to
        // the last digit. If "before" is itself beyond a limit, because it looks ahead, search outside.
        const double was = std::clamp(std::atanh(std::clamp((lag_.before - middle_) / half_, -1.0, 1.0)), -20.0, 20.0);
        double low = std::min(was, at_rest), high = std::max(was, at_rest);
        for (double step = 1.0; missing(low) > 0.0; step *= 4.0) {
            if (step > 1e300) return low;
            low -= step;
        }
        for (double step = 1.0; missing(high) < 0.0; step *= 4.0) {
            if (step > 1e300) return high;
            high += step;
        }
        // Newton's method, or half the interval where that does not get on.
        double x = std::clamp(0.0, low, high), last = high - low;
        for (int i = 0; i < 200; ++i) {
            const double value = missing(x);
            if (value == 0.0) return x;
            (value > 0.0 ? high : low) = x;
            const double pull = speed_ * (u - half_ / gain_ * x);
            const double rise = half_ * tanh_slope(x) + speed_ * half_ / gain_ / lag_.rate * (slew_ > 0.0 ? tanh_slope(pull / slew_) : 1.0);
            double next = x - value / rise;
            if (!(next > low && next < high) || std::abs(next - x) > last / 2.0) next = low / 2.0 + high / 2.0;
            last = std::abs(next - x);
            if (next == x || last <= 1e-16 * std::abs(x)) return next;
            x = next;
        }
        return x;
    }

    double middle_, half_, gain_, offset_, speed_, slew_;
    Charging lag_;  // rate 0 at rest
};

// The tangents of such a curve are of little use far from where they touch: steep in
// the middle, and flat at the limits. Returns true if it changed `wanted`.
//   output:    of the curve at `at`, and the slope there
//   input_for: the inverse of the curve
template <class Inverse>
bool limit_bounded(const Bounded& curve, double at, double& wanted, char& turned, double output, double slope, Inverse&& input_for) {
    if (std::abs(wanted - at) <= 0.1 * curve.scale) return false;
    const double leads_to = output + (wanted - at) * slope;
    if (leads_to > curve.low && leads_to < curve.high) {
        // Go to where the CURVE has this output, as for a junction.
        wanted = input_for(leads_to);
        return true;
    }
    if ((wanted > curve.center) == (leads_to > curve.low / 2.0 + curve.high / 2.0)) return false;  // at that limit, or beyond it
    // At one limit, but the circuit answers with an input for the other. With
    // positive feedback it stays there. With negative feedback it would come
    // back again, and then the answer lies between.
    if (!turned) {
        turned = true;
        return false;
    }
    wanted = curve.center;
    return true;
}

DiodeCurrent output_stage(const Part& p, double v) {
    const double x = v / (p.value * p.model.most_current);
    return {p.model.most_current * std::tanh(x) + junction_gmin * v, tanh_slope(x) / p.value + junction_gmin};
}

// How far the gate is above the threshold. Below it a tangent is flat and says
// nothing about how strongly the MOSFET will conduct, so enter with half a volt at most.
// Just above it a tangent is almost flat and asks for far too much: go where the CURVE,
// a parabola, gives the current that the tangent predicted. Never less than half a volt
// again, or small voltages would take long to grow. On the way down a parabola's
// tangents overshoot by at most a factor of two, and need no help.
bool limit_gate(double at, double& wanted) {
    constexpr double entry = 0.5;  // volts
    at = std::max(at, 0.0);
    if (wanted <= entry || wanted <= 2.0 * at) return false;
    wanted = std::min(wanted, std::max(entry, std::sqrt(at * (2.0 * wanted - at))));
    return true;
}

}  // namespace

Devices::Devices(const Circuit& circuit) : circuit_(circuit) {
    const auto add = [this](std::size_t k, NodeId plus, NodeId minus, double saturation, double scale, bool starts_on, double transit, const Depletion& depletion) {
        controls_.push_back({circuit_.parts[k].name, k, Curve::Junction, plus, minus, scale, saturation, knee_of(saturation, scale), starts_on, transit, depletion});
    };
    for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
        const Part& p = circuit.parts[k];
        if (p.kind == PartKind::Diode) {
            add(k, p.a, p.b, p.model.saturation, p.model.emission * thermal_voltage, true, p.model.transit, p.model.junction);
            controls_.back().breakdown = p.model.breakdown;
            controls_.back().breakdown_knee = knee_of(p.model.breakdown_current, p.model.emission * thermal_voltage);
        } else if (is_bipolar(p)) {
            const auto [be, eb] = p.kind == PartKind::Pnp ? std::pair(p.c, p.b) : std::pair(p.b, p.c);
            const auto [bc, cb] = p.kind == PartKind::Pnp ? std::pair(p.a, p.b) : std::pair(p.b, p.a);
            add(k, be, eb, p.model.saturation, p.model.forward_emission * thermal_voltage, true, p.model.transit, p.model.junction);
            add(k, bc, cb, p.model.saturation, p.model.reverse_emission * thermal_voltage, false, p.model.reverse_transit, p.model.collector_junction);
        } else if (is_mosfet(p)) {
            const double sign = p.kind == PartKind::Pmos ? -1.0 : 1.0;
            controls_.push_back({p.name, k, Curve::Gate, p.b, p.c, sign, 0.0, p.model.threshold, true, 0.0, {p.model.gate_source}});
            controls_.push_back({p.name, k, Curve::Gate, p.b, p.a, sign, 0.0, p.model.threshold, false, 0.0, {p.model.gate_drain}});
        } else if (p.kind == PartKind::OpAmp) {
            controls_.push_back({p.name, k, Curve::OpAmp, p.a, p.b, half(p.model) / p.model.gain, 0.0, -p.model.offset});
        } else if (p.kind == PartKind::OutputStage) {
            controls_.push_back({p.name, k, Curve::Stage, p.a, p.b, p.value * p.model.most_current});
        } else if (follows_formula(p)) {
            for (const auto& [plus, minus] : p.follows) controls_.push_back({p.name, k, Curve::Formula, plus, minus, 1.0});
        }
    }
}

std::vector<double> Devices::voltages(const std::vector<double>& node_volts) const {
    std::vector<double> out;
    for (const Control& j : controls_) out.push_back(node_volts[j.plus] - node_volts[j.minus]);
    return out;
}

std::vector<std::string> Devices::overdriven(const std::vector<double>& node_volts) const {
    std::vector<std::string> out;
    for (const Control& j : controls_) {
        if (j.kind != Curve::Junction) continue;
        const double v = node_volts[j.plus] - node_volts[j.minus], beyond = j.breakdown > 0.0 ? std::max(v, -v - j.breakdown) : v;
        if (beyond > 2.0 * std::max(1.0, j.scale / thermal_voltage) && (out.empty() || out.back() != j.part)) out.push_back(j.part);
    }
    return out;
}

std::vector<double> Devices::starting_point() const {
    std::vector<double> out;
    for (const Control& j : controls_) out.push_back(j.kind == Curve::Gate ? j.knee + (j.starts_on ? 0.5 * j.scale : 0.0) : j.starts_on || j.kind == Curve::OpAmp ? j.knee : 0.0);
    return out;
}

std::vector<double> Devices::conducting(double amperes) const {
    std::vector<double> out;
    for (const Control& j : controls_) {
        if (j.kind == Curve::Gate) {
            const double above = std::sqrt(2.0 * amperes / circuit_.parts[j.index].model.transconductance);
            out.push_back(j.knee + (j.starts_on ? above * j.scale : 0.0));
        } else if (j.kind == Curve::OpAmp) {
            out.push_back(j.knee);
        } else {
            out.push_back(j.starts_on ? j.scale * std::log1p(amperes / j.saturation) : 0.0);
        }
    }
    return out;
}

bool Devices::stores(std::size_t i) const { return controls_[i].transit > 0.0 || controls_[i].depletion.capacitance > 0.0; }

Charge Devices::charge(std::size_t i, double v, double other) const {
    const Control& j = controls_[i];
    if (!stores(i)) return {};
    if (j.kind == Curve::Gate) return {j.depletion.capacitance * v, j.depletion.capacitance, j.depletion.capacitance};
    Charge out = depletion(j.depletion, v);
    out.fixed = out.farads;
    if (const Part& p = circuit_.parts[j.index]; is_bipolar(p) && j.starts_on) {
        if (j.transit == 0.0) return out;
        const Sloped q = crossing(p.model, v, other);
        out.coulombs += q.value;
        out.farads += q.vbe;
        out.across = q.vbc;
        return out;
    }
    out.coulombs += j.transit * j.saturation * std::expm1(v / j.scale);
    out.farads += j.transit * j.saturation / j.scale * std::exp(v / j.scale);
    return out;
}

std::vector<Charge> Devices::charges(const std::vector<double>& at) const {
    std::vector<Charge> out;
    for (std::size_t i = 0; i < at.size(); ++i) out.push_back(charge(i, at[i], i + 1 < at.size() ? at[i + 1] : 0.0));
    return out;
}

Devices::ChargingCurrent Devices::charging(std::size_t i, double v, double other, const Terms& terms) const {
    if (terms.charging.empty() || !stores(i)) return {};
    const Charging& c = terms.charging[i];
    const Charge q = charge(i, v, other);
    return {c.rate * (q.coulombs - c.before), c.rate * q.farads, c.rate * q.across, c.rate * (std::abs(q.coulombs) + std::abs(c.before))};
}

void Devices::add_capacitance(const std::vector<double>& at, Terms& terms) const {
    std::size_t j = 0, q = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::Diode) terms.slope[k] += charge(j, at[j], 0.0).farads;
        if (is_transistor(p)) {
            TransistorLine& t = terms.transistors[q++];
            const Charge emitter = charge(j, at[j], at[j + 1]);
            const double be = emitter.farads, bc = charge(j + 1, at[j + 1], 0.0).farads;
            t.base_vbe += be;
            t.base_vbc += bc + emitter.across;
            t.collector_vbc -= bc;
        }
        j += curve_voltages(p);
    }
}

double Devices::opamp_output(const Part& p, double curve, const Terms& terms) {
    if (terms.opamp_share == 1.0 || p.c == ground) return curve;
    return terms.opamp_share * curve + (1.0 - terms.opamp_share) * terms.shunt_to[p.c - 1];
}

double Devices::followed(const Part& p, double formula, const Terms& terms) {
    const double all = terms.formula_share * formula;
    if (terms.opamp_share == 1.0 || p.kind != PartKind::VoltageByFormula) return all;
    const auto before = [&](NodeId node) { return node == ground ? 0.0 : terms.shunt_to[node - 1]; };
    return terms.opamp_share * all + (1.0 - terms.opamp_share) * (before(p.a) - before(p.b));
}

std::vector<std::string> Devices::undefined(const std::vector<double>& node_volts) const {
    std::vector<std::string> out;
    for (const Part& p : circuit_.parts) {
        if (!follows_formula(p)) continue;
        std::vector<double> v;
        for (const auto& [plus, minus] : p.follows) v.push_back(node_volts[plus] - node_volts[minus]);
        if (!p.formula->evaluate(v).defined) out.push_back(p.name);
    }
    return out;
}

void Devices::linearise(const std::vector<double>& at, Terms& terms) const {
    std::size_t j = 0;
    terms.transistors.clear();
    terms.formulas.clear();
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::Diode) {
            const double v = at[j];
            const ChargingCurrent q = charging(j++, v, 0.0, terms);
            const DiodeCurrent still = diode(p.model, v);
            terms.slope[k] = still.slope + q.slope;
            terms.start[k] = v;
            terms.offset[k] = still.amperes + q.amperes;
        } else if (is_transistor(p)) {
            const double vbe = at[j], vbc = at[j + 1];
            const ChargingCurrent be = charging(j, vbe, vbc, terms), bc = charging(j + 1, vbc, 0.0, terms);
            j += 2;
            TransistorLine t{vbe, vbc, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
            if (is_mosfet(p)) {
                const auto [amperes, by_vgs, by_vgd] = mosfet(p, vbe, vbc);
                t.collector = amperes;
                t.collector_vbe = by_vgs;
                t.collector_vbc = by_vgd;
            } else {
                const auto [collector, base] = transistor(p.model, vbe, vbc);
                t = {vbe, vbc, collector.value, base.value, collector.vbe, collector.vbc, base.vbe, base.vbc};
            }
            // Charge comes in through the base or gate, and pushes as much out at the other side.
            t.base += be.amperes + bc.amperes;
            t.base_vbe += be.slope;
            t.base_vbc += bc.slope + be.across;
            t.collector -= bc.amperes;
            t.collector_vbc -= bc.slope;
            // Turning the sign of voltages and currents leaves the slopes as they are.
            if (p.kind == PartKind::Pnp) t = {-t.vbe, -t.vbc, -t.collector, -t.base, t.collector_vbe, t.collector_vbc, t.base_vbe, t.base_vbc};
            terms.transistors.push_back(t);
        } else if (p.kind == PartKind::OpAmp) {
            const double v = at[j];
            const OpAmpCurve curve(p.model, lag(j++, terms));
            terms.slope[k] = terms.opamp_share * curve.slope(v);  // volts per volt
            terms.start[k] = v;
            terms.offset[k] = opamp_output(p, curve.output(v), terms);
        } else if (p.kind == PartKind::OutputStage) {
            const double v = at[j++];
            const DiodeCurrent through = output_stage(p, v);
            terms.slope[k] = through.slope;
            terms.start[k] = v;
            terms.offset[k] = through.amperes;
        } else if (follows_formula(p)) {
            FormulaLine line;
            for (std::size_t i = 0; i < p.follows.size(); ++i) line.at.push_back(at[j++]);
            line.value = followed(p, p.formula->evaluate(line.at, &line.slopes).value, terms);
            for (double& s : line.slopes) {
                s *= terms.formula_share * (p.kind == PartKind::VoltageByFormula ? terms.opamp_share : 1.0);
                line.steepest = std::max(line.steepest, std::abs(s));
            }
            terms.formulas.push_back(std::move(line));
        }
    }
}

// Two rules that need to know nothing about the formula.
bool Devices::limit_formula(std::size_t k, std::size_t i, const std::vector<double>& at, std::vector<double>& wanted, Limits& limits) const {
    const Formula& formula = *circuit_.parts[k].formula;
    const std::size_t n = circuit_.parts[k].follows.size();
    bool held_back = false;
    // One: a voltage that goes to and fro has the answer somewhere between. Each time it turns round, halve the
    // largest step. If it then keeps going one way, let the steps grow again.
    std::vector<double> from(at.begin() + static_cast<std::ptrdiff_t>(i), at.begin() + static_cast<std::ptrdiff_t>(i + n)), step(n), slopes;
    for (std::size_t j = 0; j < n; ++j) {
        double& d = step[j] = wanted[i + j] - from[j];
        double& most = limits.most[i + j];
        if (std::abs(d) <= 1e-11 * (std::abs(wanted[i + j]) + std::abs(from[j])) + 1e-12) continue;  // rounding
        const double last = limits.step[i + j];
        if (last * d < 0.0 && std::abs(d) > 0.5 * std::abs(last)) most = std::min(most, std::abs(last) / 2.0);
        if (std::abs(d) > most) {
            d = std::copysign(most, d);
            held_back = true;
            if (last * d > 0.0 && ++limits.clipped[i + j] >= 2) most *= 2.0;
        } else {
            limits.clipped[i + j] = 0;
        }
    }
    // Two: the rule for a junction, for any curve. Where the curve bends away from its tangent and ends up far
    // steeper, as an exponential does, or has no value at all, go to where the CURVE has changed by as much as the
    // tangent said.
    const Formula::Result here = formula.evaluate(from, &slopes);
    const auto along = [&](const std::vector<double>& s) {
        double sum = 0.0;
        for (std::size_t j = 0; j < n; ++j) sum += s[j] * step[j];
        return std::abs(sum);
    };
    const auto after = [&](double share, std::vector<double>* s = nullptr) {
        std::vector<double> there(n);
        for (std::size_t j = 0; j < n; ++j) there[j] = from[j] + share * step[j];
        return formula.evaluate(there, s);
    };
    const double foretold = along(slopes);
    const Formula::Result end = after(1.0, &slopes);
    const double changed = std::abs(end.value - here.value);
    const bool runs_away = here.defined && (!end.defined || (changed > 10.0 * foretold + 1e-3 * std::abs(here.value) + 1e-12 && along(slopes) > changed));
    constexpr int patience = 30;
    if (runs_away && limits.held[i] < patience) {
        ++limits.held[i];
        double low = 0.0, high = 1.0;
        for (int round = 0; round < 50; ++round) {
            const double middle = (low + high) / 2.0;
            const Formula::Result r = after(middle);
            (r.defined && std::abs(r.value - here.value) <= foretold ? low : high) = middle;
        }
        // Just past that point, so that a formula that jumps there gets across.
        const double share = after(high).defined ? high : low;
        if (share > 0.0) {
            for (double& d : step) d *= share;
            held_back = true;
        }
    } else if (!runs_away) {
        limits.held[i] = 0;
    }
    for (std::size_t j = 0; j < n; ++j) {
        limits.step[i + j] = step[j];
        if (held_back) wanted[i + j] = from[j] + step[j];
    }
    return held_back;
}

bool Devices::limit(const std::vector<double>& at, std::vector<double>& wanted, Limits& limits, const Terms& terms) const {
    bool held_back = false;
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        const Control& j = controls_[i];
        if (j.kind == Curve::Formula) {
            if (!limits.full_steps && (i == 0 || controls_[i - 1].index != j.index)) held_back |= limit_formula(j.index, i, at, wanted, limits);
            continue;
        }
        if (j.kind == Curve::Gate) {
            double above = j.scale * (wanted[i] - j.knee);
            if (!limit_gate(j.scale * (at[i] - j.knee), above)) continue;
            wanted[i] = j.knee + j.scale * above;
            held_back = true;
            continue;
        }
        if (j.kind == Curve::OpAmp) {
            const OpAmpCurve curve(circuit_.parts[j.index].model, lag(i, terms));
            if (const auto range = curve.range())
                held_back |= limit_bounded(*range, at[i], wanted[i], limits.turned[i], curve.output(at[i]), curve.slope(at[i]), [&](double y) { return curve.input(y); });
            continue;
        }
        if (j.kind == Curve::Stage) {
            // In units of its limit.
            const double x = at[i] / j.scale;
            held_back |= limit_bounded({-1.0, 1.0, 0.0, j.scale}, at[i], wanted[i], limits.turned[i], std::tanh(x), tanh_slope(x) / j.scale, [&](double y) { return j.scale * std::atanh(y); });
            continue;
        }
        if (limit_junction(at[i], wanted[i], j.knee, j.scale)) held_back = true;
        if (j.breakdown == 0.0) continue;
        // Breakdown is the same exponential curve, seen from -BV backwards.
        double back = -(wanted[i] + j.breakdown);
        if (!limit_junction(-(at[i] + j.breakdown), back, j.breakdown_knee, j.scale)) continue;
        wanted[i] = -(back + j.breakdown);
        held_back = true;
    }
    return held_back;
}

void Devices::push(std::vector<double>& at, std::size_t part, int side, const Terms& terms) const {
    if (const Part& p = circuit_.parts[part]; follows_formula(p)) {
        const auto first = std::find_if(controls_.begin(), controls_.end(), [&](const Control& c) { return c.index == part; });
        const auto from = at.begin() + (first - controls_.begin());
        std::vector<double> slopes;
        p.formula->evaluate({from, from + static_cast<std::ptrdiff_t>(p.follows.size())}, &slopes);
        // Far enough for any that has a limit.
        for (std::size_t j = 0; j < slopes.size(); ++j)
            if (slopes[j] != 0.0) from[static_cast<std::ptrdiff_t>(j)] += std::copysign(side * 100.0 * (1.0 + std::abs(from[static_cast<std::ptrdiff_t>(j)])), side * slopes[j]);
        return;
    }
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        if (controls_[i].index != part) continue;
        // Where the curve is flat.
        if (const auto range = OpAmpCurve(circuit_.parts[part].model, lag(i, terms)).range()) at[i] = range->center + 100.0 * side * range->scale;
    }
}

Devices::Mismatch Devices::mismatch(const Mna& mna, const Solution& solution, const std::vector<double>& at,
                                    const Terms& terms, double tolerance) const {
    Mismatch out{true, std::vector<double>(mna.size(), 0.0), std::vector<double>(circuit_.nodes.size(), 0.0), 0.0};
    constexpr double epsilon = std::numeric_limits<double>::epsilon();
    const auto& volts = solution.volts;
    const auto compare = [&](double real, double line, double rounding, NodeId from, NodeId to) {
        const double missing = real - line, difference = std::abs(missing);
        // Written so that a NaN fails.
        if (!(difference <= tolerance * std::abs(real) + 16.0 * epsilon * rounding + negligible_current)) out.within = false;
        // What leaves one node enters the other.
        if (from != ground) out.by_equation[from - 1] += missing;
        if (to != ground) out.by_equation[to - 1] -= missing;
        out.total[from] += difference;
        out.total[to] += difference;
        out.largest = std::max(out.largest, difference);
    };
    std::size_t j = 0, q = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const std::size_t first = mna.first_current(k);
        // Rounding in a current: what one unit in the last place of the node
        // voltages amounts to, through the slope.
        if (p.kind == PartKind::Diode) {
            const double v = volts[p.a] - volts[p.b];
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j]);
            const ChargingCurrent c = charging(j++, v, 0.0, terms);
            compare(diode(p.model, v).amperes + c.amperes, solution.amperes[first], terms.slope[k] * size + p.model.saturation + c.rounding, p.a, p.b);
        } else if (p.kind == PartKind::OutputStage) {
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j++]);
            compare(output_stage(p, volts[p.a] - volts[p.b]).amperes, solution.amperes[first], terms.slope[k] * size, p.a, p.b);
        } else if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[q++];
            const double sign = mirror(p), vbe = sign * (volts[p.b] - volts[p.c]), vbc = sign * (volts[p.b] - volts[p.a]);
            const ChargingCurrent be = charging(j, vbe, vbc, terms), bc = charging(j + 1, vbc, 0.0, terms);
            const TransistorCurrents still = [&]() -> TransistorCurrents {
                if (is_mosfet(p)) return {mosfet(p, vbe, vbc).amperes, 0.0};
                const TransistorCurve curve = transistor(p.model, vbe, vbc);
                return {curve.collector.value, curve.base.value};
            }();
            const double threshold = is_mosfet(p) ? std::abs(p.model.threshold) : 0.0;
            const double e = threshold + std::abs(volts[p.b]) + std::abs(volts[p.c]) + std::abs(at[j]);
            const double c = threshold + std::abs(volts[p.b]) + std::abs(volts[p.a]) + std::abs(at[j + 1]);
            j += 2;
            const double saturation = is_mosfet(p) ? 0.0 : p.model.saturation * (1.0 + 1.0 / p.model.reverse_gain) + p.model.emitter_leak + p.model.collector_leak;
            compare(sign * (still.collector - bc.amperes), solution.amperes[first], std::abs(t.collector_vbe) * e + std::abs(t.collector_vbc) * c + saturation + bc.rounding, p.a, p.c);
            compare(sign * (still.base + be.amperes + bc.amperes), solution.amperes[first + 1], std::abs(t.base_vbe) * e + std::abs(t.base_vbc) * c + saturation + be.rounding + bc.rounding, p.b, p.c);
        } else if (p.kind == PartKind::OpAmp) {
            // In volts, at the output. See Mna for the equation and its scale.
            const double real = opamp_output(p, OpAmpCurve(p.model, lag(j, terms)).output(volts[p.a] - volts[p.b]), terms), missing = real - volts[p.c];
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j++]);
            const double rounding = terms.slope[k] * size + std::abs(p.model.low) + std::abs(p.model.high);
            if (!(std::abs(missing) <= tolerance * std::abs(real) + 16.0 * epsilon * rounding)) out.within = false;
            out.by_equation[*mna.branch_row(k)] = -missing * Mna::row_scale(terms.slope[k]);
        } else if (follows_formula(p)) {
            const FormulaLine& line = terms.formulas[formula++];
            std::vector<double> v;
            double rounding = 0.0;
            for (std::size_t i = 0; i < p.follows.size(); ++i) {
                const double plus = volts[p.follows[i].plus], minus = volts[p.follows[i].minus];
                v.push_back(plus - minus);
                rounding += std::abs(line.slopes[i]) * (std::abs(plus) + std::abs(minus) + std::abs(at[j++]));
            }
            const Formula::Result r = p.formula->evaluate(v);
            const double real = followed(p, r.value, terms);
            rounding += r.size;
            if (!r.defined) out.within = false;
            if (p.kind == PartKind::CurrentByFormula) {
                compare(real, solution.amperes[first], rounding, p.a, p.b);
                continue;
            }
            const double missing = real - (volts[p.a] - volts[p.b]);
            rounding += std::abs(volts[p.a]) + std::abs(volts[p.b]);
            if (!(std::abs(missing) <= tolerance * std::abs(real) + 16.0 * epsilon * rounding)) out.within = false;
            out.by_equation[*mna.branch_row(k)] = -missing * Mna::row_scale(line.steepest);
        }
    }
    return out;
}

}  // namespace komvos
