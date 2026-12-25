// Command-line program: komvos [--json | --csv] file.cir
// A netlist with a .tran line gets a transient analysis, one with an .ac line a
// frequency sweep, and any other DC.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/transient.hpp"

namespace {

// Six significant digits with an SI prefix: 0.0025 A -> "2.5 mA".
std::string engineering(double value, const char* unit) {
    char text[64];
    if (value == 0.0) return std::string("0 ") + unit;
    std::snprintf(text, sizeof text, "%.5e", value);  // round first: 999.9999m is 1
    const double rounded = std::strtod(text, nullptr);
    const int exponent = std::atoi(std::string(text).substr(std::string(text).find('e') + 1).c_str());
    const int group = static_cast<int>(std::floor(exponent / 3.0));
    if (group < -5 || group > 4) {
        std::snprintf(text, sizeof text, "%.6g %s", rounded, unit);
        return text;
    }
    static constexpr const char* prefixes[] = {"f", "p", "n", "u", "m", "", "k", "M", "G", "T"};
    std::snprintf(text, sizeof text, "%.6g %s%s", rounded / std::pow(10.0, 3 * group), prefixes[group + 5], unit);
    return text;
}

std::string json(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", static_cast<unsigned>(c));
            out += code;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string json(double value) {
    if (!std::isfinite(value)) return "null";
    char text[32];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

std::string json(const std::vector<double>& values) {
    std::string out = "[";
    for (double v : values) out += (out.size() > 1 ? ", " : "") + json(v);
    return out + "]";
}

template <class Result>
std::string json_status(const Result& r) {
    std::string out = "\"status\": " + json(std::string(to_string(r.status))) + ", \"diagnostics\": [";
    const char* separator = "";
    for (const auto& d : r.diagnostics) {
        out += separator + ("{\"code\": " + json(std::string(to_string(d.code)))) + ", \"line\": " +
               std::to_string(d.line) + ", \"message\": " + json(d.message) + "}";
        separator = ", ";
    }
    return out + "]";
}

void print_json(const komvos::TransientResult& r) {
    std::string out = "{" + json_status(r) + ", \"times\": " + json(r.times) + ", \"voltages\": {";
    for (std::size_t n = 0; n < r.voltages.size(); ++n) out += (n ? ", " : "") + json(r.nodes[n]) + ": " + json(r.voltages[n]);
    out += "}, \"currents\": {";
    for (std::size_t k = 0; k < r.currents.size(); ++k) out += (k ? ", " : "") + json(r.parts[k]) + ": " + json(r.currents[k]);
    out += "}, \"rejected_steps\": " + std::to_string(r.rejected_steps) + ", \"jumps\": " + std::to_string(r.jumps) +
           ", \"iterations\": " + std::to_string(r.iterations) + ", \"kcl_error\": " + json(r.kcl_error) +
           ", \"estimated_error\": " + json(r.estimated_error) + "}";
    std::puts(out.c_str());
}

// One row per time, in seconds, volts and amperes.
void print_csv(const komvos::TransientResult& r) {
    std::string header = "time";
    for (const auto& n : r.nodes) header += ",V(" + n + ")";
    for (const auto& p : r.parts) header += ",I(" + p + ")";
    std::puts(header.c_str());
    for (std::size_t t = 0; t < r.times.size(); ++t) {
        std::string row = json(r.times[t]);
        for (const auto& v : r.voltages) row += "," + json(v[t]);
        for (const auto& c : r.currents) row += "," + json(c[t]);
        std::puts(row.c_str());
    }
}

std::string json(const std::vector<komvos::Complex>& values) {
    std::string out = "[";
    for (const auto& v : values) out += (out.size() > 1 ? ", [" : "[") + json(v.real()) + ", " + json(v.imag()) + "]";
    return out + "]";
}

void print_json(const komvos::AcResult& r) {
    std::string out = "{" + json_status(r) + ", \"frequencies\": " + json(r.frequencies) + ", \"voltages\": {";
    for (std::size_t n = 0; n < r.voltages.size(); ++n) out += (n ? ", " : "") + json(r.nodes[n]) + ": " + json(r.voltages[n]);
    out += "}, \"currents\": {";
    for (std::size_t k = 0; k < r.currents.size(); ++k) out += (k ? ", " : "") + json(r.parts[k]) + ": " + json(r.currents[k]);
    out += "}, \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
    std::puts(out.c_str());
}

double degrees(komvos::Complex v) { return std::arg(v) * 180.0 / std::numbers::pi; }

// One row per frequency: hertz, then amplitude (volts or amperes) and phase
// (degrees) for each signal.
void print_csv(const komvos::AcResult& r) {
    std::string header = "frequency";
    for (const auto& n : r.nodes) header += ",V(" + n + "),V(" + n + ") degrees";
    for (const auto& p : r.parts) header += ",I(" + p + "),I(" + p + ") degrees";
    std::puts(header.c_str());
    for (std::size_t f = 0; f < r.frequencies.size(); ++f) {
        std::string row = json(r.frequencies[f]);
        for (const auto* signals : {&r.voltages, &r.currents})
            for (const auto& s : *signals) row += "," + json(std::abs(s[f])) + "," + json(degrees(s[f]));
        std::puts(row.c_str());
    }
}

void print_json(const komvos::DcResult& r) {
    std::string out = "{" + json_status(r);
    const char* separator = "";
    out += ", \"voltages\": {";
    for (const auto& v : r.voltages) {
        out += separator + json(v.node) + ": " + json(v.volts);
        separator = ", ";
    }
    out += "}, \"currents\": {";
    separator = "";
    for (const auto& c : r.currents) {
        out += separator + json(c.part) + ": " + json(c.amperes);
        separator = ", ";
    }
    out += "}, \"unknowns\": " + std::to_string(r.unknowns) + ", \"iterations\": " + std::to_string(r.iterations) +
           ", \"help\": " + json(std::string(to_string(r.help))) + ", \"equation_error\": " + json(r.equation_error) +
           ", \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
    std::puts(out.c_str());
}

template <class Result>
void print_status(const Result& r, std::FILE* file) {
    std::fprintf(file, "Status: %s\n", to_string(r.status));
    for (const auto& d : r.diagnostics) {
        std::fprintf(file, "  %s", d.severity == komvos::Severity::Error ? "error" : "warning");
        if (d.line > 0) std::fprintf(file, " on line %d", d.line);
        std::fprintf(file, ": %s\n", d.message.c_str());
    }
}

void print_text(const komvos::TransientResult& r) {
    print_status(r, stdout);
    if (r.status == komvos::Status::Failed) return;
    std::printf("\n%zu times from 0 to %s\n\n  %-10s %14s %14s %14s\n", r.times.size(),
                engineering(r.times.back(), "s").c_str(), "", "lowest", "highest", "at the end");
    const auto row = [](const std::string& name, const std::vector<double>& values, const char* unit) {
        const auto [low, high] = std::minmax_element(values.begin(), values.end());
        std::printf("  %-10s %14s %14s %14s\n", name.c_str(), engineering(*low, unit).c_str(),
                    engineering(*high, unit).c_str(), engineering(values.back(), unit).c_str());
    };
    for (std::size_t n = 0; n < r.nodes.size(); ++n) row("V(" + r.nodes[n] + ")", r.voltages[n], "V");
    for (std::size_t k = 0; k < r.parts.size(); ++k) row("I(" + r.parts[k] + ")", r.currents[k], "A");
    std::printf("\nChecks: worst current imbalance at a node %.1e A, estimated rounding error %.1e\n", r.kcl_error,
                r.estimated_error);
    std::puts("Use --csv for every value.");
}

void print_text(const komvos::AcResult& r) {
    print_status(r, stdout);
    if (r.status == komvos::Status::Failed) return;
    std::printf("\n%zu frequencies from %s to %s\n\n  %-10s %24s %24s %14s\n", r.frequencies.size(), engineering(r.frequencies.front(), "Hz").c_str(),
                engineering(r.frequencies.back(), "Hz").c_str(), "", "at the first", "at the last", "largest at");
    const auto row = [&](const std::string& name, const std::vector<komvos::Complex>& values, const char* unit) {
        const auto cell = [&](komvos::Complex v) {
            char angle[32];
            std::snprintf(angle, sizeof angle, " at %.1f deg", degrees(v));
            return engineering(std::abs(v), unit) + angle;
        };
        const auto peak = std::max_element(values.begin(), values.end(), [](auto p, auto q) { return std::abs(p) < std::abs(q); });
        std::printf("  %-10s %24s %24s %14s\n", name.c_str(), cell(values.front()).c_str(), cell(values.back()).c_str(),
                    engineering(r.frequencies[static_cast<std::size_t>(peak - values.begin())], "Hz").c_str());
    };
    for (std::size_t n = 0; n < r.nodes.size(); ++n) row("V(" + r.nodes[n] + ")", r.voltages[n], "V");
    for (std::size_t k = 0; k < r.parts.size(); ++k) row("I(" + r.parts[k] + ")", r.currents[k], "A");
    std::printf("\nChecks: worst current imbalance at a node %.1e A, estimated relative error %.1e\n", r.kcl_error, r.estimated_error);
    std::puts("Use --csv for every value.");
}

void print_text(const komvos::DcResult& r) {
    print_status(r, stdout);
    if (r.status == komvos::Status::Failed) return;

    std::puts("\nNode voltages");
    for (const auto& v : r.voltages) std::printf("  %-10s %s\n", v.node.c_str(), engineering(v.volts, "V").c_str());
    bool heading = false;
    for (const auto& c : r.currents) {
        if (c.kind == komvos::PartKind::Resistor) continue;
        if (!heading) std::puts("\nCurrents (positive: enters at the first node and leaves at the second; for transistors, enters)");
        heading = true;
        std::printf("  %-10s %s\n", c.part.c_str(), engineering(c.amperes, "A").c_str());
    }
    std::printf("\nChecks: worst current imbalance at a node %.1e A, estimated relative error %.1e\n", r.kcl_error,
                r.estimated_error);
    if (r.iterations > 0) {
        std::printf("Newton iterations: %d", r.iterations);
        std::puts(r.help == komvos::Help::None ? "" : (std::string(", with ") + to_string(r.help)).c_str());
    }
}

// Prints a transient or AC result, and returns the exit code.
template <class Result>
int print(const Result& result, bool as_json, bool as_csv) {
    const bool failed = result.status == komvos::Status::Failed;
    if (as_json) print_json(result);
    else if (!as_csv) print_text(result);
    else if (failed) print_status(result, stderr);
    else print_csv(result);
    return failed ? 1 : 0;
}

}  // namespace

// Exit code: 0 solved (perhaps with a warning), 1 failed, 2 wrong usage.
int main(int argc, char** argv) {
    bool as_json = false, as_csv = false;
    komvos::DcSettings checks;
    std::string path;
    bool usage_ok = argc > 1;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") as_json = true;
        else if (arg == "--csv") as_csv = true;
        else if (arg == "--dense") checks.linear = komvos::LinearSolver::Dense;
        else if (arg == "--sparse") checks.linear = komvos::LinearSolver::Sparse;
        else if (path.empty() && (arg == "-" || !arg.starts_with("-"))) path = arg;
        else usage_ok = false;
    }
    if (!usage_ok || path.empty() || (as_json && as_csv)) {
        std::fputs("usage: komvos [--json | --csv] [--dense | --sparse] FILE\n  FILE is a netlist, or - to read standard input\n  --csv needs a .tran or .ac line in the netlist\n"
                   "  --dense, --sparse: how to solve the equations, instead of choosing by size\n", stderr);
        return 2;
    }
    std::string text;
    if (path == "-") {
        text.assign(std::istreambuf_iterator<char>(std::cin), {});
    } else {
        std::ifstream file(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(file), {});
        if (!file.is_open() || file.bad()) {
            std::fprintf(stderr, "komvos: cannot read %s\n", path.c_str());
            return 2;
        }
    }
    const auto parsed = komvos::parse_netlist(text);
    if (auto settings = komvos::transient_settings(parsed)) {
        settings->checks = checks;
        komvos::TransientResult result;
        if (parsed.ok()) result = komvos::solve_transient(parsed.circuit, *settings);
        else result.diagnostics = parsed.errors;
        return print(result, as_json, as_csv);
    }
    if (auto settings = komvos::ac_settings(parsed)) {
        settings->checks = checks;
        komvos::AcResult result;
        if (parsed.ok()) result = komvos::solve_ac(parsed.circuit, *settings);
        else result.diagnostics = parsed.errors;
        return print(result, as_json, as_csv);
    }
    if (as_csv) {
        std::fputs("komvos: --csv needs a .tran or .ac line in the netlist\n", stderr);
        return 2;
    }
    const komvos::DcResult result = komvos::solve_dc(text, checks);
    as_json ? print_json(result) : print_text(result);
    return result.status == komvos::Status::Failed ? 1 : 0;
}
