// Measures the solver. The same file runs natively and in a browser, so the two
// can be compared fairly. report/ runs both and makes the figures.
//
//   komvos_bench KIND SIZE METHOD   one line of JSON
//
// KIND   ladder: resistors in a row, a capacitor from each joint to ground
//        grid:   the same in a square of SIZE by SIZE joints
//          METHOD dense, sparse-first (choosing an order) or sparse (reusing it):
//          the time to factor and solve the equations of one time step
//        run:    everything from netlist text to result, for the netlist on
//                standard input. SIZE is ignored; METHOD is auto, dense or sparse

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/bind.h>
#endif

#include "komvos/ac.hpp"
#include "komvos/transient.hpp"
#include "mna.hpp"

namespace {

using namespace komvos;
using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

// Seconds for one call, measured several times. Quick work is repeated within
// each measurement, because a browser's clock is coarse.
template <class Work>
std::vector<double> measure(Work&& work) {
    constexpr double shortest = 0.02;
    constexpr int samples = 9;
    std::size_t repeats = 1;
    work();  // warm up
    for (;;) {
        const auto start = Clock::now();
        for (std::size_t i = 0; i < repeats; ++i) work();
        const double time = seconds_since(start);
        if (time >= shortest) break;
        repeats = time > shortest / 50.0 ? static_cast<std::size_t>(static_cast<double>(repeats) * 1.3 * shortest / time) + 1 : repeats * 10;
    }
    std::vector<double> out;
    for (int s = 0; s < samples; ++s) {
        const auto start = Clock::now();
        for (std::size_t i = 0; i < repeats; ++i) work();
        out.push_back(seconds_since(start) / static_cast<double>(repeats));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string report(std::size_t unknowns, std::size_t stored, const std::vector<double>& times) {
    char text[256];
    std::snprintf(text, sizeof text, R"({"unknowns": %zu, "stored": %zu, "samples": %zu, "median": %.6g, "fastest": %.6g, "slowest": %.6g})",
                  unknowns, stored, times.size(), times[times.size() / 2], times.front(), times.back());
    return text;
}

std::string network(bool square, int size) {
    std::string text = "V1 in 0 5\nRin in n0_0 100\n";
    const auto node = [](int x, int y) { return "n" + std::to_string(x) + "_" + std::to_string(y); };
    int count = 0;
    for (int y = 0; y < (square ? size : 1); ++y)
        for (int x = 0; x < size; ++x) {
            const std::string k = std::to_string(count++);
            text += "C" + k + " " + node(x, y) + " 0 1n\n";
            if (x + 1 < size) text += "RX" + k + " " + node(x, y) + " " + node(x + 1, y) + " 1k\n";
            if (square && y + 1 < size) text += "RY" + k + " " + node(x, y) + " " + node(x, y + 1) + " 1k\n";
        }
    return text;
}

std::string bench_equations(const std::string& kind, int size, const std::string& method) {
    const ParseResult parsed = parse_netlist(network(kind == "grid", size));
    const Mna mna(parsed.circuit);
    Terms terms = mna.dc_terms();
    for (std::size_t k = 0; k < parsed.circuit.parts.size(); ++k)
        if (parsed.circuit.parts[k].kind == PartKind::Capacitor) terms.slope[k] = 2.0 * parsed.circuit.parts[k].value / 1e-7;
    const SparseMatrix a = mna.matrix(terms);
    const std::vector<double> b(a.size(), 1e-3);
    std::size_t stored = 0;
    double sink = 0.0;  // so that no work can be optimised away
    std::vector<double> times;
    if (method == "dense") {
        stored = a.size() * a.size();
        times = measure([&] {
            Factors lu(LinearSolver::Dense);
            if (!lu.factor(a)) throw std::runtime_error("singular");
            sink += lu.solve(b)[0];
        });
    } else {
        SparseLu lu;
        if (!lu.factor(a)) throw std::runtime_error("singular");
        stored = lu.stored();
        Factors reused(LinearSolver::Sparse);
        reused.factor(a);
        times = measure([&] {
            if (method == "sparse-first") reused = Factors(LinearSolver::Sparse);
            reused.factor(a);
            sink += reused.solve_refined(a, b)[0];
        });
    }
    if (sink == 0.12345) std::puts("");
    return report(a.size(), stored, times);
}

std::string bench_run(const std::string& netlist, const std::string& method) {
    DcSettings checks;
    checks.linear = method == "dense" ? LinearSolver::Dense : method == "sparse" ? LinearSolver::Sparse : LinearSolver::Auto;
    std::size_t unknowns = 0;
    const auto times = measure([&] {
        const ParseResult parsed = parse_netlist(netlist);
        if (!parsed.ok()) throw std::runtime_error("bad netlist");
        // A transient with junctions also solves for the current of each capacitor.
        const auto& parts = parsed.circuit.parts;
        const bool junctions = std::any_of(parts.begin(), parts.end(), [](const auto& p) { return p.kind == PartKind::Diode || p.kind == PartKind::Npn; });
        unknowns = Mna(parsed.circuit, junctions && transient_settings(parsed)).size();
        Status status = Status::Failed;
        if (auto run = transient_settings(parsed)) {
            run->checks = checks;
            status = solve_transient(parsed.circuit, *run).status;
        } else if (auto sweep = ac_settings(parsed)) {
            sweep->checks = checks;
            status = solve_ac(parsed.circuit, *sweep).status;
        } else {
            status = solve_dc(parsed.circuit, checks).status;
        }
        if (status == Status::Failed) throw std::runtime_error("not solved");
    });
    return report(unknowns, 0, times);
}

}  // namespace

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_BINDINGS(komvos_bench) {
    emscripten::function("benchEquations", &bench_equations);
    emscripten::function("benchRun", &bench_run);
}
#else
int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const std::string kind = argv[1];
    const std::string out = kind == "run" ? bench_run({std::istreambuf_iterator<char>(std::cin), {}}, argv[3])
                                          : bench_equations(kind, std::stoi(argv[2]), argv[3]);
    std::puts(out.c_str());
}
#endif
