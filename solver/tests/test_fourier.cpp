// Harmonics and distortion, against the Fourier series in any textbook.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <numbers>
#include <string>

#include "komvos/fourier.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr double pi = std::numbers::pi;

FourierResult solve(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    for (const auto& d : parsed.errors) UNSCOPED_INFO(d.message);
    REQUIRE(parsed.ok());
    REQUIRE(fourier_settings(parsed));
    auto r = solve_fourier(parsed.circuit, *transient_settings(parsed), *fourier_settings(parsed));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    return r;
}
const Spectrum& of(const FourierResult& r, const std::string& node) {
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        if (r.nodes[n] == node) return r.voltages[n];
    FAIL("no node " << node);
    return r.voltages[0];
}
std::string first_error(const std::string& netlist) {
    const auto parsed = parse_netlist(netlist);
    if (!parsed.ok()) return parsed.errors[0].message;
    const auto r = solve_fourier(parsed.circuit, *transient_settings(parsed), *fourier_settings(parsed));
    REQUIRE(r.status == Status::Failed);
    CHECK(r.voltages.empty());
    return r.diagnostics.at(0).message;
}

}  // namespace

TEST_CASE("harmonics of straight lines are exact, whatever the points") {
    // A triangle from 0 to 1 and back in 2 s, seen from 7 s on: 1/2 - 4/pi^2 sum of cos(k pi t) / k^2 over odd k.
    const std::vector<double> times{6.0, 7.0, 7.0001, 8.0, 8.3, 8.99, 9.0, 10.0};
    std::vector<double> values;
    for (double t : times) values.push_back(1.0 - std::abs(std::remainder(t - 1.0, 2.0)));
    for (double from : {6.0, 7.0, 7.4, 8.0}) {
        CAPTURE(from);
        const auto c = harmonics_of(times, values, from, 0.5, 9);
        REQUIRE(c.size() == 10);
        CHECK_THAT(c[0].real(), WithinAbs(0.5, 1e-13));
        for (std::size_t k = 1; k < 10; ++k) {
            const double kk = static_cast<double>(k), expected = k % 2 ? -4.0 / (pi * pi * kk * kk) : 0.0;
            CHECK(std::abs(c[k] - expected) < 1e-13);
        }
    }
}

TEST_CASE("a step between two points costs no accuracy") {
    // A square wave of +-1 with edges of 1e-9 of a period: 4 / (pi k) for odd k.
    std::vector<double> times, values;
    for (int i = 0; i < 4; ++i) {
        times.insert(times.end(), {i * 0.5 + 1e-9 * (i > 0), (i + 1) * 0.5});
        values.insert(values.end(), 2, i % 2 ? -1.0 : 1.0);
    }
    const auto c = harmonics_of(times, values, 0.5, 1.0, 20);
    for (std::size_t k = 1; k <= 20; ++k) CHECK_THAT(std::abs(c[k]), WithinAbs(k % 2 ? 4.0 / (pi * static_cast<double>(k)) : 0.0, 1e-7));
}

TEST_CASE("resistors do not distort, and we do not claim that they do") {
    const auto r = solve("V1 in 0 SIN(1 5 1k)\nR1 in out 1k\nR2 out 0 3k\n.tran 10u 5m\n.four 1k\n");
    REQUIRE(r.status == Status::Solved);
    const auto& s = of(r, "out");
    CHECK_THAT(r.from, WithinAbs(4e-3, 1e-12));
    CHECK_THAT(s.harmonics[0].real(), WithinRel(0.75, 1e-6));
    CHECK_THAT(std::abs(s.harmonics[1]), WithinRel(3.75, 1e-5));
    // A sine lags a cosine by 90 degrees.
    CHECK_THAT(std::arg(s.harmonics[1]), WithinAbs(-pi / 2.0, 1e-5));
    CHECK(s.distortion < 1e-6);
    CHECK(s.change < 1e-6);
}

