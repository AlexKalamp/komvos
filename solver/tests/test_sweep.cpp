#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/sweep.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

DcSweepResult sweep(const std::string& text) {
    const ParseResult parsed = parse_netlist(text);
    INFO((parsed.ok() ? "" : parsed.errors[0].message));
    REQUIRE(parsed.ok());
    REQUIRE(parsed.dc);
    return solve_dc_sweep(parsed.circuit, *parsed.dc);
}

const std::vector<double>& volts(const DcSweepResult& r, const std::string& node) {
    const auto it = std::find(r.nodes.begin(), r.nodes.end(), node);
    REQUIRE(it != r.nodes.end());
    return r.voltages[static_cast<std::size_t>(it - r.nodes.begin())];
}
const std::vector<double>& amperes(const DcSweepResult& r, const std::string& part) {
    const auto it = std::find(r.parts.begin(), r.parts.end(), part);
    REQUIRE(it != r.parts.end());
    return r.currents[static_cast<std::size_t>(it - r.parts.begin())];
}

const std::string schmitt = "V1 in 0 0\nR1 p 0 10k\nR2 p out 10k\nX1 p in out U\n.model U OPAMP(GAIN=1meg LOW=-15 HIGH=15)\n";
const std::string latch =
    "V1 vdd 0 5\nV2 in 0 0\nR1 in a 10k\nR2 out a 30k\nM1 b a 0 0 N\nM2 b a vdd vdd P\nM3 out b 0 0 N\nM4 out b vdd vdd P\n"
    ".model N NMOS(VTO=1 KP=1m LAMBDA=0.02)\n.model P PMOS(VTO=-1 KP=1m LAMBDA=0.02)\n";

// Where V(out) crosses the middle, as the first point beyond it.
double switches_at(const DcSweepResult& r, double middle) {
    const auto& out = volts(r, "out");
    for (std::size_t i = 1; i < out.size(); ++i)
        if ((out[i] > middle) != (out[i - 1] > middle)) return r.values[i];
    return NAN;
}

}  // namespace

TEST_CASE("sweeping a source: every point is the exact answer") {
    const auto r = sweep("V1 in 0 5\nR1 in out 1k\nR2 out 0 3k\n.dc V1 -2 2 0.5\n");
    REQUIRE(r.status == Status::Solved);
    REQUIRE(r.values == std::vector<double>{-2, -1.5, -1, -0.5, 0, 0.5, 1, 1.5, 2});
    for (std::size_t i = 0; i < r.values.size(); ++i) {
        CHECK_THAT(volts(r, "out")[i], WithinAbs(0.75 * r.values[i], 1e-14));
        CHECK_THAT(amperes(r, "V1")[i], WithinAbs(-r.values[i] / 4000, 1e-17));
    }
}

TEST_CASE("sweeping a resistor, a current source and a slider") {
    auto r = sweep("V1 in 0 10\nR1 in out 1k\nR2 out 0 1k\n.dc r2 1k 9k 4k\n");
    REQUIRE(r.values == std::vector<double>{1000, 5000, 9000});
    CHECK_THAT(volts(r, "out")[1], WithinRel(50.0 / 6, 1e-13));
    CHECK_THAT(volts(r, "out")[2], WithinRel(9.0, 1e-13));
    r = sweep("I1 0 a 0\nR1 a 0 2k\n.dc I1 0 3m 1m\n");
    CHECK_THAT(volts(r, "a")[3], WithinRel(6.0, 1e-13));
    r = sweep("V1 in 0 10\nR1 in s 2k\nR2 s 0 8k\n.dc POT(R1,R2) 0 100 25\n");
    REQUIRE(r.values.size() == 5);
    CHECK_THAT(volts(r, "s")[1], WithinRel(2.5, 1e-13));
    CHECK_THAT(volts(r, "s")[3], WithinRel(7.5, 1e-13));
    // At the ends a ten-thousandth is left, because no resistor may be zero.
    CHECK_THAT(volts(r, "s")[0], WithinRel(10.0 * 1e-4 / 1.0001, 1e-12));
    CHECK_THAT(volts(r, "s")[4], WithinRel(10.0 / 1.0001, 1e-12));
    // That little must not stay: the total is 10k at every point in between.
    CHECK_THAT(amperes(r, "V1")[2], WithinRel(-1e-3, 1e-13));
}

