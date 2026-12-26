#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <random>
#include <string>

#include "komvos/dc.hpp"

using namespace komvos;
using Catch::Matchers::WithinRel;

static double volts(const DcResult& r, const std::string& node) {
    for (const auto& v : r.voltages)
        if (v.node == node) return v.volts;
    FAIL("no node " << node);
    return 0;
}
static double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no part " << part);
    return 0;
}

TEST_CASE("resistor stamp and current source direction") {
    const auto r = solve_dc("I1 0 out 2m\nR1 out 0 1k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "out"), WithinRel(2.0, 1e-14));
    CHECK_THAT(amperes(r, "R1"), WithinRel(2e-3, 1e-14));
    CHECK(amperes(r, "I1") == 2e-3);
}

TEST_CASE("a source that powers a circuit has negative current") {
    const auto r = solve_dc("V1 in 0 10\nR1 in out 1k\nR2 out 0 3k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "in"), WithinRel(10.0, 1e-14));
    CHECK_THAT(volts(r, "out"), WithinRel(7.5, 1e-14));
    CHECK_THAT(amperes(r, "V1"), WithinRel(-2.5e-3, 1e-14));
    CHECK_THAT(amperes(r, "R1"), WithinRel(2.5e-3, 1e-14));
    CHECK(r.unknowns == 3);
}

TEST_CASE("reversing a source reverses everything") {
    const auto r = solve_dc("V1 0 in 10\nR1 in out 1k\nR2 out 0 3k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "out"), WithinRel(-7.5, 1e-14));
}

TEST_CASE("superposition: two sources together equal the sum of each alone") {
    const auto circuit = [](const char* v, const char* i) {
        return solve_dc(std::string("V1 a 0 ") + v + "\nR1 a b 1k\nR2 b 0 2k\nR3 b c 3k\nR4 c 0 4k\nI1 0 c " + i + "\n");
    };
    const auto both = circuit("7", "2m"), v = circuit("7", "0"), i = circuit("0", "2m");
    for (const char* node : {"a", "b", "c"})
        CHECK_THAT(volts(both, node), WithinRel(volts(v, node) + volts(i, node), 1e-12));
}

TEST_CASE("a circuit with no excitation solves to zero") {
    const auto r = solve_dc("R1 a 0 1k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK(volts(r, "a") == 0.0);
}

TEST_CASE("Kirchhoff's current law holds at every node of a random network") {
    // A chain to ground with extra links, values spread over six decades.
    std::string text = "V1 n0 0 10\nI1 0 n7 3m\n";
    unsigned seed = 1;
    const auto next = [&seed] { return seed = (seed * 1103515245u + 12345u) & 0x7fffffffu; };
    for (int i = 0; i < 30; ++i) {
        const auto ohms = [&] { return std::to_string(std::pow(10.0, next() % 7)); };
        const std::string to = i == 29 ? "0" : "n" + std::to_string(i + 1);
        text += "R" + std::to_string(i) + " n" + std::to_string(i) + " " + to + " " + ohms() + "\n";
        text += "Rx" + std::to_string(i) + " n" + std::to_string(i) + " n" + std::to_string(next() % 30) + " " + ohms() + "\n";
    }
    CAPTURE(text);
    const auto parsed = parse_netlist(text);
    REQUIRE(parsed.ok());
    const auto r = solve_dc(parsed.circuit);
    REQUIRE(r.status == Status::Solved);
    // Recomputed here from the published numbers only.
    std::vector<double> net(parsed.circuit.nodes.size(), 0.0), size(net);
    for (std::size_t k = 0; k < parsed.circuit.parts.size(); ++k) {
        const auto& p = parsed.circuit.parts[k];
        net[p.a] -= r.currents[k].amperes;
        net[p.b] += r.currents[k].amperes;
        size[p.a] += std::abs(r.currents[k].amperes);
        size[p.b] += std::abs(r.currents[k].amperes);
    }
    for (std::size_t n = 0; n < net.size(); ++n) CHECK(std::abs(net[n]) <= 1e-9 * size[n]);
    CHECK(r.kcl_error < 1e-9);
}

TEST_CASE("a failed result carries no numbers") {
    for (const char* text : {"R1 a 0 bad\n", "R1 a b 1k\n", "R1 a 0 1\nR2 x y 1\n", "V1 a 0 5\nV2 a 0 5\n"}) {
        CAPTURE(text);
        const auto r = solve_dc(text);
        CHECK(r.status == Status::Failed);
        CHECK_FALSE(r.diagnostics.empty());
        CHECK(r.voltages.empty());
        CHECK(r.currents.empty());
    }
}

TEST_CASE("size limit") {
    DcSettings settings;
    settings.max_unknowns = 1;
    const auto r = solve_dc("R1 a 0 1\nR2 a b 1\n", settings);
    REQUIRE(r.status == Status::Failed);
    CHECK(r.diagnostics[0].code == Code::TooLarge);
}

TEST_CASE("widely spread values that are well behaved are simply solved") {
    const auto r = solve_dc("V1 in 0 1\nR1 in a 1t\nR2 a 0 1t\nR3 in 0 1m\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "a"), WithinRel(0.5, 1e-12));
}

TEST_CASE("answers spoiled by rounding are never reported as solved") {
    // The only path to ground is so weak beside the 1 milliohm link that
    // double precision loses it: 1e3 + 1e-12 keeps about one digit of 1e-12.
    // The exact answer is V(b) = 1 V.
    SECTION("too inaccurate: failed") {
        const auto r = solve_dc("I1 0 a 1p\nR1 a b 1m\nR2 b 0 1t\n");
        REQUIRE(r.status == Status::Failed);
        CHECK(r.voltages.empty());
    }
    SECTION("sensitive but usable: warning") {
        const auto r = solve_dc("I1 0 a 1n\nR1 a b 1\nR2 b 0 1g\n");
        REQUIRE(r.status == Status::Warning);
        CHECK(r.diagnostics[0].code == Code::Sensitive);
        const double error = std::abs(volts(r, "b") - 1.0);
        CHECK(error <= r.estimated_error);
        CHECK(error < 1e-3);
    }
}

TEST_CASE("overflow is a failure, not infinity") {
    const auto r = solve_dc("I1 0 a 1e300\nR1 a 0 1e300\n");
    CHECK(r.status == Status::Failed);
    CHECK(r.voltages.empty());
}

TEST_CASE("in DC a capacitor is open and an inductor is a wire") {
    const auto r = solve_dc("V1 in 0 10\nR1 in a 1k\nL1 a b 1m\nR2 b 0 3k\nC1 b 0 1u\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "a"), WithinRel(7.5, 1e-14));
    CHECK_THAT(volts(r, "b"), WithinRel(7.5, 1e-14));
    CHECK_THAT(amperes(r, "L1"), WithinRel(2.5e-3, 1e-14));
    CHECK(amperes(r, "C1") == 0.0);
}

TEST_CASE("DC uses a source's value at time zero") {
    const auto r = solve_dc("V1 a 0 SIN(3 1 1k)\nR1 a 0 1k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "a"), WithinRel(3.0, 1e-14));
}

TEST_CASE("where no current flows, its rounding is no reason to refuse") {
    // A chain that ends in the air. Every node is at the source's voltage, exactly.
    std::mt19937_64 random(1);
    std::uniform_real_distribution<double> decade(0.0, 7.0), level(0.1, 20.0);
    for (int i = 0; i < 500; ++i) {
        const double v = level(random);
        const std::string netlist = "V1 a 0 " + std::to_string(v) + "\nR1 a b " + std::to_string(std::pow(10.0, decade(random))) + "\nR2 b c " +
                                    std::to_string(std::pow(10.0, decade(random))) + "\nR3 b d " + std::to_string(std::pow(10.0, decade(random))) + "\n";
        CAPTURE(netlist);
        const auto r = solve_dc(netlist);
        REQUIRE(r.status == Status::Solved);
        // The error may be no larger than the solver says.
        for (const char* node : {"a", "b", "c", "d"}) CHECK_THAT(volts(r, node), WithinRel(std::stod(std::to_string(v)), std::max(1e-14, r.estimated_error)));
        for (const auto& c : r.currents) CHECK(std::abs(c.amperes) <= 1e-9 * v / 1e7);
    }
    // A small current that does flow must not be taken for none.
    const auto r = solve_dc("V1 a 0 10\nR1 a b 1\nR2 b 0 1g\n");
    REQUIRE(r.status != Status::Failed);
    CHECK_THAT(amperes(r, "R2"), WithinRel(10.0 / (1e9 + 1.0), 1e-6));
}