TEST_CASE("the distortion of well-known waves") {
    double square = 0.0, triangle = 0.0;
    for (int k = 3; k <= 20; k += 2) square += 1.0 / (k * k), triangle += 1.0 / std::pow(k, 4);
    const auto s = solve("V1 in 0 PULSE(-1 1 0 1n 1n 499.999u 1m)\nR1 in 0 1k\n.tran 10u 3m\n.four 1k\n");
    REQUIRE(s.status == Status::Solved);
    CHECK_THAT(of(s, "in").distortion, WithinAbs(std::sqrt(square), 1e-5));
    CHECK_THAT(s.currents[1].distortion, WithinAbs(std::sqrt(square), 1e-5));
    const auto t = solve("V1 in 0 PULSE(-1 1 0 0.5m 0.499999m 1n 1m)\nR1 in 0 1k\n.tran 10u 3m\n.four 1k\n");
    CHECK_THAT(of(t, "in").distortion, WithinAbs(std::sqrt(triangle), 1e-5));
}

TEST_CASE("a filter weakens each harmonic by its own amount") {
    const auto r = solve("V1 in 0 PULSE(-1 1 0 1n 1n 499.999u 1m)\nR1 in out 1k\nC1 out 0 100n\n.tran 10u 5m\n.four 1k\n");
    REQUIRE(r.status == Status::Solved);
    for (std::size_t k = 1; k <= 20; ++k) {
        CAPTURE(k);
        const double kk = static_cast<double>(k), size = k % 2 ? 4.0 / (pi * kk) / std::hypot(1.0, 2.0 * pi * kk * 1e3 * 1e-4) : 0.0;
        CHECK_THAT(std::abs(of(r, "out").harmonics[k]), WithinAbs(size, 2e-5));
        CHECK(of(r, "out").errors[k] < 1e-4);
    }
}

TEST_CASE("the error we admit covers the error we make") {
    // Two known distortions: a MOSFET's square law, and a tanh.
    const auto m = solve("V1 g 0 SIN(3 0.5 1k)\nV2 d 0 12\nM1 d g 0 NM\n.model NM NMOS(VTO=1 KP=2m)\n.tran 10u 5m\n.four 1k\n");
    REQUIRE(m.status == Status::Solved);
    // KP/2 (2 + a sin)^2: the second harmonic is a / 8 of the first.
    const auto drain = [&] {
        for (std::size_t k = 0; k < m.parts.size(); ++k)
            if (m.parts[k] == "M1.d") return m.currents[k];
        FAIL("no M1.d");
        return m.currents[0];
    }();
    CHECK_THAT(drain.distortion, WithinAbs(0.5 / 8.0, 1e-6));
    CHECK(std::abs(drain.distortion - 0.0625) <= drain.distortion_error + 1e-9);

    const auto s = solve("V1 in 0 SIN(0 1 1k)\nX1 in 0 out soft\n.model soft OPAMP(GAIN=2 LOW=-2 HIGH=2)\n.tran 10u 5m\n.four 1k\n");
    double sum = 0.0, first = 0.0;
    for (int k = 1; k <= 20; ++k) {
        double c = 0.0;
        for (int i = 0; i < 4096; ++i) c += 2.0 * std::tanh(std::sin(2.0 * pi * i / 4096.0)) * std::sin(2.0 * pi * k * i / 4096.0) / 2048.0;
        if (k == 1) first = c;
        else sum += c * c;
    }
    const auto& out = of(s, "out");
    CHECK_THAT(out.distortion, WithinAbs(std::sqrt(sum) / first, 1e-6));
    CHECK(std::abs(out.distortion - std::sqrt(sum) / first) <= out.distortion_error);
}

