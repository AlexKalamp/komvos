// The parts pack: PNP transistors, breakdown and series resistance in diodes, switches and
// coupled coils. Most answers come from a formula, or from a second circuit that must behave the same.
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

DcResult dc(const std::string& netlist, Status wanted = Status::Solved) {
    auto r = solve_dc(netlist);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == wanted);
    return r;
}
double volts(const DcResult& r, const std::string& node) {
    for (const auto& v : r.voltages)
        if (v.node == node) return v.volts;
    FAIL("no node " << node);
    return 0.0;
}
double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no part " << part);
    return 0.0;
}
TransientResult run(const std::string& netlist, Status wanted = Status::Solved) {
    const auto parsed = parse_netlist(netlist);
    for (const auto& d : parsed.errors) UNSCOPED_INFO(d.message);
    REQUIRE(parsed.ok());
    auto r = solve_transient(parsed.circuit, *transient_settings(parsed));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == wanted);
    return r;
}
AcResult sweep(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    REQUIRE(parsed.ok());
    auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status == Status::Solved);
    return r;
}
template <class Result>
std::size_t place(const Result& names, const std::string& name) {
    const auto it = std::find(names.begin(), names.end(), name);
    REQUIRE(it != names.end());
    return static_cast<std::size_t>(it - names.begin());
}
const std::vector<double>& volts(const TransientResult& r, const std::string& node) { return r.voltages[place(r.nodes, node)]; }
const std::vector<double>& amperes(const TransientResult& r, const std::string& part) { return r.currents[place(r.parts, part)]; }
double at(const TransientResult& r, const std::vector<double>& y, double time) {
    const auto it = std::lower_bound(r.times.begin(), r.times.end(), time);
    if (it == r.times.begin()) return y.front();
    REQUIRE(it != r.times.end());
    const auto i = static_cast<std::size_t>(it - r.times.begin());
    return y[i - 1] + (y[i] - y[i - 1]) * (time - r.times[i - 1]) / (r.times[i] - r.times[i - 1]);
}
Diagnostic first_error(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    REQUIRE(!parsed.errors.empty());
    return parsed.errors[0];
}

}  // namespace

// --- PNP ---

TEST_CASE("a PNP is an NPN with every voltage and current turned round") {
    const std::string numbers = "(IS=3f BF=120 BR=3)\n";
    for (const std::string load : {"4.7k", "100", "47k"}) {  // working, strongly working, saturated
        const std::string rest = "R1 cc b 220k\nR2 cc c " + load + "\nQ1 c b 0 T\n.model T ";
        const auto n = dc("V1 cc 0 9\n" + rest + "NPN" + numbers), p = dc("V1 cc 0 -9\n" + rest + "PNP" + numbers);
        for (const char* node : {"b", "c"}) CHECK_THAT(volts(p, node), WithinRel(-volts(n, node), 1e-12));
        for (const char* part : {"Q1.c", "Q1.b", "Q1.e"}) CHECK_THAT(amperes(p, part), WithinRel(-amperes(n, part), 1e-9));
    }
}

TEST_CASE("a PNP keeps its mirror image over time and in AC, with charge") {
    const std::string numbers = "(IS=10f BF=100 BR=1 TF=600p TR=250n CJE=8p CJC=4.5p)\n";
    const auto circuit = [&](const std::string& supply, const std::string& pulse, const std::string& type) {
        return "V1 cc 0 " + supply + "\nV2 in 0 PULSE(0 " + pulse + " 100n 5n 5n 1u 3u) AC 1\nR1 in b 4.7k\nR2 cc c 1k\nQ1 c b 0 T\n.model T " + type + numbers;
    };
    const auto n = run(circuit("5", "5", "NPN") + ".tran 10n 3u\n"), p = run(circuit("-5", "-5", "PNP") + ".tran 10n 3u\n");
    REQUIRE(n.times == p.times);
    for (std::size_t i = 0; i < n.times.size(); ++i) CHECK_THAT(volts(p, "c")[i], WithinAbs(-volts(n, "c")[i], 1e-9));
    const auto bias = [&](const std::string& supply, const std::string& type) {
        return "V1 cc 0 " + supply + "\nV2 in 0 AC 1\nC1 in b 1u\nR1 cc b 470k\nR2 cc c 2.2k\nQ1 c b 0 T\n.model T " + type + numbers + ".ac dec 3 10 1g\n";
    };
    const auto np = sweep(bias("9", "NPN")), pp = sweep(bias("-9", "PNP"));
    for (std::size_t f = 0; f < np.frequencies.size(); ++f)
        CHECK_THAT(std::abs(np.voltages[place(np.nodes, "c")][f] - pp.voltages[place(pp.nodes, "c")][f]), WithinAbs(0.0, 1e-9));
}

