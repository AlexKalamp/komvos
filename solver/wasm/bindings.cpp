// Browser bindings: turns results into JavaScript objects. No solver logic
// belongs here. Numbers are passed as Float64Array, not as text.
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <string>
#include <vector>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/transient.hpp"
#include "komvos/value.hpp"

using emscripten::val;

EMSCRIPTEN_DECLARE_VAL_TYPE(JsDcResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsTransientResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsAcResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsEquations);

namespace {

// Copies the numbers out of WebAssembly memory, which may move when it grows.
val to_js(const std::vector<double>& numbers) {
    return val::global("Float64Array").new_(emscripten::typed_memory_view(numbers.size(), numbers.data()));
}

val to_js(const std::vector<std::string>& strings) { return val::array(strings); }

const char* kind_name(komvos::PartKind kind) {
    switch (kind) {
        case komvos::PartKind::Resistor: return "resistor";
        case komvos::PartKind::Capacitor: return "capacitor";
        case komvos::PartKind::Inductor: return "inductor";
        case komvos::PartKind::VoltageSource: return "voltage-source";
        case komvos::PartKind::CurrentSource: return "current-source";
        case komvos::PartKind::Diode: return "diode";
        case komvos::PartKind::Npn: return "npn";
        case komvos::PartKind::OpAmp: return "opamp";
        case komvos::PartKind::Nmos: return "nmos";
        case komvos::PartKind::Pmos: return "pmos";
        case komvos::PartKind::Pnp: return "pnp";
        case komvos::PartKind::Switch: return "switch";
    }
    return "?";
}

val to_js(const std::vector<komvos::Diagnostic>& diagnostics) {
    val out = val::array();
    for (const auto& d : diagnostics) {
        val item = val::object();
        item.set("severity", std::string(d.severity == komvos::Severity::Error ? "error" : "warning"));
        item.set("code", std::string(to_string(d.code)));
        item.set("message", d.message);
        item.set("line", d.line);
        item.set("parts", to_js(d.parts));
        item.set("nodes", to_js(d.nodes));
        out.call<void>("push", item);
    }
    return out;
}

// All signals in one array, one after the other.
val to_js(const std::vector<std::vector<double>>& signals) {
    const std::size_t length = signals.empty() ? 0 : signals[0].size();
    val out = val::global("Float64Array").new_(static_cast<double>(signals.size() * length));
    for (std::size_t i = 0; i < signals.size(); ++i)
        out.call<void>("set", val(emscripten::typed_memory_view(length, signals[i].data())), static_cast<double>(i * length));
    return out;
}

// Real and imaginary part in turn, which is how C++ stores them.
val to_js(const std::vector<komvos::Complex>& numbers) {
    return val::global("Float64Array").new_(
        emscripten::typed_memory_view(2 * numbers.size(), reinterpret_cast<const double*>(numbers.data())));
}

val to_js(const std::vector<std::vector<komvos::Complex>>& signals) {
    std::vector<komvos::Complex> all;
    for (const auto& s : signals) all.insert(all.end(), s.begin(), s.end());
    return to_js(all);
}

// A .tran line overrides the other two. A stop of 0 lets the solver choose.
komvos::TransientSettings transient_settings(const komvos::ParseResult& parsed, double stop, bool steady) {
    komvos::TransientSettings settings;
    if (const auto from_netlist = komvos::transient_settings(parsed)) {
        settings = *from_netlist;
    } else {
        settings.stop = stop == 0.0 ? komvos::suggest_stop_time(parsed.circuit) : stop;
        settings.start = steady ? komvos::Start::SteadyState : komvos::Start::InitialConditions;
    }
    settings.max_points = 200'000;    // a few seconds
    settings.max_values = 5'000'000;  // 40 MB, copied once on its way to the page
    return settings;
}

JsAcResult solve_ac(const std::string& netlist, double start, double stop) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    komvos::AcResult r;
    if (!parsed.ok()) {
        r.diagnostics = parsed.errors;
    } else {
        komvos::AcSettings settings;
        if (const auto from_netlist = komvos::ac_settings(parsed)) {
            settings = *from_netlist;
        } else {
            settings.sweep = {komvos::AcCommand::Spacing::Decade, 20, start, stop};
            settings.curve_tolerance = 2e-3;
        }
        r = komvos::solve_ac(parsed.circuit, settings);
    }
    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("frequencies", to_js(r.frequencies));
    out.set("nodes", to_js(r.nodes));
    out.set("voltages", to_js(r.voltages));
    out.set("parts", to_js(r.parts));
    out.set("currents", to_js(r.currents));
    out.set("estimatedError", r.estimated_error);
    return JsAcResult(out);
}

