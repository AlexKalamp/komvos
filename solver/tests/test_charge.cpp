// Charge stored in diodes, transistors and MOSFETs. Reference answers come from charge
// control: the current into a junction either adds to its charge q or recombines, i = dq/dt + I(v).
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <complex>
#include <numbers>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr double vt = 1.380649e-23 * 300.15 / 1.602176634e-19;

TransientResult run(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    for (const auto& d : parsed.errors) UNSCOPED_INFO(d.message);
    REQUIRE(parsed.ok());
    auto r = solve_transient(parsed.circuit, *transient_settings(parsed));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
const std::vector<double>& volts(const TransientResult& r, const std::string& node) {
    const auto it = std::find(r.nodes.begin(), r.nodes.end(), node);
    REQUIRE(it != r.nodes.end());
    return r.voltages[static_cast<std::size_t>(it - r.nodes.begin())];
}
const std::vector<double>& amperes(const TransientResult& r, const std::string& part) {
    const auto it = std::find(r.parts.begin(), r.parts.end(), part);
    REQUIRE(it != r.parts.end());
    return r.currents[static_cast<std::size_t>(it - r.parts.begin())];
}
double integral(const std::vector<double>& t, const std::vector<double>& y) {
    double sum = 0.0;
    for (std::size_t i = 1; i < t.size(); ++i) sum += (t[i] - t[i - 1]) * (y[i] + y[i - 1]) / 2.0;
    return sum;
}
std::string first_error(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    REQUIRE(!parsed.errors.empty());
    return parsed.errors[0].message;
}

}  // namespace

TEST_CASE("a steady current fills a diode with charge") {
    const auto r = run("I1 0 a 1m\nD1 a 0 DX\n.model DX D(IS=1e-14 N=1.5 TT=1u)\n.tran 20n 5u uic\n");
    for (std::size_t i = 1; i < r.times.size(); ++i) {
        const double stored = -std::expm1(-r.times[i] / 1e-6);  // share of its final charge
        // Its first femtocoulomb takes the voltage up in no time: 0.4 V in a picosecond.
        if (r.times[i] < 1e-11) continue;
        CAPTURE(r.times[i]);
        CHECK_THAT(volts(r, "a")[i], WithinAbs(1.5 * vt * std::log1p(1e-3 * stored / 1e-14), 2e-4));
    }
}

TEST_CASE("a diode conducts backwards until its charge is gone") {
    // From IF = 10 mA to IR = 5 mA the other way: q reaches zero after TT ln(1 + IF / IR), and then v = 0.
    const auto r = run("I1 0 a PULSE(10m -5m 100n 10p 10p 1u 3u)\nR1 a 0 100k\nD1 a 0 DX\n.model DX D(IS=1e-14 TT=100n CJO=1p)\n.tran 1n 400n\n");
    const auto& v = volts(r, "a");
    const auto zero = static_cast<std::size_t>(std::find_if(v.begin(), v.end(), [](double x) { return x < 0.0; }) - v.begin());
    REQUIRE(zero < v.size());
    CHECK_THAT(r.times[zero] - 100e-9, WithinRel(100e-9 * std::log(3.0), 5e-3));
    CHECK_THAT(amperes(r, "D1")[zero - 1], WithinRel(-5e-3, 1e-2));
}

TEST_CASE("a junction with no grading is an ordinary capacitor") {
    const auto r = run("V1 in 0 5\nR1 in out 10k\nD1 0 out DX\n.model DX D(IS=1e-14 CJO=100p M=0)\n.tran 50n 5u uic\n");
    for (std::size_t i = 0; i < r.times.size(); ++i)
        CHECK_THAT(volts(r, "out")[i], WithinAbs(-5.0 * std::expm1(-r.times[i] / 1e-6), 5e-4));
}