TEST_CASE("the model decides between NPN and PNP, and nothing else fits") {
    CHECK(parse_netlist("Q1 c b 0 T\nR1 c b 1\n.model T PNP(BF=50)\n").circuit.parts[0].kind == PartKind::Pnp);
    CHECK_THAT(first_error("Q1 c b 0 T\n.model T NMOS(VTO=1)\n").message, ContainsSubstring("NPN or PNP"));
}

// --- Breakdown and series resistance ---

TEST_CASE("a Zener diode conducts backwards beyond its breakdown voltage") {
    // At -BV the current is IBV, and it grows by a factor e every N Vt.
    const auto r = dc("I1 a 0 5m\nD1 a 0 DZ\n.model DZ D(IS=10f N=1.2 BV=5.1 IBV=5m)\n");
    CHECK_THAT(volts(r, "a"), WithinAbs(-5.1, 1e-9));
    const auto more = dc("I1 a 0 50m\nD1 a 0 DZ\n.model DZ D(IS=10f N=1.2 BV=5.1 IBV=5m)\n");
    CHECK_THAT(volts(more, "a"), WithinAbs(-5.1 - 1.2 * vt * std::log(10.0), 1e-9));
}

TEST_CASE("breakdown changes nothing forwards, and no current flows at zero volts") {
    const auto with = dc("I1 0 a 5m\nD1 a 0 DZ\n.model DZ D(IS=10f BV=5.1)\n"), without = dc("I1 0 a 5m\nD1 a 0 DZ\n.model DZ D(IS=10f)\n");
    CHECK_THAT(volts(with, "a"), WithinRel(volts(without, "a"), 1e-12));
    const auto still = dc("V1 a 0 0\nD1 a 0 DZ\n.model DZ D(IS=10f N=4 BV=1)\n");
    CHECK(amperes(still, "D1") == 0.0);
}

TEST_CASE("breakdown is found from any distance") {
    for (const char* supply : {"5.2", "12", "100", "10k"}) {
        const auto r = dc(std::string("V1 in 0 ") + supply + "\nR1 in a 1meg\nD1 0 a DZ\n.model DZ D(IS=10f BV=5.1 IBV=1u)\n");
        INFO(supply);
        CHECK(volts(r, "a") > 5.0);
        CHECK(volts(r, "a") < 5.4);
    }
    CHECK_THAT(solve_dc("V1 a 0 50\nD1 0 a DZ\n.model DZ D(BV=5.1)\n").diagnostics.at(0).message, ContainsSubstring("D1"));
}

TEST_CASE("series resistance adds i R to the voltage of a diode and a coil") {
    const auto bare = dc("I1 0 a 20m\nD1 a 0 DX\n.model DX D(IS=1n N=1.8)\n"), with = dc("I1 0 a 20m\nD1 a 0 DX\n.model DX D(IS=1n N=1.8 RS=5)\n");
    CHECK_THAT(volts(with, "a") - volts(bare, "a"), WithinRel(0.1, 1e-9));
    CHECK_THAT(amperes(with, "D1"), WithinRel(0.02, 1e-9));
    CHECK_THAT(volts(dc("I1 0 a 2\nL1 a 0 1m RS=3\n"), "a"), WithinRel(6.0, 1e-12));
}

