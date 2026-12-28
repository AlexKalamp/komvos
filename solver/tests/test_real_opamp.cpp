// The op-amp's optional numbers. With y the voltage inside, before ROUT, and u = V(in+) - V(in-) + VOS:
//   at rest     y = middle + half tanh(GAIN u / half)
//   over time   dy/dt = SR tanh(2 pi GBW (u - u0(y)) / SR), where u0(y) is the input that would hold y at rest
//   output      i = IMAX tanh((y - V(out)) / (ROUT IMAX))
// Reference answers come from these formulas, worked out for each circuit.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <complex>
#include <functional>
#include <numbers>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/live.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr double pi = std::numbers::pi;

std::string amp(const std::string& numbers) { return ".model amp OPAMP(" + numbers + ")\n"; }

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
    auto r = solve_dc(netlist);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
TransientResult run(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    for (const auto& d : parsed.errors) UNSCOPED_INFO(d.message);
    REQUIRE(parsed.ok());
    auto r = solve_transient(parsed.circuit, *transient_settings(parsed));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
const std::vector<double>& wave(const TransientResult& r, const std::string& node) {
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        if (r.nodes[n] == node) return r.voltages[n];
    FAIL("no node " << node);
    return r.times;
}
double at(const TransientResult& r, const std::string& node, double time) {
    const auto& v = wave(r, node);
    const auto i = std::max<std::size_t>(1, static_cast<std::size_t>(std::lower_bound(r.times.begin(), r.times.end(), time) - r.times.begin()));
    const double share = (time - r.times[i - 1]) / (r.times[i] - r.times[i - 1]);
    return v[i - 1] + share * (v[i] - v[i - 1]);
}
std::string first_error(const std::string& netlist) {
    const auto r = solve_dc(netlist);
    REQUIRE(r.status == Status::Failed);
    REQUIRE(!r.diagnostics.empty());
    return r.diagnostics[0].message;
}
// The root of a rising function.
double bisect(const std::function<double(double)>& f, double low, double high) {
    for (int i = 0; i < 200; ++i) {
        const double middle = (low + high) / 2.0;
        (f(middle) > 0.0 ? high : low) = middle;
    }
    return (low + high) / 2.0;
}

}  // namespace

TEST_CASE("an offset voltage adds to the input") {
    for (double offset : {-5e-3, 0.0, 2e-3}) {
        CAPTURE(offset);
        const auto r = solved("V1 in 0 10m\nX1 in n out amp\nR1 n 0 1k\nR2 n out 99k\n" + amp("GAIN=1meg VOS=" + std::to_string(offset)));
        const double half = 15.0;
        const double out = bisect([&](double y) { return y - half * std::tanh(1e6 * (0.01 + offset - y / 100.0) / half); }, -15.0, 15.0);
        CHECK_THAT(volts(r, "out"), WithinRel(out, 1e-9));
        CHECK_THAT(out, WithinRel(100.0 * (0.01 + offset), 2e-4));
    }
    // With its inputs joined, it goes to a limit.
    CHECK_THAT(volts(solved("X1 0 0 out amp\nR1 out 0 1k\n" + amp("VOS=1m")), "out"), WithinRel(15.0, 1e-12));
}

TEST_CASE("speed does not change a DC answer") {
    for (const char* in : {"-4", "-0.3", "0", "20u", "1.1", "7"}) {
        CAPTURE(in);
        const std::string circuit = std::string("V1 in 0 ") + in + "\nR1 in n 1k\nR2 n out 10k\nX1 0 n out amp\n";
        const auto plain = solved(circuit + amp("GAIN=200k LOW=-3 HIGH=14")), real = solved(circuit + amp("GAIN=200k LOW=-3 HIGH=14 GBW=1meg SR=500k"));
        CHECK(volts(plain, "out") == volts(real, "out"));
        CHECK(amperes(plain, "X1") == amperes(real, "X1"));
    }
}

