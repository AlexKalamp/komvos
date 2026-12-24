// Command-line program: komvos [--json] file.cir
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "komvos/dc.hpp"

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

void print_json(const komvos::DcResult& r) {
    std::string out = "{\"status\": " + json(std::string(to_string(r.status))) + ", \"diagnostics\": [";
    const char* separator = "";
    for (const auto& d : r.diagnostics) {
        out += separator + ("{\"code\": " + json(std::string(to_string(d.code)))) + ", \"line\": " +
               std::to_string(d.line) + ", \"message\": " + json(d.message) + "}";
        separator = ", ";
    }
    out += "], \"voltages\": {";
    separator = "";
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
    out += "}, \"unknowns\": " + std::to_string(r.unknowns) + ", \"equation_error\": " + json(r.equation_error) +
           ", \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
    std::puts(out.c_str());
}

void print_text(const komvos::DcResult& r) {
    std::printf("Status: %s\n", to_string(r.status));
    for (const auto& d : r.diagnostics) {
        std::printf("  %s", d.severity == komvos::Severity::Error ? "error" : "warning");
        if (d.line > 0) std::printf(" on line %d", d.line);
        std::printf(": %s\n", d.message.c_str());
    }
    if (r.status == komvos::Status::Failed) return;

    std::puts("\nNode voltages");
    for (const auto& v : r.voltages) std::printf("  %-10s %s\n", v.node.c_str(), engineering(v.volts, "V").c_str());
    bool heading = false;
    for (const auto& c : r.currents) {
        if (c.kind == komvos::PartKind::Resistor) continue;
        if (!heading) std::puts("\nSource currents (positive: enters at the first node, leaves at the second)");
        heading = true;
        std::printf("  %-10s %s\n", c.part.c_str(), engineering(c.amperes, "A").c_str());
    }
    std::printf("\nChecks: worst current imbalance at a node %.1e A, estimated relative error %.1e\n", r.kcl_error,
                r.estimated_error);
}

}  // namespace

// Exit code: 0 solved (perhaps with a warning), 1 failed, 2 wrong usage.
int main(int argc, char** argv) {
    bool as_json = false;
    std::string path;
    bool usage_ok = argc > 1;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") as_json = true;
        else if (path.empty() && (arg == "-" || !arg.starts_with("-"))) path = arg;
        else usage_ok = false;
    }
    if (!usage_ok || path.empty()) {
        std::fputs("usage: komvos [--json] FILE\n  FILE is a netlist, or - to read standard input\n", stderr);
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
    const komvos::DcResult result = komvos::solve_dc(text);
    as_json ? print_json(result) : print_text(result);
    return result.status == komvos::Status::Failed ? 1 : 0;
}