JsEquations to_js(const komvos::Equations& e) {
    // Beyond this nobody can read the table, so do not send it.
    constexpr std::size_t readable = 12;
    std::vector<std::string> names, parts, helps;
    std::vector<double> voltage, rows, columns, changes, errors, limited, volts;
    std::vector<komvos::Complex> values;
    for (const auto& u : e.unknowns) {
        names.push_back(u.name);
        voltage.push_back(u.voltage ? 1.0 : 0.0);
    }
    if (e.unknowns.size() <= readable)
        for (const auto& entry : e.entries) {
            parts.push_back(entry.part);
            rows.push_back(static_cast<double>(entry.row));
            columns.push_back(static_cast<double>(entry.column));
            values.push_back(entry.value);
        }
    for (const auto& i : e.iterations) {
        helps.emplace_back(to_string(i.help));
        changes.push_back(i.change);
        errors.push_back(i.current_error);
        limited.push_back(i.limited ? 1.0 : 0.0);
        volts.insert(volts.end(), i.volts.begin(), i.volts.end());
    }
    val out = val::object();
    out.set("status", std::string(to_string(e.status)));
    out.set("diagnostics", to_js(e.diagnostics));
    out.set("names", to_js(names));
    out.set("isVoltage", to_js(voltage));
    out.set("readable", e.unknowns.size() <= readable);
    out.set("entryParts", to_js(parts));
    out.set("entryRows", to_js(rows));
    out.set("entryColumns", to_js(columns));
    out.set("entryValues", to_js(values));
    out.set("solution", to_js(e.solution));
    out.set("helps", to_js(helps));
    out.set("changes", to_js(changes));
    out.set("currentErrors", to_js(errors));
    out.set("limited", to_js(limited));
    out.set("iterationVolts", to_js(volts));
    out.set("time", e.time);
    out.set("step", e.step);
    out.set("trapezoidal", e.method == komvos::Method::Trapezoidal);
    return JsEquations(out);
}

template <class Explain>
JsEquations explain(const std::string& netlist, Explain&& how) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    if (parsed.ok()) return to_js(how(parsed));
    komvos::Equations failed;
    failed.diagnostics = parsed.errors;
    return to_js(failed);
}

JsEquations explain_dc(const std::string& netlist) {
    return explain(netlist, [](const auto& parsed) { return komvos::explain_dc(parsed.circuit); });
}
JsEquations explain_ac(const std::string& netlist, double frequency) {
    return explain(netlist, [&](const auto& parsed) { return komvos::explain_ac(parsed.circuit, frequency); });
}
JsEquations explain_transient(const std::string& netlist, double stop, bool steady, double time) {
    return explain(netlist, [&](const auto& parsed) {
        return komvos::explain_transient(parsed.circuit, transient_settings(parsed, stop, steady), time);
    });
}

JsTransientResult solve_transient(const std::string& netlist, double stop, bool steady) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    komvos::TransientResult r;
    komvos::TransientSettings settings;
    if (!parsed.ok()) {
        r.diagnostics = parsed.errors;
    } else {
        settings = transient_settings(parsed, stop, steady);
        r = komvos::solve_transient(parsed.circuit, settings);
    }
    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("stop", settings.stop);
    out.set("times", to_js(r.times));
    out.set("nodes", to_js(r.nodes));
    out.set("voltages", to_js(r.voltages));
    out.set("parts", to_js(r.parts));
    out.set("currents", to_js(r.currents));
    out.set("kclError", r.kcl_error);
    out.set("voltageError", r.voltage_error);
    out.set("currentError", r.current_error);
    return JsTransientResult(out);
}