TEST_CASE("steps shrink until a tuned circuit is right") {
    // It magnifies small errors in time: at first the third harmonic was 3e-4 off.
    const auto r = solve("V1 in 0 PULSE(-1 1 0 1u 1u 499u 1m)\nR1 in out 1k\nL1 out 0 2.814m\nC1 out 0 1u\n.tran 5u 40m\n.four 1k\n");
    REQUIRE(r.status == Status::Solved);
    const auto &in = of(r, "in"), &out = of(r, "out");
    const double largest = std::abs(out.harmonics[3]);
    for (std::size_t k = 1; k <= 20; ++k) {
        const Complex s(0.0, 2.0 * pi * 1e3 * static_cast<double>(k)), tank = s * 2.814e-3 / (1.0 + s * s * 2.814e-9);
        const double off = std::abs(out.harmonics[k] - in.harmonics[k] * tank / (1e3 + tank));
        CHECK(off < 1e-4 * largest);
        CHECK(off < out.errors[k] + 1e-6 * largest);
    }
}

TEST_CASE("a wave that has not settled is said to change") {
    // The capacitor takes 10 ms to charge.
    const auto r = solve("V1 in 0 SIN(5 1 1k)\nR1 in out 10k\nC1 out 0 1u IC=0\n.tran 10u 5m uic\n.four 1k\n");
    CHECK(r.status == Status::Warning);
    REQUIRE(!r.diagnostics.empty());
    CHECK(r.diagnostics[0].code == Code::NotSettled);
    CHECK_THAT(r.diagnostics[0].message, ContainsSubstring("longer"));
    CHECK(of(r, "out").change > 0.1);
    CHECK(of(r, "in").change < 1e-6);
    CHECK(of(r, "out").distortion_error > 0.01);
}

TEST_CASE("without a stop time, the run gets as long as the circuit needs") {
    // The same capacitor. After 10 time constants 5e-5 of its charging is left.
    const auto parsed = parse_netlist("V1 in 0 SIN(5 1 1k)\nR1 in out 10k\nC1 out 0 1u\n");
    REQUIRE(parsed.ok());
    TransientSettings transient;
    transient.stop = 0.0;
    transient.start = Start::InitialConditions;
    FourierSettings settings;
    settings.frequency = 1e3;
    const auto r = solve_fourier(parsed.circuit, transient, settings);
    CHECK(r.status == Status::Solved);
    CHECK(r.to > 0.05);
    CHECK(r.to < 2.0);
    CHECK_THAT(of(r, "out").harmonics[0].real(), WithinAbs(5.0, 1e-3));

    // The wrong frequency never settles, and that must end too.
    settings.frequency = 700.0;
    CHECK(solve_fourier(parsed.circuit, transient, settings).status == Status::Warning);
}

TEST_CASE("the wrong frequency is noticed") {
    const auto r = solve("V1 in 0 SIN(0 1 1k)\nR1 in 0 1k\n.tran 10u 5m\n.four 700\n");
    CHECK(r.status == Status::Warning);
    CHECK(r.diagnostics.at(0).code == Code::NotSettled);
}

TEST_CASE("a steady voltage has no distortion to speak of") {
    const auto r = solve("V1 in 0 SIN(0 1 1k)\nV2 vcc 0 5\nR1 in vcc 1k\n.tran 10u 5m\n.four 1k\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(of(r, "vcc").harmonics[0].real(), WithinRel(5.0, 1e-12));
    CHECK(std::isnan(of(r, "vcc").distortion));
}

TEST_CASE("asking for harmonics: mistakes are reported") {
    const std::string circuit = "V1 in 0 SIN(0 1 1k)\nR1 in 0 1k\n";
    CHECK_THAT(first_error(circuit + ".four 1k\n"), ContainsSubstring(".four needs a .tran"));
    CHECK_THAT(first_error(circuit + ".tran 1u 5m\n.four\n"), ContainsSubstring(".four frequency"));
    CHECK_THAT(first_error(circuit + ".tran 1u 5m\n.four -1\n"), ContainsSubstring("greater than zero"));
    CHECK_THAT(first_error(circuit + ".tran 1u 5m\n.four 1k\n.four 2k\n"), ContainsSubstring("one .four"));
    CHECK_THAT(first_error(circuit + ".tran 1u 1.5m\n.four 1k\n"), ContainsSubstring("two periods"));
}
