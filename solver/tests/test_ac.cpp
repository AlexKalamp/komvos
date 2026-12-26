#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <numbers>
#include <random>

#include "komvos/ac.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

AcResult run(const std::string& netlist, double curve_tolerance = 0.0) {
    const auto parsed = parse_netlist(netlist);
    REQUIRE(parsed.ok());
    auto settings = ac_settings(parsed);
    REQUIRE(settings);
    settings->curve_tolerance = curve_tolerance;
    return solve_ac(parsed.circuit, *settings);
}

const std::vector<Complex>& find(const std::vector<std::string>& names, const std::vector<std::vector<Complex>>& all, const std::string& name) {
    const auto it = std::find(names.begin(), names.end(), name);
    REQUIRE(it != names.end());
    return all[static_cast<std::size_t>(it - names.begin())];
}
const std::vector<Complex>& volts(const AcResult& r, const std::string& node) { return find(r.nodes, r.voltages, node); }
const std::vector<Complex>& amperes(const AcResult& r, const std::string& part) { return find(r.parts, r.currents, part); }

void check_same(Complex got, Complex want, double relative = 1e-12) {
    INFO("got " << got.real() << " + " << got.imag() << "i, want " << want.real() << " + " << want.imag() << "i");
    CHECK(std::abs(got - want) <= relative * std::abs(want));
}

Code only_error(const AcResult& r) {
    CHECK(r.status == Status::Failed);
    CHECK(r.frequencies.empty());
    REQUIRE(r.diagnostics.size() == 1);
    return r.diagnostics[0].code;
}

}  // namespace

TEST_CASE("complex LU solves what a real one cannot express") {
    // A dense random system with a known answer.
    std::mt19937 random(7);
    std::uniform_real_distribution<double> any(-1.0, 1.0);
    constexpr std::size_t n = 12;
    ComplexMatrix a(n);
    std::vector<Complex> x(n), b(n), bt(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = {any(random), any(random)};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) a(i, j) = {any(random), any(random)};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            b[i] += a(i, j) * x[j];
            bt[i] += a(j, i) * x[j];
        }
    const auto lu = ComplexLu::factor(a);
    REQUIRE(lu);
    const auto y = lu->solve(b), z = lu->solve_transposed(bt);
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(std::abs(y[i] - x[i]) < 1e-13);
        CHECK(std::abs(z[i] - x[i]) < 1e-13);
    }
    // The error bound against the true value from the full inverse.
    double exact = 0.0;
    std::vector<double> row(n, 0.0);
    for (std::size_t j = 0; j < n; ++j) {
        std::vector<Complex> unit(n);
        unit[j] = 1.0;
        const auto column = lu->solve(unit);
        for (std::size_t i = 0; i < n; ++i) row[i] += std::abs(column[i]);
    }
    for (double v : row) exact = std::max(exact, v);
    const double bound = lu->error_bound(std::vector<double>(n, 1.0), std::vector<double>(n, 1.0));
    CHECK(bound <= exact * (1 + 1e-12));
    CHECK(bound > exact / 3.0);
}

TEST_CASE("RC low-pass: amplitude, phase and every current") {
    const auto r = run("V1 in 0 AC 1\nR1 in out 1k\nC1 out 0 100n\n.ac dec 10 1 1meg\n");
    REQUIRE(r.status == Status::Solved);
    REQUIRE(r.frequencies.size() == 61);
    for (std::size_t k = 0; k < r.frequencies.size(); ++k) {
        CHECK_THAT(r.frequencies[k], WithinRel(std::pow(10.0, static_cast<double>(k) / 10.0), 1e-12));
        const Complex s(0.0, 2.0 * std::numbers::pi * r.frequencies[k]);
        const Complex out = 1.0 / (1.0 + s * 1e-4), i = s * 1e-7 * out;
        check_same(volts(r, "out")[k], out);
        check_same(amperes(r, "C1")[k], i);
        check_same(amperes(r, "R1")[k], i, 1e-9);  // a small difference of two voltages at low frequency
        check_same(amperes(r, "V1")[k], -i, 1e-9);
    }
    // At 1 Hz the current is so small that rounding in the voltages shows a little.
    CHECK(r.estimated_error < 1e-10);
    CHECK(r.kcl_error < 1e-15);
}

