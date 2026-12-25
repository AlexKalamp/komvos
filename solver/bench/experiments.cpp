// The numerical experiments of report/, on a netlist from standard input. Each
// prints one line of JSON.
//
//   komvos_experiments steps COUNT euler|trapezoidal
//       A transient with COUNT equal steps and no step-size control.
//   komvos_experiments newton
//       Newton iterations at DC with and without junction limiting. The other
//       ways of helping Newton (gmin stepping and so on) are off.
//   komvos_experiments equations
//       The equations of a DC circuit, with the parts that each number is from.

#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "komvos/explain.hpp"

namespace {

using namespace komvos;

std::string number(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.17g", v);
    return text;
}

// Node and part names hold no characters that JSON would need to escape.
std::string series(const std::vector<std::string>& names, const std::vector<std::vector<double>>& values) {
    std::string out = "{";
    for (std::size_t k = 0; k < names.size(); ++k) {
        out += (k ? ", \"" : "\"") + names[k] + "\": [";
        for (std::size_t t = 0; t < values[k].size(); ++t) out += (t ? ", " : "") + number(values[k][t]);
        out += "]";
    }
    return out + "}";
}

int steps(const ParseResult& parsed, double count, bool euler) {
    auto settings = transient_settings(parsed);
    if (!settings) return 2;
    settings->fixed = FixedStep{settings->stop / count, euler ? Method::BackwardEuler : Method::Trapezoidal};
    const TransientResult r = solve_transient(parsed.circuit, *settings);
    std::printf("{\"status\": \"%s\", \"times\": %s, \"voltages\": %s, \"currents\": %s}\n", to_string(r.status),
                series({"t"}, {r.times}).c_str(), series(r.nodes, r.voltages).c_str(), series(r.parts, r.currents).c_str());
    return 0;
}

int newton(const ParseResult& parsed) {
    std::string out = "{";
    for (const bool limited : {true, false}) {
        DcSettings settings;
        settings.newton.limit_junctions = limited;
        settings.newton.help = false;
        const DcResult r = solve_dc(parsed.circuit, settings);
        out += std::string(limited ? "" : ", ") + (limited ? "\"limited\"" : "\"plain\"") + ": {\"status\": \"" + to_string(r.status) +
               "\", \"iterations\": " + std::to_string(r.iterations) + "}";
    }
    const DcResult r = solve_dc(parsed.circuit);
    // Refused before any iteration, because the wiring allows no DC answer.
    const bool refused = r.status == Status::Failed && r.iterations == 0;
    std::printf("%s, \"normal\": {\"status\": \"%s\", \"iterations\": %d, \"help\": \"%s\"}, \"refused\": %s}\n", out.c_str(),
                to_string(r.status), r.iterations, to_string(r.help), refused ? "true" : "false");
    return 0;
}

int equations(const ParseResult& parsed) {
    const Equations e = explain_dc(parsed.circuit);
    std::string out = "{\"unknowns\": [";
    for (std::size_t i = 0; i < e.unknowns.size(); ++i)
        out += (i ? ", " : "") + ("{\"name\": \"" + e.unknowns[i].name) + "\", \"voltage\": " + (e.unknowns[i].voltage ? "true" : "false") +
               ", \"value\": " + number(e.solution[i].real()) + "}";
    out += "], \"entries\": [";
    for (std::size_t i = 0; i < e.entries.size(); ++i)
        out += (i ? ", " : "") + ("{\"part\": \"" + e.entries[i].part) + "\", \"row\": " + std::to_string(e.entries[i].row) +
               ", \"column\": " + std::to_string(e.entries[i].column) + ", \"value\": " + number(e.entries[i].value.real()) + "}";
    std::printf("%s]}\n", out.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string what = argc > 1 ? argv[1] : "";
    const ParseResult parsed = parse_netlist(std::string(std::istreambuf_iterator<char>(std::cin), {}));
    if (!parsed.ok()) return 2;
    if (what == "steps" && argc == 4) return steps(parsed, std::stod(argv[2]), std::string(argv[3]) == "euler");
    if (what == "newton") return newton(parsed);
    if (what == "equations") return equations(parsed);
    return 2;
}