TEST_CASE("the capacitance of a junction depends on its voltage") {
    // Along a ramp of 1 V/us, i = C(v) dv/dt + I(v). Above VJ / 2 the capacitance goes on along its tangent.
    const auto r = run("V1 a 0 PULSE(-5 0.55 0 5.55u 1u 1u 10u)\nD1 a 0 DX\n.model DX D(IS=1e-14 CJO=100p VJ=0.8 M=0.4)\n.tran 50n 5.55u uic\n");
    const auto& v = volts(r, "a");
    for (std::size_t i = 2; i < r.times.size(); ++i) {
        if (r.times[i] < 1e-8) continue;
        const double c = v[i] < 0.4 ? 100e-12 * std::pow(1.0 - v[i] / 0.8, -0.4)
                                    : 100e-12 * std::pow(0.5, -1.4) * (1.0 - 0.5 * 1.4 + 0.4 * v[i] / 0.8);
        CAPTURE(v[i]);
        CHECK_THAT(amperes(r, "D1")[i], WithinRel(c * 1e6 + 1e-14 * std::expm1(v[i] / vt) + 1e-12 * v[i], 2e-3));
    }
}

TEST_CASE("the charge that goes into a gate matches its capacitances") {
    // Gate from 0 to 10 V, drain from 24 V to nearly 0: Q = CGS 10 + CGD (24 + 10 - vds).
    const auto r = run("V1 vdd 0 24\nV2 in 0 PULSE(0 10 100n 10n 10n 20u 50u)\nR1 in g 100\nR2 vdd d 24\nM1 d g 0 0 MX\n"
                       ".model MX NMOS(VTO=3 KP=2 CGS=800p CGD=150p)\n.tran 50n 10u\n");
    const double vds = volts(r, "d").back();
    CHECK_THAT(integral(r.times, amperes(r, "M1.g")), WithinRel(800e-12 * 10.0 + 150e-12 * (34.0 - vds), 2e-3));
    for (std::size_t i = 0; i < r.times.size(); ++i)
        CHECK_THAT(amperes(r, "M1.d")[i] + amperes(r, "M1.g")[i] + amperes(r, "M1.s")[i], WithinAbs(0.0, 1e-14));
}

TEST_CASE("a PMOS stores charge like an NMOS in a mirror") {
    const std::string rest = "R1 in g 1k\nR2 vdd d 100\nM1 d g 0 0 MX\n.tran 20n 5u\n";
    const auto n = run("V1 vdd 0 10\nV2 in 0 PULSE(0 8 100n 10n 10n 2u 5u)\n.model MX NMOS(VTO=2 KP=100m CGS=200p CGD=50p)\n" + rest);
    const auto p = run("V1 vdd 0 -10\nV2 in 0 PULSE(0 -8 100n 10n 10n 2u 5u)\n.model MX PMOS(VTO=-2 KP=100m CGS=200p CGD=50p)\n" + rest);
    REQUIRE(n.times.size() == p.times.size());
    for (std::size_t i = 0; i < n.times.size(); ++i) {
        CHECK_THAT(volts(n, "d")[i] + volts(p, "d")[i], WithinAbs(0.0, 1e-9));
        CHECK_THAT(amperes(n, "M1.g")[i] + amperes(p, "M1.g")[i], WithinAbs(0.0, 1e-9));
    }
}

TEST_CASE("over a whole period a junction gives back what it took") {
    // Without leaks, no net current passes a capacitor in the steady state, however crooked its curve.
    const auto r = run("V1 a 0 SIN(-3 3 1meg)\nD1 a 0 DX\n.model DX D(IS=1e-18 CJO=50p VJ=0.7 M=0.5 TT=1n)\n.tran 10n 3u\n");
    const auto& i = amperes(r, "D1");
    const double peak = *std::max_element(i.begin(), i.end());
    CHECK(peak > 1e-4);
    CHECK_THAT(integral(r.times, i), WithinAbs(0.0, 1e-3 * peak * 1e-6));
}