TEST_CASE("the node and resistor inside a part stay out of the results") {
    const std::string parts = "V1 in 0 5 AC 1\nR1 in a 100\nL1 a b 1m RS=2\nD1 b 0 DX\n.model DX D(RS=5 CJO=1p)\n";
    const std::vector<std::string> nodes{"in", "a", "b"}, currents{"V1", "R1", "L1", "D1"};
    const auto d = dc(parts);
    REQUIRE(d.voltages.size() == 3);
    REQUIRE(d.currents.size() == 4);
    for (std::size_t i = 0; i < 3; ++i) CHECK(d.voltages[i].node == nodes[i]);
    const auto t = run(parts + ".tran 1u 10u\n");
    CHECK(t.nodes == nodes);
    CHECK(t.parts == currents);
    REQUIRE(t.voltages.size() == 3);
    CHECK_THAT(volts(t, "b")[0], WithinRel(volts(d, "b"), 1e-9));
    const auto a = sweep(parts + ".ac dec 1 1 1k\n");
    CHECK(a.nodes == nodes);
    CHECK(a.parts == currents);
    CHECK(a.currents.size() == 4);
    // The equations do show them.
    const auto e = explain_dc(parse_netlist(parts).circuit);
    CHECK(std::any_of(e.unknowns.begin(), e.unknowns.end(), [](const auto& u) { return u.name == "D1.rs"; }));
    // And messages do not.
    const auto floating = solve_dc("V1 in 0 1\nR1 in 0 1\nL1 a b 1m RS=2\nR2 a b 1\n");
    for (const auto& p : floating.diagnostics.at(0).parts) CHECK(p.find('.') == std::string::npos);
}

// --- Switches ---

TEST_CASE("a switch is a small or a huge resistance") {
    const auto r = dc("V1 in 0 10\nS1 in a CLOSED RON=1\nR1 a 0 9\nS2 in b OPEN ROFF=9k\nR2 b 0 1k\n");
    CHECK_THAT(volts(r, "a"), WithinRel(9.0, 1e-12));
    CHECK_THAT(volts(r, "b"), WithinRel(1.0, 1e-12));
    CHECK_THAT(amperes(r, "S1"), WithinRel(1.0, 1e-12));
    CHECK_THAT(volts(dc("V1 in 0 10\nS1 in a closed\nR1 a 0 1k\n"), "a"), WithinRel(10.0 * 1000.0 / 1000.01, 1e-12));
    CHECK_THAT(amperes(dc("V1 in 0 10\nS1 in a open\nR1 a 0 1k\n"), "S1"), WithinRel(1e-11, 1e-6));
}

TEST_CASE("a capacitor starts to charge when the switch closes") {
    for (const char* flip : {"0", "1m"}) {
        const double start = std::string(flip) == "0" ? 0.0 : 1e-3;
        const auto r = run(std::string("V1 in 0 5\nS1 in a OPEN AT=") + flip + "\nR1 a out 1k\nC1 out 0 1u\nR2 out 0 1k\n.tran 50u 5m\n");
        for (double t : {0.5e-3, 1.2e-3, 2e-3, 4e-3}) {
            const double now = std::max(0.0, t - start), final = 5.0 * 1000.0 / 2000.01, tau = 1e-6 / (1.0 / 1000.01 + 1e-3);
            INFO("flip " << flip << ", t " << t);
            CHECK_THAT(at(r, volts(r, "out"), t), WithinAbs(final * -std::expm1(-now / tau), 1e-3 * final));
        }
    }
}

