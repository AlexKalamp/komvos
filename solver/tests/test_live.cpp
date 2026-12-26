// Changes while a circuit runs, planned with .change or made by hand in a live run.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>

#include "komvos/explain.hpp"
#include "komvos/live.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

ParseResult parsed(const std::string& text) {
    ParseResult p = parse_netlist(text);
    INFO((p.ok() ? "" : p.errors[0].message));
    REQUIRE(p.ok());
    return p;
}

TransientResult run(const std::string& text) {
    const ParseResult p = parsed(text);
    REQUIRE(p.tran);
    auto r = solve_transient(p.circuit, *transient_settings(p));
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    return r;
}

const std::vector<double>& volts(const TransientResult& r, const std::string& node) {
    const auto it = std::find(r.nodes.begin(), r.nodes.end(), node);
    REQUIRE(it != r.nodes.end());
    return r.voltages[static_cast<std::size_t>(it - r.nodes.begin())];
}
const std::vector<double>& amperes(const TransientResult& r, const std::string& part) {
    const auto it = std::find(r.parts.begin(), r.parts.end(), part);
    REQUIRE(it != r.parts.end());
    return r.currents[static_cast<std::size_t>(it - r.parts.begin())];
}

double worst(const TransientResult& r, const std::vector<double>& signal, const std::function<double(double)>& exact) {
    REQUIRE(signal.size() == r.times.size());
    double most = 0;
    for (std::size_t i = 0; i < signal.size(); ++i) most = std::max(most, std::abs(signal[i] - exact(r.times[i])));
    return most;
}

std::string error(const std::string& text) {
    const auto p = parse_netlist(text);
    REQUIRE_FALSE(p.ok());
    return p.errors[0].message;
}

// Straight between two points, as drawn.
double value_at(const TransientResult& r, const std::vector<double>& signal, double time) {
    const auto it = std::lower_bound(r.times.begin(), r.times.end(), time);
    REQUIRE(it != r.times.end());
    const auto i = static_cast<std::size_t>(it - r.times.begin());
    if (i == 0 || *it == time) return signal[i];
    const double share = (time - r.times[i - 1]) / (r.times[i] - r.times[i - 1]);
    return signal[i - 1] + share * (signal[i] - signal[i - 1]);
}

const std::string rc = "V1 in 0 5\nR1 in out 1k\nC1 out 0 1u\n";

}  // namespace

TEST_CASE("reading .change") {
    const auto p = parsed(
        "V1 in 0 5\nV2 x 0 SIN(0 1 1k)\nS1 in a OPEN RON=2 ROFF=1meg\nR1 a b 1k\nR2 b 0 3k\nR3 x 0 1k\n.tran 1u 10m\n"
        ".change 4m R1=2k\n.change 1m s1=closed\n.change 2m V2 = SIN(1, 3 2k)\n.change 3m POT(R1,R2)=25  ; a comment\n.change 1m V1 = DC 7\n");
    REQUIRE(p.changes.size() == 5);
    // In order of time, and as written where that is equal.
    CHECK(p.changes[0].target.name == "S1");
    CHECK(p.changes[0].closed);
    CHECK(p.changes[0].time == 1e-3);
    CHECK(p.changes[1].target.name == "V1");
    CHECK(std::get<Dc>(p.changes[1].waveform).value == 7.0);
    CHECK(std::get<Sine>(p.changes[2].waveform).amplitude == 3.0);
    CHECK(std::get<Sine>(p.changes[2].waveform).frequency == 2000.0);
    CHECK(p.changes[3].target.second);
    CHECK(p.changes[3].value == 25.0);
    CHECK(p.changes[4].value == 2000.0);
}

