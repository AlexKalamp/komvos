#include "devices.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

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

double diode(const Model& m, double v) {
    return m.saturation * std::expm1(v / (m.emission * thermal_voltage)) + junction_gmin * v;
}

}  // namespace

Devices::Devices(const Circuit& circuit) : circuit_(circuit) {
    const auto add = [this](const std::string& part, NodeId plus, NodeId minus, double saturation, double scale, bool starts_on) {
        const double knee = std::max(0.0, scale * std::log(scale / (std::numbers::sqrt2 * saturation)));
        junctions_.push_back({part, plus, minus, saturation, scale, knee, starts_on});
    };
    for (const Part& p : circuit.parts) {
        if (p.kind == PartKind::Diode) {
            add(p.name, p.a, p.b, p.model.saturation, p.model.emission * thermal_voltage, true);
        } else if (p.kind == PartKind::Npn) {
            add(p.name, p.b, p.c, p.model.saturation, thermal_voltage, true);
            add(p.name, p.b, p.a, p.model.saturation, thermal_voltage, false);
        }
    }
}

std::vector<double> Devices::voltages(const std::vector<double>& node_volts) const {
    std::vector<double> out;
    for (const Junction& j : junctions_) out.push_back(node_volts[j.plus] - node_volts[j.minus]);
    return out;
}

std::vector<std::string> Devices::overdriven(const std::vector<double>& node_volts) const {
    std::vector<std::string> out;
    for (const Junction& j : junctions_)
        if (node_volts[j.plus] - node_volts[j.minus] > 2.0 * std::max(1.0, j.scale / thermal_voltage) && (out.empty() || out.back() != j.part))
            out.push_back(j.part);
    return out;
}

std::vector<double> Devices::starting_point() const {
    std::vector<double> out;
    for (const Junction& j : junctions_) out.push_back(j.starts_on ? j.knee : 0.0);
    return out;
}

std::vector<double> Devices::conducting(double amperes) const {
    std::vector<double> out;
    for (const Junction& j : junctions_) out.push_back(j.starts_on ? j.scale * std::log1p(amperes / j.saturation) : 0.0);
    return out;
}

void Devices::linearise(const std::vector<double>& at, Terms& terms) const {
    std::size_t j = 0;
    terms.transistors.clear();
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (p.kind == PartKind::Diode) {
            const Junction& junction = junctions_[j];
            const double v = at[j++];
            terms.slope[k] = junction.saturation / junction.scale * std::exp(v / junction.scale) + junction_gmin;
            terms.start[k] = v;
            terms.offset[k] = diode(p.model, v);
        } else if (p.kind == PartKind::Npn) {
            const Model& m = p.model;
            const double vbe = at[j++], vbc = at[j++];
            const double f = m.saturation / thermal_voltage * std::exp(vbe / thermal_voltage);  // dF / dvbe
            const double r = m.saturation / thermal_voltage * std::exp(vbc / thermal_voltage);  // dR / dvbc
            const auto [collector, base] = transistor(m, vbe, vbc);
            terms.transistors.push_back({vbe, vbc, collector, base, f, -r - r / m.reverse_gain - junction_gmin,
                                         f / m.forward_gain + junction_gmin, r / m.reverse_gain + junction_gmin});
        }
    }
}

// The rule used in SPICE since the 1970s (Nagel). Above the knee, a tangent
// overshoots wildly: it asks for a voltage at which the real current would be
// astronomical. Take the voltage where the CURVE gives the current that the
// tangent predicted, which grows with the logarithm instead.
bool Devices::limit(const std::vector<double>& at, std::vector<double>& wanted) const {
    bool held_back = false;
    for (std::size_t i = 0; i < junctions_.size(); ++i) {
        const Junction& j = junctions_[i];
        const double step = wanted[i] - at[i];
        if (!(wanted[i] > j.knee && std::abs(step) > 2.0 * j.scale)) continue;
        if (at[i] > 0.0) wanted[i] = step > -j.scale ? at[i] + j.scale * std::log1p(step / j.scale) : j.knee;
        else wanted[i] = j.scale * std::log(std::max(wanted[i] / j.scale, 1.0));
        held_back = true;
    }
    return held_back;
}

Devices::Mismatch Devices::mismatch(const Mna& mna, const Solution& solution, const std::vector<double>& at,
                                    const Terms& terms, double tolerance) const {
    Mismatch out{true, std::vector<double>(circuit_.nodes.size(), 0.0), std::vector<double>(circuit_.nodes.size(), 0.0), 0.0};
    constexpr double epsilon = std::numeric_limits<double>::epsilon();
    const auto& volts = solution.volts;
    const auto compare = [&](double real, double line, double rounding, NodeId from, NodeId to) {
        const double missing = real - line, difference = std::abs(missing);
        // Written so that a NaN fails.
        if (!(difference <= tolerance * std::abs(real) + 16.0 * epsilon * rounding + negligible_current)) out.within = false;
        // What leaves one node enters the other.
        out.by_node[from] += missing;
        out.by_node[to] -= missing;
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
            const double size = std::abs(volts[p.a]) + std::abs(volts[p.b]) + std::abs(at[j++]);
            compare(diode(p.model, v), solution.amperes[first], terms.slope[k] * size + p.model.saturation, p.a, p.b);
        } else if (p.kind == PartKind::Npn) {
            const TransistorLine& t = terms.transistors[q++];
            const auto [collector, base] = transistor(p.model, volts[p.b] - volts[p.c], volts[p.b] - volts[p.a]);
            const double e = std::abs(volts[p.b]) + std::abs(volts[p.c]) + std::abs(at[j]);
            const double c = std::abs(volts[p.b]) + std::abs(volts[p.a]) + std::abs(at[j + 1]);
            j += 2;
            const double saturation = p.model.saturation * (1.0 + 1.0 / p.model.reverse_gain);
            compare(collector, solution.amperes[first], std::abs(t.collector_vbe) * e + std::abs(t.collector_vbc) * c + saturation, p.a, p.c);
            compare(base, solution.amperes[first + 1], t.base_vbe * e + t.base_vbc * c + saturation, p.b, p.c);
        }
    }
    return out;
}

}  // namespace komvos