TEST_CASE("a switch that opens passes the current of a coil to the resistor beside it") {
    const auto r = run("V1 in 0 10\nS1 in a CLOSED AT=100u\nR1 a l 100\nL1 l 0 10m\nR2 l 0 1k\n.tran 1u 150u\n");
    const auto after = static_cast<std::size_t>(std::upper_bound(r.times.begin(), r.times.end(), 100e-6) - r.times.begin());
    CHECK(r.times[after] < 100e-6 + 1e-9);
    CHECK_THAT(volts(r, "l")[after], WithinRel(-1000.0 * 10.0 / 100.01, 1e-4));
    CHECK_THAT(volts(r, "l")[after - 1], WithinAbs(0.0, 1e-9));
}

TEST_CASE("a coil with nowhere to go is reported, for a circuit with and without diodes") {
    for (const char* extra : {"", "D1 0 in DX\n.model DX D(BV=50)\n"}) {
        const auto r = run(std::string("V1 in 0 10\nS1 in a CLOSED AT=100u\nR1 a l 100\nL1 l 0 10m\n") + extra + ".tran 1u 200u\n", Status::Warning);
        CHECK_THAT(r.diagnostics.at(0).message, ContainsSubstring("L1 is cut off instantly"));
        CHECK_THAT(at(r, amperes(r, "L1"), 150e-6), WithinAbs(0.0, 1e-9));
        CHECK(std::abs(at(r, volts(r, "l"), 150e-6)) < 0.1);
    }
}

TEST_CASE("switches keep the starting position in DC and AC") {
    CHECK_THAT(volts(dc("V1 in 0 1\nS1 in a OPEN AT=1u ROFF=1k\nR1 a 0 1k\n"), "a"), WithinRel(0.5, 1e-12));
    const auto r = sweep("V1 in 0 AC 1\nS1 in a CLOSED AT=1u RON=1k\nR1 a 0 1k\n.ac dec 1 1 10\n");
    CHECK_THAT(std::abs(r.voltages[place(r.nodes, "a")][0]), WithinRel(0.5, 1e-12));
}

TEST_CASE("switches that flip together or one after the other") {
    const auto r = run("V1 in 0 6\nS1 in a OPEN AT=1m\nS2 in b OPEN AT=1m\nS3 a c CLOSED AT=2m\nR1 a 0 1k\nR2 b 0 1k\nR3 c 0 1k\n.tran 0.1m 3m\n");
    CHECK_THAT(at(r, volts(r, "a"), 0.9e-3), WithinAbs(0.0, 1e-6));
    CHECK_THAT(at(r, volts(r, "b"), 1.1e-3), WithinRel(6.0, 1e-4));
    CHECK_THAT(at(r, volts(r, "c"), 1.9e-3), WithinRel(6.0, 1e-4));
    CHECK_THAT(at(r, volts(r, "c"), 2.1e-3), WithinAbs(0.0, 1e-6));
}

TEST_CASE("switch lines that make no sense are refused") {
    CHECK(first_error("S1 a 0\nR1 a 0 1\n").code == Code::Syntax);
    CHECK(first_error("S1 a 0 HALF\nR1 a 0 1\n").code == Code::Syntax);
    CHECK(first_error("S1 a 0 OPEN FOO=1\nR1 a 0 1\n").code == Code::Syntax);
    CHECK(first_error("S1 a 0 OPEN RON=1 RON=2\nR1 a 0 1\n").code == Code::Syntax);
    CHECK(first_error("S1 a 0 OPEN AT=-1\nR1 a 0 1\n").code == Code::InvalidValue);
    CHECK(first_error("S1 a 0 OPEN RON=0\nR1 a 0 1\n").code == Code::InvalidValue);
    CHECK(first_error("S1 a 0 OPEN RON=2 ROFF=1\nR1 a 0 1\n").code == Code::InvalidValue);
}

// --- Coupled coils ---

