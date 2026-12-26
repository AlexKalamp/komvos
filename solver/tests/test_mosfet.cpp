// MOSFETs with the square law (SPICE level 1), body joined to the source, no charge:
//   off         vgs < VTO              id = 0
//   linear      vds < vgs - VTO        id = KP ((vgs - VTO) vds - vds^2 / 2) (1 + LAMBDA vds)
//   saturation  otherwise              id = KP / 2 (vgs - VTO)^2 (1 + LAMBDA vds)
// Reference answers come from those formulas, solved here by hand or by bisection.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <functional>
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

const std::string models = ".model N1 NMOS(VTO=2 KP=2m LAMBDA=0.02)\n.model P1 PMOS(VTO=-2 KP=2m LAMBDA=0.02)\n"
                           ".model N0 NMOS(VTO=1 KP=200u)\n.model P0 PMOS(VTO=-1 KP=200u)\n";

double volts(const DcResult& r, const std::string& node) {
    for (const auto& v : r.voltages)
        if (v.node == node) return v.volts;
    FAIL("no node " << node);
    return 0;
}
double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no part " << part);
    return 0;
}
DcResult solved(const std::string& netlist) {
    auto r = solve_dc(netlist + models);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
std::string first_error(const std::string& netlist) {
    const auto r = solve_dc(netlist + models);
    REQUIRE(r.status == Status::Failed);
    REQUIRE(!r.diagnostics.empty());
    CHECK(r.voltages.empty());
    return r.diagnostics[0].message;
}
// The textbook form, with the 1e-12 S leak from drain to source.
double nmos(double vgs, double vds, double vto = 2.0, double kp = 2e-3, double lambda = 0.02) {
    if (vds < 0.0) return -nmos(vgs - vds, -vds, vto, kp, lambda);
    const double over = vgs - vto;
    const double channel = over <= 0.0 ? 0.0 : vds < over ? over * vds - vds * vds / 2.0 : over * over / 2.0;
    return kp * channel * (1.0 + lambda * vds) + 1e-12 * vds;
}
double bisect(const std::function<double(double)>& f, double low, double high) {
    for (int i = 0; i < 200; ++i) {
        const double middle = (low + high) / 2.0;
        (f(middle) > 0.0 ? high : low) = middle;
    }
    return (low + high) / 2.0;
}

}  // namespace

TEST_CASE("a MOSFET follows the square law in every region") {
    for (double vgs : {-3.0, 0.0, 1.999, 2.0, 2.001, 3.0, 5.0, 12.0})
        for (double vds : {-10.0, -3.0, -0.5, 0.0, 0.1, 1.0, 2.999, 3.0, 3.001, 20.0}) {
            CAPTURE(vgs, vds);
            const auto r = solved("V1 g 0 " + std::to_string(vgs) + "\nV2 d 0 " + std::to_string(vds) + "\nM1 d g 0 0 N1\n");
            const double expected = nmos(vgs, vds);
            CHECK_THAT(amperes(r, "M1.d"), WithinRel(expected, 1e-12) || WithinAbs(expected, 1e-20));
            CHECK(amperes(r, "M1.g") == 0.0);
            CHECK_THAT(amperes(r, "M1.s"), WithinRel(-expected, 1e-12) || WithinAbs(-expected, 1e-20));
            // A PMOS is its mirror image.
            const auto p = solved("V1 g 0 " + std::to_string(-vgs) + "\nV2 d 0 " + std::to_string(-vds) + "\nM1 d g 0 0 P1\n");
            CHECK_THAT(amperes(p, "M1.d"), WithinRel(-expected, 1e-12) || WithinAbs(-expected, 1e-20));
        }
}

