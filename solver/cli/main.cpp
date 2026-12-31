// Command-line program: komvos [--json | --csv] file.cir
// A netlist with a .tran line gets a transient analysis, one with an .ac line a
// frequency sweep, one with a .dc line a DC sweep, and any other DC. With .step or .mc the
// analysis is repeated. ".include FILE" brings in a manufacturer's model file: see import.hpp. komvos --models FILE
// says what is in one. A .four line asks for the harmonics of the waves instead of the waves. A netlist with any of the last three gives {"runs": [...]} as JSON.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <iterator>
#include <numbers>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/fourier.hpp"
#include "komvos/import.hpp"
#include "komvos/sweep.hpp"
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

std::string json(const std::vector<komvos::LogicTrace>& logic) {
    std::string out = "{";
    for (const auto& t : logic) out += (out.size() > 1 ? ", " : "") + json(t.part + "." + t.pin) + ": {\"first\": " + (t.first ? "1" : "0") + ", \"changes\": " + json(t.changes) + "}";
    return out + "}";
}

std::string to_json(const komvos::TransientResult& r) {
    std::string out = "{" + json_status(r) + ", \"times\": " + json(r.times) + ", \"voltages\": {";
    for (std::size_t n = 0; n < r.voltages.size(); ++n) out += (n ? ", " : "") + json(r.nodes[n]) + ": " + json(r.voltages[n]);
    out += "}, \"currents\": {";
    for (std::size_t k = 0; k < r.currents.size(); ++k) out += (k ? ", " : "") + json(r.parts[k]) + ": " + json(r.currents[k]);
    out += "}, \"logic\": " + json(r.logic) + ", \"rejected_steps\": " + std::to_string(r.rejected_steps) + ", \"jumps\": " + std::to_string(r.jumps) +
           ", \"iterations\": " + std::to_string(r.iterations) + ", \"kcl_error\": " + json(r.kcl_error) +
           ", \"estimated_error\": " + json(r.estimated_error) + "}";
    return out;
}

// What is different in this run, as extra columns in front. The heading is written once.
struct Lead {
    std::string names, values;
    bool heading = true;
};

