// Controlled sources, and circuits used as parts.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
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

double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no current " << part);
    return 0;
}
double volts(const DcResult& r, const std::string& node) {
    for (const auto& v : r.voltages)
        if (v.node == node) return v.volts;
    FAIL("no node " << node);
    return 0;
}
DcResult solved(const std::string& netlist) {
    auto r = solve_dc(netlist);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
Diagnostic first_error(const std::string& netlist) {
    const auto r = solve_dc(netlist);
    REQUIRE(r.status == Status::Failed);
    CHECK(r.voltages.empty());
    return r.diagnostics.at(0);
}

}  // namespace

TEST_CASE("the four controlled sources", "[controlled]") {
    // V1 drives 2 mA through R1 and R2, so V(a) - V(b) = 2 V.
    const std::string input = "V1 in 0 6\nR1 in a 1k\nR2 a b 1k\nR3 b 0 1k\n";
    const auto e = solved(input + "E1 x 0 a b -4\nR4 x 0 1k");
    CHECK_THAT(volts(e, "x"), WithinRel(-8.0, 1e-12));
    CHECK_THAT(amperes(e, "E1"), WithinRel(8e-3, 1e-12));  // from + through the source to -
    const auto g = solved(input + "G1 x 0 a b 3m\nR4 x 0 1k");
    CHECK_THAT(volts(g, "x"), WithinRel(-6.0, 1e-12));  // the current leaves x
    CHECK_THAT(amperes(g, "G1"), WithinRel(6e-3, 1e-12));
    const auto f = solved(input + "F1 x 0 V1 5\nR4 x 0 1k");  // V1 carries -2 mA
    CHECK_THAT(volts(f, "x"), WithinRel(10.0, 1e-12));
    CHECK_THAT(amperes(f, "F1"), WithinRel(-10e-3, 1e-12));
    const auto h = solved(input + "H1 x 0 v1 700\nR4 x 0 1k");
    CHECK_THAT(volts(h, "x"), WithinRel(-1.4, 1e-12));
    CHECK_THAT(amperes(h, "H1"), WithinRel(1.4e-3, 1e-12));
}

TEST_CASE("a controlled source that watches itself is a resistor", "[controlled]") {
    const auto r = solved("I1 0 a 1m\nG1 a 0 a 0 2m");
    CHECK_THAT(volts(r, "a"), WithinRel(0.5, 1e-12));
}

TEST_CASE("a huge gain in a loop acts like an ideal op-amp", "[controlled]") {
    const auto r = solved("V1 in 0 1\nR1 in n 1k\nR2 n out 10k\nE1 out 0 0 n 1e9");
    CHECK_THAT(volts(r, "out"), WithinRel(-10.0, 1e-7));
}

TEST_CASE("controlled sources over frequency and time", "[controlled]") {
    // A gyrator: a capacitor C behind two transconductances g is a coil of C / g^2 = 0.1 H.
    const std::string gyrator = "G1 a 0 b 0 1m\nG2 0 b a 0 1m\nC1 b 0 100n\n";
    const auto parsed = parse_netlist("I1 0 a AC 1\nR1 a 0 1meg\n" + gyrator + ".ac lin 1 1k 1k");
    REQUIRE(parsed.ok());
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(r.status != Status::Failed);
    const Complex coil(0.0, 2 * std::numbers::pi * 1e3 * 0.1), want = coil * 1e6 / (coil + 1e6);
    CHECK_THAT(std::abs(r.voltages[0][0] - want), WithinAbs(0.0, 1e-6));
    // Its current rises as that of a coil behind a resistor does.
    const auto over_time = parse_netlist("V1 in 0 1\nR1 in a 1k\n" + gyrator + ".tran 1u 200u uic");
    REQUIRE(over_time.ok());
    const auto t = solve_transient(over_time.circuit, *transient_settings(over_time));
    REQUIRE(t.status != Status::Failed);
    CHECK_THAT(t.voltages[1].back(), WithinRel(std::exp(-200e-6 / (0.1 / 1e3)), 1e-3));
}