TEST_CASE("an output resistance divides the voltage with the load") {
    const auto r = solved("V1 in 0 1\nX1 in 0 out amp\nR1 out 0 300\n" + amp("LOW=-12 HIGH=12 ROUT=100"));
    CHECK_THAT(volts(r, "out"), WithinRel(9.0, 1e-12));
    CHECK_THAT(amperes(r, "X1"), WithinRel(-0.03, 1e-12));
    // What is inside is not shown.
    CHECK(r.voltages.size() == 2);
    CHECK(r.currents.size() == 3);
    // Feedback makes up for it.
    CHECK_THAT(volts(solved("V1 in 0 2\nX1 in out out amp\nR1 out 0 300\n" + amp("GAIN=1meg ROUT=100")), "out"), WithinRel(2.0, 1e-5));
}

TEST_CASE("the output current never passes its limit") {
    for (double load : {1.0, 100.0, 600.0, 2e3, 1e5}) {
        for (double in : {-20.0, -5.0, 0.0, 1.0, 5.0, 20.0}) {
            CAPTURE(load, in);
            const auto r = solved("V1 in 0 " + std::to_string(in) + "\nX1 in out out amp\nR1 out 0 " + std::to_string(load) + "\n" +
                                  amp("GAIN=100k LOW=-14 HIGH=14 GBW=1meg SR=500k ROUT=75 IMAX=20m"));
            const auto current = [&](double y, double out) { return 0.02 * std::tanh((y - out) / 1.5) + 1e-12 * (y - out); };
            const double out = bisect([&](double v) { return v / load - current(14.0 * std::tanh(1e5 * (in - v) / 14.0), v); }, -20.0, 20.0);
            CHECK_THAT(volts(r, "out"), WithinRel(out, 1e-6) || WithinAbs(out, 1e-9));
            CHECK(std::abs(amperes(r, "X1")) <= 0.02 * (1.0 + 1e-9));
        }
    }
}

TEST_CASE("the numbers of a real op-amp: mistakes are reported") {
    const std::string circuit = "V1 in 0 1\nX1 in out out A\nR1 out 0 1k\n";
    CHECK_THAT(first_error(circuit + ".model A OPAMP(GBW=0)\n"), ContainsSubstring("GBW must be greater than zero"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(GBW=1meg SR=-1)\n"), ContainsSubstring("SR must be greater than zero"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(SR=500k)\n"), ContainsSubstring("SR needs GBW"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(IMAX=20m)\n"), ContainsSubstring("IMAX needs ROUT"));
    CHECK_THAT(first_error(circuit + ".model A OPAMP(ROUT=-1)\n"), ContainsSubstring("ROUT cannot be negative"));
    solved(circuit + ".model A OPAMP(ROUT=0)\n");
}

TEST_CASE("an output resistance lets a source hold the output") {
    // Without one this is refused: two voltage sources on one node.
    const auto r = solved("V1 in 0 1\nV2 out 0 5\nX1 in 0 out amp\n" + amp("ROUT=100 HIGH=10"));
    CHECK_THAT(amperes(r, "X1"), WithinRel(-0.05, 1e-9));
}

TEST_CASE("gain-bandwidth: gain times bandwidth stays the same") {
    for (double gain : {0.5, 10.0, 1000.0}) {
        const auto parsed = parse_netlist("V1 in 0 AC 1\nX1 in n out amp\nR1 n 0 1k\nR2 n out " + std::to_string(1e3 * gain) + "\n" +
                                          amp("GAIN=200k GBW=1meg SR=1meg") + ".ac dec 5 1 10meg\n");
        REQUIRE(parsed.ok());
        const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
        REQUIRE(r.status != Status::Failed);
        const std::size_t out = static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), "out") - r.nodes.begin());
        for (std::size_t k = 0; k < r.frequencies.size(); ++k) {
            const Complex open = 2e5 / Complex(1.0, r.frequencies[k] * 2e5 / 1e6);
            const Complex expected = open / (1.0 + open / (gain + 1.0));
            CHECK(std::abs(r.voltages[out][k] - expected) <= 1e-7 * std::abs(expected));
        }
    }
}

