// Logic chips: gates, flip-flops, the counter and the 555 timer. The expected values are worked out by hand:
// an RC circuit between two voltages, plus the delay of the chip.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/live.hpp"
#include "komvos/sweep.hpp"
#include "komvos/topology.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

double volts(const DcResult& r, const std::string& node) {
    for (const auto& v : r.voltages) if (v.node == node) return v.volts;
    FAIL("no node " + node);
    return 0.0;
}

double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents) if (c.part == part) return c.amperes;
    FAIL("no current " + part);
    return 0.0;
}

template <class Result>
std::string messages(const Result& r) {
    std::string out;
    for (const auto& d : r.diagnostics) out += d.message + "\n";
    return out;
}

TransientResult run(const std::string& netlist) {
    const ParseResult parsed = parse_netlist(netlist);
    REQUIRE(parsed.ok());
    TransientResult r = solve_transient(parsed.circuit, *transient_settings(parsed));
    INFO(messages(r));
    REQUIRE(r.status != Status::Failed);
    return r;
}

const LogicTrace& trace(const std::vector<LogicTrace>& logic, const std::string& part, const std::string& pin) {
    const auto it = std::find_if(logic.begin(), logic.end(), [&](const LogicTrace& t) { return t.part == part && t.pin == pin; });
    REQUIRE(it != logic.end());
    return *it;
}

// What a pin is at a time.
bool level(const TransientResult& r, const std::string& part, const std::string& pin, double time) {
    const LogicTrace& t = trace(r.logic, part, pin);
    const auto changes = std::upper_bound(t.changes.begin(), t.changes.end(), time) - t.changes.begin();
    return t.first != (changes % 2 == 1);
}

double at(const TransientResult& r, const std::string& node, double time) {
    const auto n = static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), node) - r.nodes.begin());
    REQUIRE(n < r.nodes.size());
    const auto i = static_cast<std::size_t>(std::upper_bound(r.times.begin(), r.times.end(), time) - r.times.begin());
    if (i == r.times.size()) return r.voltages[n].back();
    const double share = (time - r.times[i - 1]) / (r.times[i] - r.times[i - 1]);
    return r.voltages[n][i - 1] + share * (r.voltages[n][i] - r.voltages[n][i - 1]);
}

}  // namespace

TEST_CASE("gates follow their truth tables", "[logic]") {
    const struct { const char* type; int table; } gates[] = {  // bit i: the output for inputs b a = i
        {"AND", 0b1000}, {"OR", 0b1110}, {"NAND", 0b0111}, {"NOR", 0b0001}, {"XOR", 0b0110}};
    for (const auto& g : gates)
        for (int i = 0; i < 4; ++i) {
            const auto r = solve_dc("Va a 0 " + std::to_string(i & 1 ? 5 : 0) + "\nVb b 0 " + std::to_string(i & 2 ? 5 : 0) +
                                    "\nU1 a b y G\nR1 y 0 1meg\n.model G " + g.type + "(VDD=5 ROUT=50 TD=10n)\n");
            INFO(g.type << " of " << i << ": " << messages(r));
            REQUIRE(r.status == Status::Solved);
            const bool high = (g.table >> i) & 1;
            CHECK_THAT(volts(r, "y"), WithinAbs(high ? 5.0 * 1e6 / (1e6 + 50.0) : 0.0, 1e-9));
            CHECK(trace(r.logic, "U1", "q").first == high);
            CHECK(trace(r.logic, "U1", "a").first == bool(i & 1));
        }
    for (const char* type : {"NOT", "SCHMITT"})
        for (int i = 0; i < 2; ++i) {
            const auto r = solve_dc("Va a 0 " + std::to_string(5 * i) + "\nU1 a y G\n.model G " + type + "()\n");
            REQUIRE(r.status == Status::Solved);
            CHECK_THAT(volts(r, "y"), WithinAbs(i ? 0.0 : 5.0, 1e-9));
        }
}