TEST_CASE("the values of a sweep") {
    const auto values = [](double start, double stop, double step) { return sweep_values({{}, start, stop, step}, 1000); };
    CHECK(values(0, 1, 0.1).size() == 11);
    CHECK(values(0, 1, 0.1).back() == 1.0);  // ten steps of 0.1 would give 0.9999999999999999
    CHECK(values(0, 1, 0.3).size() == 4);    // like SPICE, it stops short
    CHECK_THAT(values(0, 1, 0.3).back(), WithinRel(0.9, 1e-15));
    CHECK(values(5, -5, -2.5) == std::vector<double>{5, 2.5, 0, -2.5, -5});
    CHECK(values(3, 3, 1) == std::vector<double>{3});
}

TEST_CASE("a sweep replaces whatever a source did before") {
    const auto r = sweep("V1 a 0 SIN(1 2 50)\nR1 a 0 1k\n.dc V1 4 4 1\n");
    CHECK(volts(r, "a") == std::vector<double>{4});
}

TEST_CASE("points of a sweep agree with the circuit solved on its own") {
    const std::string circuits[] = {
        "V1 in 0 1\nR1 in d 100\nD1 d 0 M\n.model M D(IS=10f N=1.5 RS=2 BV=6)\n.dc V1 -9 9 0.75\n",
        "V1 vcc 0 12\nV2 in 0 1\nR1 vcc c 4.7k\nR2 e 0 1k\nQ1 c in e M\n.model M NPN(IS=10f BF=100 BR=1)\n.dc V2 0 12 0.5\n",
        "V1 vdd 0 5\nV2 in 0 1\nM1 o in 0 0 N\nM2 o in vdd vdd P\nR1 o 0 1meg\n.model N NMOS(VTO=1 KP=1m LAMBDA=0.01)\n.model P PMOS(VTO=-1 KP=1m LAMBDA=0.01)\n.dc V2 0 5 0.21\n",
        "V1 in 0 1\nR1 in m 1k\nR2 m out 20k\nX1 0 m out U\n.model U OPAMP(GAIN=100k LOW=-12 HIGH=12)\n.dc V1 -1 1 0.11\n"};
    for (const std::string& text : circuits) {
        CAPTURE(text);
        const ParseResult parsed = parse_netlist(text);
        REQUIRE(parsed.ok());
        const auto r = solve_dc_sweep(parsed.circuit, *parsed.dc);
        REQUIRE(r.status == Status::Solved);
        for (std::size_t i = 0; i < r.values.size(); ++i) {
            Circuit alone = parsed.circuit;
            set_value(alone, parsed.dc->target, r.values[i]);
            const DcResult one = solve_dc(alone);
            REQUIRE(one.status == Status::Solved);
            for (std::size_t n = 0; n < r.nodes.size(); ++n) CHECK_THAT(r.voltages[n][i], WithinAbs(one.voltages[n].volts, 1e-7));
            for (std::size_t k = 0; k < r.parts.size(); ++k) CHECK_THAT(r.currents[k][i], WithinAbs(one.currents[k].amperes, 1e-9 + 1e-6 * std::abs(one.currents[k].amperes)));
        }
    }
}

TEST_CASE("a Schmitt trigger remembers its state: it switches at +7.5 V going up and -7.5 V going down") {
    const auto up = sweep(schmitt + ".dc V1 -10 10 0.16\n"), down = sweep(schmitt + ".dc V1 10 -10 -0.16\n");
    REQUIRE(up.failed == 0);
    REQUIRE(down.failed == 0);
    CHECK_THAT(volts(up, "out").front(), WithinRel(15.0, 1e-6));
    CHECK_THAT(volts(up, "out").back(), WithinRel(-15.0, 1e-6));
    CHECK(switches_at(up, 0) > 7.5);
    CHECK(switches_at(up, 0) < 7.5 + 0.17);
    CHECK(switches_at(down, 0) < -7.5);
    CHECK(switches_at(down, 0) > -7.5 - 0.17);
}

TEST_CASE("so does one made of transistors, and it is quiet about its other state") {
    // Two inverters with feedback: each threshold is where a = 2.5 V, so in = 2.5 V -+ 2.5 V / 3.
    const auto up = sweep(latch + ".dc V2 0 5 0.04\n"), down = sweep(latch + ".dc V2 5 0 -0.04\n");
    REQUIRE(up.failed == 0);
    REQUIRE(down.failed == 0);
    CHECK_THAT(switches_at(up, 2.5), WithinAbs(2.5 + 2.5 / 3, 0.06));
    CHECK_THAT(switches_at(down, 2.5), WithinAbs(2.5 - 2.5 / 3, 0.06));
}