TEST_CASE("a small step of a follower is an exponential") {
    const auto r = run("V1 in 0 PULSE(0 10m 1u 1n 1n 1 2)\nX1 in out out amp\n" + amp("GAIN=1meg GBW=1meg") + ".tran 20n 4u\n");
    const double w = 2.0 * pi * 1e6;
    for (double t : {1.05e-6, 1.1e-6, 1.2e-6, 1.5e-6, 2e-6, 3e-6}) {
        CAPTURE(t);
        CHECK_THAT(at(r, "out", t), WithinAbs(0.01 * (1.0 - std::exp(-w * (t - 1.0005e-6))), 3e-6));
    }
}

TEST_CASE("a large step climbs at the slew rate, both ways") {
    // With e the distance still to go:  sinh(w e / SR) = sinh(w step / SR) exp(-w t).
    const double w = 2.0 * pi * 1e6, slew = 5e5;
    for (double step : {8.0, -8.0}) {
        const auto r = run("V1 in 0 PULSE(0 " + std::to_string(step) + " 1u 1n 1n 1 2)\nX1 in out out amp\n" +
                           amp("GAIN=1meg GBW=1meg SR=500k") + ".tran 0.1u 30u\n");
        for (double t = 2e-6; t < 30e-6; t += 1.3e-6) {
            CAPTURE(t);
            const double x = w * std::abs(step) / slew, after = t - 1.0005e-6;
            // sinh(x) overflows no double here, but logarithms are safer.
            const double left = std::asinh(std::exp(x - std::log(2.0) + std::log1p(-std::exp(-2.0 * x)) - w * after)) * slew / w;
            CHECK_THAT(at(r, "out", t), WithinAbs(std::copysign(std::abs(step) - left, step), 8.0 * 1e-4));
        }
    }
}

TEST_CASE("an overloaded op-amp stays within its limits and leaves them at once") {
    // Open loop, 1 V one way for 100 us and then the other way. No lingering at the limit.
    const auto r = run("V1 in 0 PULSE(1 -1 100u 10n 10n 100u 1)\nX1 in 0 out amp\nR1 out 0 1k\n" + amp("GAIN=100k LOW=-10 HIGH=12 GBW=1meg SR=1meg") +
                       ".tran 1u 200u\n");
    const auto& out = wave(r, "out");
    CHECK(*std::max_element(out.begin(), out.end()) <= 12.0 * (1.0 + 1e-9));
    CHECK(*std::min_element(out.begin(), out.end()) >= -10.0 * (1.0 + 1e-9));
    CHECK_THAT(at(r, "out", 99e-6), WithinRel(12.0, 1e-9));
    for (double t : {101e-6, 105e-6, 110e-6, 120e-6}) CHECK_THAT(at(r, "out", t), WithinAbs(12.0 - 1e6 * (t - 100.005e-6), 0.03));
    CHECK_THAT(at(r, "out", 130e-6), WithinRel(-10.0, 1e-9));
}

TEST_CASE("without a slew rate, overload drives the output as fast as the bandwidth allows") {
    const auto r = run("V1 in 0 PULSE(-1 1 1u 1n 1n 1 2)\nX1 in 0 out amp\n" + amp("GAIN=1meg GBW=1meg") + ".tran 0.1u 20u\n");
    CHECK_THAT(at(r, "out", 3e-6), WithinAbs(-15.0 + 2.0 * pi * 1e6 * (2e-6 - 0.5e-9), 0.03));
    CHECK_THAT(at(r, "out", 10e-6), WithinRel(15.0, 1e-9));
}