TEST_CASE("an output is a voltage behind a resistance", "[logic]") {
    const auto r = solve_dc("Va a 0 0\nU1 a y G\nR1 y 0 100\n.model G NOT(VDD=3 ROUT=50)\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "y"), WithinRel(2.0, 1e-12));
    // Positive into the output, so a chip that feeds a load has a negative current.
    CHECK_THAT(amperes(r, "U1.q"), WithinRel(-0.02, 1e-12));
}

TEST_CASE("an output changes one delay after the input crosses half the supply", "[logic]") {
    // Rises from 1 us to 2 us, falls from 5 us to 7 us. Half way at 1.5 us and 6 us.
    const auto r = run("Va a 0 PULSE(0 5 1u 1u 2u 3u 20u)\nU1 a y G\nR1 y 0 10k\n.model G NOT(TD=100n)\n.tran 1u 10u\n");
    const auto& y = trace(r.logic, "U1", "q");
    CHECK(y.first);
    REQUIRE(y.changes.size() == 2);
    CHECK_THAT(y.changes[0], WithinAbs(1.6e-6, 1e-15));
    CHECK_THAT(y.changes[1], WithinAbs(6.1e-6, 1e-15));
    CHECK_THAT(trace(r.logic, "U1", "a").changes[0], WithinAbs(1.5e-6, 1e-15));
    CHECK(at(r, "y", 1.59e-6) > 4.9);
    CHECK(at(r, "y", 1.61e-6) < 1e-6);
}

TEST_CASE("the crossing of a curve is found, not guessed from the last step", "[logic]") {
    // v = 5 (1 - exp(-t / RC)) is at 2.5 V after RC ln 2.
    const auto r = run("V1 in 0 5\nR1 in a 1k\nC1 a 0 1u\nU1 a y G\n.model G NOT(TD=1u)\n.tran 5u 5m uic\n");
    REQUIRE(trace(r.logic, "U1", "a").changes.size() == 1);
    CHECK_THAT(trace(r.logic, "U1", "a").changes[0], WithinRel(1e-3 * std::log(2.0), 1e-5));
    CHECK_THAT(trace(r.logic, "U1", "q").changes[0] - trace(r.logic, "U1", "a").changes[0], WithinAbs(1e-6, 1e-12));
}

TEST_CASE("a pulse shorter than the delay is swallowed", "[logic]") {
    const std::string rest = "\nU1 a y G\n.model G NOT(TD=100n)\n.tran 100n 2u\n";
    CHECK(trace(run("Va a 0 PULSE(0 5 1u 1n 1n 80n 9u)" + rest).logic, "U1", "q").changes.empty());
    const auto longer = trace(run("Va a 0 PULSE(0 5 1u 1n 1n 120n 9u)" + rest).logic, "U1", "q");
    REQUIRE(longer.changes.size() == 2);
    CHECK_THAT(longer.changes[1] - longer.changes[0], WithinAbs(121e-9, 1e-14));
}

TEST_CASE("three inverters in a ring swing with a period of six delays", "[logic]") {
    const auto r = run("U1 a b G\nU2 b c G\nU3 c a G\n.model G NOT(TD=10n)\n.tran 10n 1u\n");
    const auto& changes = trace(r.logic, "U1", "q").changes;
    REQUIRE(changes.size() > 20);
    for (std::size_t i = 2; i < changes.size(); ++i) CHECK_THAT(changes[i] - changes[i - 2], WithinRel(60e-9, 1e-6));
}

TEST_CASE("a ring slowed by resistors and capacitors keeps its exact period", "[logic]") {
    const auto r = run("U1 a2 b G\nR1 b b2 1k\nC1 b2 0 200p\nU2 b2 c G\nR2 c c2 1k\nC2 c2 0 300p\nU3 c2 a2 G\n.model G NOT(VDD=5 ROUT=50 TD=20n)\n.tran 50n 20u\n");
    // In the long run each capacitor swings evenly around half the supply. It gets to 5 / (1 + exp(-T / tau)) in a half
    // period T, and is back at half the supply after tau ln(2 / (1 + exp(-T / tau))).
    double half = 0.25e-6;
    for (int i = 0; i < 200; ++i) {
        const double before = half;
        half = 3 * 20e-9;
        for (double tau : {1050 * 200e-12, 1050 * 300e-12}) half += tau * std::log(2.0 / (1.0 + std::exp(-before / tau)));
    }
    const auto& changes = trace(r.logic, "U1", "q").changes;
    REQUIRE(changes.size() > 60);
    CHECK_THAT((changes.back() - changes[changes.size() - 21]) / 20.0, WithinRel(half, 2e-5));
}

TEST_CASE("a Schmitt inverter with a resistor and capacitor oscillates", "[logic]") {
    const auto r = run("U1 a y G\nR1 y a 10k\nC1 a 0 10n\n.model G SCHMITT(VDD=5 ROUT=50 TD=100n)\n.tran 10u 2m\n");
    // It switches at 1/3 and 2/3 of the supply, and goes on for one delay after each.
    const double tau = 10050.0 * 10e-9, delay = 100e-9;
    const double turn = 5.0 / 3.0 * std::exp(-delay / tau);
    const double half = tau * std::log((5.0 - turn) / (5.0 / 3.0)) + delay;
    const auto& changes = trace(r.logic, "U1", "q").changes;
    REQUIRE(changes.size() > 20);
    for (std::size_t i = 3; i < changes.size(); ++i) CHECK_THAT(changes[i] - changes[i - 1], WithinRel(half, 1e-4));
}

TEST_CASE("a D flip-flop takes its input at the rising edge", "[logic]") {
    // D goes up between the first and second edge (1, 3, 5, 7 us) and down between the third and fourth.
    const auto r = run("Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nVd d 0 PULSE(0 5 2u 10n 10n 4u 90u)\n"
                       "U1 d clk 0 q nq F\nU2 q clk 0 q2 nq2 F\n.model F DFF(TD=20n)\n.tran 100n 12u\n");
    const auto& q = trace(r.logic, "U1", "q");
    CHECK_FALSE(q.first);
    REQUIRE(q.changes.size() == 2);
    CHECK_THAT(q.changes[0], WithinAbs(3.025e-6, 1e-14));
    CHECK_THAT(q.changes[1], WithinAbs(7.025e-6, 1e-14));
    // The second takes what the first had before the edge: a shift register.
    REQUIRE(trace(r.logic, "U2", "q").changes.size() == 2);
    CHECK_THAT(trace(r.logic, "U2", "q").changes[0], WithinAbs(5.025e-6, 1e-14));
    CHECK(trace(r.logic, "U1", "nq").changes == q.changes);
    CHECK(trace(r.logic, "U1", "nq").first);
}

TEST_CASE("a D flip-flop fed by its own inverse divides by two, until it is reset", "[logic]") {
    const auto r = run("Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nVr r 0 PULSE(0 5 9.5u 10n 10n 90u 200u)\n"
                       "U1 nq clk r q nq F\n.model F DFF(TD=20n)\n.tran 100n 16u\n");
    const auto& q = trace(r.logic, "U1", "q").changes;
    // Up at 1 us, down at 3, up at 5, down at 7, up at 9, and then the reset at once.
    REQUIRE(q.size() == 6);
    CHECK_THAT(q[4], WithinAbs(9.025e-6, 1e-14));
    CHECK_THAT(q[5], WithinAbs(9.525e-6, 1e-14));
}

TEST_CASE("a JK flip-flop holds, sets, resets and toggles", "[logic]") {
    // Edges at 1, 3, 5, ... us. J is up from 2 to 8.5 us, K from 4 to 6 us, 8 to 10 us and so on.
    const auto r = run("Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nVj j 0 PULSE(0 5 2u 10n 10n 6.5u 90u)\nVk k 0 PULSE(0 5 4u 10n 10n 2u 4u)\n"
                       "U1 j k clk 0 q nq F\n.model F JKFF(TD=20n)\n.tran 100n 20u\n");
    // At 1: hold 0. 3: set. 5: toggle to 0. 7: set. 9: reset. 11: hold. 13: reset, still 0.
    const auto& q = trace(r.logic, "U1", "q").changes;
    REQUIRE(q.size() == 4);
    const double edges[] = {3e-6, 5e-6, 7e-6, 9e-6};
    for (std::size_t i = 0; i < 4; ++i) CHECK_THAT(q[i], WithinAbs(edges[i] + 25e-9, 1e-14));
}

TEST_CASE("a counter counts to fifteen and starts again", "[logic]") {
    const auto r = run("Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nU1 clk 0 q0 q1 q2 q3 F\n.model F COUNTER(TD=20n)\n.tran 200n 40u\n");
    for (int edge = 0; edge < 19; ++edge) {
        const double time = 1e-6 + 2e-6 * edge + 0.5e-6;
        int count = 0;
        for (int bit = 0; bit < 4; ++bit) count += level(r, "U1", "q" + std::to_string(bit), time) << bit;
        CHECK(count == (edge + 1) % 16);
        CHECK((at(r, "q0", time) > 2.5) == (count % 2 == 1));
    }
}

TEST_CASE("a counter that resets itself counts to nine", "[logic]") {
    const auto r = run("Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nU1 clk r q0 q1 q2 q3 F\nU2 q1 q3 r A\n.model F COUNTER(TD=20n)\n.model A AND(TD=20n)\n.tran 200n 44u\n");
    for (int edge = 0; edge < 21; ++edge) {
        int count = 0;
        for (int bit = 0; bit < 4; ++bit) count += level(r, "U1", "q" + std::to_string(bit), 1.5e-6 + 2e-6 * edge) << bit;
        CHECK(count == (edge + 1) % 10);
    }
}

TEST_CASE("a latch of two gates keeps what it was told", "[logic]") {
    const std::string latch = "U1 r nq q G\nU2 s q nq G\n.model G NOR(TD=10n)\n";
    const auto r = run("Vs s 0 PULSE(0 5 1u 10n 10n 100n 90u)\nVr r 0 PULSE(0 5 3u 10n 10n 100n 90u)\n" + latch + ".tran 100n 5u\n");
    CHECK(level(r, "U1", "q", 2e-6));
    CHECK_FALSE(level(r, "U1", "q", 4e-6));
    CHECK(level(r, "U2", "q", 4e-6));
    // Without an input, nobody can know which way it is.
    const auto dc = solve_dc("Vs s 0 0\nVr r 0 0\n" + latch);
    CHECK(dc.status == Status::Warning);
    REQUIRE(dc.diagnostics.size() == 1);
    CHECK(dc.diagnostics[0].code == Code::SeveralStates);
    CHECK_THAT(volts(dc, "q") + volts(dc, "nq"), WithinAbs(5.0, 1e-9));
    CHECK(solve_dc("Vs s 0 5\nVr r 0 0\n" + latch).status == Status::Solved);
}

TEST_CASE("logic that never comes to rest has no steady state", "[logic]") {
    const std::string ring = "U1 a b G\nU2 b c G\nU3 c a G\nV1 x 0 AC 1\nR1 x 0 1k\n.model G NOT()\n";
    const auto dc = solve_dc(ring);
    CHECK(dc.status == Status::Failed);
    REQUIRE(dc.diagnostics.size() == 1);
    CHECK(dc.diagnostics[0].code == Code::NoSteadyState);
    CHECK(dc.diagnostics[0].parts == std::vector<std::string>{"U1", "U2", "U3"});
    CHECK(dc.voltages.empty());
    const auto parsed = parse_netlist(ring + ".ac dec 5 1 1k\n");
    const auto ac = solve_ac(parsed.circuit, *ac_settings(parsed));
    CHECK(ac.status == Status::Failed);
    CHECK(ac.diagnostics[0].code == Code::NoSteadyState);
}

namespace {
// Charges from a towards b until c, with this time constant.
double time_to(double a, double b, double c, double tau) { return tau * std::log((b - a) / (b - c)); }
}  // namespace

TEST_CASE("a 555 timer oscillates as its formula says", "[logic]") {
    const auto r = run("V1 vcc 0 9\nR1 vcc dis 1k\nR2 dis c 10k\nC1 c 0 10n\nU1 0 c out vcc ctrl c dis vcc T\n.model T TIMER(ROUT=10 TD=100n)\n.tran 10u 3m\n");
    CHECK_THAT(at(r, "ctrl", 1e-3), WithinRel(6.0, 1e-9));
    // The discharge pin is 10 ohm when on, so the capacitor heads for a little above zero.
    const double c = 10e-9, delay = 100e-9, up = 11e3 * c, down = (10e3 + 1e4 / 1010.0) * c, low = 9.0 * 10.0 / 1010.0;
    double from = 3.0, high_time = 0.0, low_time = 0.0;
    for (int i = 0; i < 5; ++i) {
        high_time = time_to(from, 9.0, 6.0, up) + delay;
        const double top = 9.0 - 3.0 * std::exp(-delay / up);
        low_time = time_to(top, low, 3.0, down) + delay;
        from = low + (3.0 - low) * std::exp(-delay / down);
    }
    const auto& out = trace(r.logic, "U1", "out");
    REQUIRE(out.changes.size() > 20);
    for (std::size_t i = 4; i < out.changes.size(); ++i) {
        const bool rose = out.first == (i % 2 == 1);
        CHECK_THAT(out.changes[i] - out.changes[i - 1], WithinRel(rose ? low_time : high_time, 1e-4));
    }
}

TEST_CASE("a 555 timer with hardly any delay agrees with the textbook", "[logic]") {
    // Period ln 2 (R1 + 2 R2) C, high for (R1 + R2) / (R1 + 2 R2) of it.
    const auto r = run("V1 vcc 0 9\nR1 vcc dis 1k\nR2 dis c 10k\nC1 c 0 10n\nU1 0 c out vcc ctrl c dis vcc T\n.model T TIMER(ROUT=0.01 TD=1n)\n.tran 10u 2m\n");
    const auto& out = trace(r.logic, "U1", "out");
    const std::size_t n = out.changes.size();
    REQUIRE(n > 20);
    const double period = std::log(2.0) * 21e3 * 10e-9;
    CHECK_THAT(out.changes[n - 1] - out.changes[n - 3], WithinRel(period, 1e-4));
    const bool rose = out.first == (n % 2 == 0);  // the last change
    const double before = out.changes[n - 1] - out.changes[n - 2];
    CHECK_THAT(rose ? period - before : before, WithinRel(period * 11.0 / 21.0, 1e-4));
}

TEST_CASE("a 555 timer makes one pulse when it is triggered", "[logic]") {
    const auto r = run("V1 vcc 0 5\nR1 vcc c 10k\nC1 c 0 10n\nVt t 0 PULSE(5 0 50u 10n 10n 5u 1m)\nU1 0 t out vcc ctrl c c vcc T\n.model T TIMER(ROUT=10 TD=100n)\n.tran 5u 400u\n");
    const auto& out = trace(r.logic, "U1", "out");
    CHECK_FALSE(out.first);
    REQUIRE(out.changes.size() == 2);
    // From the 5 mV that the discharge pin leaves to two thirds, near RC ln 3.
    CHECK_THAT(out.changes[1] - out.changes[0], WithinRel(time_to(5.0 * 10.0 / 10010.0, 5.0, 10.0 / 3.0, 1e-4) + 100e-9, 1e-4));
}

TEST_CASE("the reset pin of a 555 holds its output down", "[logic]") {
    const auto r = solve_dc("V1 vcc 0 5\nU1 0 0 out 0 ctrl 0 dis vcc T\nR1 out 0 1k\nR2 vcc dis 1k\n.model T TIMER()\n");
    INFO(messages(r));
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(volts(r, "out"), WithinAbs(0.0, 1e-6));
    const auto on = solve_dc("V1 vcc 0 5\nU1 0 0 out vcc ctrl 0 dis vcc T\nR1 out 0 1k\nR2 vcc dis 1k\n.model T TIMER(ROUT=10)\n");
    CHECK_THAT(volts(on, "out"), WithinRel(5.0 * 1000.0 / 1010.0, 1e-6));
}

TEST_CASE("a Schmitt inverter remembers where it came from", "[logic]") {
    const std::string circuit = "V1 a 0 0\nU1 a y G\nR1 y 0 1meg\n.model G SCHMITT(VDD=6)\n";
    const auto sweep = [&](const char* line) {
        const auto parsed = parse_netlist(circuit + line);
        REQUIRE(parsed.ok());
        return solve_dc_sweep(parsed.circuit, *parsed.dc);
    };
    const auto up = sweep(".dc V1 0 6 0.5\n"), down = sweep(".dc V1 6 0 -0.5\n");
    REQUIRE(up.values.size() == 13);
    const auto y = [](const DcSweepResult& r) { return static_cast<std::size_t>(std::find(r.nodes.begin(), r.nodes.end(), "y") - r.nodes.begin()); };
    for (std::size_t i = 0; i < 13; ++i) {
        CHECK((up.voltages[y(up)][i] > 3.0) == (up.values[i] <= 4.0));
        CHECK((down.voltages[y(down)][i] > 3.0) == (down.values[i] < 2.0));
    }
}

TEST_CASE("a gate switches a transistor, and the transistor another gate", "[logic]") {
    const auto r = run("Va a 0 PULSE(0 5 1u 10n 10n 5u 20u)\nVs s 0 5\nU1 a g G\nM1 d g 0 N\nR1 s d 1k\nU2 d y G\nR2 y led 330\nD1 led 0 D\n"
                       ".model G NOT(TD=50n)\n.model N NMOS(VTO=1.5 KP=0.1)\n.model D D(IS=1e-18 N=1.8)\n.tran 200n 10u\n");
    CHECK(level(r, "U2", "q", 0.5e-6));
    CHECK_FALSE(level(r, "U2", "q", 3e-6));
    CHECK(level(r, "U2", "q", 8e-6));
    CHECK(at(r, "led", 0.5e-6) > 1.5);
    CHECK(at(r, "led", 3e-6) < 0.1);
}

TEST_CASE("for a small sine a logic output is a fixed voltage", "[logic]") {
    const auto parsed = parse_netlist("V1 a 0 5 AC 1\nU1 a y G\nR1 a y 950\n.model G NOT(ROUT=50)\n.ac lin 1 1k 1k\n");
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    INFO(messages(r));
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(std::abs(r.voltages[1][0]), WithinRel(0.05, 1e-9));
}

TEST_CASE("the maths shows a logic output as a voltage and a resistance", "[logic]") {
    const auto e = explain_dc(parse_netlist("V1 a 0 0\nU1 a y G\nR1 y 0 1k\n.model G NOT(ROUT=50)\n").circuit);
    REQUIRE(e.status == Status::Solved);
    const auto has = [&](std::size_t column, double value) {
        return std::any_of(e.entries.begin(), e.entries.end(), [&](const auto& x) { return x.part == "U1.q" && x.column == column && std::abs(x.value - value) < 1e-12; });
    };
    CHECK(has(3, -50.0));
    CHECK(has(4, 5.0));
}

TEST_CASE("a live run goes on as one run, and gates follow a switch", "[logic]") {
    const std::string counting = "Vc clk 0 PULSE(0 5 1u 10n 10n 1u 2u)\nU1 clk 0 q0 q1 q2 q3 F\n.model F COUNTER(TD=20n)\n";
    const auto parsed = parse_netlist(counting);
    TransientSettings settings;
    settings.stop = 20e-6;
    LiveRun live(parsed.circuit, settings);
    std::vector<double> changes;
    bool now = false;
    for (int piece = 1; piece <= 40; ++piece) {
        const auto r = live.advance(piece * 0.5e-6, 100'000);
        REQUIRE(r.status != Status::Failed);
        const auto& q = trace(r.logic, "U1", "q0");
        CHECK(q.first == now);
        now = q.first != (q.changes.size() % 2 == 1);
        changes.insert(changes.end(), q.changes.begin(), q.changes.end());
    }
    REQUIRE(changes.size() == 10);
    for (std::size_t i = 0; i < 10; ++i) CHECK_THAT(changes[i], WithinAbs(1.025e-6 + 2e-6 * static_cast<double>(i), 1e-13));

    const auto by_hand = [](const char* position) {
        return parse_netlist(std::string("V1 s 0 5\nS1 s a ") + position + "\nR1 a 0 10k\nU1 a y G\n.model G NOT(TD=1u)\n").circuit;
    };
    LiveRun gate(by_hand("OPEN"), settings);
    CHECK(trace(gate.advance(1e-3, 100'000).logic, "U1", "q").first);
    REQUIRE(gate.change(by_hand("CLOSED")));
    const auto after = gate.advance(2e-3, 100'000);
    REQUIRE(trace(after.logic, "U1", "q").changes.size() == 1);
    CHECK(after.voltages[2].back() < 1e-6);
}

TEST_CASE("mistakes with chips are explained", "[logic]") {
    const auto first = [](const std::string& netlist) {
        const auto parsed = parse_netlist(netlist);
        if (!parsed.ok()) return parsed.errors[0];
        const auto problems = check_topology(parsed.circuit, Analysis::Dc);
        REQUIRE(!problems.empty());
        return problems[0];
    };
    CHECK(first("U1 a b y G\n").code == Code::UnknownModel);
    CHECK(first("U1 a y G\n.model G NAND()\n").message.find("a b q") != std::string::npos);
    CHECK(first("U1 a b y G\n.model G D(IS=1f)\n").code == Code::UnknownModel);
    CHECK(first("D1 a 0 G\n.model G NAND()\n").code == Code::UnknownModel);
    CHECK(first("U1 a y G\n.model G NOT(TD=0)\n").code == Code::InvalidValue);
    CHECK(first("U1 a y G\n.model G NOT(IS=0)\n").code == Code::Unsupported);
    CHECK(first("V1 a 0 5\nU1 a y G\n.model G NOT()\n.tran 1u 1m\n.change 1u U1=3\n").code == Code::Unsupported);
    const auto floating = first("V1 a 0 5\nU1 a b y G\n.model G NAND()\n");
    CHECK(floating.code == Code::FloatingNode);
    CHECK(floating.parts == std::vector<std::string>{"U1"});
    CHECK(floating.message.find("logic") != std::string::npos);
}

TEST_CASE("an input that rests on its threshold is no second state", "[logic]") {
    CHECK(solve_dc("V1 a 0 2.5\nU1 a y G\n.model G NOT(VDD=5)\n").status == Status::Solved);
    CHECK(solve_dc("V1 a 0 2.5\nU1 a y G\n.model G SCHMITT(VDD=5)\n").status == Status::Warning);  // both are possible
}