TEST_CASE("a MOSFET switch, on and off") {
    // On: 20m (3 d - d^2 / 2) = (12 - d) / 1k
    const auto on = solve_dc("V1 vdd 0 12\nV2 g 0 5\nR1 vdd d 1k\nM1 d g 0 0 M\n.model M NMOS(VTO=2 KP=20m)\n");
    REQUIRE(on.status == Status::Solved);
    const double d = bisect([](double v) { return nmos(5, v, 2, 20e-3, 0) - (12 - v) / 1e3; }, 0, 12);
    CHECK_THAT(volts(on, "d"), WithinRel(d, 1e-12));
    const auto off = solved("V1 vdd 0 12\nR1 vdd d 1k\nM1 d 0 0 0 N1\n");
    CHECK_THAT(volts(off, "d"), WithinRel(12.0, 1e-8));
    CHECK_THAT(amperes(off, "M1.d"), WithinRel(12e-12, 1e-3));
}

TEST_CASE("MOSFETs bias themselves through feedback") {
    // Diode-connected: KP / 2 (v - VTO)^2 = (10 - v) / R, without modulation.
    for (double r : {10.0, 1e3, 1e5, 1e8}) {
        CAPTURE(r);
        const auto a = solved("V1 vdd 0 10\nR1 vdd d " + std::to_string(r) + "\nM1 d d 0 0 N0\n");
        const double v = bisect([r](double x) { return nmos(x, x, 1, 200e-6, 0) - (10 - x) / r; }, 0, 10);
        CHECK_THAT(volts(a, "d"), WithinRel(v, 1e-9));
    }
    // A follower at a high voltage.
    const auto f = solved("V1 vdd 0 400\nV2 g 0 300\nR1 s 0 10k\nM1 vdd g s s N1\n");
    const double s = bisect([](double x) { return x / 1e4 - nmos(300 - x, 400 - x); }, 0, 300);
    CHECK_THAT(volts(f, "s"), WithinRel(s, 1e-10));
}

TEST_CASE("a CMOS inverter over its whole input range") {
    for (int k = 0; k <= 50; ++k) {
        const double in = 0.1 * k;
        CAPTURE(in);
        const auto r = solved("V1 vdd 0 5\nV2 in 0 " + std::to_string(in) + "\nM1 out in 0 0 N1\nM2 out in vdd vdd P1\n");
        const double out = bisect([in](double v) { return nmos(in, v) - nmos(5 - in, 5 - v); }, 0, 5);
        CHECK_THAT(volts(r, "out"), WithinAbs(out, 1e-6));
    }
}

TEST_CASE("CMOS gates chained together") {
    // Ten inverters restore a poor input to full levels.
    std::string text = "V1 vdd 0 5\nV2 n0 0 2.2\n";
    for (int k = 0; k < 10; ++k) {
        const std::string i = std::to_string(k), o = std::to_string(k + 1);
        text += "M" + o + "n n" + o + " n" + i + " 0 0 N1\nM" + o + "p n" + o + " n" + i + " vdd vdd P1\n";
    }
    const auto r = solved(text);
    CHECK_THAT(volts(r, "n10"), WithinAbs(0.0, 1e-6));
    CHECK_THAT(volts(r, "n9"), WithinAbs(5.0, 1e-6));
}

TEST_CASE("a MOSFET that discharges a capacitor") {
    // From 10 V, a constant 9 mA down to 3 V, then a curve.
    const auto parsed = parse_netlist("V1 g 0 5\nC1 d 0 1u IC=10\nM1 d g 0 0 M\n.model M NMOS(VTO=2 KP=2m)\n");
    REQUIRE(parsed.ok());
    TransientSettings settings;
    settings.stop = 3e-3;
    settings.start = Start::InitialConditions;
    const auto r = solve_transient(parsed.circuit, settings);
    REQUIRE(r.status == Status::Solved);
    const double corner = 7.0 / 9000.0;
    for (std::size_t i = 0; i < r.times.size(); ++i) {
        const double t = r.times[i], fall = std::exp(-6000.0 * (t - corner));
        const double v = t < corner ? 10.0 - 9000.0 * t : 6.0 * fall / (1.0 + fall);
        CAPTURE(t);
        CHECK_THAT(r.voltages[1][i], WithinAbs(v, 0.01));
    }
}