TEST_CASE("from starting values, a real output starts at 0 V") {
    const auto r = run("V1 in 0 5\nX1 in out out amp\n" + amp("GAIN=1meg GBW=1meg SR=1meg") + ".tran 0.1u 20u uic\n");
    CHECK_THAT(wave(r, "out")[0], WithinAbs(0.0, 1e-3));
    CHECK_THAT(at(r, "out", 2e-6), WithinAbs(2.0, 2e-3));
    CHECK_THAT(at(r, "out", 20e-6), WithinRel(5.0, 1e-5));
    // Or at the limit nearest to it.
    const auto s = run("V1 in 0 5\nX1 in out out amp\n" + amp("LOW=1 HIGH=9 GBW=1meg SR=1meg") + ".tran 0.1u 20u uic\n");
    CHECK_THAT(wave(s, "out")[0], WithinAbs(1.0, 1e-3));
    CHECK_THAT(at(s, "out", 20e-6), WithinRel(5.0, 1e-4));
}

TEST_CASE("a slow Schmitt trigger swings instead of jumping") {
    const auto r = run("V1 in 0 SIN(0 10 1k)\nR1 p 0 10k\nR2 p out 10k\nX1 p in out amp\n" + amp("LOW=-10 HIGH=10 GBW=1meg SR=1meg") + ".tran 5u 3m\n");
    CHECK(r.jumps == 0);
    // It turns when the sine reaches 5 V, half of the output. In the middle of a swing the output moves at the slew rate.
    const auto& out = wave(r, "out");
    std::size_t swings = 0;
    for (std::size_t i = 1; i < out.size(); ++i) {
        CHECK(std::abs(out[i] - out[i - 1]) <= 1.001e6 * (r.times[i] - r.times[i - 1]) + 1e-6);
        swings += (out[i] < 0.0) != (out[i - 1] < 0.0);
    }
    CHECK((swings == 5 || swings == 6));  // it may start on either side
}

TEST_CASE("live: a real op-amp follows a change by hand") {
    const std::string circuit = "V1 in 0 ", rest = "\nX1 in out out amp\nR1 out 0 1k\n" + amp("GAIN=1meg GBW=1meg SR=1meg ROUT=50 IMAX=20m");
    const auto from = parse_netlist(circuit + "1" + rest), to = parse_netlist(circuit + "4" + rest);
    REQUIRE(from.ok());
    TransientSettings settings;
    settings.stop = 100e-6;
    settings.start = Start::SteadyState;
    LiveRun live(from.circuit, settings);
    auto piece = live.advance(50e-6, 100000);
    REQUIRE(piece.status != Status::Failed);
    CHECK_THAT(wave(piece, "out").back(), WithinRel(1.0, 1e-4));
    const double changed = live.time();
    REQUIRE(live.change(to.circuit));
    piece = live.advance(changed + 20e-6, 100000);
    REQUIRE(piece.status != Status::Failed);
    // Inside it climbs at 1 V per microsecond, of which 50 ohm and 1 kohm leave 1 / 1.05.
    CHECK_THAT(at(piece, "out", changed + 1e-6), WithinAbs(1.0 + 1.0 / 1.05, 1e-3));
    CHECK_THAT(wave(piece, "out").back(), WithinRel(4.0, 1e-4));
}

TEST_CASE("the equations of a moment hold a real op-amp too") {
    const auto parsed = parse_netlist("V1 in 0 SIN(0 5 20k)\nX1 in out out amp\nR1 out 0 1k\n" + amp("GAIN=200k GBW=1meg SR=500k ROUT=75 IMAX=25m") + ".tran 1u 100u\n");
    REQUIRE(parsed.ok());
    const auto e = explain_transient(parsed.circuit, *transient_settings(parsed), 40e-6);
    REQUIRE(e.status != Status::Failed);
    CHECK(e.unknowns.size() == 5);  // in, out, inside, and the currents of V1 and X1
}
