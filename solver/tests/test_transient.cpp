#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>

#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::WithinRel;

static TransientResult run(const std::string& netlist, TransientSettings settings) {
    const auto parsed = parse_netlist(netlist);
    REQUIRE(parsed.ok());
    auto result = solve_transient(parsed.circuit, settings);
    for (const auto& d : result.diagnostics) UNSCOPED_INFO(d.message);
    return result;
}
static TransientResult run(const std::string& netlist, double stop, Start start = Start::InitialConditions) {
    TransientSettings settings;
    settings.stop = stop;
    settings.start = start;
    return run(netlist, settings);
}
static const std::vector<double>& volts(const TransientResult& r, const std::string& node) {
    const auto it = std::find(r.nodes.begin(), r.nodes.end(), node);
    REQUIRE(it != r.nodes.end());
    return r.voltages[static_cast<std::size_t>(it - r.nodes.begin())];
}
static const std::vector<double>& amperes(const TransientResult& r, const std::string& part) {
    const auto it = std::find(r.parts.begin(), r.parts.end(), part);
    REQUIRE(it != r.parts.end());
    return r.currents[static_cast<std::size_t>(it - r.parts.begin())];
}
static double worst(const TransientResult& r, const std::vector<double>& signal, const std::function<double(double)>& exact) {
    REQUIRE(signal.size() == r.times.size());
    double most = 0;
    for (std::size_t i = 0; i < signal.size(); ++i) most = std::max(most, std::abs(signal[i] - exact(r.times[i])));
    return most;
}

TEST_CASE("RC charging follows the exponential, including at time zero") {
    const auto r = run("V1 in 0 5\nR1 in out 1k\nC1 out 0 1u\n", 5e-3);
    REQUIRE(r.status == Status::Solved);
    CHECK(r.times.front() == 0.0);
    CHECK(r.times.back() == 5e-3);
    CHECK(worst(r, volts(r, "out"), [](double t) { return 5 * (1 - std::exp(-t / 1e-3)); }) < 5e-3);
    CHECK(worst(r, amperes(r, "C1"), [](double t) { return 5e-3 * std::exp(-t / 1e-3); }) < 5e-6);
    CHECK(worst(r, amperes(r, "V1"), [](double t) { return -5e-3 * std::exp(-t / 1e-3); }) < 5e-6);
}

TEST_CASE("RL current rise") {
    const auto r = run("V1 in 0 10\nR1 in out 100\nL1 out 0 10m\n", 5e-4);
    REQUIRE(r.status == Status::Solved);
    CHECK(worst(r, amperes(r, "L1"), [](double t) { return 0.1 * (1 - std::exp(-t / 1e-4)); }) < 1e-4);
    CHECK(worst(r, volts(r, "out"), [](double t) { return 10 * std::exp(-t / 1e-4); }) < 1e-2);
}

TEST_CASE("starting values and their signs") {
    // C1's first node is ground, so IC=5 puts "out" at -5 V.
    const auto c = run("C1 0 out 1u IC=5\nR1 out 0 1k\n", 1e-3);
    REQUIRE(c.status == Status::Solved);
    CHECK(worst(c, volts(c, "out"), [](double t) { return -5 * std::exp(-t / 1e-3); }) < 5e-3);
    // 20 mA leaves "out" through L1 and returns through R1, so "out" is at -1 V.
    const auto l = run("L1 out 0 10m IC=20m\nR1 out 0 50\n", 1e-3);
    REQUIRE(l.status == Status::Solved);
    CHECK(worst(l, volts(l, "out"), [](double t) { return -std::exp(-t / 2e-4); }) < 1e-3);
}

TEST_CASE("a loss-free LC circuit keeps swinging") {
    // 10 periods. Neither damping nor growth may creep in.
    const auto r = run("C1 a 0 1u IC=1\nL1 a 0 1m\n", 10 * 2 * std::numbers::pi * std::sqrt(1e-9));
    REQUIRE(r.status == Status::Solved);
    CHECK(worst(r, volts(r, "a"), [](double t) { return std::cos(t / std::sqrt(1e-9)); }) < 0.02);
    CHECK(std::abs(volts(r, "a").back()) > 0.99);
}