TEST_CASE("a MOSFET amplifier's gain") {
    // Saturated at 3 V on the gate: gm = KP (vgs - VTO) (1 + LAMBDA vds), gds = KP / 2 (vgs - VTO)^2 LAMBDA.
    const auto parsed = parse_netlist("V1 vdd 0 12\nV2 g 0 3 AC 1\nR1 vdd d 5k\nM1 d g 0 0 N1\n.ac lin 1 1k 1k\n" + models);
    REQUIRE(parsed.ok());
    const double d = bisect([](double v) { return nmos(3, v) - (12 - v) / 5e3; }, 0, 12);
    const double gm = 2e-3 * (1 + 0.02 * d), gds = 1e-3 * 0.02 + 1e-12;
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(r.status == Status::Solved);
    const auto at = static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), "d") - r.nodes.begin());
    CHECK_THAT(r.voltages[at][0].real(), WithinRel(-gm / (gds + 1 / 5e3), 1e-10));
}

namespace {
const std::string latch_models = ".model N NMOS(VTO=1 KP=200u LAMBDA=0.01)\n.model P PMOS(VTO=-1 KP=100u LAMBDA=0.01)\n";
// Two inverters in a ring, which can hold one bit.
std::string latch(const std::string& q, const std::string& p, const std::string& name) {
    return "M" + name + "1 " + q + " " + p + " 0 0 N\nM" + name + "2 " + q + " " + p + " vdd vdd P\n" +
           "M" + name + "3 " + p + " " + q + " 0 0 N\nM" + name + "4 " + p + " " + q + " vdd vdd P\n";
}
bool warns(const std::vector<Diagnostic>& all, Code code) {
    return std::any_of(all.begin(), all.end(), [code](const Diagnostic& d) { return d.code == code; });
}
}  // namespace

// Halfway is a solution of the equations too, but no real latch stays there.
TEST_CASE("a latch takes a side") {
    for (int copies : {1, 2, 3}) {
        CAPTURE(copies);
        std::string text = "V1 vdd 0 5\n" + latch_models;
        for (int k = 0; k < copies; ++k) text += latch("q" + std::to_string(k), "p" + std::to_string(k), std::to_string(k));
        const auto r = solve_dc(text);
        REQUIRE(r.status == Status::Warning);
        CHECK(warns(r.diagnostics, Code::SeveralStates));
        for (int k = 0; k < copies; ++k) {
            const double q = volts(r, "q" + std::to_string(k)), p = volts(r, "p" + std::to_string(k));
            CHECK_THAT(std::max(q, p), WithinAbs(5.0, 1e-3));
            CHECK_THAT(std::min(q, p), WithinAbs(0.0, 1e-3));
        }
    }
    // Two latches that fall over at almost the same speed: found by
    // trying random latches. One of them used to stay half way.
    const auto two = solve_dc("V1 vdd 0 5\nM1 q0 p0 0 0 A\nM2 q0 p0 vdd vdd B\nR1 q0 0 5.057meg\nM3 p0 q0 0 0 C\nM4 p0 q0 vdd vdd D\n"
                              "M5 q1 p1 0 0 E\nM6 q1 p1 vdd vdd F\nM7 p1 q1 0 0 G\nM8 p1 q1 vdd vdd H\n"
                              ".model A NMOS(VTO=1.789 KP=9.924e-05 LAMBDA=0.0451)\n.model B PMOS(VTO=-1.645 KP=0.0001435 LAMBDA=0.0142)\n"
                              ".model C NMOS(VTO=0.314 KP=0.001949 LAMBDA=0.0125)\n.model D PMOS(VTO=-0.3275 KP=0.009852 LAMBDA=0.0474)\n"
                              ".model E NMOS(VTO=0.7783 KP=0.008708 LAMBDA=0.0129)\n.model F PMOS(VTO=-1.176 KP=0.001185 LAMBDA=0.00599)\n"
                              ".model G NMOS(VTO=0.7228 KP=0.0001985 LAMBDA=0.0367)\n.model H PMOS(VTO=-0.8403 KP=1.653e-05 LAMBDA=0.0238)\n");
    CHECK(std::abs(volts(two, "q0") - volts(two, "p0")) > 4.0);
    CHECK(std::abs(volts(two, "q1") - volts(two, "p1")) > 4.0);
    // The same with NPN transistors.
    const auto r = solve_dc("V1 vcc 0 5\nR1 vcc a 1k\nR2 vcc b 1k\nR3 a y 10k\nR4 b x 10k\nQ1 a x 0 Q\nQ2 b y 0 Q\n.model Q NPN(IS=1f)\n");
    REQUIRE(r.status == Status::Warning);
    CHECK(std::min(volts(r, "a"), volts(r, "b")) < 0.2);
    CHECK(std::max(volts(r, "a"), volts(r, "b")) > 4.0);
}