TEST_CASE("a coil leads and a capacitor lags by 90 degrees") {
    const auto r = run("I1 0 a AC 2\nL1 a 0 1m\nR1 a 0 1g\nI2 0 b AC 2\nC1 b 0 1u\n.ac lin 1 1k 1k\n");
    REQUIRE(r.status == Status::Solved);
    const double w = 2.0 * std::numbers::pi * 1e3;
    check_same(volts(r, "a")[0], Complex(0.0, 2.0 * w * 1e-3), 1e-6);
    check_same(volts(r, "b")[0], Complex(0.0, -2.0 / (w * 1e-6)));
    check_same(amperes(r, "I1")[0], 2.0);
}

TEST_CASE("sources add up with their phase, and those without AC are silent") {
    const auto r = run("V1 a 0 5 AC 3\nV2 b 0 SIN(1 2 50) AC 4 90\nV3 c 0 9\nR1 a o 1k\nR2 b o 1k\nR3 c o 1k\nR4 o 0 1k\n.ac lin 1 1k 1k\n");
    REQUIRE(r.status == Status::Solved);
    check_same(volts(r, "o")[0], Complex(3.0, 4.0) / 4.0);
    CHECK(std::abs(volts(r, "c")[0]) == 0.0);
}

TEST_CASE("sweeps by decade, octave and equal steps") {
    const auto count = [](const std::string& sweep) { return run("V1 a 0 AC 1\nR1 a 0 1\n.ac " + sweep + "\n").frequencies; };
    CHECK(count("dec 1 1 1k") == std::vector<double>{1, 10, 100, 1000});
    CHECK(count("oct 1 1 9") == std::vector<double>{1, 2, 4, 8});
    CHECK(count("lin 5 10 50") == std::vector<double>{10, 20, 30, 40, 50});
    CHECK(count("LIN 1 10 50") == std::vector<double>{10});
}

TEST_CASE("a diode acts as the slope of its curve") {
    const auto r = run("V1 in 0 5 AC 1\nR1 in d 4.3k\nD1 d 0 DX\n.model DX D(IS=10f N=1)\n.ac lin 1 1k 1k\n");
    REQUIRE(r.status == Status::Solved);
    const auto dc = solve_dc(parse_netlist("V1 in 0 5\nR1 in d 4.3k\nD1 d 0 DX\n.model DX D(IS=10f N=1)\n").circuit);
    const double slope = (dc.currents[2].amperes + 1e-14) / (1.380649e-23 * 300.15 / 1.602176634e-19);
    check_same(volts(r, "d")[0], 1.0 / (1.0 + 4300.0 * slope), 1e-9);
}

TEST_CASE("AC works without a DC path, and at resonance") {
    const auto r = run("V1 in 0 AC 1\nC1 in out 1n\nC2 out 0 3n\n.ac dec 1 1 1g\n");
    REQUIRE(r.status == Status::Solved);
    for (Complex v : volts(r, "out")) check_same(v, 0.25);
}

