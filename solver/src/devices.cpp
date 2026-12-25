#include "devices.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace komvos {
namespace {

struct TransistorCurrents {
    double collector, base;
};

TransistorCurrents transistor(const Model& m, double vbe, double vbc) {
    const double f = m.saturation * std::expm1(vbe / thermal_voltage);
    const double r = m.saturation * std::expm1(vbc / thermal_voltage);
    return {f - r - r / m.reverse_gain - junction_gmin * vbc,
            f / m.forward_gain + r / m.reverse_gain + junction_gmin * (vbe + vbc)};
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
    const double m = d.grading, corner = d.potential / 2.0;
    if (d.capacitance == 0.0) return {};
    // With x = 1 - v / VJ:  q = CJO VJ (1 - x^(1 - M)) / (1 - M). Written this way it is exact near 0 V.
    const auto area = [&](double log_x) { return -d.capacitance * d.potential * std::expm1((1.0 - m) * log_x) / (1.0 - m); };
    if (v < corner) {
        const double log_x = std::log1p(-v / d.potential);
        return {area(log_x), d.capacitance * std::exp(-m * log_x)};
    }
    const double at_corner = d.capacitance * std::pow(0.5, -m), rise = m * at_corner / corner, over = v - corner;
    return {area(std::log(0.5)) + over * (at_corner + rise * over / 2.0), at_corner + rise * over};
}

double middle(const Model& m) { return m.high / 2.0 + m.low / 2.0; }
double half(const Model& m) { return m.high / 2.0 - m.low / 2.0; }

double opamp(const Model& m, double v) { return middle(m) + half(m) * std::tanh(m.gain * v / half(m)); }

// How fast tanh rises. It reaches zero far from the middle.
double tanh_slope(double x) {
    const double c = std::cosh(x);
    return 1.0 / c / c;
}

// An op-amp's tangents are of little use far from where they touch: steep in
// the middle, and flat at the limits. All voltages here are in units of the scale,
// and outputs run from -1 to 1. Returns true if it changed `wanted`.
bool limit_opamp(double at, double& wanted, char& turned) {
    if (std::abs(wanted - at) <= 0.1) return false;
    const double output = std::tanh(at) + (wanted - at) * tanh_slope(at);  // where the tangent leads
    if (std::abs(output) < 1.0) {
        // Go to where the CURVE has this output, as for a junction.
        wanted = std::atanh(output);
        return true;
    }
    if ((wanted > 0.0) == (output > 0.0)) return false;  // at that limit, or beyond it
    // At one limit, but the circuit answers with an input for the other. With
    // positive feedback it stays there. With negative feedback it would come
    // back again, and then the answer lies between.
    if (!turned) {
        turned = true;
        return false;
    }
    wanted = 0.0;
    return true;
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
            add(k, be, eb, p.model.saturation, thermal_voltage, true, p.model.transit, p.model.junction);
            add(k, bc, cb, p.model.saturation, thermal_voltage, false, p.model.reverse_transit, p.model.collector_junction);
        } else if (is_mosfet(p)) {
            const double sign = p.kind == PartKind::Pmos ? -1.0 : 1.0;
            controls_.push_back({p.name, k, Curve::Gate, p.b, p.c, sign, 0.0, p.model.threshold, true, 0.0, {p.model.gate_source}});
            controls_.push_back({p.name, k, Curve::Gate, p.b, p.a, sign, 0.0, p.model.threshold, false, 0.0, {p.model.gate_drain}});
        } else if (p.kind == PartKind::OpAmp) {
            controls_.push_back({p.name, k, Curve::OpAmp, p.a, p.b, half(p.model) / p.model.gain});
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
    for (const Control& j : controls_) out.push_back(j.kind == Curve::Gate ? j.knee + (j.starts_on ? 0.5 * j.scale : 0.0) : j.starts_on ? j.knee : 0.0);
    return out;
}

std::vector<double> Devices::conducting(double amperes) const {
    std::vector<double> out;
    for (const Control& j : controls_) {
        if (j.kind == Curve::Gate) {
            const double above = std::sqrt(2.0 * amperes / circuit_.parts[j.index].model.transconductance);
            out.push_back(j.knee + (j.starts_on ? above * j.scale : 0.0));
        } else {
            out.push_back(j.starts_on ? j.scale * std::log1p(amperes / j.saturation) : 0.0);
        }
    }
    return out;
}

bool Devices::stores(std::size_t i) const { return controls_[i].transit > 0.0 || controls_[i].depletion.capacitance > 0.0; }

Charge Devices::charge(std::size_t i, double v) const {
    const Control& j = controls_[i];
    if (!stores(i)) return {};
    if (j.kind == Curve::Gate) return {j.depletion.capacitance * v, j.depletion.capacitance, j.depletion.capacitance};
    Charge out = depletion(j.depletion, v);
    out.fixed = out.farads;
    out.coulombs += j.transit * j.saturation * std::expm1(v / j.scale);
    out.farads += j.transit * j.saturation / j.scale * std::exp(v / j.scale);
    return out;
}

std::vector<Charge> Devices::charges(const std::vector<double>& at) const {
    std::vector<Charge> out;
    for (std::size_t i = 0; i < at.size(); ++i) out.push_back(charge(i, at[i]));
    return out;
}

Devices::ChargingCurrent Devices::charging(std::size_t i, double v, const Terms& terms) const {
    if (terms.charging.empty() || !stores(i)) return {};
    const Charging& c = terms.charging[i];
    const Charge q = charge(i, v);
    return {c.rate * (q.coulombs - c.before), c.rate * q.farads, c.rate * (std::abs(q.coulombs) + std::abs(c.before))};
}

void Devices::add_capacitance(const std::vector<double>& at, Terms& terms) const {
    std::size_t j = 0, q = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::Diode) terms.slope[k] += charge(j, at[j]).farads;
        if (is_transistor(p)) {
            TransistorLine& t = terms.transistors[q++];
            const double be = charge(j, at[j]).farads, bc = charge(j + 1, at[j + 1]).farads;
            t.base_vbe += be;
            t.base_vbc += bc;
            t.collector_vbc -= bc;
        }
        j += is_transistor(p) ? 2 : is_curved(p) ? 1 : 0;
    }
}