TEST_CASE("only real latches are called that") {
    // Three inverters in a ring have one solution, halfway. It does not last either, but there is no other.
    const std::string supply = "V1 vdd 0 5\n" + latch_models;
    std::string ring = supply;
    for (int k = 0; k < 3; ++k) {
        const std::string i = std::to_string(k), o = std::to_string((k + 1) % 3);
        ring += "M" + i + "n n" + o + " n" + i + " 0 0 N\nM" + i + "p n" + o + " n" + i + " vdd vdd P\n";
    }
    const auto r = solve_dc(ring);
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "n0"), WithinAbs(volts(r, "n1"), 1e-6));
    // An amplifier of six stages has an enormous gain, but nothing goes back to its input.
    std::string chain = supply + "V2 n0 0 2.2444\n";
    for (int k = 0; k < 6; ++k) {
        const std::string i = std::to_string(k), o = std::to_string(k + 1);
        chain += "M" + i + "n n" + o + " n" + i + " 0 0 N\nM" + i + "p n" + o + " n" + i + " vdd vdd P\n";
    }
    CHECK(solve_dc(chain).status == Status::Solved);
    // A latch that an input holds to one side.
    CHECK(solve_dc(supply + latch("q", "p", "a") + "V2 set 0 5\nMset q set 0 0 BIG\n.model BIG NMOS(VTO=1 KP=10m)\n").status == Status::Solved);
}

TEST_CASE("a coil whose current starts to rise is not called cut off") {
    const auto parsed = parse_netlist("V1 vdd 0 12\nV2 g 0 PULSE(12 0 0 100n 100n 8u 20u)\nM1 x g vdd vdd PX\nD1 0 x DX\nL1 x out 100u\n"
                                      "C1 out 0 10u\nR1 out 0 10\n.model PX PMOS(VTO=-3 KP=1)\n.model DX D(IS=1n N=1.5)\n");
    REQUIRE(parsed.ok());
    TransientSettings settings;
    settings.stop = 100e-6;
    CHECK(solve_transient(parsed.circuit, settings).status == Status::Solved);
    // Without the diode it is.
    const auto cut = parse_netlist("V1 vdd 0 12\nV2 g 0 PULSE(12 0 0 100n 100n 8u 20u)\nM1 x g vdd vdd PX\nL1 x out 100u\n"
                                   "R1 out 0 10\n.model PX PMOS(VTO=-3 KP=1)\n");
    const auto r = solve_transient(cut.circuit, settings);
    CHECK(r.status != Status::Solved);
}

TEST_CASE("waiting with every current at zero takes few steps") {
    // Nothing happens before 50 us. The curve check once compared rounding noise with
    // rounding noise there, and took 150,000 steps.
    const auto parsed = parse_netlist(R"(
V1 vdd 0 3.3
V2 in 0 PULSE(3.3 0 0.05m 0.1m 0.1m 0.1m 0.4m)
M0 vdd 0 in in MX
M1 n0 vdd n2 n2 MX
R1 n0 0 21k
R2 n2 0 770k
R3 n2 n0 7k
C1 n0 0 0.44n
C2 n2 0 0.35n
.model MX NMOS(VTO=2.5 KP=0.05)
)");
    REQUIRE(parsed.ok());
    TransientSettings settings;
    settings.stop = 1e-3;
    settings.max_step = 5e-6;
    settings.start = Start::InitialConditions;
    const auto r = solve_transient(parsed.circuit, settings);
    REQUIRE(r.status == Status::Solved);
    CHECK(r.times.size() < 2000);
}