TEST_CASE("extra frequencies follow a sharp peak") {
    // Quality factor 1000. Ten points per decade alone miss the top by far.
    const std::string netlist = "V1 in 0 AC 1\nR1 in a 1\nL1 a out 10m\nC1 out 0 10n\n.ac dec 10 100 10meg\n";
    const auto highest = [](const AcResult& r) {
        double most = 0.0;
        for (Complex v : volts(r, "out")) most = std::max(most, std::abs(v));
        return most;
    };
    CHECK(highest(run(netlist)) < 200.0);
    const auto fine = run(netlist, 2e-3);
    REQUIRE(fine.status == Status::Solved);
    CHECK(std::is_sorted(fine.frequencies.begin(), fine.frequencies.end()));
    CHECK(fine.frequencies.front() == 100.0);
    CHECK_THAT(fine.frequencies.back(), WithinRel(1e7, 1e-12));
    CHECK_THAT(highest(fine), WithinRel(1000.0, 3e-3));
    CHECK(fine.frequencies.size() < 1500);
    // Straight lines between the points stay close to the exact curve.
    const auto& out = volts(fine, "out");
    for (std::size_t k = 1; k < out.size(); ++k) {
        const double f = std::sqrt(fine.frequencies[k - 1] * fine.frequencies[k]);
        const Complex s(0.0, 2.0 * std::numbers::pi * f);
        const double exact = std::abs(1.0 / (1.0 + s * 1e-8 + s * s * 1e-10));
        const double line = std::sqrt(std::abs(out[k - 1]) * std::abs(out[k]));
        CHECK_THAT(line, WithinRel(exact, 1e-2));
    }
}

TEST_CASE("an exact null does not need endless frequencies") {
    const auto r = run("V1 in 0 AC 1\nR1 in a 10k\nR2 a out 10k\nC3 a 0 20n\nC1 in b 10n\nC2 b out 10n\nR3 b 0 5k\n.ac dec 20 10 1meg\n", 2e-3);
    REQUIRE(r.status == Status::Solved);
    CHECK(r.frequencies.size() < 2000);
    double least = 1.0;
    for (Complex v : volts(r, "out")) least = std::min(least, std::abs(v));
    CHECK(least < 1e-4);
}

TEST_CASE("a large capacitor at high frequency keeps its small voltage") {
    // Its two ends differ by 1e-10 of their voltage, so V(a) - V(b) has lost ten
    // digits. The current must not be worked out from that difference.
    const auto r = run("V1 in 0 AC 1\nR1 in a 1\nC1 a b 1\nR2 b 0 1\n.ac lin 1 1g 1g\n");
    REQUIRE(r.status == Status::Solved);
    const Complex current = 1.0 / Complex(2.0, -1.0 / (2.0 * std::numbers::pi * 1e9));
    check_same(amperes(r, "C1")[0], current);
    check_same(amperes(r, "R1")[0], current, 1e-11);
    CHECK(r.estimated_error < 1e-9);
}

TEST_CASE("a huge current does not spoil a small one beside it") {
    // L1 is nearly a short circuit and carries 160 gigaamperes.
    const auto r = run("V1 in 0 AC 1\nL1 in 0 1p\nR1 in a 1meg\nL2 a 0 1u\n.ac lin 1 1 1\n");
    REQUIRE(r.status != Status::Failed);
    const double w = 2.0 * std::numbers::pi;
    check_same(amperes(r, "L1")[0], Complex(0.0, -1.0 / (w * 1e-12)));
    check_same(amperes(r, "L2")[0], 1.0 / Complex(1e6, w * 1e-6));
    check_same(volts(r, "a")[0], Complex(0.0, w * 1e-6) / Complex(1e6, w * 1e-6));
}

TEST_CASE("AC problems are explained") {
    const auto solve = [](const std::string& netlist) {
        const auto parsed = parse_netlist(netlist);
        REQUIRE(parsed.ok());
        return solve_ac(parsed.circuit, *ac_settings(parsed));
    };
    const auto silent = solve("V1 a 0 5\nI1 0 a 1\nR1 a 0 1\n.ac dec 10 1 1k\n");
    CHECK(only_error(silent) == Code::NoAcSource);
    CHECK(silent.diagnostics[0].parts == std::vector<std::string>{"V1", "I1"});
    CHECK(only_error(solve("V1 a 0 AC 1\nV2 a 0 5\nR1 a 0 1\n.ac dec 10 1 1k\n")) == Code::VoltageSourceLoop);
    CHECK(only_error(solve("V1 a 0 AC 1\nR1 a 0 1\n.ac dec 1meg 1 1g\n")) == Code::TooManySteps);
    // The bias point cannot be found, so there is nothing to linearise.
    const auto stuck = solve("V1 a 0 40 AC 1\nQ1 a a 0 QX\n.model QX NPN()\n.ac dec 10 1 1k\n");
    CHECK(stuck.status == Status::Failed);
    CHECK(stuck.frequencies.empty());
    AcSettings settings;
    settings.sweep = {AcCommand::Spacing::Decade, 10, 0.0, 1e3};
    CHECK(only_error(solve_ac(parse_netlist("V1 a 0 AC 1\nR1 a 0 1\n").circuit, settings)) == Code::InvalidFrequency);
}