TEST_CASE("a point that cannot be solved leaves a gap, never a number") {
    // Nothing limits the current of a diode straight across a source, and from about 18 V on it is too
    // large a number for double precision.
    const auto r = sweep("V1 d 0 0\nD1 d 0 M\nR1 d 0 1k\n.model M D(IS=10f N=1)\n.dc V1 0 40 1\n");
    REQUIRE(r.status == Status::Warning);
    REQUIRE(r.failed > 0);
    REQUIRE(r.failed < r.values.size());
    CHECK_FALSE(r.diagnostics.empty());
    std::size_t gaps = 0;
    for (std::size_t i = 0; i < r.values.size(); ++i) {
        const bool gap = std::isnan(volts(r, "d")[i]);
        gaps += gap;
        for (const auto& c : r.currents) CHECK(std::isnan(c[i]) == gap);
        if (!gap) CHECK_THAT(volts(r, "d")[i], WithinAbs(r.values[i], 1e-9));
    }
    CHECK(gaps == r.failed);
    // The message says where.
    CHECK(std::any_of(r.diagnostics.begin(), r.diagnostics.end(), [](const Diagnostic& d) { return d.message.find("V1 = ") != std::string::npos; }));
}

TEST_CASE("a circuit without any answer has a failed sweep without numbers") {
    const auto r = sweep("V1 a 0 0\nR1 a b 1k\nR2 x y 1k\n.dc V1 0 1 0.1\n");
    CHECK(r.status == Status::Failed);
    CHECK(r.voltages.empty());
    CHECK(r.currents.empty());
    REQUIRE_FALSE(r.diagnostics.empty());
    CHECK(r.diagnostics[0].code == Code::FloatingNode);
}

TEST_CASE("too many points are refused before any work") {
    const auto r = sweep("V1 a 0 0\nR1 a 0 1k\n.dc V1 0 1 1n\n");
    REQUIRE(r.status == Status::Failed);
    CHECK(r.diagnostics[0].code == Code::TooManySteps);
}

TEST_CASE("runs from a list") {
    const auto parsed = parse_netlist("V1 in 0 5\nR1 in out 1k\nR2 out 0 1k\n.step R2 list 1k 4k\n");
    REQUIRE(parsed.ok());
    const auto all = runs(parsed);
    REQUIRE(all.size() == 2);
    CHECK(all[1].values[0].first.name == "R2");
    CHECK(all[1].values[0].second == 4000);
    const auto r = solve_dc(with_run(parsed.circuit, all[1]));
    CHECK_THAT(r.voltages[1].volts, WithinRel(4.0, 1e-13));
    CHECK(runs(parse_netlist("R1 a 0 1\n")).size() == 1);
    CHECK(runs(parse_netlist("R1 a 0 1\n"))[0].values.empty());
}

TEST_CASE("changing a coil keeps its coupling") {
    const auto parsed = parse_netlist("L1 a 0 4m\nL2 b 0 1m\nK1 L1 L2 0.5\nR1 a b 1\n.step L1 list 1m 16m\n");
    REQUIRE(parsed.ok());
    CHECK_THAT(parsed.circuit.couplings[0].mutual, WithinRel(1e-3, 1e-13));
    CHECK_THAT(with_run(parsed.circuit, runs(parsed)[1]).couplings[0].mutual, WithinRel(2e-3, 1e-13));
}

TEST_CASE("tolerance runs: within the range, spread evenly, and the same every time") {
    const std::string circuit = "V1 in 0 5\nR1 in out 1k\nR2 out 0 2k\nC1 out 0 1u\n";
    const auto parsed = parse_netlist(circuit + ".mc 4000 7 R1=5% R2=5 C1=20\n");
    REQUIRE(parsed.ok());
    const auto all = runs(parsed);
    REQUIRE(all.size() == 4001);
    CHECK(all[0].values.empty());  // exactly as given
    std::vector<int> bins(10);
    double sum = 0.0, product = 0.0;
    std::set<double> different;
    for (std::size_t i = 1; i < all.size(); ++i) {
        REQUIRE(all[i].values.size() == 3);
        const double a = all[i].values[0].second / 1000 - 1, b = all[i].values[1].second / 2000 - 1, c = all[i].values[2].second / 1e-6 - 1;
        CHECK((std::abs(a) <= 0.05 && std::abs(b) <= 0.05 && std::abs(c) <= 0.2));
        ++bins[std::min<std::size_t>(9, static_cast<std::size_t>((a + 0.05) * 100))];
        sum += a;
        product += a * b;
        different.insert(a);
    }
    // 400 in each tenth, with a standard deviation of 19.
    for (int count : bins) CHECK(std::abs(count - 400) < 80);
    // The mean has a standard deviation of 0.05 / sqrt(3 * 4000), and the product of two independent ones 0.05^2 / 3 / sqrt(4000).
    CHECK(std::abs(sum / 4000) < 4 * 0.00046);
    CHECK(std::abs(product / 4000) < 4 * 1.3e-5);
    CHECK(different.size() == 4000);
    // The very numbers matter: a shared link must show the same circuits everywhere, now and later.
    CHECK_THAT(all[1].values[0].second, WithinRel(runs(parsed)[1].values[0].second, 1e-15));
}