JsDcResult solve_dc(const std::string& netlist) {
    const komvos::DcResult r = komvos::solve_dc(netlist);

    std::vector<std::string> nodes, parts, kinds;
    std::vector<double> voltages, currents;
    for (const auto& v : r.voltages) {
        nodes.push_back(v.node);
        voltages.push_back(v.volts);
    }
    for (const auto& c : r.currents) {
        parts.push_back(c.part);
        kinds.emplace_back(kind_name(c.kind));
        currents.push_back(c.amperes);
    }

    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("nodes", to_js(nodes));
    out.set("voltages", to_js(voltages));
    out.set("parts", to_js(parts));
    out.set("kinds", to_js(kinds));
    out.set("currents", to_js(currents));
    out.set("unknowns", static_cast<double>(r.unknowns));
    out.set("equationError", r.equation_error);
    out.set("kclError", r.kcl_error);
    out.set("estimatedError", r.estimated_error);
    out.set("iterations", r.iterations);
    return JsDcResult(out);
}

}  // namespace

EMSCRIPTEN_BINDINGS(komvos) {
    emscripten::register_optional<double>();
    // Lets the tests check that the page reads values exactly as the solver does.
    emscripten::function("parseValue", +[](const std::string& text) { return komvos::parse_value(text); });

    // Volts are relative to ground. Amperes are positive from a part's first
    // node to its second. A transistor has three entries, "Q1.c", "Q1.b" and
    // "Q1.e", each positive into its terminal. nodes[i] goes with voltages[i], parts[i] with currents[i].
    emscripten::register_type<JsDcResult>("DcResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  kinds: ("resistor" | "capacitor" | "inductor" | "voltage-source" | "current-source" | "diode" | "npn" | "pnp" | "nmos" | "pmos" | "opamp" | "switch")[];
  currents: Float64Array<ArrayBuffer>;
  unknowns: number;
  equationError: number;
  kclError: number;
  estimatedError: number;
  iterations: number;
})");
    emscripten::function("solveDc", &solve_dc);

    // times.length values per signal: node i has voltages[i * times.length + t].
    // stop is in seconds; 0 lets the solver choose, and the result says what it
    // chose. steady starts from the DC solution. A .tran line overrides both.
    emscripten::register_type<JsTransientResult>("TransientResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  stop: number;
  times: Float64Array<ArrayBuffer>;
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  currents: Float64Array<ArrayBuffer>;
  kclError: number;
  voltageError: number;
  currentError: number;
})");
    emscripten::function("solveTransient(netlist, stop, steady)", &solve_transient);

    // Amplitude and phase as complex numbers: signal i at frequency f has its real
    // part at 2 * (i * frequencies.length + f), and its imaginary part next to it.
    // start and stop are in hertz. An .ac line overrides both.
    emscripten::register_type<JsAcResult>("AcResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  frequencies: Float64Array<ArrayBuffer>;
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  currents: Float64Array<ArrayBuffer>;
  estimatedError: number;
})");
    emscripten::function("solveAc(netlist, start, stop)", &solve_ac);

    // The equations A x = b behind an answer. See komvos/explain.hpp. Entry k adds
    // entryValues[2k] + j entryValues[2k + 1] at a row and column; the column after
    // the last unknown is b. If not readable, there are too many to list.
    emscripten::register_type<JsEquations>("Equations", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  names: string[];
  isVoltage: Float64Array<ArrayBuffer>;
  readable: boolean;
  entryParts: string[];
  entryRows: Float64Array<ArrayBuffer>;
  entryColumns: Float64Array<ArrayBuffer>;
  entryValues: Float64Array<ArrayBuffer>;
  solution: Float64Array<ArrayBuffer>;
  helps: ("none" | "gmin-stepping" | "source-stepping" | "settling")[];
  changes: Float64Array<ArrayBuffer>;
  currentErrors: Float64Array<ArrayBuffer>;
  limited: Float64Array<ArrayBuffer>;
  iterationVolts: Float64Array<ArrayBuffer>;
  time: number;
  step: number;
  trapezoidal: boolean;
})");
    emscripten::function("explainDc(netlist)", &explain_dc);
    emscripten::function("explainAc(netlist, frequency)", &explain_ac);
    emscripten::function("explainTransient(netlist, stop, steady, time)", &explain_transient);
}