TEST_CASE("what a controlled source watches must exist", "[controlled]") {
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1k\nF1 a 0 V9 2").message, ContainsSubstring("V9"));
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1k\nF1 a 0 R1 2").message, ContainsSubstring("voltage source"));
    CHECK(first_error("V1 a 0 1\nE1 b 0 x y 2\nR1 b 0 1k").code == Code::FloatingNode);
    CHECK(first_error("V1 a 0 1\nE1 a 0 a 0 2").code == Code::VoltageSourceLoop);
    CHECK(first_error("V1 a 0 1\nE1 a 0 a 2").code == Code::Syntax);
    CHECK(first_error("V1 a 0 1\nR1 a 0 1\nG1 a 0 a 0 many").code == Code::InvalidValue);
}

TEST_CASE("a circuit as a part", "[subckt]") {
    const std::string half = ".subckt HALF in out com\nR1 in out 1k\nR2 out com 1k\n.ends\n";
    const auto r = solved("V1 a 0 8\nX1 a b 0 HALF\nR1 b 0 1k\n" + half);
    CHECK_THAT(volts(r, "b"), WithinRel(8.0 / 3.0, 1e-12));
    // The current into each pin, by its name. Nothing else of what is inside.
    CHECK_THAT(amperes(r, "X1.in"), WithinRel(16.0 / 3.0 * 1e-3, 1e-12));
    CHECK_THAT(amperes(r, "X1.out"), WithinRel(-8.0 / 3.0 * 1e-3, 1e-12));
    CHECK_THAT(amperes(r, "X1.com"), WithinRel(-8.0 / 3.0 * 1e-3, 1e-12));
    CHECK(r.voltages.size() == 2);
    CHECK(r.currents.size() == 5);
    // It may come first, and be used again and again.
    const auto twice = solved(half + "V1 a 0 8\nX1 a b 0 HALF\nX2 b c 0 HALF\n");
    CHECK_THAT(volts(twice, "c"), WithinRel(8.0 * (2.0 / 3.0) / (1.0 + 2.0 / 3.0) / 2.0, 1e-12));
}

TEST_CASE("inside a circuit, names are its own", "[subckt]") {
    // Node b, R1 and model M mean something else outside. Ground is the same everywhere.
    const auto r = solved("V1 a 0 3\nX1 a INNER\nR1 a b 1k\nR2 b 0 2k\nR3 a c 1k\nD1 c 0 M\n.model M D(IS=1f)\n"
                          ".subckt INNER p\nR1 p b 500\nD1 b gnd M\n.model M D(IS=1n N=2)\n.ends inner");
    CHECK_THAT(volts(r, "b"), WithinRel(2.0, 1e-12));
    const double i = amperes(r, "X1.p"), vt = 1.380649e-23 * 300.15 / 1.602176634e-19;
    CHECK_THAT(i, WithinRel(1e-9 * std::expm1((3 - 500 * i) / (2 * vt)), 1e-6));
}

TEST_CASE("circuits inside circuits", "[subckt]") {
    const std::string inner = ".subckt ONE a b\nR1 a b 1k\n.ends\n";
    const std::string outer = ".subckt TWO a b\nX1 a m ONE\nX2 m b ONE\n";
    CHECK_THAT(amperes(solved("V1 a 0 2\nX1 a 0 TWO\n" + inner + outer + ".ends"), "V1"), WithinRel(-1e-3, 1e-12));
    CHECK_THAT(amperes(solved("V1 a 0 2\nX1 a 0 TWO\n" + outer + inner + ".ends"), "V1"), WithinRel(-1e-3, 1e-12));
    CHECK_THAT(first_error("V1 a 0 2\nX1 a 0 ONE\n" + outer + inner + ".ends").message, ContainsSubstring("no .subckt line for 'ONE'"));  // ONE belongs to TWO
}

TEST_CASE("a circuit has no end if it contains itself", "[subckt]") {
    CHECK_THAT(first_error("V1 a 0 1\nX1 a 0 LOOP\n.subckt LOOP a b\nX1 a b LOOP\n.ends").message, ContainsSubstring("itself"));
    CHECK_THAT(first_error("V1 a 0 1\nX1 a 0 P\n.subckt P a b\nX1 a b Q\n.ends\n.subckt Q a b\nX1 a b P\n.ends").message, ContainsSubstring("itself"));
}

