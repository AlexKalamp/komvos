// Browser bindings: turns results into JavaScript objects. No solver logic
// belongs here. Numbers are passed as Float64Array, not as text.
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <string>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/transient.hpp"
#include "komvos/value.hpp"

using emscripten::val;

EMSCRIPTEN_DECLARE_VAL_TYPE(JsDcResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsTransientResult);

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

JsTransientResult solve_transient(const std::string& netlist, double stop, bool steady) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    komvos::TransientResult r;
    komvos::TransientSettings settings;
    if (!parsed.ok()) {
        r.diagnostics = parsed.errors;
    } else {
        if (const auto from_netlist = komvos::transient_settings(parsed)) {
            settings = *from_netlist;
        } else {
            settings.stop = stop == 0.0 ? komvos::suggest_stop_time(parsed.circuit) : stop;
            settings.start = steady ? komvos::Start::SteadyState : komvos::Start::InitialConditions;
        }
        settings.max_values = 5'000'000;  // 40 MB, copied once on its way to the page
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
  kinds: ("resistor" | "capacitor" | "inductor" | "voltage-source" | "current-source" | "diode" | "npn")[];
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
}
