// Diodes and transistors. Reference answers come from the device equations,
// solved here by bisection, which cannot fail to converge.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include "komvos/dc.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr double Vt = 1.380649e-23 * 300.15 / 1.602176634e-19;  // 27 degrees C
constexpr double gmin = 1e-12;
const std::string models = ".model DX D(IS=10f N=1)\n.model QX NPN(IS=10f BF=100 BR=1)\n";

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
bool has(const std::vector<Diagnostic>& all, Code code) {
    return std::any_of(all.begin(), all.end(), [&](const Diagnostic& d) { return d.code == code; });
}

double diode(double v, double is = 1e-14, double n = 1.0) { return is * std::expm1(v / (n * Vt)) + gmin * v; }

// The root of a rising function.
double bisect(const std::function<double(double)>& f, double low, double high) {
    for (int i = 0; i < 200; ++i) {
        const double middle = (low + high) / 2.0;
        (f(middle) > 0.0 ? high : low) = middle;
    }
    return (low + high) / 2.0;
}

}  // namespace

TEST_CASE("a diode and a resistor, over a wide range of sources") {
    for (double source : {-100.0, -5.0, -0.1, 0.0, 0.1, 0.4, 0.7, 1.0, 5.0, 100.0, 1000.0}) {
        CAPTURE(source);
        const auto r = solve_dc("V1 in 0 " + std::to_string(source) + "\nR1 in d 1k\nD1 d 0 DX\n" + models);
        REQUIRE(r.status == Status::Solved);
        const double v = bisect([&](double x) { return diode(x) - (source - x) / 1e3; }, -1100.0, 2.0);
        CHECK_THAT(volts(r, "d"), WithinRel(v, 1e-9) || WithinAbs(v, 1e-12));
        CHECK_THAT(amperes(r, "D1"), WithinRel(diode(v), 1e-8) || WithinAbs(diode(v), 1e-18));
        CHECK(r.kcl_error < 1e-12);
    }
}