TEST_CASE("starting from the steady state, nothing moves") {
    const auto r = run("V1 in 0 5\nR1 in out 1k\nC1 out 0 1u\nR2 out x 1k\nL1 x 0 1m\n", 5e-3, Start::SteadyState);
    REQUIRE(r.status == Status::Solved);
    CHECK(worst(r, volts(r, "out"), [](double) { return 2.5; }) < 1e-9);
    CHECK(worst(r, amperes(r, "L1"), [](double) { return 2.5e-3; }) < 1e-12);
}

TEST_CASE("the rounding estimate is judged against the whole run, not its quiet start") {
    const std::string rlc = "V1 in 0 5\nR1 in a 10\nL1 a out 1m\nC1 out 0 1u\n";
    // Settled: no current flows, so there is no current to compare rounding with.
    const auto idle = run(rlc, 2e-4, Start::SteadyState);
    CHECK(idle.status == Status::Solved);
    CHECK(idle.current_error < 1e-9);
    // The largest values come later than the first, very short steps.
    const auto ringing = run(rlc, 2e-4);
    CHECK(ringing.status == Status::Solved);
    CHECK(ringing.estimated_error < 1e-6);
    // Nothing at all happens before the pulse.
    CHECK(run("V1 a 0 PULSE(0 5 1m 1n 1n 1m 5m)\nR1 a b 1k\nC1 b 0 1u\n", 5e-3, Start::SteadyState).status == Status::Solved);
    // All zero, always.
    CHECK(run("V1 a 0 0\nR1 a b 1k\nC1 b 0 1u\n", 5e-3).status == Status::Solved);
}

TEST_CASE("part values too far apart are still reported") {
    const auto r = run("V1 a 0 1\nR1 a b 1f\nR2 b 0 1t\nC1 b 0 1p\n", 1.0);
    CHECK(r.status != Status::Solved);
}

TEST_CASE("fixed steps: backward Euler is first order, trapezoidal second") {
    const auto error = [](Method method, int steps) {
        TransientSettings settings;
        settings.stop = 2e-3;
        settings.fixed = FixedStep{2e-3 / steps, method};
        const auto r = run("C1 out 0 1u IC=1\nR1 out 0 1k\n", settings);
        REQUIRE(r.status == Status::Solved);
        REQUIRE(r.times.size() == static_cast<std::size_t>(steps) + 1);
        return std::abs(volts(r, "out").back() - std::exp(-2.0));
    };
    for (int steps : {100, 200, 400}) {
        CAPTURE(steps);
        const double euler = error(Method::BackwardEuler, steps) / error(Method::BackwardEuler, 2 * steps);
        const double trapezoidal = error(Method::Trapezoidal, steps) / error(Method::Trapezoidal, 2 * steps);
        CHECK(std::abs(euler - 2) < 0.1);
        CHECK(std::abs(trapezoidal - 4) < 0.4);
    }
}

TEST_CASE("steps land exactly on every pulse corner") {
    const std::string netlist = "V1 a 0 PULSE(0 1 1u 1n 1n 5u 20u)\nR1 a b 50\nC1 b 0 1n\n";
    const auto r = run(netlist, 40e-6);
    REQUIRE(r.status == Status::Solved);
    const Waveform p = parse_netlist(netlist).circuit.parts[0].waveform;
    for (auto corner = next_corner(p, 0, 1e-15); corner && *corner < 40e-6; corner = next_corner(p, *corner, 1e-15)) {
        CAPTURE(*corner);
        CHECK(std::find(r.times.begin(), r.times.end(), *corner) != r.times.end());
    }
    CHECK_THAT(*std::max_element(volts(r, "a").begin(), volts(r, "a").end()), WithinRel(1.0, 1e-12));
}

TEST_CASE("a pulse much shorter than the simulation is not missed") {
    const auto r = run("V1 a 0 PULSE(0 1 0.5 1n 1n 1n 1)\nR1 a 0 1k\nC1 a b 1n\nR2 b 0 1k\n", 0.9);
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(*std::max_element(volts(r, "a").begin(), volts(r, "a").end()), WithinRel(1.0, 1e-12));
}