// Two coils that share a ground behave exactly like three separate ones: L1 - M and L2 - M
// in series with a common M. (With M below both, all three are positive.)
TEST_CASE("coupled coils behave like the T circuit of textbooks") {
    const std::string around = "V1 in 0 SIN(0 5 2k) AC 1\nR1 in p 20\nR2 s 0 50\nC1 s 0 100n\n";
    const std::string coupled = around + "L1 p 0 2m\nL2 s 0 3m\nK1 L1 L2 0.6\n";
    char three[200];
    const double m = 0.6 * std::sqrt(6e-6);
    std::snprintf(three, sizeof three, "LA p x %.17g\nLB s x %.17g\nLM x 0 %.17g\n", 2e-3 - m, 3e-3 - m, m);
    const auto a = run(coupled + ".tran 2u 1m uic\n"), b = run(around + three + ".tran 2u 1m uic\n");
    for (double t = 1e-5; t < 1e-3; t += 7e-6) CHECK_THAT(at(a, volts(a, "s"), t), WithinAbs(at(b, volts(b, "s"), t), 3e-3));
    const auto c = sweep(coupled + ".ac dec 5 10 1meg\n"), d = sweep(around + three + ".ac dec 5 10 1meg\n");
    for (std::size_t f = 0; f < c.frequencies.size(); ++f)
        CHECK_THAT(std::abs(c.voltages[place(c.nodes, "s")][f] - d.voltages[place(d.nodes, "s")][f]), WithinAbs(0.0, 1e-10));
}

TEST_CASE("the same with a diode in the circuit, and starting currents") {
    const std::string around = "V1 in 0 SIN(0 5 2k)\nR1 in p 20\nR2 s 0 50\nD1 s o DX\nC1 o 0 1u\nR3 o 0 1k\n.model DX D(IS=1n CJO=10p)\n.tran 2u 1m uic\n";
    char three[200];
    const double m = 0.5 * 2e-3;
    std::snprintf(three, sizeof three, "LA p x %.17g IC=30m\nLB s x %.17g IC=10m\nLM x 0 %.17g IC=40m\n", 2e-3 - m, 2e-3 - m, m);
    const auto a = run(around + "L1 p 0 2m IC=30m\nL2 s 0 2m IC=10m\nK1 L1 L2 0.5\n"), b = run(around + three, Status::Warning);  // a node with nothing but coils is sensitive
    for (double t = 1e-5; t < 1e-3; t += 7e-6) CHECK_THAT(at(a, volts(a, "s"), t), WithinAbs(at(b, volts(b, "s"), t), 1e-2));
}

TEST_CASE("the dot is at the first node, and tight coupling gives the turns ratio") {
    const auto r = sweep("V1 p 0 AC 1\nL1 p 0 1\nL2 s 0 4\nL3 0 t 1\nK1 L1 L2 0.999999\nK2 L1 L3 0.999999\nK3 L2 L3 0.999999\nR1 s 0 1k\nR2 t 0 1k\n.ac dec 1 1k 1k\n");
    const auto s = r.voltages[place(r.nodes, "s")][0], t = r.voltages[place(r.nodes, "t")][0];
    CHECK_THAT(s.real(), WithinRel(2.0, 1e-4));
    CHECK_THAT(t.real(), WithinRel(-1.0, 1e-4));
}

TEST_CASE("when the primary is cut off, the flux lives on in the secondary") {
    // L1 i1 + M i2 = L2 / M times what the secondary had to carry: with k = 0.999, 1 A in the
    // primary becomes k sqrt(L1 / L2) = 0.4995 A in a secondary of four times the inductance.
    const auto r = run("V1 in 0 10\nS1 in a CLOSED AT=1m\nR1 a p 10\nL1 p 0 1m\nL2 0 s 4m\nK1 L1 L2 0.999\nD1 s o DX\nR2 o 0 1\n.model DX D(IS=1n)\n.tran 10u 1.5m\n");
    const auto after = static_cast<std::size_t>(std::upper_bound(r.times.begin(), r.times.end(), 1e-3) - r.times.begin());
    CHECK_THAT(std::abs(amperes(r, "L2")[after]), WithinRel(0.999 * 0.5 * 10.0 / 10.01, 1e-3));
}