// One row per time, in seconds, volts and amperes.
void print_csv(const komvos::TransientResult& r, const Lead& lead) {
    std::string header = lead.names + "time";
    for (const auto& n : r.nodes) header += ",V(" + n + ")";
    for (const auto& p : r.parts) header += ",I(" + p + ")";
    if (lead.heading) std::puts(header.c_str());
    for (std::size_t t = 0; t < r.times.size(); ++t) {
        std::string row = lead.values + json(r.times[t]);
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

std::string to_json(const komvos::AcResult& r) {
    std::string out = "{" + json_status(r) + ", \"frequencies\": " + json(r.frequencies) + ", \"voltages\": {";
    for (std::size_t n = 0; n < r.voltages.size(); ++n) out += (n ? ", " : "") + json(r.nodes[n]) + ": " + json(r.voltages[n]);
    out += "}, \"currents\": {";
    for (std::size_t k = 0; k < r.currents.size(); ++k) out += (k ? ", " : "") + json(r.parts[k]) + ": " + json(r.currents[k]);
    out += "}, \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
    return out;
}

std::string json(const std::vector<std::string>& names, const std::vector<komvos::Spectrum>& spectra) {
    std::string out = "{";
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& s = spectra[i];
        out += (i ? ", " : "") + json(names[i]) + ": {\"harmonics\": " + json(s.harmonics) + ", \"errors\": " + json(s.errors) + ", \"distortion\": " + json(s.distortion) +
               ", \"distortion_error\": " + json(s.distortion_error) + ", \"change\": " + json(s.change) + "}";
    }
    return out + "}";
}

std::string to_json(const komvos::FourierResult& r) {
    return "{" + json_status(r) + ", \"frequency\": " + json(r.frequency) + ", \"points\": " + std::to_string(r.points) + ", \"voltages\": " + json(r.nodes, r.voltages) +
           ", \"currents\": " + json(r.parts, r.currents) + "}";
}

double degrees(komvos::Complex v) { return std::arg(v) * 180.0 / std::numbers::pi; }

// One row per frequency: hertz, then amplitude (volts or amperes) and phase
// (degrees) for each signal.
void print_csv(const komvos::AcResult& r, const Lead& lead) {
    std::string header = lead.names + "frequency";
    for (const auto& n : r.nodes) header += ",V(" + n + "),V(" + n + ") degrees";
    for (const auto& p : r.parts) header += ",I(" + p + "),I(" + p + ") degrees";
    if (lead.heading) std::puts(header.c_str());
    for (std::size_t f = 0; f < r.frequencies.size(); ++f) {
        std::string row = lead.values + json(r.frequencies[f]);
        for (const auto* signals : {&r.voltages, &r.currents})
            for (const auto& s : *signals) row += "," + json(std::abs(s[f])) + "," + json(degrees(s[f]));
        std::puts(row.c_str());
    }
}

// One row per harmonic: its number and hertz, then amplitude (volts or amperes) and phase (degrees) for each signal.
void print_csv(const komvos::FourierResult& r, const Lead& lead) {
    std::string header = lead.names + "harmonic,frequency";
    for (const auto& n : r.nodes) header += ",V(" + n + "),V(" + n + ") degrees";
    for (const auto& p : r.parts) header += ",I(" + p + "),I(" + p + ") degrees";
    if (lead.heading) std::puts(header.c_str());
    for (std::size_t k = 0; !r.voltages.empty() && k < r.voltages[0].harmonics.size(); ++k) {
        std::string row = lead.values + std::to_string(k) + "," + json(static_cast<double>(k) * r.frequency);
        for (const auto* all : {&r.voltages, &r.currents})
            for (const auto& s : *all) row += "," + json(std::abs(s.harmonics[k])) + "," + json(degrees(s.harmonics[k]));
        std::puts(row.c_str());
    }
}

// Points without an answer are null.
std::string to_json(const komvos::DcSweepResult& r) {
    std::string out = "{" + json_status(r) + ", \"values\": " + json(r.values) + ", \"voltages\": {";
    for (std::size_t n = 0; n < r.voltages.size(); ++n) out += (n ? ", " : "") + json(r.nodes[n]) + ": " + json(r.voltages[n]);
    out += "}, \"currents\": {";
    for (std::size_t k = 0; k < r.currents.size(); ++k) out += (k ? ", " : "") + json(r.parts[k]) + ": " + json(r.currents[k]);
    return out + "}, \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
}

// One row per value. Points without an answer have empty cells.
void print_csv(const komvos::DcSweepResult& r, const Lead& lead) {
    std::string header = lead.names + "value";
    for (const auto& n : r.nodes) header += ",V(" + n + ")";
    for (const auto& p : r.parts) header += ",I(" + p + ")";
    if (lead.heading) std::puts(header.c_str());
    for (std::size_t i = 0; i < r.values.size(); ++i) {
        std::string row = lead.values + json(r.values[i]);
        for (const auto* signals : {&r.voltages, &r.currents})
            for (const auto& s : *signals) row += "," + (std::isfinite(s[i]) ? json(s[i]) : "");
        std::puts(row.c_str());
    }
}

std::string to_json(const komvos::DcResult& r) {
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
    out += "}, \"logic\": " + json(r.logic) + ", \"unknowns\": " + std::to_string(r.unknowns) + ", \"iterations\": " + std::to_string(r.iterations) +
           ", \"help\": " + json(std::string(to_string(r.help))) + ", \"equation_error\": " + json(r.equation_error) +
           ", \"kcl_error\": " + json(r.kcl_error) + ", \"estimated_error\": " + json(r.estimated_error) + "}";
    return out;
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

void print_text(const komvos::FourierResult& r) {
    print_status(r, stdout);
    if (r.status == komvos::Status::Failed) return;
    std::printf("\nHarmonics of %s in the last period\n\n  %-10s %14s %14s %14s %14s %16s\n", engineering(r.frequency, "Hz").c_str(), "", "average", "first", "second", "third", "distortion");
    const auto rows = [](const std::vector<std::string>& names, const std::vector<komvos::Spectrum>& all, const char* letter, const char* unit) {
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto& s = all[i];
            char percent[32] = "-";
            if (s.distortion <= s.distortion_error) std::snprintf(percent, sizeof percent, "under %.2g%%", 100.0 * s.distortion_error);
            else if (std::isfinite(s.distortion)) std::snprintf(percent, sizeof percent, "%.4g%%", 100.0 * s.distortion);
            std::printf("  %-10s %14s", (letter + ("(" + names[i]) + ")").c_str(), engineering(s.harmonics[0].real(), unit).c_str());
            for (std::size_t k = 1; k <= 3; ++k) std::printf(" %14s", engineering(std::abs(s.harmonics[k]), unit).c_str());
            std::printf(" %16s\n", percent);
        }
    };
    rows(r.nodes, r.voltages, "V", "V");
    rows(r.parts, r.currents, "I", "A");
    std::puts("\nAmplitudes are from the middle to the peak. Use --csv for every harmonic.");
}

void print_text(const komvos::DcSweepResult& r) {
    print_status(r, stdout);
    if (r.status == komvos::Status::Failed) return;
    std::printf("\n%zu points, %zu without an answer\n\n  %-10s %14s %14s\n", r.values.size(), r.failed, "", "lowest", "highest");
    const auto row = [](const std::string& name, const std::vector<double>& values, const char* unit) {
        double low = INFINITY, high = -INFINITY;
        for (double v : values)
            if (std::isfinite(v)) low = std::min(low, v), high = std::max(high, v);
        std::printf("  %-10s %14s %14s\n", name.c_str(), engineering(low, unit).c_str(), engineering(high, unit).c_str());
    };
    for (std::size_t n = 0; n < r.nodes.size(); ++n) row("V(" + r.nodes[n] + ")", r.voltages[n], "V");
    for (std::size_t k = 0; k < r.parts.size(); ++k) row("I(" + r.parts[k] + ")", r.currents[k], "A");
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

// Never reached: main refuses --csv for a single DC answer.
void print_csv(const komvos::DcResult&, const Lead&) {}

enum class Form { Text, Json, Csv };

// Solves every run with "solve", prints the results, and returns the exit code.
template <class Solve>
int print(const komvos::ParseResult& parsed, Form form, Solve&& solve) {
    using Result = decltype(solve(parsed.circuit));
    const bool many = parsed.step || parsed.tolerance, swept = many || parsed.dc;
    if (!parsed.ok()) {
        Result failed;
        failed.diagnostics = parsed.errors;
        if (form == Form::Json) std::puts(to_json(failed).c_str());
        else print_status(failed, form == Form::Csv ? stderr : stdout);
        return 1;
    }
    bool all_solved = true;
    Lead lead;
    if (form == Form::Json && swept) std::puts("{\"runs\": [");
    const auto all = komvos::runs(parsed);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const komvos::Circuit circuit = komvos::with_run(parsed.circuit, all[i]);
        const Result result = solve(circuit);
        const bool failed = result.status == komvos::Status::Failed;
        all_solved &= !failed;
        // The first tolerance run changes nothing, but its values belong in the table too.
        std::string values, title;
        lead.names = lead.values = "";
        for (const auto& [target, changed] : all.back().values) {
            double value = circuit.parts[target.part].value;
            if (const auto* dc = std::get_if<komvos::Dc>(&circuit.parts[target.part].waveform); dc && value == 0.0) value = dc->value;
            if (target.second) value = all[i].values[0].second;
            values += (values.empty() ? "" : ", ") + json(target.name) + ": " + json(value);
            title += (title.empty() ? "" : ", ") + target.name + " = " + engineering(value, "");
            lead.names += target.name.find(',') == std::string::npos ? target.name + "," : "\"" + target.name + "\",";
            lead.values += json(value) + ",";
        }
        if (form == Form::Json) {
            std::string text = to_json(result);
            if (swept) text = "{\"values_set\": {" + values + "}, " + text.substr(1) + (i + 1 < all.size() ? "," : "\n]}");
            std::puts(text.c_str());
        } else if (form == Form::Csv) {
            if (failed) print_status(result, stderr);
            else {
                print_csv(result, lead);
                lead.heading = false;
            }
        } else {
            if (many) std::printf("%s== %s\n", i ? "\n" : "", title.c_str());
            print_text(result);
        }
    }
    return all_solved ? 0 : 1;
}

std::optional<std::string> read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::string text(std::istreambuf_iterator<char>(file), {});
    if (!file.is_open() || file.bad()) return std::nullopt;
    return text;
}