TEST_CASE("mistakes in .change are explained") {
    const std::string c = "V1 in 0 5\nS1 in a OPEN\nR1 a 0 1k\nR2 a 0 1k\nC1 a 0 1u\nD1 a 0 DX\n.model DX D(IS=1f)\n.tran 1u 1m\n";
    CHECK(error(c + ".change 1u\n") == "expected '.change time name=value', as in .change 2m R1=4.7k or .change 2m S1=CLOSED");
    CHECK(error(c + ".change 1u R1\n") == "expected '.change time name=value', as in .change 2m R1=4.7k or .change 2m S1=CLOSED");
    CHECK(error(c + ".change 1u R1=\n") == "expected '.change time name=value', as in .change 2m R1=4.7k or .change 2m S1=CLOSED");
    CHECK(error(c + ".change 0 R1=1k\n") == ".change: the time must be after the start and before the stop time");
    CHECK(error(c + ".change 1m R1=1k\n") == ".change: the time must be after the start and before the stop time");
    CHECK(error(c + ".change x R1=1k\n") == ".change: 'x' is not a valid time: use forms like 100u or 2m");
    CHECK(error(c + ".change 1u R9=1k\n") == ".change: there is no part 'R9'");
    CHECK(error(c + ".change 1u R1=0\n") == ".change: R1 must stay above zero");
    CHECK(error(c + ".change 1u R1=2x\n") == ".change: '2x' is not a valid value: use forms like 100, 4.7k, 10m or 1meg");
    CHECK(error(c + ".change 1u R1=2 3\n") == ".change: '2 3' is not a valid value: use forms like 100, 4.7k, 10m or 1meg");
    CHECK(error(c + ".change 1u S1=1\n") == ".change: S1 is a switch, so it can become OPEN or CLOSED");
    CHECK(error(c + ".change 1u POT(R1,R2)=101\n") == ".change: POT(R1,R2) must stay from 0 to 100 percent");
    CHECK(error(c + ".change 1u C1=1u\n") == ".change: only resistors, potentiometers, switches and sources can change during a run, not C1");
    CHECK(error(c + ".change 1u D1=1u\n") == ".change: only resistors, potentiometers, switches and sources can change during a run, not D1");
    CHECK(error("V1 in 0 5\nR1 in 0 1k\n.change 1u R1=2k\n") == ".change needs a .tran line: only there does time pass");
    // The rest of the netlist cannot sweep a switch, still.
    CHECK(error(c + ".step S1 list 1 2\n") == ".step: only resistors, capacitors, coils and sources can be changed, not S1");
}

TEST_CASE("a changed resistor: the charge stays and the time constant changes") {
    const auto r = run(rc + ".tran 50u 5m uic\n.change 500u R1=10k\n.change 2m R1=220\n");
    REQUIRE(r.status == Status::Solved);
    const double v1 = 5 * (1 - std::exp(-0.5)), v2 = 5 + (v1 - 5) * std::exp(-0.15);
    const auto exact = [&](double t) {
        if (t <= 0.5e-3) return 5 * (1 - std::exp(-t / 1e-3));
        if (t <= 2e-3) return 5 + (v1 - 5) * std::exp(-(t - 0.5e-3) / 10e-3);
        return 5 + (v2 - 5) * std::exp(-(t - 2e-3) / 220e-6);
    };
    CHECK(worst(r, volts(r, "out"), exact) < 1e-3);
    // Nothing is left of the short steps that absorb the change: the current jumps at once.
    const double jump = (5 - v1) / 10e3;
    CHECK_THAT(value_at(r, amperes(r, "R1"), 0.5e-3 * (1 + 1e-6)), WithinRel(jump, 1e-3));
}

TEST_CASE("a changed source: the current of a coil goes on") {
    const auto r = run("V1 in 0 5\nR1 in a 100\nL1 a 0 10m\n.tran 5u 1m\n.change 200u V1=10\n.change 600u V1=-3\n");
    REQUIRE(r.status == Status::Solved);
    const double i2 = 0.1 - 0.05 * std::exp(-4.0);
    const auto exact = [&](double t) {
        if (t <= 200e-6) return 0.05;
        if (t <= 600e-6) return 0.1 - 0.05 * std::exp(-(t - 200e-6) / 1e-4);
        return -0.03 + (i2 + 0.03) * std::exp(-(t - 600e-6) / 1e-4);
    };
    CHECK(worst(r, amperes(r, "L1"), exact) < 2e-5);
}

TEST_CASE("a switch by hand, also after its own flip time") {
    // Flips by itself at 1 ms; by hand it opens at 2 ms and closes at 3 ms.
    const std::string c = "V1 in 0 6\nS1 in a OPEN AT=1m RON=1\nR1 a 0 999\n.tran 50u 4m\n";
    const auto r = run(c + ".change 2m S1=OPEN\n.change 3m S1=CLOSED\n");
    REQUIRE(r.status == Status::Solved);
    const auto& a = volts(r, "a");
    CHECK_THAT(value_at(r, a, 0.5e-3), WithinAbs(0.0, 1e-8));
    CHECK_THAT(value_at(r, a, 1.5e-3), WithinRel(5.994, 1e-9));
    CHECK_THAT(value_at(r, a, 2.5e-3), WithinAbs(0.0, 1e-8));
    CHECK_THAT(value_at(r, a, 3.5e-3), WithinRel(5.994, 1e-9));
    // Touched before that time, it is in your hands and no longer flips by itself.
    const auto early = run(c + ".change 500u S1=CLOSED\n");
    CHECK_THAT(value_at(early, volts(early, "a"), 0.7e-3), WithinRel(5.994, 1e-9));
    CHECK_THAT(value_at(early, volts(early, "a"), 3e-3), WithinRel(5.994, 1e-9));
}