TEST_CASE("the leakage of a loosely coupled primary still makes a spike") {
    const auto r = run("V1 in 0 10\nS1 in a CLOSED AT=1m\nR1 a p 10\nL1 p 0 1m\nL2 0 s 4m\nK1 L1 L2 0.8\nD1 s o DX\nR2 o 0 1\n.model DX D(IS=1n)\n.tran 10u 1.5m\n", Status::Warning);
    CHECK_THAT(r.diagnostics.at(0).message, ContainsSubstring("L1"));
}

TEST_CASE("couplings are checked") {
    const std::string coils = "V1 a 0 1\nL1 a 0 1m\nL2 b 0 1m\nR1 b 0 1\n";
    CHECK(first_error(coils + "K1 L1 L2 1\n").code == Code::InvalidValue);
    CHECK(first_error(coils + "K1 L1 L2 0\n").code == Code::InvalidValue);
    CHECK(first_error(coils + "K1 L1 L2\n").code == Code::Syntax);
    CHECK(first_error(coils + "K1 L1 L9 0.5\n").code == Code::UnknownPart);
    CHECK(first_error(coils + "K1 L1 R1 0.5\n").code == Code::UnknownPart);
    CHECK(first_error(coils + "K1 L1 L1 0.5\n").code == Code::InvalidValue);
    CHECK(first_error(coils + "K1 L1 L2 0.5\nK2 L2 L1 0.4\n").code == Code::DuplicateName);
    CHECK(parse_netlist("K1 l1 L2 0.5\n" + coils).ok());  // before the coils, any case
    CHECK_THAT(first_error(coils + "L3 b 0 1m\nK1 L1 L2 0.95\nK2 L1 L3 0.95\n").message, ContainsSubstring("contradict"));
}

TEST_CASE("both sides of a transformer need a ground") {
    const auto r = solve_dc("V1 in 0 1\nR1 in p 1\nL1 p 0 1m\nL2 s t 1m\nR2 s t 1\nK1 L1 L2 0.9\n");
    REQUIRE(r.status == Status::Failed);
    CHECK_THAT(r.diagnostics.at(0).message, ContainsSubstring("both sides of a transformer"));
}

TEST_CASE("the equations name the coupling that a number comes from") {
    const auto parsed = parse_netlist("V1 in 0 AC 1\nR1 in p 1\nL1 p 0 1m\nL2 s 0 4m\nK1 L1 L2 0.5\nR2 s 0 1\n");
    const auto e = explain_ac(parsed.circuit, 1000.0);
    REQUIRE(e.status == Status::Solved);
    int found = 0;
    for (const auto& entry : e.entries)
        if (entry.part == "K1") {
            ++found;
            CHECK_THAT(entry.value.imag(), WithinRel(-2.0 * std::numbers::pi * 1000.0 * 1e-3, 1e-12));
        }
    CHECK(found == 2);
}

TEST_CASE("the suggested time fits circuits with large and coupled coils") {
    // One coil of 10 H and 100 ohm: 0.1 s. It settles in 5 of those.
    CHECK_THAT(suggest_stop_time(parse_netlist("V1 a 0 1\nR1 a b 100\nL1 b 0 10\n").circuit), WithinRel(0.5, 1e-9));
    // Two equal coils in parallel with full loads: the slow behaviour is L (1 + k) / R.
    CHECK_THAT(suggest_stop_time(parse_netlist("R1 a 0 1\nR2 b 0 1\nL1 a 0 1\nL2 b 0 1\nK1 L1 L2 0.95\n").circuit), WithinRel(10.0, 1e-9));
}

TEST_CASE("a high voltage is only suspicious for a diode without a breakdown voltage") {
    const std::string circuit = "V1 in 0 1500\nR1 in a 1meg\nD1 0 a DX\n";
    CHECK(solve_dc(circuit + ".model DX D(BV=1200)\n").status == Status::Solved);
    CHECK(solve_dc(circuit + ".model DX D(IS=1n)\n").status == Status::Warning);
}