TEST_CASE("without charge parameters, or with zeros, nothing changes") {
    const std::string circuit = "V1 in 0 SIN(0 5 1k)\nR1 in a 1k\nD1 a b DX\nC1 b 0 1u\nR2 b 0 10k\nQ1 in b e QX\nR3 e 0 1k\nM1 in b s s MX\nR4 s 0 1k\n.tran 50u 3m uic\n";
    const auto plain = run(circuit + ".model DX D(IS=1e-14)\n.model QX NPN(IS=1e-15)\n.model MX NMOS(VTO=1 KP=1m)\n");
    const auto zeros = run(circuit + ".model DX D(IS=1e-14 TT=0 CJO=0 VJ=0.7 M=0.4)\n.model QX NPN(IS=1e-15 TF=0 TR=0 CJE=0 CJC=0)\n"
                                     ".model MX NMOS(VTO=1 KP=1m CGS=0 CGD=0)\n");
    CHECK(plain.times == zeros.times);
    CHECK(plain.voltages == zeros.voltages);
}

TEST_CASE("charge changes nothing at DC") {
    const std::string circuit = "V1 in 0 5\nR1 in b 10k\nR2 in c 1k\nQ1 c b 0 QX\nD1 c d DX\nR3 d 0 1k\n";
    const auto plain = solve_dc(circuit + ".model DX D(IS=1e-14)\n.model QX NPN(IS=1e-15)\n");
    const auto charged = solve_dc(circuit + ".model DX D(IS=1e-14 TT=1u CJO=1n)\n.model QX NPN(IS=1e-15 TF=1n TR=1u CJE=1n CJC=1n)\n");
    REQUIRE(plain.status == Status::Solved);
    for (std::size_t n = 0; n < plain.voltages.size(); ++n) CHECK(plain.voltages[n].volts == charged.voltages[n].volts);
}

TEST_CASE("a transistor's current gain falls with frequency") {
    // Into a short: beta(f) = beta / (1 + j f / f_beta), and |gain| = 1 near fT = gm / (2 pi (C_be + C_bc)).
    const auto parsed = parse_netlist("V1 c 0 5\nI1 0 b DC 10u AC 1\nQ1 c b 0 QX\n.model QX NPN(IS=1e-14 BF=100 TF=1n)\n.ac dec 10 1k 1g\n");
    REQUIRE(parsed.ok());
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(r.status == Status::Solved);
    const auto c = static_cast<std::size_t>(std::find(r.parts.begin(), r.parts.end(), "Q1.c") - r.parts.begin());
    for (std::size_t i = 0; i < r.frequencies.size(); ++i) {
        // With TF alone: ib = v (gm / beta + jw TF gm).
        const std::complex<double> expected = 1.0 / std::complex<double>(1.0 / 100.0, 2.0 * std::numbers::pi * r.frequencies[i] * 1e-9);
        CHECK_THAT(std::abs(r.currents[c][i] / expected), WithinRel(1.0, 1e-5));
    }
}

TEST_CASE("a small sine over time matches the AC answer") {
    // Two different ways through the solver, around the same working point.
    const std::string circuit = "V1 vcc 0 12\nR1 in b 1k\nR2 vcc c 1k\nQ1 c b 0 QX\n.model QX NPN(IS=1e-14 BF=100 TF=400p TR=50n CJE=5p CJC=4p)\n";
    const auto parsed = parse_netlist(circuit + "V2 in 0 DC 0.7 AC 1\n.ac lin 1 20meg 20meg\n");
    const auto ac = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(ac.status == Status::Solved);
    const auto at = [](const auto& r) { return static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), "c") - r.nodes.begin()); };
    const auto r = run(circuit + "V2 in 0 SIN(0.7 1m 20meg)\n.tran 0.5n 1u\n");
    const auto& v = volts(r, "c");
    double low = INFINITY, high = -INFINITY;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (r.times[i] > 900e-9) low = std::min(low, v[i]), high = std::max(high, v[i]);
    CHECK_THAT((high - low) / 2e-3, WithinRel(std::abs(ac.voltages[at(ac)][0]), 5e-3));
}

