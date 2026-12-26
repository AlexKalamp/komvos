#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <numbers>

#include "komvos/explain.hpp"
#include "komvos/sweep.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

Circuit read(const std::string& text) {
    auto parsed = parse_netlist(text);
    REQUIRE(parsed.ok());
    return parsed.circuit;
}

std::size_t index(const Equations& e, const std::string& name, bool voltage) {
    const auto it = std::find_if(e.unknowns.begin(), e.unknowns.end(), [&](const auto& u) { return u.name == name && u.voltage == voltage; });
    REQUIRE(it != e.unknowns.end());
    return static_cast<std::size_t>(it - e.unknowns.begin());
}

// Everything the parts add must give equations that the solution satisfies.
void check_consistent(const Equations& e, double tolerance = 1e-9) {
    REQUIRE(e.status != Status::Failed);
    REQUIRE(e.solution.size() == e.unknowns.size());
    std::vector<Complex> left(e.unknowns.size()), right(e.unknowns.size());
    std::vector<double> size(e.unknowns.size(), 0.0);
    for (const auto& entry : e.entries) {
        REQUIRE(entry.row < e.unknowns.size());
        REQUIRE(entry.column <= e.unknowns.size());
        const bool known = entry.column == e.unknowns.size();
        const Complex term = known ? entry.value : entry.value * e.solution[entry.column];
        (known ? right : left)[entry.row] += term;
        size[entry.row] += std::abs(term);
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        INFO("equation of " << e.unknowns[i].name);
        CHECK(std::abs(left[i] - right[i]) <= tolerance * size[i] + 1e-18);
    }
}

}  // namespace

TEST_CASE("a divider, taken apart") {
    const auto e = explain_dc(read("V1 in 0 10\nR1 in out 1k\nR2 out 0 3k\n"));
    check_consistent(e);
    REQUIRE(e.unknowns.size() == 3);
    const auto out = index(e, "out", true), in = index(e, "in", true), source = index(e, "V1", false);
    std::vector<std::pair<std::string, double>> diagonal;
    for (const auto& entry : e.entries)
        if (entry.row == out && entry.column == out) diagonal.emplace_back(entry.part, entry.value.real());
    REQUIRE(diagonal.size() == 2);
    CHECK(diagonal[0] == std::pair<std::string, double>{"R1", 1.0 / 1e3});
    CHECK(diagonal[1] == std::pair<std::string, double>{"R2", 1.0 / 3e3});
    CHECK_THAT(e.solution[out].real(), WithinRel(7.5, 1e-12));
    CHECK_THAT(e.solution[in].real(), WithinRel(10.0, 1e-12));
    CHECK_THAT(e.solution[source].real(), WithinRel(-2.5e-3, 1e-12));
    CHECK(e.iterations.empty());
}

TEST_CASE("every kind of part gives consistent equations") {
    const std::string netlist =
        "V1 vcc 0 12\nV2 in 0 SIN(0 10m 1k) AC 1\nI1 0 b 1u\nR1 vcc b 47k\nR2 b 0 10k\nR3 vcc c 4.7k\nR4 e x 1k\nL1 x 0 1m\n"
        "C1 in b 10u\nC2 e 0 100u\nD1 b c DX\nQ1 c b e QX\n.model DX D(IS=10f)\n.model QX NPN(IS=10f BF=100 BR=1)\n";
    const Circuit circuit = read(netlist);
    check_consistent(explain_dc(circuit), 1e-6);
    check_consistent(explain_ac(circuit, 1234.0), 1e-9);
    TransientSettings settings;
    settings.stop = 1e-3;
    for (double t : {0.0, 1e-5, 4e-4, 1e-3}) check_consistent(explain_transient(circuit, settings, t), 1e-6);
}