double Devices::opamp_output(const Part& p, double v, const Terms& terms) {
    const double curve = opamp(p.model, v);
    if (terms.opamp_share == 1.0 || p.c == ground) return curve;
    return terms.opamp_share * curve + (1.0 - terms.opamp_share) * terms.shunt_to[p.c - 1];
}

void Devices::linearise(const std::vector<double>& at, Terms& terms) const {
    std::size_t j = 0;
    terms.transistors.clear();
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::Diode) {
            const double v = at[j];
            const ChargingCurrent q = charging(j++, v, terms);
            const DiodeCurrent still = diode(p.model, v);
            terms.slope[k] = still.slope + q.slope;
            terms.start[k] = v;
            terms.offset[k] = still.amperes + q.amperes;
        } else if (is_transistor(p)) {
            const Model& m = p.model;
            const double vbe = at[j], vbc = at[j + 1];
            const ChargingCurrent be = charging(j, vbe, terms), bc = charging(j + 1, vbc, terms);
            j += 2;
            TransistorLine t{vbe, vbc, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
            if (is_mosfet(p)) {
                const auto [amperes, by_vgs, by_vgd] = mosfet(p, vbe, vbc);
                t.collector = amperes;
                t.collector_vbe = by_vgs;
                t.collector_vbc = by_vgd;
            } else {
                const double f = m.saturation / thermal_voltage * std::exp(vbe / thermal_voltage);  // dF / dvbe
                const double r = m.saturation / thermal_voltage * std::exp(vbc / thermal_voltage);  // dR / dvbc
                const auto [collector, base] = transistor(m, vbe, vbc);
                t = {vbe, vbc, collector, base, f, -r - r / m.reverse_gain - junction_gmin,
                     f / m.forward_gain + junction_gmin, r / m.reverse_gain + junction_gmin};
            }
            // Charge comes in through the base or gate, and pushes as much out at the other side.
            t.base += be.amperes + bc.amperes;
            t.base_vbe += be.slope;
            t.base_vbc += bc.slope;
            t.collector -= bc.amperes;
            t.collector_vbc -= bc.slope;
            // Turning the sign of voltages and currents leaves the slopes as they are.
            if (p.kind == PartKind::Pnp) t = {-t.vbe, -t.vbc, -t.collector, -t.base, t.collector_vbe, t.collector_vbc, t.base_vbe, t.base_vbc};
            terms.transistors.push_back(t);
        } else if (p.kind == PartKind::OpAmp) {
            const double v = at[j++];
            terms.slope[k] = terms.opamp_share * p.model.gain * tanh_slope(p.model.gain * v / half(p.model));  // volts per volt
            terms.start[k] = v;
            terms.offset[k] = opamp_output(p, v, terms);
        }
    }
}

