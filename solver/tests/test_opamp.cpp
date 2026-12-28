// The ideal op-amp with output limits:
//   V(out) = middle + half tanh(GAIN (V(in+) - V(in-)) / half)
// Reference answers come from that formula and the resistors around it, solved
// here by bisection, or from textbook formulas where the gain hardly matters.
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

const std::string model = ".model ideal OPAMP(GAIN=1meg LOW=-15 HIGH=15)\n";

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
const std::vector<double>& wave(const TransientResult& r, const std::string& node) {
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        if (r.nodes[n] == node) return r.voltages[n];
    FAIL("no node " << node);
    return r.times;
}
DcResult solved(const std::string& netlist) {
    auto r = solve_dc(netlist + model);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
TransientResult run(const std::string& netlist, double stop, Start start = Start::InitialConditions, double max_step = 0.0) {
    const auto parsed = parse_netlist(netlist + model);
    REQUIRE(parsed.ok());
    TransientSettings settings;
    settings.stop = stop;
    settings.start = start;
    settings.max_step = max_step;
    auto r = solve_transient(parsed.circuit, settings);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
double opamp(double difference, double gain = 1e6, double low = -15.0, double high = 15.0) {
    const double half = (high - low) / 2.0;
    return (high + low) / 2.0 + half * std::tanh(gain * difference / half);
}
// The root of a rising function.
double bisect(const std::function<double(double)>& f, double low, double high) {
    for (int i = 0; i < 200; ++i) {
        const double middle = (low + high) / 2.0;
        (f(middle) > 0.0 ? high : low) = middle;
    }
    return (low + high) / 2.0;
}
// The times at which a waveform passes through zero.
std::vector<double> crossings(const TransientResult& r, const std::vector<double>& signal) {
    std::vector<double> out;
    for (std::size_t i = 1; i < signal.size(); ++i)
        if ((signal[i - 1] < 0.0) != (signal[i] < 0.0)) out.push_back(r.times[i]);
    return out;
}
std::string first_error(const std::string& netlist) {
    const auto r = solve_dc(netlist);
    REQUIRE(r.status == Status::Failed);
    REQUIRE(!r.diagnostics.empty());
    CHECK(r.voltages.empty());
    return r.diagnostics[0].message;
}

}  // namespace

TEST_CASE("without feedback, the output follows the curve") {
    for (double in : {-10.0, -1e-3, -4e-5, -1e-5, -1e-7, 0.0, 3e-6, 2e-5, 1e-4, 0.5, 10.0}) {
        CAPTURE(in);
        const auto r = solved("V1 in 0 " + std::to_string(in * 1e6) + "u\nX1 in 0 out ideal\nR1 out 0 1k\n");
        CHECK_THAT(volts(r, "out"), WithinRel(opamp(in), 1e-9) || WithinAbs(0.0, 1e-9));
        // Positive into the output, so a load at a positive voltage makes it negative.
        CHECK_THAT(amperes(r, "X1"), WithinRel(-opamp(in) / 1e3, 1e-9) || WithinAbs(0.0, 1e-12));
        CHECK(amperes(r, "V1") == 0.0);  // the inputs take no current
    }
}

TEST_CASE("an inverting amplifier, from one limit to the other") {
    for (double in : {-100.0, -2.0, -1.51, -1.5, -1.499, -1.0, -1e-3, 0.0, 0.3, 1.4999, 1.5, 1.5001, 3.0, 1000.0}) {
        CAPTURE(in);
        const auto r = solved("V1 in 0 " + std::to_string(in) + "\nR1 in n 1k\nR2 n out 10k\nX1 0 n out ideal\n");
        const double d = bisect([&](double x) { return opamp(x) + 11.0 * x + 10.0 * in; }, -1000.0, 1000.0);
        CHECK_THAT(volts(r, "out"), WithinRel(opamp(d), 1e-9) || WithinAbs(opamp(d), 1e-9));
        CHECK_THAT(volts(r, "n"), WithinAbs(-d, 1e-9));
    }
}

TEST_CASE("op-amp model values, and what is left out") {
    const std::string circuit = "V1 in 0 1\nX1 in 0 out A\nR1 out 0 1k\n";
    CHECK_THAT(volts(solve_dc(circuit + ".model A OPAMP\n"), "out"), WithinRel(15.0, 1e-12));
    CHECK_THAT(volts(solve_dc(circuit + ".model A OPAMP(LOW=0 HIGH=3.3)\n"), "out"), WithinRel(3.3, 1e-12));
    CHECK_THAT(volts(solve_dc(circuit + ".model A opamp(gain=2 low=-5 high=5)\n"), "out"), WithinRel(opamp(1.0, 2.0, -5.0, 5.0), 1e-12));
    CHECK_THAT(volts(solve_dc(circuit + ".model A OPAMP(LOW=-9 HIGH=-3 GAIN=1k)\n"), "out"), WithinRel(-3.0, 1e-12));
}

TEST_CASE("op-amp lines: every mistake is reported clearly") {
    const std::string circuit = "V1 in 0 1\nX1 in out out A\nR1 out 0 1k\n";
    CHECK_THAT(first_error(circuit), ContainsSubstring("no .model line for 'A'"));
    CHECK_THAT(first_error(circuit + ".model A D\n"), ContainsSubstring("'A' is not an op-amp (OPAMP) model"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(GAIN=0)\n"), ContainsSubstring("GAIN must be greater than zero"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(GAIN=-5)\n"), ContainsSubstring("GAIN must be greater than zero"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(LOW=5 HIGH=5)\n"), ContainsSubstring("LOW must be below HIGH"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(HIGH=-20)\n"), ContainsSubstring("LOW must be below HIGH"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(CMRR=1meg)\n"), ContainsSubstring("only GAIN, LOW, HIGH, GBW, SR, ROUT, IMAX and VOS are"));
    CHECK_THAT(first_error("V1 in 0 1\nX1 in out A\n.model A OPAMP\n"), ContainsSubstring("X1 in+ in- out model"));
}

TEST_CASE("op-amp wiring that cannot work is refused") {
    // Two outputs on one node.
    CHECK_THAT(first_error("V1 a 0 1\nX1 a 0 out ideal\nX2 0 a out ideal\nR1 out 0 1k\n" + model),
               ContainsSubstring("X1, X2") && ContainsSubstring("output"));
    CHECK_THAT(first_error("V1 a 0 1\nX1 a b a ideal\nR1 b 0 1k\n" + model), ContainsSubstring("V1, X1"));
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1k\nX1 a 0 0 ideal\n" + model), ContainsSubstring("X1") && ContainsSubstring("ground"));
    // An input that nothing drives.
    CHECK_THAT(first_error("X1 p out out ideal\nR1 out 0 1k\nI1 0 out 1m\n" + model),
               ContainsSubstring("node p has no path to ground") && ContainsSubstring("op-amp"));
    CHECK_THAT(first_error("V1 in 0 1\nC1 in p 1u\nX1 p out out ideal\nR1 out 0 1k\n" + model), ContainsSubstring("node p"));
    // The output is a path to ground, as a source would be.
    solved("V1 in 0 1\nX1 in out out ideal\nR1 out a 1k\n");
}

TEST_CASE("positive feedback: a state balanced between the limits is never the answer") {
    const std::string trigger = "R1 p 0 10k\nR2 p out 10k\nX1 p in out ideal\n";
    for (double in : {-7.0, -1.0, 0.0, 1e-6, 1.0, 7.0}) {
        CAPTURE(in);  // both limits are possible here, and so is out = 2 in, but a real one would leave that
        const auto r = solved("V1 in 0 " + std::to_string(in) + "\n" + trigger);
        CHECK_THAT(std::abs(volts(r, "out")), WithinRel(15.0, 1e-9));
    }
    CHECK_THAT(volts(solved("V1 in 0 8\n" + trigger), "out"), WithinRel(-15.0, 1e-9));
    CHECK_THAT(volts(solved("V1 in 0 -8\n" + trigger), "out"), WithinRel(15.0, 1e-9));
}

TEST_CASE("several circuits with positive feedback at once") {
    // Two separate ones: each must be found, though two wrongs hide each other in a determinant.
    const auto two = solved("R1 p 0 10k\nR2 p a 10k\nX1 p 0 a ideal\nR3 q 0 10k\nR4 q b 10k\nX2 q 0 b ideal\n");
    CHECK_THAT(std::abs(volts(two, "a")), WithinRel(15.0, 1e-9));
    CHECK_THAT(std::abs(volts(two, "b")), WithinRel(15.0, 1e-9));
    // A latch: two inverting amplifiers in a ring.
    const auto latch = solved("R1 a n 1k\nR2 n b 10k\nX1 0 n b ideal\nR3 b m 1k\nR4 m a 10k\nX2 0 m a ideal\n");
    CHECK_THAT(std::abs(volts(latch, "a")), WithinRel(15.0, 1e-9));
    CHECK_THAT(volts(latch, "a") * volts(latch, "b"), WithinRel(-225.0, 1e-9));
}

TEST_CASE("a tangle where Newton goes round in circles settles in the end") {
    // Found by validation/random_opamps.py. X1 feeds back to itself, right at its lower limit.
    const auto r = solve_dc("V1 in 0 6.42549\nV2 ref 0 -2.43522\nR1 a b 518.642\nR2 a 0 3511\nR3 c in 3641.65\nR4 c d 36908.8\n"
                            "R5 e b 11710.7\nR6 e f 74006.9\nR7 a 0 142628\nR8 c 0 62138.5\nR9 e 0 896417\nX1 b e b amp\n"
                            "X2 c ref d amp\nX3 ref f f amp\n.model amp OPAMP(GAIN=15292.2 LOW=0 HIGH=5)\n");
    REQUIRE(r.status == Status::Solved);
    CHECK(r.help == Help::Settling);
    CHECK_THAT(volts(r, "b"), WithinRel(5.0, 1e-9));  // the only state that lasts
}

TEST_CASE("a negative resistance is stable only against a smaller resistance") {
    const auto circuit = [](const std::string& source) {
        return "V1 in 0 1\nR1 in a " + source + "\nR2 a out 1k\nR3 n out 1k\nR4 n 0 2k\nX1 a n out ideal\n";
    };
    CHECK_THAT(volts(solved(circuit("1k")), "a"), WithinRel(2.0, 1e-5));   // 1 V * -2k / (1k - 2k)
    CHECK_THAT(volts(solved(circuit("1.9k")), "out"), WithinAbs(15.0, 1e-3));  // would need 30 V
    CHECK_THAT(std::abs(volts(solved(circuit("4k")), "out")), WithinAbs(15.0, 1e-9));
}

TEST_CASE("op-amps with diodes and transistors in the feedback") {
    const std::string parts = ".model DX D(IS=1e-14)\n.model QX NPN(IS=1e-14 BF=50)\n";
    for (double in : {-3.0, -0.1, -1e-3, 0.0, 1e-3, 0.1, 3.0}) {
        CAPTURE(in);
        const auto r = solved("V1 in 0 " + std::to_string(in) + "\nX1 in out d ideal\nD1 d out DX\nR1 out 0 10k\n" + parts);
        CHECK_THAT(volts(r, "out"), WithinAbs(std::max(in, 0.0), 1e-5));
    }
    for (double in : {1e-3, 0.1, 10.0}) {  // logarithmic amplifier
        CAPTURE(in);
        const auto r = solved("V1 in 0 " + std::to_string(in) + "\nR1 in n 10k\nD1 n out DX\nX1 0 n out ideal\n" + parts);
        CHECK_THAT(volts(r, "out"), WithinAbs(-0.0258649 * std::log(in / 1e4 / 1e-14 + 1.0), 1e-3));
    }
    for (double load : {5.0, 50.0, 5e3}) {
        CAPTURE(load);
        const auto r = solved("V1 s 0 14\nV2 ref 0 5\nX1 ref n b ideal\nQ1 s b out QX\nR1 out n 10k\nR2 n 0 10k\nR3 out 0 " +
                              std::to_string(load) + "\n" + parts);
        CHECK_THAT(volts(r, "out"), WithinRel(10.0, 1e-4));
    }
}

TEST_CASE("many op-amps in a row and in one loop") {
    std::string chain = "V1 n0 0 1\n";
    for (int k = 0; k < 30; ++k) {
        const std::string a = "n" + std::to_string(k), b = "n" + std::to_string(k + 1), m = "m" + std::to_string(k), i = std::to_string(k);
        chain += "RA" + i + " " + a + " " + m + " 1k\nRB" + i + " " + m + " " + b + " 1.05k\nX" + i + " 0 " + m + " " + b + " ideal\n";
    }
    CHECK_THAT(volts(solved(chain), "n30"), WithinRel(std::pow(1.05, 30), 1e-3));
    // Three inverting amplifiers in one stable loop: a = -(in + c), b = -a, c = -b, so a = -in / 2.
    const auto loop = solved("V1 in 0 1\nR1 in x 1k\nR2 c x 1k\nR3 x a 1k\nX1 0 x a ideal\nR4 a y 1k\nR5 y b 1k\nX2 0 y b ideal\n"
                             "R6 b z 1k\nR7 z c 1k\nX3 0 z c ideal\n");
    CHECK_THAT(volts(loop, "a"), WithinRel(-0.5, 1e-4));
}

TEST_CASE("a relaxation oscillator keeps exact time") {
    const std::string circuit = "R1 n out 10k\nR2 p out 10k\nR3 p 0 10k\nX1 p n out ideal\n";
    const auto r = run("C1 n 0 100n IC=8\n" + circuit, 10e-3, Start::InitialConditions, 10e-6);
    const auto flips = crossings(r, wave(r, "out"));
    const double tau = 1e-3;
    REQUIRE(flips.size() == 9);
    for (std::size_t k = 0; k < flips.size(); ++k) {
        CAPTURE(k);
        const double exact = tau * (std::log(23.0 / 7.5) + static_cast<double>(k) * std::log(3.0));
        CHECK_THAT(flips[k], WithinAbs(exact, 1e-3 * tau));
    }
    // Between flips the output is at a limit.
    for (double v : wave(r, "out")) CHECK(std::abs(v) > 14.9);
}

TEST_CASE("an oscillator starts by itself, from rest") {
    // At rest everything is zero and balanced, which a real one leaves at once.
    const std::string circuit = "C1 n 0 100n\nR1 n out 10k\nR2 p out 10k\nR3 p 0 10k\nX1 p n out ideal\n";
    for (Start start : {Start::InitialConditions, Start::SteadyState}) {
        const auto r = run(circuit, 10e-3, start);
        CHECK(crossings(r, wave(r, "out")).size() >= 8);
    }
}

TEST_CASE("a Schmitt trigger switches at its thresholds") {
    const auto r = run("V1 in 0 SIN(0 10 100)\nR1 p 0 10k\nR2 p out 20k\nX1 p in out ideal\n", 20e-3);
    const auto flips = crossings(r, wave(r, "out"));
    const double up = std::asin(0.5) / (2.0 * std::numbers::pi * 100.0);  // the sine reaches 5 V
    std::vector<double> exact{up, 5e-3 + up, 10e-3 + up, 15e-3 + up};
    REQUIRE(flips.size() >= 4);
    // At time zero either state is possible, so there may be one more flip.
    for (std::size_t k = 0; k < 4; ++k) CHECK_THAT(flips[flips.size() - 1 - k], WithinAbs(exact[3 - k], 2e-6));
}

TEST_CASE("the first step after a corner follows a sudden bend") {
    // As the input leaves zero, the op-amp jumps the diode's 0.6 V within nanoseconds.
    const auto r = run("V1 in 0 SIN(0 1 1k)\nX1 in out a ideal\nD1 a out DX\nR1 out 0 10k\n.model DX D(IS=1e-14)\n", 2e-3);
    const auto& a = wave(r, "a");
    for (double t : {2e-9, 5e-9, 2e-8, 1e-7, 1e-6}) {
        CAPTURE(t);
        const auto after = static_cast<std::size_t>(std::upper_bound(r.times.begin(), r.times.end(), t) - r.times.begin());
        const double share = (t - r.times[after - 1]) / (r.times[after] - r.times[after - 1]);
        const double in = std::sin(2.0 * std::numbers::pi * 1e3 * t);
        const double exact = in + 0.0258649 * std::log1p(in / 1e4 / 1e-14);
        CHECK_THAT(a[after - 1] + share * (a[after] - a[after - 1]), WithinAbs(exact, 0.005));
    }
}

TEST_CASE("an integrator runs up to its limit and stays there") {
    const auto r = run("V1 in 0 1\nR1 in n 10k\nC1 n out 100n\nX1 0 n out ideal\n", 30e-3);
    const auto& out = wave(r, "out");
    for (std::size_t i = 0; i < out.size(); ++i) CHECK_THAT(out[i], WithinAbs(std::max(-1000.0 * r.times[i], -15.0), 0.02));
}

TEST_CASE("microamperes next to a large gain keep their digits") {
    // Found by validation/random_opamps.py: without refinement, rounding failed Kirchhoff's law here.
    run("V1 a 0 SIN(-0.2 0.5 2k)\nC1 a p 4.061n\nR1 p 0 10k\nX1 p b b amp\nX2 b c d amp\nD1 d c DX\nR2 c 0 10k\n"
        ".model DX D(IS=10f)\n.model amp OPAMP(GAIN=100k LOW=-12 HIGH=12)\n", 3e-3, Start::SteadyState, 3e-6);
}

TEST_CASE("a capacitor straight on an op-amp output") {
    // It takes the output's voltage, as it would from a source: nothing to warn about.
    const auto follower = run("V1 in 0 SIN(0 1 1k)\nX1 in out out ideal\nC1 out 0 1u\n", 2e-3);
    for (std::size_t i = 0; i < follower.times.size(); ++i)
        CHECK_THAT(wave(follower, "out")[i], WithinAbs(std::sin(2.0 * std::numbers::pi * 1e3 * follower.times[i]), 1e-4));
    const auto jumping = run("V1 in 0 PULSE(-1 1 1m 1u 1u 1m 3m)\nX1 in 0 out ideal\nC1 out 0 1u\n", 3e-3);
    CHECK_THAT(wave(jumping, "out").back(), WithinRel(-15.0, 1e-9));
}

TEST_CASE("AC sees the gain at the DC solution") {
    const auto gain = [](const std::string& netlist) {
        const auto parsed = parse_netlist(netlist + model + ".ac dec 1 100 1k\n");
        REQUIRE(parsed.ok());
        const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
        for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
        REQUIRE(r.status == Status::Solved);
        const auto n = static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), "out") - r.nodes.begin());
        return r.voltages[n][0];
    };
    const std::string amplifier = "R1 in n 1k\nR2 n out 10k\nX1 0 n out ideal\n";
    CHECK(std::abs(gain("V1 in 0 AC 1\n" + amplifier) + 10.0) < 2e-4);
    CHECK(std::abs(gain("V1 in 0 5 AC 1\n" + amplifier)) < 1e-12);  // stuck at the limit
    // Half way up the bare curve, the slope is GAIN (1 - tanh^2).
    const double x = 10e-6 * 1e6 / 15.0;
    CHECK_THAT(gain("V1 in 0 10u AC 1\nX1 in 0 out ideal\nR1 out 0 1k\n").real(), WithinRel(1e6 * (1.0 - std::pow(std::tanh(x), 2)), 1e-8));
}

TEST_CASE("an op-amp in the equations table") {
    const auto parsed = parse_netlist("V1 in 0 1\nR1 in n 1k\nR2 n out 10k\nX1 0 n out ideal\n" + model);
    REQUIRE(parsed.ok());
    const auto e = explain_dc(parsed.circuit);
    REQUIRE(e.status == Status::Solved);
    REQUIRE(e.unknowns.size() == 5);  // in, n, out, and the currents of V1 and X1
    CHECK(e.unknowns[4].name == "X1");
    CHECK_FALSE(e.unknowns[4].voltage);
    std::vector<double> left(5), right(5), size(5);
    for (const auto& entry : e.entries) {
        const double term = entry.value.real() * (entry.column == 5 ? 1.0 : e.solution[entry.column].real());
        (entry.column == 5 ? right : left)[entry.row] += term;
        size[entry.row] += std::abs(term);
    }
    for (std::size_t i = 0; i < 5; ++i) CHECK(std::abs(left[i] - right[i]) <= 1e-9 * size[i] + 1e-18);
}