TEST_CASE("a sine is smooth even without capacitors or inductors") {
    const auto r = run("V1 a 0 SIN(0 1 1k)\nR1 a 0 1k\n", 10e-3);
    REQUIRE(r.status == Status::Solved);
    CHECK(r.times.size() >= 400);
}

TEST_CASE("a capacitor straight across a source: the jump at time zero does not leave a mark") {
    const auto r = run("V1 a 0 5\nC1 a 0 1u\nR1 a 0 1k\n", 1e-3);
    REQUIRE(r.status == Status::Solved);
    CHECK(worst(r, amperes(r, "C1"), [](double) { return 0.0; }) < 1e-9);
    CHECK(worst(r, volts(r, "a"), [](double) { return 5.0; }) < 1e-12);
}

TEST_CASE("a large capacitor next to a light load gives clean currents") {
    // Tiny steps multiply the rounding of 5 V by C / step, up to 1e8.
    for (const char* netlist : {"V1 a 0 5\nC1 a 0 100u\nR1 a 0 10k\n", "C1 a 0 100u IC=5\nR1 a 0 10k\n"}) {
        const auto r = run(netlist, 1e-3);
        REQUIRE(r.status == Status::Solved);
        CHECK(worst(r, amperes(r, "R1"), [](double) { return 5e-4; }) < 1e-6);
        CHECK(r.kcl_error < 1e-12);
    }
}

TEST_CASE("a sine across a capacitor, with much faster parts elsewhere") {
    // The first steps are far shorter than the instant used to find the values at zero.
    const auto r = run("V1 n1 0 SIN(0 2 1k)\nR1 n1 n2 393\nR2 n2 n3 1.84k\nR3 n3 0 5.85\nL1 0 n2 104u\nL2 n3 0 28.5u\n"
                       "L3 n1 n2 149n\nC4 n1 0 60.2n\n", 2e-3);
    REQUIRE(r.status == Status::Solved);
    const double w = 2000 * std::numbers::pi;
    CHECK(worst(r, amperes(r, "C4"), [w](double t) { return 60.2e-9 * 2 * w * std::cos(w * t); }) < 1e-3 * 60.2e-9 * 4 * w);
}

TEST_CASE("a circuit that is almost still is not refused") {
    // What is left of each change is then far below the rounding of the voltages.
    CHECK(run("V1 n1 0 PULSE(-3 3 0 1u 1u 5u 20u)\nR1 n1 n2 1.84k\nR2 n2 n3 166\nR3 n3 0 4.2k\nC1 0 n1 74.9p\n", 4.4e-4,
              Start::SteadyState).status == Status::Solved);
    CHECK(run("V1 n1 0 PULSE(0 5 10u 1n 1n 200u 1m)\nR1 n1 n2 1.75\nR2 n2 n3 621k\nR3 n3 n4 823\nR4 n4 n5 323k\nR5 n5 0 95.3k\n"
              "L1 n2 n4 2.04u\nC2 n1 n2 5.74p\nL3 n4 n5 7.26u\nL4 n5 0 1.27m\n", 4.5e-4).status == Status::Solved);
}

TEST_CASE("a charged capacitor across a sine that starts at zero") {
    const auto r = run("V1 a 0 SIN(0 2 1k)\nC1 a 0 1u IC=1\nR1 a b 1k\nC2 b 0 1n\n", 2e-3);
    CHECK(r.status == Status::Solved);
}

TEST_CASE("charge is shared between capacitors in series") {
    const auto r = run("V1 a 0 SIN(0 3 1k)\nC1 a b 1u\nC2 b 0 2u\n", 2e-3);
    REQUIRE(r.status == Status::Solved);
    CHECK(worst(r, volts(r, "b"), [](double t) { return std::sin(2000 * std::numbers::pi * t); }) < 1e-3);
}