std::string json(const std::vector<std::string>& words) {
    std::string out = "[";
    for (const auto& w : words) out += (out.size() > 1 ? ", " : "") + json(w);
    return out + "]";
}

std::string brief(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.6g", value);
    return text;
}

int list_models(const komvos::ImportedModels& all, bool as_json) {
    std::string out = "[";
    for (const auto& m : all.models) {
        std::string settings;
        if (as_json) {
            for (const auto& [name, value] : m.settings) settings += (settings.empty() ? "" : ", ") + json(name) + ": " + json(value);
            out += (out.size() > 1 ? ",\n " : "") + ("{\"name\": " + json(m.name)) + ", \"pins\": " + json(m.pins) + ", \"problem\": " + json(m.problem) + ", \"missing\": " + json(m.missing) +
                   ", \"unused\": " + json(m.unused) + ", \"settings\": {" + settings + "}, \"netlist\": " + json(m.netlist) + "}";
            continue;
        }
        std::string pins;
        for (const auto& pin : m.pins) pins += " " + pin;
        std::printf("%s%s\n", m.name.c_str(), m.problem.empty() ? pins.c_str() : (" cannot be used: " + m.problem).c_str());
        for (const auto& [name, value] : m.settings) settings += " " + name + "=" + brief(value);
        if (!settings.empty()) std::printf("  settings:%s\n", settings.c_str());
        for (const auto& line : m.missing) std::printf("  missing: %s\n", line.c_str());
        for (const auto& line : m.unused) std::printf("  no matter: %s\n", line.c_str());
    }
    if (as_json) std::puts((out + "]").c_str());
    if (!all.note.empty()) std::fprintf(stderr, "komvos: %s\n", all.note.c_str());
    return all.models.empty() ? 1 : 0;
}