bool Devices::limit(const std::vector<double>& at, std::vector<double>& wanted, std::vector<char>& turned) const {
    bool held_back = false;
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        const Control& j = controls_[i];
        if (j.kind == Curve::Gate) {
            double above = j.scale * (wanted[i] - j.knee);
            if (!limit_gate(j.scale * (at[i] - j.knee), above)) continue;
            wanted[i] = j.knee + j.scale * above;
            held_back = true;
            continue;
        }
        if (j.kind == Curve::OpAmp) {
            double x = wanted[i] / j.scale;
            if (!limit_opamp(at[i] / j.scale, x, turned[i])) continue;
            wanted[i] = x * j.scale;
            held_back = true;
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

void Devices::push(std::vector<double>& at, std::size_t part, int side) const {
    for (std::size_t i = 0; i < controls_.size(); ++i)
        if (controls_[i].index == part) at[i] = 100.0 * side * controls_[i].scale;  // where the curve is flat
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
    std::size_t j = 0, q = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const std::size_t first = mna.first_current(k);
        // Rounding in a current: what one unit in the last place of the node
        // voltages amounts to, through the slope.
        if (p.kind == PartKind::Diode) {
            const double v = volts[p.a] - volts[p.b];
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j]);
            const ChargingCurrent c = charging(j++, v, terms);
            compare(diode(p.model, v).amperes + c.amperes, solution.amperes[first], terms.slope[k] * size + p.model.saturation + c.rounding, p.a, p.b);
        } else if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[q++];
            const double sign = mirror(p), vbe = sign * (volts[p.b] - volts[p.c]), vbc = sign * (volts[p.b] - volts[p.a]);
            const ChargingCurrent be = charging(j, vbe, terms), bc = charging(j + 1, vbc, terms);
            const TransistorCurrents still = is_mosfet(p) ? TransistorCurrents{mosfet(p, vbe, vbc).amperes, 0.0} : transistor(p.model, vbe, vbc);
            const double threshold = is_mosfet(p) ? std::abs(p.model.threshold) : 0.0;
            const double e = threshold + std::abs(volts[p.b]) + std::abs(volts[p.c]) + std::abs(at[j]);
            const double c = threshold + std::abs(volts[p.b]) + std::abs(volts[p.a]) + std::abs(at[j + 1]);
            j += 2;
            const double saturation = is_mosfet(p) ? 0.0 : p.model.saturation * (1.0 + 1.0 / p.model.reverse_gain);
            compare(sign * (still.collector - bc.amperes), solution.amperes[first], std::abs(t.collector_vbe) * e + std::abs(t.collector_vbc) * c + saturation + bc.rounding, p.a, p.c);
            compare(sign * (still.base + be.amperes + bc.amperes), solution.amperes[first + 1], t.base_vbe * e + t.base_vbc * c + saturation + be.rounding + bc.rounding, p.b, p.c);
        } else if (p.kind == PartKind::OpAmp) {
            // In volts, at the output. See Mna for the equation and its scale.
            const double real = opamp_output(p, volts[p.a] - volts[p.b], terms), missing = real - volts[p.c];
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j++]);
            const double rounding = terms.slope[k] * size + std::abs(p.model.low) + std::abs(p.model.high);
            if (!(std::abs(missing) <= tolerance * std::abs(real) + 16.0 * epsilon * rounding)) out.within = false;
            out.by_equation[*mna.branch_row(k)] = -missing * Mna::row_scale(terms.slope[k]);
        }
    }
    return out;
}

}  // namespace komvos