TEST_CASE("a small text cannot unfold into something enormous", "[subckt]") {
    std::string text = ".subckt S0 a b\nR1 a b 1k\n.ends\n";
    for (int i = 1; i <= 30; ++i) text += ".subckt S" + std::to_string(i) + " a b\nX1 a b S" + std::to_string(i - 1) + "\nX2 a b S" + std::to_string(i - 1) + "\n.ends\n";
    // Within the levels that are allowed there are 32,768 resistors. Beyond them it is refused at once.
    for (const auto& [top, why] : {std::pair{"S15", "parts"}, std::pair{"S30", "inside each other"}}) {
        const auto r = solve_dc("V1 a 0 1\nX1 a 0 " + std::string(top) + "\n" + text);
        REQUIRE(r.status == Status::Failed);
        REQUIRE(r.diagnostics.size() == 1);
        CHECK(r.diagnostics[0].code == Code::TooLarge);
        CHECK_THAT(r.diagnostics[0].message, ContainsSubstring(why));
    }
}

TEST_CASE("mistakes around circuits are explained", "[subckt]") {
    const std::string one = "\n.subckt ONE a b\nR1 a b 1k\n.ends";
    CHECK_THAT(first_error("V1 a 0 1\nX1 a ONE" + one).message, ContainsSubstring("ONE has 2 pins (a b)"));
    CHECK_THAT(first_error("V1 a 0 1\nX1 a 0 MISSING" + one).message, ContainsSubstring("MISSING"));
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1\n.subckt ONE a b\nR1 a b 1k").message, ContainsSubstring(".ends"));
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1\n.ends").message, ContainsSubstring(".subckt"));
    CHECK(first_error("V1 a 0 1\nR1 a 0 1\n" + one + one).code == Code::DuplicateName);
    CHECK_THAT(first_error("V1 a 0 1\nR1 a 0 1\n.subckt ONE a a\nR1 a 0 1k\n.ends").message, ContainsSubstring("twice"));
    CHECK_THAT(first_error("V1 a 0 1\nX1 a 0 ONE\n.subckt ONE a b\nR1 a b 1k\n.tran 1 2\n.ends").message, ContainsSubstring("inside"));
    // The name says where to look, and the line is that of the mistake.
    const auto wrong = first_error("V1 a 0 1\nX1 a 0 ONE\n.subckt ONE a b\nR1 a b -1k\n.ends");
    CHECK_THAT(wrong.message, ContainsSubstring("X1.R1"));
    CHECK(wrong.line == 4);
}

TEST_CASE("a fault inside a circuit names the part that was drawn", "[subckt]") {
    const auto floating = first_error("V1 a 0 1\nR9 a 0 1\nX1 a b ONE\nR1 b 0 1k\n.subckt ONE a b\nR1 a b 1k\nC1 a m 1n\nC2 m b 1n\n.ends");
    CHECK(floating.code == Code::FloatingNode);
    CHECK(floating.parts == std::vector<std::string>{"X1"});
    CHECK_THAT(floating.message, ContainsSubstring("inside X1") && !ContainsSubstring("X1.m"));
    const auto loop = first_error("V1 a 0 1\nX1 a 0 ONE\n.subckt ONE a b\nV1 a b 1\n.ends");
    CHECK(loop.code == Code::VoltageSourceLoop);
    CHECK(loop.parts == std::vector<std::string>{"V1", "X1"});
}

TEST_CASE("coils, sources and op-amps work inside a circuit", "[subckt]") {
    const auto parsed = parse_netlist("V1 a 0 AC 1\nX1 a b T\nR1 b 0 100\n.subckt T p s\nL1 p 0 1\nL2 s 0 4\nK1 L1 L2 0.999999\n.ends\n.ac lin 1 1k 1k");
    for (const auto& e : parsed.errors) UNSCOPED_INFO(e.message);
    REQUIRE(parsed.ok());
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(r.status != Status::Failed);
    CHECK_THAT(std::abs(r.voltages[1][0]), WithinRel(2.0, 1e-3));
    const auto follower = solved("V1 a 0 2\nX1 a b F\nR1 b 0 1k\n.subckt F i o\nX1 i o o AMP\n.model AMP OPAMP(GAIN=1e9)\n.ends");
    CHECK_THAT(volts(follower, "b"), WithinRel(2.0, 1e-6));
}