TEST_CASE("Kirchhoff's current law holds at every time") {
    const auto parsed = parse_netlist(
        "V1 in 0 PULSE(0 5 100u 10u 10u 400u 1m)\nR1 in a 100\nL1 a b 1m\nC1 b 0 1u\nR2 b c 1k\nC2 c 0 10n\nI1 0 c SIN(0 1m 5k)\n");
    REQUIRE(parsed.ok());
    TransientSettings settings;
    settings.stop = 3e-3;
    const auto r = solve_transient(parsed.circuit, settings);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    for (std::size_t t = 0; t < r.times.size(); ++t) {
        std::vector<double> net(parsed.circuit.nodes.size(), 0.0);
        for (std::size_t k = 0; k < parsed.circuit.parts.size(); ++k) {
            net[parsed.circuit.parts[k].a] -= r.currents[k][t];
            net[parsed.circuit.parts[k].b] += r.currents[k][t];
        }
        for (double n : net) REQUIRE(std::abs(n) < 1e-9);
    }
}

TEST_CASE("a transient that cannot be finished gives no waveforms") {
    const auto check = [](const TransientResult& r, Code code) {
        REQUIRE(r.status == Status::Failed);
        REQUIRE_FALSE(r.diagnostics.empty());
        CHECK(r.diagnostics[0].code == code);
        CHECK(r.times.empty());
        CHECK(r.voltages.empty());
        CHECK(r.currents.empty());
    };
    check(run("V1 a 0 5\nR1 a 0 1k\n", 0.0), Code::InvalidTime);
    check(run("V1 a 0 5\nR1 a 0 1k\n", NAN), Code::InvalidTime);
    check(run("V1 a 0 SIN(0 1 1g)\nR1 a 0 1k\n", 1.0), Code::TooManySteps);
    check(run("I1 0 a 1m\nR1 b 0 1k\n", 1.0), Code::FloatingNode);
    check(run("V1 a 0 5\nC1 a b 1u\nC2 b 0 1u\n", 1.0, Start::SteadyState), Code::FloatingNode);
}

TEST_CASE("suggested stop time") {
    const auto suggest = [](const std::string& text) {
        const auto parsed = parse_netlist(text);
        REQUIRE(parsed.ok());
        return suggest_stop_time(parsed.circuit);
    };
    const auto between = [](double value, double low, double high) {
        CAPTURE(value);
        CHECK(value >= low);
        CHECK(value <= high);
    };
    SECTION("RC: a few time constants") { between(suggest("V1 a 0 5\nR1 a b 1k\nC1 b 0 1u\n"), 4e-3, 10e-3); }
    SECTION("RL") { between(suggest("V1 a 0 5\nR1 a b 100\nL1 b 0 10m\n"), 4e-4, 1e-3); }
    SECTION("the slowest of two stages") {
        between(suggest("V1 in 0 5\nR1 in a 1k\nC1 a 0 1n\nR2 a b 10k\nC2 b 0 1u\n"), 40e-3, 100e-3);
    }
    SECTION("ringing: a few swings, period 0.2 ms, fading in 0.2 ms") {
        between(suggest("V1 in 0 5\nR1 in a 10\nL1 a out 1m\nC1 out 0 1u\n"), 5e-4, 2.5e-3);
    }
    SECTION("ringing that never fades: not forever") {
        between(suggest("C1 a 0 1u IC=1\nL1 a 0 1m\n"), 5e-4, 5e-3);
    }
    SECTION("a sine source: a few periods") {
        between(suggest("V1 a 0 SIN(0 1 50)\nR1 a 0 1k\n"), 0.05, 0.2);
        between(suggest("V1 in 0 SIN(0 1 1k)\nR1 in out 1meg\nC1 out 0 1u\n"), 3e-3, 50e-3);
    }
    SECTION("no clue: 1 ms") { CHECK(suggest("V1 a 0 5\nR1 a 0 1k\n") == 1e-3); }
    SECTION("nodes between capacitors only do not confuse it") {
        between(suggest("V1 a 0 SIN(0 1 1k)\nC1 a b 1u\nC2 b 0 1u\n"), 1e-3, 50e-3);
    }
}