TEST_CASE("a slider that visits its end comes back to the same total") {
    const auto r = run("V1 in 0 10\nR1 in w 5k\nR2 w 0 5k\n.tran 50u 4m\n.change 1m POT(R1,R2)=0\n.change 2m POT(R1,R2)=100\n.change 3m POT(R1,R2)=40\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(value_at(r, volts(r, "w"), 1.5e-3), WithinRel(10 * 1e-4 / 1.0001, 1e-9));
    CHECK_THAT(value_at(r, volts(r, "w"), 3.5e-3), WithinRel(4.0, 1e-12));
    CHECK_THAT(value_at(r, amperes(r, "V1"), 3.5e-3), WithinRel(-1e-3, 1e-12));
}

TEST_CASE("a change of the value it already has changes nothing") {
    const auto r = run(rc + ".tran 50u 5m uic\n.change 1m R1=1k\n.change 2m V1=5\n");
    CHECK(worst(r, volts(r, "out"), [](double t) { return 5 * (1 - std::exp(-t / 1e-3)); }) < 1e-3);
}

TEST_CASE("the equations behind a time after a change use the new value") {
    const auto p = parsed("V1 in 0 5\nR1 in out 1k\nR2 out 0 1k\n.tran 50u 5m\n.change 1m R2=3k\n.change 2m V1=8\n");
    const auto settings = *transient_settings(p);
    const auto at = [&](double time) {
        const Equations e = explain_transient(p.circuit, settings, time);
        REQUIRE(e.status == Status::Solved);
        double conductance = 0, source = 0;
        for (const auto& entry : e.entries) {
            if (entry.part == "R2") conductance = entry.value.real();
            if (entry.part == "V1" && entry.column == e.unknowns.size()) source = entry.value.real();
        }
        return std::pair(conductance, source);
    };
    CHECK_THAT(at(0.5e-3).first, WithinRel(1e-3, 1e-12));
    CHECK_THAT(at(1.5e-3).first, WithinRel(1.0 / 3e3, 1e-12));
    CHECK_THAT(at(1.5e-3).second, WithinRel(5.0, 1e-12));
    CHECK_THAT(at(2.5e-3).second, WithinRel(8.0, 1e-12));
}

// ---- Live runs ----

namespace {

TransientSettings live_settings(double span, Start start = Start::InitialConditions) {
    TransientSettings s;
    s.stop = span;
    s.start = start;
    return s;
}

void append(TransientResult& all, const TransientResult& more) {
    if (all.nodes.empty()) {
        all = more;
        return;
    }
    all.status = more.status;
    all.diagnostics = more.diagnostics;
    all.times.insert(all.times.end(), more.times.begin(), more.times.end());
    for (std::size_t n = 0; n < all.voltages.size(); ++n) all.voltages[n].insert(all.voltages[n].end(), more.voltages[n].begin(), more.voltages[n].end());
    for (std::size_t k = 0; k < all.currents.size(); ++k) all.currents[k].insert(all.currents[k].end(), more.currents[k].begin(), more.currents[k].end());
}

// In pieces of a few steps, as the page does.
void advance(LiveRun& live, TransientResult& all, double until, std::size_t steps = 7) {
    while (live.time() < until) {
        const TransientResult piece = live.advance(until, steps);
        for (const auto& d : piece.diagnostics) UNSCOPED_INFO(d.message);
        REQUIRE(piece.status != Status::Failed);
        append(all, piece);
    }
}

const std::string oscillator =
    "V1 vcc 0 5\nR1 vcc c1 1k\nR2 vcc b2 47k\nR3 vcc b1 47k\nR4 vcc c2 1k\nC1 c1 b2 10n IC=1\nC2 c2 b1 10n\nQ1 c1 b1 0 N\nQ2 c2 b2 0 N\n.model N NPN(IS=10f BF=100)\n";

}  // namespace

TEST_CASE("a live run nobody touches takes exactly the steps of a transient") {
    const std::string text = GENERATE(rc, std::string("V1 in 0 SIN(0 10 50)\nD1 in out D\nR1 out 0 1k\nC1 out 0 47u\n.model D D(IS=10f)\n"),
                                      std::string("V1 in 0 PULSE(0 5 1m 1u 1u 2m 5m)\nR1 in a 20\nL1 a b 1m\nC1 b 0 1u\n"), oscillator);
    const auto p = parsed(text);
    const TransientSettings s = live_settings(20e-3);
    const auto whole = solve_transient(p.circuit, s);
    REQUIRE(whole.status != Status::Failed);
    LiveRun live(p.circuit, s);
    TransientResult all;
    advance(live, all, 20e-3);
    // The transient ends exactly at its stop time, so only its last steps differ.
    std::size_t same = 0;
    while (same < whole.times.size() && same < all.times.size() && whole.times[same] == all.times[same]) ++same;
    CHECK(whole.times[same - 1] > 0.9 * 20e-3);
    for (std::size_t n = 0; n < whole.voltages.size(); ++n)
        REQUIRE(std::equal(whole.voltages[n].begin(), whole.voltages[n].begin() + static_cast<std::ptrdiff_t>(same), all.voltages[n].begin()));
}

TEST_CASE("a live run goes on for thousands of spans and stays right") {
    // After 2000 spans of 1 ms, a filtered sine is still the exact one.
    const auto p = parsed("V1 in 0 SIN(0 1 1k)\nR1 in out 1k\nC1 out 0 100n\n");
    LiveRun live(p.circuit, live_settings(1e-3));
    std::size_t most = 0;
    while (live.time() < 2.0) {
        const auto piece = live.advance(2.0, 500);
        REQUIRE(piece.status == Status::Solved);
        most = std::max(most, piece.times.size());
    }
    CHECK(most <= 500);  // nothing piles up
    TransientResult last;
    advance(live, last, 2.002);
    const double w = 2 * std::numbers::pi * 1e3, rc_ = 1e-4, size = 1 / std::hypot(1.0, w * rc_), lag = std::atan(w * rc_);
    CHECK(worst(last, volts(last, "out"), [&](double t) { return size * std::sin(w * t - lag); }) < 2e-3);
}

TEST_CASE("changes by hand: the same as planned ones at the same time") {
    const std::string before = "V1 in 0 5\nS1 in a OPEN\nR1 a out 1k\nR2 out 0 2k\nC1 out 0 1u\n";
    LiveRun live(parsed(before).circuit, live_settings(8e-3));
    TransientResult all;
    advance(live, all, 1e-3);
    const double t1 = live.time();
    REQUIRE(live.change(parsed("V1 in 0 5\nS1 in a CLOSED\nR1 a out 1k\nR2 out 0 2k\nC1 out 0 1u\n").circuit));
    advance(live, all, 3e-3);
    const double t2 = live.time();
    REQUIRE(live.change(parsed("V1 in 0 5\nS1 in a CLOSED\nR1 a out 500\nR2 out 0 2k\nC1 out 0 1u\n").circuit));
    advance(live, all, 6e-3);
    const double v1 = 10.0 / 3, tau1 = 2e-3 / 3, v2 = 4.0, tau2 = 0.4e-3;
    const double at2 = v1 * (1 - std::exp(-(t2 - t1) / tau1));
    CHECK(worst(all, volts(all, "out"), [&](double t) {
              if (t <= t1) return 0.0;
              if (t <= t2) return v1 * (1 - std::exp(-(t - t1) / tau1));
              return v2 + (at2 - v2) * std::exp(-(t - t2) / tau2);
          }) < 1e-3);
}

TEST_CASE("which edits a live run can follow") {
    const std::string c = "V1 in 0 5\nS1 in a OPEN\nR1 a b 1k\nL1 b 0 1m RS=2\nC1 b 0 1u\nD1 b 0 DX\n.model DX D(IS=1f)\n";
    const auto edited = [&](const std::string& from, const std::string& to) {
        std::string text = c;
        text.replace(text.find(from), from.size(), to);
        LiveRun live(parsed(c).circuit, live_settings(1e-3));
        REQUIRE(live.advance(1e-5, 20).status != Status::Failed);
        return live.change(parsed(text).circuit);
    };
    CHECK(edited("5\n", "SIN(0 5 1k)\n"));
    CHECK(edited("OPEN", "CLOSED"));
    CHECK(edited("OPEN", "OPEN RON=3"));
    CHECK(edited("1k", "2k"));
    CHECK(edited("RS=2", "RS=3"));
    CHECK_FALSE(edited("RS=2", ""));
    CHECK_FALSE(edited("1u", "2u"));
    CHECK_FALSE(edited("1m", "2m"));
    CHECK_FALSE(edited("1f", "2f"));
    CHECK_FALSE(edited("R1 a b", "R1 a 0"));
    CHECK_FALSE(edited("R1 a b", "R2 a b"));
    CHECK_FALSE(edited("D1 b 0 DX\n", ""));
}

TEST_CASE("another edit leaves a switch that flipped by itself where it is") {
    LiveRun live(parsed("V1 in 0 6\nS1 in a OPEN AT=1m RON=1\nR1 a 0 999\n").circuit, live_settings(4e-3));
    TransientResult all;
    advance(live, all, 2e-3);
    REQUIRE(live.change(parsed("V1 in 0 12\nS1 in a OPEN AT=1m RON=1\nR1 a 0 999\n").circuit));
    advance(live, all, 3e-3);
    CHECK_THAT(volts(all, "a").back(), WithinRel(11.988, 1e-9));
    // The page leaves the flip time out once the switch has been clicked.
    REQUIRE(live.change(parsed("V1 in 0 12\nS1 in a OPEN RON=1\nR1 a 0 999\n").circuit));
    advance(live, all, 4e-3);
    CHECK_THAT(volts(all, "a").back(), WithinAbs(0.0, 1e-7));
}

TEST_CASE("a small signal after a large one gets its own accuracy") {
    // At 100 V, errors of 50 mV do not show. A little later, at 100 mV, they would.
    const std::string rectifier = "R1 in out 100\nD1 out 0 D\nD2 0 out D\n.model D D(IS=1n)\n";
    LiveRun live(parsed("V1 in 0 SIN(0 100 1k)\n" + rectifier).circuit, live_settings(5e-3));
    TransientResult all, small;
    advance(live, all, 10e-3);
    REQUIRE(live.change(parsed("V1 in 0 SIN(0 100m 1k)\n" + rectifier).circuit));
    advance(live, all, 30e-3);
    advance(live, small, 32e-3);
    const auto fine = solve_transient(parsed("V1 in 0 SIN(0 100m 1k)\n" + rectifier).circuit, live_settings(2e-3));
    double most = 0;
    for (std::size_t i = 1; i < fine.times.size() - 1; ++i)
        if (fine.times[i] + 30e-3 > small.times.front() && fine.times[i] + 30e-3 < small.times.back())
            most = std::max(most, std::abs(value_at(small, amperes(small, "D1"), fine.times[i] + 30e-3) - amperes(fine, "D1")[i]));
    CHECK(most < 5e-3 * *std::max_element(amperes(fine, "D1").begin(), amperes(fine, "D1").end()));
}

TEST_CASE("a live run that cannot start or go on says why, and stays stopped") {
    LiveRun loop(parsed("V1 a 0 5\nV2 a 0 3\nR1 a 0 1k\n").circuit, live_settings(1e-3));
    auto r = loop.advance(1e-3, 10);
    CHECK(r.status == Status::Failed);
    REQUIRE_FALSE(r.diagnostics.empty());
    CHECK(r.times.empty());
    CHECK(loop.failed());
    CHECK(loop.advance(1e-3, 10).status == Status::Failed);
}

TEST_CASE("a live run whose circuit has no answer after a change stops there") {
    const auto text = [](const std::string& amperes) { return "I1 0 a " + amperes + "\nR1 a 0 1e200\n"; };
    LiveRun live(parsed(text("1n")).circuit, live_settings(1e-3));
    REQUIRE(live.advance(1e-3, 1000).status == Status::Solved);
    REQUIRE(live.change(parsed(text("1e200")).circuit));
    const auto r = live.advance(2e-3, 1000);
    CHECK(r.status == Status::Failed);
    REQUIRE_FALSE(r.diagnostics.empty());
    CHECK(live.failed());
}

TEST_CASE("another span changes how finely time is divided") {
    LiveRun live(parsed("V1 in 0 5\nR1 in 0 1k\n").circuit, live_settings(1e-3));
    TransientResult all, slow;
    advance(live, all, 5e-3);
    CHECK(all.times.back() - all.times[all.times.size() - 2] <= 1.001e-5);
    live.set_span(1.0);
    advance(live, slow, 2.0);
    CHECK_THAT(slow.times.back() - slow.times[slow.times.size() - 2], WithinRel(1e-2, 1e-6));
}