TEST_CASE("a part keeps its random values when others come and go, and with another seed it gets new ones") {
    const auto first = [](const std::string& text) {
        const auto parsed = parse_netlist(text);
        REQUIRE(parsed.ok());
        return runs(parsed)[3].values.back().second;
    };
    const double value = first("R1 a 0 1k\n.mc 5 1 R1=5\n");
    CHECK(first("R1 a 0 1k\n.mc 50 1 R1=5\n") == value);
    CHECK(first("R0 a 0 1k\nR1 a 0 1k\n.mc 5 1 R0=5 R1=5\n") == value);
    CHECK(first("r1 a 0 1k\n.mc 5 1 r1=5\n") == value);
    CHECK(first("R1 a 0 1k\n.mc 5 2 R1=5\n") != value);
}

TEST_CASE("every run gets the same stop time, the longest that one of them needs") {
    const auto parsed = parse_netlist("V1 in 0 5\nR1 in out 1k\nC1 out 0 1u\n.step C1 list 100n 10u 1u\n");
    const auto all = runs(parsed);
    CHECK(suggest_stop_time(parsed.circuit, all) == suggest_stop_time(with_run(parsed.circuit, all[1])));
}

TEST_CASE("mistakes in sweep commands") {
    const std::string circuit = "V1 a 0 5\nV2 s 0 SIN(0 1 50)\nR1 a b 1k\nR2 b 0 1k\nR3 s 0 1k\nD1 b 0 M\n.model M D(IS=10f N=1)\n";
    const auto code = [&](const std::string& line) {
        const auto parsed = parse_netlist(circuit + line + "\n");
        CAPTURE(line);
        REQUIRE(parsed.errors.size() == 1);
        CHECK(parsed.errors[0].line == 8);
        return parsed.errors[0].code;
    };
    CHECK(code(".dc V1 0 5") == Code::Syntax);
    CHECK(code(".dc V9 0 5 1") == Code::UnknownPart);
    CHECK(code(".dc D1 0 5 1") == Code::Unsupported);
    CHECK(code(".dc V1 0 5 0") == Code::InvalidValue);
    CHECK(code(".dc V1 0 5 -1") == Code::InvalidValue);   // away from the end
    CHECK(code(".dc V1 0 5 x") == Code::InvalidValue);
    CHECK(code(".dc R1 0 5 1") == Code::InvalidValue);    // zero ohms
    CHECK(code(".dc POT(R1) 0 5 1") == Code::Syntax);
    CHECK(code(".dc POT(R1,V1) 0 5 1") == Code::Unsupported);
    CHECK(code(".dc POT(R1,R2) 0 101 1") == Code::InvalidValue);
    CHECK(code(".step R1 1k 2k") == Code::Syntax);
    CHECK(code(".step R1 list") == Code::Syntax);
    CHECK(code(".step R1 list 1k -2k") == Code::InvalidValue);
    CHECK(code(".step V2 list 1 2") == Code::Unsupported);  // which of its numbers?
    CHECK(code(".mc 10 1") == Code::Syntax);
    CHECK(code(".mc 0 1 R1=5") == Code::InvalidValue);
    CHECK(code(".mc 10 1.5 R1=5") == Code::InvalidValue);
    CHECK(code(".mc 10 1 R1=0") == Code::InvalidValue);
    CHECK(code(".mc 10 1 R1=100") == Code::InvalidValue);
    CHECK(code(".mc 10 1 R1=5 r1=6") == Code::DuplicateName);
    CHECK(code(".mc 10 1 R9=5") == Code::UnknownPart);
    CHECK(parse_netlist(circuit + ".dc V1 0 5 1\n.step V1 list 1 2\n").errors.size() == 1);
    CHECK(parse_netlist(circuit + ".step POT(R1,R2) list 10 20\n.dc R2 1 5 1\n").errors.size() == 1);
    CHECK(parse_netlist(circuit + ".dc V1 0 5 1\n.tran 1m 1\n").errors.size() == 1);
    CHECK(parse_netlist(circuit + ".step R1 list 1 2\n.mc 5 1 R1=5\n").errors.size() == 1);
}