TEST_CASE("switching with charge needs no jumps") {
    const auto r = run("V1 vcc 0 5\nR1 vcc c1 1k\nR2 vcc b1 47k\nR3 vcc b2 47k\nR4 vcc c2 1k\nC1 c1 b2 1n IC=0\nC2 c2 b1 1n IC=1\n"
                       "Q1 c1 b1 0 QX\nQ2 c2 b2 0 QX\n.model QX NPN(IS=10f TF=400p TR=50n CJE=5p CJC=4p)\n.tran 1u 200u uic\n");
    CHECK(r.jumps == 0);
    CHECK(r.times.size() < 20000);
}

TEST_CASE("the equations of a step with stored charge, as shown to people") {
    const auto parsed = parse_netlist("V1 in 0 PULSE(5 -5 1u 10n 10n 1u 4u)\nR1 in a 1k\nD1 a 0 DX\nM1 in a 0 0 MX\nQ1 in a 0 QX\n"
                                      ".model DX D(TT=100n CJO=10p)\n.model MX NMOS(VTO=1 KP=1m CGS=10p CGD=5p)\n.model QX NPN(TF=1n TR=10n CJE=5p CJC=4p)\n.tran 10n 2u\n");
    REQUIRE(parsed.ok());
    const auto e = explain_transient(parsed.circuit, *transient_settings(parsed), 1.05e-6);
    REQUIRE(e.status == Status::Solved);
    const std::size_t n = e.unknowns.size();
    std::vector<double> sum(n, 0.0), size(n, 0.0);
    for (const auto& entry : e.entries) {
        const double term = entry.column == n ? -entry.value.real() : entry.value.real() * e.solution[entry.column].real();
        sum[entry.row] += term;
        size[entry.row] += std::abs(term);
    }
    for (std::size_t i = 0; i < n; ++i) CHECK_THAT(sum[i], WithinAbs(0.0, 1e-9 * size[i]));
}

TEST_CASE("a suggested stop time shows how gates charge") {
    const auto parsed = parse_netlist("V1 in 0 5\nR1 in g 10k\nR2 in d 1k\nM1 d g 0 0 MX\n.model MX NMOS(VTO=2 KP=1m CGS=100p CGD=1f)\n");
    const double stop = suggest_stop_time(parsed.circuit);  // the gate takes 1 us
    CHECK(stop >= 2e-6);
    CHECK(stop <= 2e-5);
}

TEST_CASE("mistakes in charge parameters are explained") {
    CHECK_THAT(first_error("V1 a 0 1\nD1 a 0 X\n.model X D(TT=-1n)\n"), ContainsSubstring("TT cannot be negative"));
    CHECK_THAT(first_error("V1 a 0 1\nD1 a 0 X\n.model X D(VJ=0)\n"), ContainsSubstring("VJ must be greater than zero"));
    CHECK_THAT(first_error("V1 a 0 1\nD1 a 0 X\n.model X D(M=1)\n"), ContainsSubstring("M must be from 0 to 0.9"));
    CHECK_THAT(first_error("V1 a 0 1\nD1 a 0 X\n.model X D(BV=5)\n"), ContainsSubstring("CJO"));
    CHECK_THAT(first_error("V1 a 0 1\nQ1 a a 0 X\n.model X NPN(CJC=-1p)\n"), ContainsSubstring("CJC cannot be negative"));
    CHECK_THAT(first_error("V1 a 0 1\nM1 a a 0 0 X\n.model X NMOS(CGSO=1n)\n"), ContainsSubstring("CGS"));
    CHECK(parse_netlist("V1 a 0 1\nD1 a 0 X\n.model X D(CJ0=1p)\n").ok());
}