TEST_CASE("Newton's rounds are recorded, and end on the answer") {
    const Circuit circuit = read("V1 in 0 5\nR1 in d 1k\nD1 d 0 DX\n.model DX D(IS=10f)\n");
    const auto e = explain_dc(circuit);
    const auto r = solve_dc(circuit);
    REQUIRE(static_cast<int>(e.iterations.size()) == r.iterations);
    CHECK(std::isinf(e.iterations.front().change));
    CHECK(e.iterations.back().change < 1e-5);
    CHECK(e.iterations.back().current_error < 1e-9);
    CHECK(e.iterations.front().current_error > e.iterations.back().current_error);
    for (const auto& i : e.iterations) CHECK(i.help == Help::None);
    REQUIRE(e.iterations.back().volts.size() == 2);
    CHECK(e.iterations.back().volts[1] == r.voltages[1].volts);
}

TEST_CASE("a transient step shows the capacitor as a resistor and a source") {
    TransientSettings settings;
    settings.stop = 1e-3;
    const Circuit circuit = read("V1 in 0 5\nR1 in out 1k\nC1 out 0 1u\n");
    const auto e = explain_transient(circuit, settings, 5e-4);
    check_consistent(e);
    CHECK(e.time >= 5e-4);
    CHECK(e.time - e.step < 5e-4);
    CHECK(e.method == Method::Trapezoidal);
    const auto out = index(e, "out", true);
    bool found = false;
    for (const auto& entry : e.entries)
        if (entry.part == "C1" && entry.row == out && entry.column == out) {
            found = true;
            CHECK_THAT(entry.value.real(), WithinRel(2.0 * 1e-6 / e.step, 1e-9));
        }
    CHECK(found);
    // It is a step of the very same run.
    const auto run = solve_transient(circuit, settings);
    const auto at = std::find(run.times.begin(), run.times.end(), e.time);
    REQUIRE(at != run.times.end());
    CHECK(run.voltages[1][static_cast<std::size_t>(at - run.times.begin())] == e.solution[out].real());
}

TEST_CASE("AC equations hold imaginary numbers") {
    const auto e = explain_ac(read("V1 in 0 AC 1\nR1 in out 1k\nC1 out 0 100n\n"), 1e3);
    check_consistent(e, 1e-12);
    const auto out = index(e, "out", true);
    for (const auto& entry : e.entries)
        if (entry.part == "C1") {
            CHECK(entry.row == out);
            CHECK(entry.value.real() == 0.0);
            CHECK_THAT(entry.value.imag(), WithinRel(2.0 * std::numbers::pi * 1e3 * 1e-7, 1e-12));
        }
}

TEST_CASE("equations that cannot be solved give the reason only") {
    for (const auto& e : {explain_dc(read("V1 a 0 1\nV2 a 0 2\n")), explain_ac(read("V1 a 0 1\nR1 a 0 1\n"), 1e3)}) {
        CHECK(e.status == Status::Failed);
        CHECK(e.entries.empty());
        CHECK(e.solution.empty());
        CHECK_FALSE(e.diagnostics.empty());
    }
}

TEST_CASE("one point of a sweep is explained in the state that the sweep is in") {
    // At 0 V a Schmitt trigger can be in either state. Which one depends on where the input came from.
    const std::string circuit = "V1 in 0 0\nR1 p 0 10k\nR2 p out 10k\nX1 p in out U\n.model U OPAMP(GAIN=1meg LOW=-15 HIGH=15)\n";
    for (const auto& [line, expected] : {std::pair{".dc V1 -10 10 0.5\n", 15.0}, {".dc V1 10 -10 -0.5\n", -15.0}}) {
        const auto parsed = parse_netlist(circuit + line);
        const Equations e = explain_dc_sweep(parsed.circuit, *parsed.dc, 0.1);  // nearest to 0
        REQUIRE(e.status == Status::Solved);
        for (std::size_t i = 0; i < e.unknowns.size(); ++i) {
            if (e.unknowns[i].name == "in") CHECK(e.solution[i].real() == 0.0);
            if (e.unknowns[i].name == "out") CHECK_THAT(e.solution[i].real(), Catch::Matchers::WithinRel(expected, 1e-6));
        }
    }
}