// Puts the models of every .include line before the .end line, so that all other lines keep their numbers.
void include_models(std::string& text, const std::filesystem::path& folder) {
    std::istringstream lines(text);
    std::string out, models, line;
    bool included = false;
    std::size_t end = std::string::npos;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string command, name;
        words >> command;
        std::transform(command.begin(), command.end(), command.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        if (command == ".end" && end == std::string::npos) end = out.size();
        if (command == ".include") {
            std::getline(words >> std::ws, name);
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ' || name.back() == '"')) name.pop_back();
            if (!name.empty() && name.front() == '"') name.erase(0, 1);
            const auto file = read(folder / name);
            if (!file) {
                std::fprintf(stderr, "komvos: cannot read %s\n", (folder / name).string().c_str());
                out += line + "\n";  // for the parser to refuse
                continue;
            }
            for (const auto& m : komvos::read_models(*file).models) {
                models += m.netlist;
                if (!m.problem.empty()) std::fprintf(stderr, "komvos: %s: %s cannot be used: %s\n", name.c_str(), m.name.c_str(), m.problem.c_str());
                for (const auto& what : m.missing) std::fprintf(stderr, "komvos: %s: %s is approximate, %s\n", name.c_str(), m.name.c_str(), what.c_str());
            }
            line.clear();
            included = true;
        }
        out += line + "\n";
    }
    if (included) text = end == std::string::npos ? out + models : out.substr(0, end) + models + out.substr(end);
}

}  // namespace

// Exit code: 0 solved (perhaps with a warning), 1 if any run failed, 2 wrong usage.
int main(int argc, char** argv) {
    bool as_json = false, as_csv = false, models_only = false;
    komvos::DcSettings checks;
    std::string path;
    bool usage_ok = argc > 1;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") as_json = true;
        else if (arg == "--csv") as_csv = true;
        else if (arg == "--models") models_only = true;
        else if (arg == "--dense") checks.linear = komvos::LinearSolver::Dense;
        else if (arg == "--sparse") checks.linear = komvos::LinearSolver::Sparse;
        else if (path.empty() && (arg == "-" || !arg.starts_with("-"))) path = arg;
        else usage_ok = false;
    }
    if (!usage_ok || path.empty() || (as_json && as_csv)) {
        std::fputs("usage: komvos [--json | --csv] [--dense | --sparse] FILE\n  FILE is a netlist, or - to read standard input\n  --csv needs a .tran, .ac or .dc line in the netlist\n"
                   "  --models: say which parts a manufacturer's model file has, instead\n  --dense, --sparse: how to solve the equations, instead of choosing by size\n", stderr);
        return 2;
    }
    std::string text;
    if (path == "-") {
        text.assign(std::istreambuf_iterator<char>(std::cin), {});
    } else {
        const auto file = read(path);
        if (!file) {
            std::fprintf(stderr, "komvos: cannot read %s\n", path.c_str());
            return 2;
        }
        text = *file;
    }
    if (models_only) return list_models(komvos::read_models(text), as_json);
    include_models(text, std::filesystem::path(path).parent_path());
    const auto parsed = komvos::parse_netlist(text);
    const Form form = as_json ? Form::Json : as_csv ? Form::Csv : Form::Text;
    if (auto settings = komvos::transient_settings(parsed)) {
        settings->checks = checks;
        if (const auto four = komvos::fourier_settings(parsed)) return print(parsed, form, [&](const komvos::Circuit& c) { return komvos::solve_fourier(c, *settings, *four); });
        return print(parsed, form, [&](const komvos::Circuit& c) { return komvos::solve_transient(c, *settings); });
    }
    if (auto settings = komvos::ac_settings(parsed)) {
        settings->checks = checks;
        return print(parsed, form, [&](const komvos::Circuit& c) { return komvos::solve_ac(c, *settings); });
    }
    if (parsed.dc) {
        komvos::DcSweepSettings settings;
        settings.checks = checks;
        return print(parsed, form, [&](const komvos::Circuit& c) { return komvos::solve_dc_sweep(c, *parsed.dc, settings); });
    }
    if (as_csv) {
        std::fputs("komvos: --csv needs a .tran, .ac or .dc line in the netlist\n", stderr);
        return 2;
    }
    return print(parsed, form, [&](const komvos::Circuit& c) { return komvos::solve_dc(c, checks); });
}