TEST_CASE("a lossless circuit at its own resonance has no finite answer") {
    // 1 / (2 pi sqrt(L C)) in the middle of the sweep, as exactly as doubles allow.
    const double f = 1.0 / (2.0 * std::numbers::pi * std::sqrt(1e-3 * 1e-6));
    AcSettings settings;
    settings.sweep = {AcCommand::Spacing::Linear, 1, f, f};
    const auto r = solve_ac(parse_netlist("V1 a 0 AC 1\nL1 a b 1m\nC1 b 0 1u\n").circuit, settings);
    REQUIRE(r.status == Status::Failed);
    CHECK((r.diagnostics[0].code == Code::Inaccurate || r.diagnostics[0].code == Code::SingularMatrix));
}

TEST_CASE("AC on netlist lines") {
    const auto ac = [](const std::string& text) { return parse_netlist("V1 a 0 " + text + "\n"); };
    const auto phase = ac("DC 5 AC 2 -45");
    REQUIRE(phase.ok());
    CHECK(phase.circuit.parts[0].ac_amplitude == 2.0);
    CHECK(phase.circuit.parts[0].ac_phase == -45.0);
    CHECK(value_at(phase.circuit.parts[0].waveform, 0.0) == 5.0);
    CHECK(value_at(ac("ac 1").circuit.parts[0].waveform, 0.0) == 0.0);
    CHECK(ac("SIN(1 2 3) AC 10m").circuit.parts[0].ac_amplitude == 10e-3);
    CHECK(ac("5").circuit.parts[0].ac_amplitude == 0.0);
    for (const std::string bad : {"AC", "5 AC", "AC 1 2 3", "AC x", "AC 1 x", "AC -1", "AC 1 AC 2", "5 6 AC 1"}) {
        INFO(bad);
        CHECK_FALSE(ac(bad).ok());
    }
    for (const std::string bad : {".ac", ".ac dec 10 1", ".ac log 10 1 10", ".ac dec 0 1 10", ".ac dec 1.5 1 10", ".ac dec 10 0 10", ".ac dec 10 10 1",
                                  ".ac dec 10 1 10 1", ".ac dec 10 1 10\n.tran 1 2"}) {
        INFO(bad);
        CHECK_FALSE(parse_netlist("V1 a 0 5\n" + bad + "\n").ok());
    }
}

TEST_CASE("AC where no current flows") {
    std::mt19937_64 random(1);
    std::uniform_real_distribution<double> decade(1.0, 5.0), level(0.1, 20.0);
    const auto ohms = [&] { return std::to_string(std::pow(10.0, decade(random))); };
    for (int i = 0; i < 200; ++i) {
        const std::string v = std::to_string(level(random));
        const std::string netlist = "V1 a 0 AC " + v + "\nR1 a b " + ohms() + "\nR2 b c " + ohms() + "\nC1 b d 1u\n.ac dec 3 1 1meg\n";
        CAPTURE(netlist);
        const auto r = run(netlist);
        // A capacitor that conducts many thousand times better than the resistor feeding it costs
        // digits, and then a warning is right. A refusal is not.
        REQUIRE(r.status != Status::Failed);
        for (const char* node : {"b", "c", "d"})
            for (const Complex& z : volts(r, node)) CHECK(std::abs(z - std::stod(v)) <= std::max(1e-12, r.estimated_error) * std::stod(v));
        for (const auto& part : r.currents)
            for (const Complex& z : part) CHECK(std::abs(z) <= 1e-6 * std::stod(v) / 1e5);
    }
}