TEST_CASE("saturation current and emission coefficient") {
    const auto r = solve_dc("I1 0 d 1m\nD1 d 0 LED\n.model LED D(IS=1e-18 N=2)\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "d"), WithinRel(2.0 * Vt * std::log(1e-3 / 1e-18 + 1.0), 1e-7));
}

TEST_CASE("model values left out take the SPICE defaults") {
    const auto r = solve_dc("I1 0 d 1m\nD1 d 0 DX\n.model DX D\nI2 0 b 10u\nV1 c 0 5\nQ1 c b 0 QX\n.model QX NPN\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "d"), WithinRel(Vt * std::log(1e-3 / 1e-14), 1e-6));
    CHECK_THAT(amperes(r, "Q1.c"), WithinRel(1e-3, 1e-4));
    CHECK_THAT(volts(r, "b"), WithinRel(Vt * std::log(1e-3 / 1e-16), 1e-4));
}

TEST_CASE("transistor currents: active, saturated, off and backwards") {
    struct { const char* name; double vb, vc; } const cases[] = {
        {"active", 0.65, 5.0}, {"saturated", 0.7, 0.1}, {"off", 0.0, 5.0}, {"backwards", 0.6, -0.05}, {"reverse", -1.0, 3.0}};
    for (const auto& c : cases) {
        CAPTURE(c.name);
        const auto r = solve_dc("V1 b 0 " + std::to_string(c.vb) + "\nV2 c 0 " + std::to_string(c.vc) +
                                "\nQ1 c b 0 QX\n.model QX NPN(IS=10f BF=50 BR=4)\n");
        REQUIRE(r.status == Status::Solved);
        const double f = 1e-14 * std::expm1(c.vb / Vt), b = 1e-14 * std::expm1((c.vb - c.vc) / Vt);
        const double leak_e = gmin * c.vb, leak_c = gmin * (c.vb - c.vc);
        const double ic = f - b - b / 4.0 - leak_c, ib = f / 50.0 + b / 4.0 + leak_e + leak_c;
        CHECK_THAT(amperes(r, "Q1.c"), WithinRel(ic, 1e-9));
        CHECK_THAT(amperes(r, "Q1.b"), WithinRel(ib, 1e-9));
        CHECK_THAT(amperes(r, "Q1.e"), WithinRel(-ic - ib, 1e-9));
        CHECK_THAT(amperes(r, "V2"), WithinRel(-ic, 1e-9));
    }
}

TEST_CASE("an amplifier bias point agrees with the equations") {
    const auto r = solve_dc("V1 vcc 0 12\nR1 vcc b 47k\nR2 b 0 10k\nR3 vcc c 4.7k\nR4 e 0 1k\nQ1 c b e QX\n" + models);
    REQUIRE(r.status == Status::Solved);
    const double vb = volts(r, "b"), ve = volts(r, "e"), vc = volts(r, "c");
    const double f = 1e-14 * std::expm1((vb - ve) / Vt);
    CHECK_THAT((12.0 - vc) / 4.7e3, WithinRel(f, 1e-7));
    CHECK_THAT((12.0 - vb) / 47e3 - vb / 10e3, WithinRel(f / 100.0, 1e-5));
    CHECK_THAT(ve / 1e3, WithinRel(f * 1.01, 1e-7));
}

TEST_CASE("limiting the junction voltages is what makes a steep circuit converge") {
    const auto circuit = parse_netlist("V1 in 0 100\nR1 in d 0.1\nD1 d 0 DX\n" + models).circuit;
    DcSettings settings;
    settings.newton.help = false;
    const auto with = solve_dc(circuit, settings);
    REQUIRE(with.status == Status::Solved);
    CHECK(with.iterations < 20);
    settings.newton.limit_junctions = false;
    const auto without = solve_dc(circuit, settings);
    CHECK(without.status == Status::Failed);
    CHECK(without.voltages.empty());
}

TEST_CASE("a result that has not converged is refused, never returned") {
    const auto circuit = parse_netlist("V1 in 0 5\nR1 in d 1k\nD1 d 0 DX\n" + models).circuit;
    DcSettings settings;
    settings.newton.max_iterations = 1;
    const auto r = solve_dc(circuit, settings);
    CHECK(r.status == Status::Failed);
    CHECK(has(r.diagnostics, Code::NoConvergence));
    CHECK(r.voltages.empty());
    CHECK(r.currents.empty());
}

TEST_CASE("each kind of help reaches the same answer as plain Newton") {
    const auto circuit = parse_netlist("V1 vcc 0 9\nV2 in 0 3\nR1 in b 1meg\nR2 e 0 100\nQ1 vcc b m QX\nQ2 vcc m e QX\n" + models).circuit;
    const auto plain = solve_dc(circuit);
    REQUIRE(plain.status == Status::Solved);
    for (Help help : {Help::GminStepping, Help::SourceStepping, Help::Settling}) {
        DcSettings settings;
        settings.newton.only = help;
        const auto r = solve_dc(circuit, settings);
        REQUIRE(r.status == Status::Solved);
        CHECK(r.help == help);
        for (std::size_t n = 0; n < r.voltages.size(); ++n)
            CHECK_THAT(r.voltages[n].volts, WithinRel(plain.voltages[n].volts, 1e-8));
    }
}

TEST_CASE("a latch has several solutions; the one found lasts and satisfies the equations") {
    const auto r = solve_dc("V1 vcc 0 5\nR1 vcc c1 1k\nR2 vcc c2 1k\nR3 c1 b2 10k\nR4 c2 b1 10k\n"
                            "Q1 c1 b1 0 QX\nQ2 c2 b2 0 QX\n" + models);
    REQUIRE(r.status == Status::Warning);
    CHECK(has(r.diagnostics, Code::SeveralStates));
    const double b1 = volts(r, "b1"), c1 = volts(r, "c1");
    // Not the one half way, which no real latch stays in.
    CHECK(std::abs(c1 - volts(r, "c2")) > 4.0);
    const double f = 1e-14 * std::expm1(b1 / Vt), b = 1e-14 * std::expm1((b1 - c1) / Vt);
    CHECK_THAT(amperes(r, "Q1.c"), WithinRel(f - 2.0 * b - gmin * (b1 - c1), 1e-7));
}

TEST_CASE("a diode straight across a source gets a warning") {
    const auto r = solve_dc("V1 a 0 5\nD1 a 0 DX\n" + models);
    REQUIRE(r.status == Status::Warning);
    REQUIRE(has(r.diagnostics, Code::Unrealistic));
    CHECK(r.diagnostics[0].parts == std::vector<std::string>{"D1"});
}

TEST_CASE("diodes and transistors connect their nodes to ground") {
    CHECK(solve_dc("V1 a 0 5\nD1 a b DX\n" + models).status == Status::Solved);
    const auto r = solve_dc("V1 a 0 5\nR1 a 0 1k\nQ1 x y z QX\n" + models);
    CHECK(r.status == Status::Failed);
    REQUIRE(has(r.diagnostics, Code::FloatingNode));
    CHECK(r.diagnostics[0].nodes.size() == 3);
}

TEST_CASE("model lines: every mistake is reported clearly") {
    const auto codes = [](const std::string& text) {
        std::vector<Code> out;
        for (const auto& d : parse_netlist(text).errors) out.push_back(d.code);
        return out;
    };
    using Codes = std::vector<Code>;
    CHECK(codes("D1 a 0 DX\n.model DX D(IS=1f, N = 1.5)\n") == Codes{});
    CHECK(codes(".MODEL dx d is=1f\nD1 a 0 DX\n") == Codes{});
    CHECK(codes("D1 a 0 DX\n") == Codes{Code::UnknownModel});
    CHECK(codes("D1 a 0 QX\n" + models) == Codes{Code::UnknownModel});
    CHECK(codes("Q1 a b 0 DX\n" + models) == Codes{Code::UnknownModel});
    CHECK(codes("D1 a 0 DX\n.model DX D(EG=1)\n") == Codes{Code::Unsupported});
    CHECK(codes("Q1 a b 0 P\n.model P NJF(BETA=10)\n") == Codes{Code::Unsupported});
    CHECK(codes("D1 a 0 DX\n.model DX D(IS=0)\n") == Codes{Code::InvalidValue});
    CHECK(codes("D1 a 0 DX\n.model DX D(IS=abc)\n") == Codes{Code::InvalidValue});
    CHECK(codes("D1 a 0 DX\n.model DX D(IS)\n") == Codes{Code::Syntax});
    CHECK(codes("D1 a 0 DX\n.model DX D(IS=1f\n") == Codes{Code::Syntax});
    CHECK(codes("D1 a 0 DX\n.model DX D\n.model dx D\n") == Codes{Code::DuplicateName});
    CHECK(codes("D1 a 0\n") == Codes{Code::Syntax});
    CHECK(codes("Q1 a b QX\n" + models) == Codes{Code::Syntax});
}

TEST_CASE("errors stay in the order of the lines they are on") {
    const auto parsed = parse_netlist("D1 a 0 NOPE\nR1 a 0 zero\n");
    REQUIRE(parsed.errors.size() == 2);
    CHECK(parsed.errors[0].line == 1);
    CHECK(parsed.errors[1].line == 2);
}

TEST_CASE("a rectifier follows the diode equation at every time") {
    const auto circuit = parse_netlist("V1 in 0 SIN(0 10 50)\nD1 in out DX\nR1 out 0 1k\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 0.04;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Solved);
    const auto &in = wave(r, "in"), &out = wave(r, "out");
    double worst = 0.0;
    for (std::size_t t = 0; t < r.times.size(); ++t) {
        const double v = bisect([&](double x) { return x / 1e3 - diode(in[t] - x); }, -11.0, 11.0);
        worst = std::max(worst, std::abs(out[t] - v));
    }
    CHECK(worst < 1e-8);
    // Between points too, or the plot would have cut-off corners.
    double gap = 0.0;
    for (std::size_t t = 1; t < r.times.size(); ++t) {
        const double middle = (r.times[t] + r.times[t - 1]) / 2.0;
        const double source = 10.0 * std::sin(2.0 * M_PI * 50.0 * middle);
        const double v = bisect([&](double x) { return x / 1e3 - diode(source - x); }, -11.0, 11.0);
        gap = std::max(gap, std::abs((out[t] + out[t - 1]) / 2.0 - v));
    }
    CHECK(gap < 0.03);
}

TEST_CASE("a capacitor discharges through a diode as the formula says") {
    // Without leakage: exp(-v/Vt) grows steadily, by IS / (C Vt) per second.
    const auto circuit = parse_netlist("C1 a 0 1u IC=0.6\nD1 a 0 DX\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 1e-3;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Solved);
    const auto& v = wave(r, "a");
    for (std::size_t t = 0; t < r.times.size(); ++t) {
        const double exact = -Vt * std::log(std::exp(-0.6 / Vt) + 1e-14 * r.times[t] / (1e-6 * Vt));
        CHECK_THAT(v[t], WithinAbs(exact, 1e-4));
    }
}

TEST_CASE("starting from the bias point, a quiet amplifier stays there") {
    const auto circuit = parse_netlist("V1 vcc 0 12\nR1 vcc b 47k\nR2 b 0 10k\nR3 vcc c 4.7k\nR4 e 0 1k\nC1 e 0 100u\n"
                                       "Q1 c b e QX\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 0.01;
    settings.start = Start::SteadyState;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Solved);
    const auto& c = wave(r, "c");
    for (double v : c) CHECK_THAT(v, WithinAbs(c.front(), 1e-7));
    CHECK(r.parts == std::vector<std::string>{"V1", "R1", "R2", "R3", "R4", "C1", "Q1.c", "Q1.b", "Q1.e"});
}

TEST_CASE("a suggested stop time exists for circuits with diodes and transistors") {
    const auto rectifier = parse_netlist("V1 in 0 SIN(0 10 50)\nD1 in out DX\nR1 out 0 1k\nC1 out 0 47u\n" + models).circuit;
    const double t = suggest_stop_time(rectifier);
    CHECK(t >= 0.05);
    CHECK(t <= 1.0);
}

TEST_CASE("a multivibrator flips back and forth by itself") {
    // Each half period, the base of the transistor that is off climbs towards
    // Vcc through 47k, from about Vbe - (Vcc - Vsat). The flip comes as soon as
    // that transistor conducts enough for a loop gain of one: near 0.56 V, well
    // before its full 0.7 V.
    const auto circuit = parse_netlist("V1 vcc 0 5\nR1 vcc c1 1k\nR2 vcc b2 47k\nR3 vcc b1 47k\nR4 vcc c2 1k\n"
                                       "C1 c1 b2 100n\nC2 c2 b1 100n IC=1\nQ1 c1 b1 0 QX\nQ2 c2 b2 0 QX\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 0.06;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Solved);
    CHECK(r.jumps >= 10);
    const auto& c1 = wave(r, "c1");
    std::vector<double> falls;
    for (std::size_t t = 1; t < c1.size(); ++t)
        if (c1[t - 1] > 2.5 && c1[t] <= 2.5) falls.push_back(r.times[t]);
    REQUIRE(falls.size() > 4);
    const double period = falls[4] - falls[3];
    const double on = 0.7, sat = 0.03, tip = 0.56;
    const double expected = 2.0 * 47e3 * 100e-9 * std::log((5.0 - on + 5.0 - sat) / (5.0 - tip));
    CHECK_THAT(period, WithinRel(expected, 0.05));

    // Capacitor voltages must be continuous through every flip.
    const auto &b2 = wave(r, "b2"), &t = r.times;
    for (std::size_t i = 1; i < t.size(); ++i)
        if (t[i] - t[i - 1] < 1e-9) CHECK(std::abs((c1[i] - b2[i]) - (c1[i - 1] - b2[i - 1])) < 1e-3);
}

TEST_CASE("a charged capacitor straight across a diode empties at once, with a warning") {
    const auto circuit = parse_netlist("C1 a 0 1u IC=5\nD1 a 0 DX\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 1e-3;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Warning);
    REQUIRE(has(r.diagnostics, Code::Unrealistic));
    CHECK(r.diagnostics[0].parts == std::vector<std::string>{"C1"});
    // How it starts is soon forgotten: v = Vt ln(C Vt / (IS t)).
    const auto& v = wave(r, "a");
    for (std::size_t t = 0; t < r.times.size(); ++t)
        if (r.times[t] > 1e-6) CHECK_THAT(v[t], WithinAbs(Vt * std::log(1e-6 * Vt / (1e-14 * r.times[t])), 2e-3));
}

TEST_CASE("cutting off a coil with no path for its current gives a warning") {
    const auto circuit = parse_netlist("V1 vcc 0 12\nV2 in 0 PULSE(0 5 100u 1u 1u 2m 4m)\nR1 in b 1k\nR2 vcc a 100\n"
                                       "L1 a c 50m\nQ1 c b 0 QX\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 4e-3;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status == Status::Warning);
    CHECK(has(r.diagnostics, Code::Unrealistic));
    CHECK(r.diagnostics[0].parts == std::vector<std::string>{"Q1"});
}

TEST_CASE("no convergence names the part that nothing protects") {
    const auto r = solve_dc("V1 a 0 40\nR1 a 0 1k\nQ1 c a 0 QX\nR2 a c 1k\n" + models);  // exp(1547) has no value
    CHECK(r.status == Status::Failed);
    REQUIRE(has(r.diagnostics, Code::NoConvergence));
    CHECK(r.diagnostics[0].parts == std::vector<std::string>{"Q1"});
}

TEST_CASE("a load held only by one blocking diode still has a solution") {
    // A bridge rectifier whose load is not wired to ground. All that fixes its
    // voltage is a picosiemens or so, next to a large capacitor.
    const auto circuit = parse_netlist("V1 a b SIN(0 10 50)\nD1 a p DX\nD2 b p DX\nD3 m a DX\nD4 0 b DX\nR1 p m 1k\nC1 p m 47u\n" + models).circuit;
    TransientSettings settings;
    settings.stop = 0.1;
    const auto r = solve_transient(circuit, settings);
    REQUIRE(r.status != Status::Failed);
    // No current can return through ground, so the load sees only the half
    // waves that D2 and D3 pass: a peak of 10 V less two junctions.
    const auto &p = wave(r, "p"), &m = wave(r, "m");
    double most = 0.0;
    for (std::size_t t = 0; t < p.size(); ++t) most = std::max(most, p[t] - m[t]);
    CHECK_THAT(most, WithinAbs(8.5, 0.2));
}