TEST_CASE("the body may be written, but only joined to the source") {
    const auto three = solved("V1 d 0 5\nV2 g 0 5\nR1 s gnd 1k\nM1 d g s N1\n"), four = solved("V1 d 0 5\nV2 g 0 5\nR1 s gnd 1k\nM1 d g s S N1\n");
    CHECK(volts(three, "s") == volts(four, "s"));
    CHECK(solve_dc("V1 d 0 5\nM1 d d 0 gnd N1\n" + models).status == Status::Solved);
    CHECK_THAT(first_error("V1 d 0 5\nR1 s 0 1k\nM1 d d s 0 N1\n"), ContainsSubstring("body") && ContainsSubstring("source"));
}

TEST_CASE("mistakes with MOSFETs are explained") {
    CHECK_THAT(first_error("V1 d 0 5\nC1 g 0 1n\nM1 d g 0 0 N1\n"), ContainsSubstring("gate") && ContainsSubstring("no current"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d 0 0 nothing\n"), ContainsSubstring("no .model"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d 0 0 D1\n.model D1 D(IS=1f)\n"), ContainsSubstring("MOSFET"));
    CHECK_THAT(first_error("V1 d 0 5\nQ1 d d 0 N1\n"), ContainsSubstring("NPN"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d 0 0 X\n.model X NMOS(VTO=1 W=3)\n"), ContainsSubstring("VTO, KP, LAMBDA"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d 0 0 X\n.model X NMOS(VTO=1 KP=0)\n"), ContainsSubstring("KP must be greater than zero"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d 0 0 X\n.model X NMOS(VTO=1 LAMBDA=-1)\n"), ContainsSubstring("LAMBDA cannot be negative"));
    CHECK_THAT(first_error("V1 d 0 5\nM1 d d N1\n"), ContainsSubstring("M1 drain gate source"));
}

TEST_CASE("the equations of a MOSFET, as shown to people") {
    const auto parsed = parse_netlist("V1 vdd 0 12\nV2 g 0 3\nR1 vdd d 5k\nM1 d g 0 0 N1\n" + models);
    REQUIRE(parsed.ok());
    const auto e = explain_dc(parsed.circuit);
    REQUIRE(e.status == Status::Solved);
    // Every equation holds with the numbers that are shown.
    const std::size_t n = e.unknowns.size();
    std::vector<double> sum(n, 0.0);
    bool named = false;
    for (const auto& entry : e.entries) {
        named |= entry.part == "M1";
        sum[entry.row] += entry.column == n ? -entry.value.real() : entry.value.real() * e.solution[entry.column].real();
    }
    CHECK(named);
    for (double s : sum) CHECK_THAT(s, WithinAbs(0.0, 1e-12));
}

TEST_CASE("a weak gate network beside a strong transistor is not refused for a little rounding") {
    // Found by validation/random_sweeps.py. Elimination solves the gate's row with that of the transistor,
    // which is 2000 times larger, and left 4e-16 A in it. Refinement takes that away.
    const std::string circuit =
        "V1 vdd 0 12\nR0 n0 0 760658\nR1 n0 n5 405.706\nR2 n1 0 34674\nR3 n1 vdd 423.801\nR4 n2 0 12932.5\nR5 n2 n0 222628\n"
        "R6 n2 n5 29104.9\nR7 n3 0 154733\nR8 n3 n4 9146.45\nR9 n4 0 81704.4\nR10 n4 in 13145.1\nR11 n4 n1 6697.95\n"
        "R12 n5 0 353186\nR13 n5 n0 196569\nM0 n4 n2 vdd vdd BIGP\n.model BIGP PMOS(VTO=-2 KP=0.02 LAMBDA=0.01)\n";
    for (const char* volts : {"1.2", "2.6", "4", "4.2"}) {
        CAPTURE(volts);
        CHECK(solve_dc(circuit + "V2 in 0 " + volts + "\n").status == Status::Solved);
    }
}
