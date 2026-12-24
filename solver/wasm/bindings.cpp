// Browser bindings: turns a DcResult into a JavaScript object. No solver logic
// belongs here. Numbers are passed as Float64Array, not as text.
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <string>
#include <vector>

#include "komvos/dc.hpp"
#include "komvos/value.hpp"

using emscripten::val;

EMSCRIPTEN_DECLARE_VAL_TYPE(JsDcResult);

namespace {

// Copies the numbers out of WebAssembly memory, which may move when it grows.
val to_js(const std::vector<double>& numbers) {
    return val::global("Float64Array").new_(emscripten::typed_memory_view(numbers.size(), numbers.data()));
}

val to_js(const std::vector<std::string>& strings) { return val::array(strings); }

const char* kind_name(komvos::PartKind kind) {
    switch (kind) {
        case komvos::PartKind::Resistor: return "resistor";
        case komvos::PartKind::VoltageSource: return "voltage-source";
        case komvos::PartKind::CurrentSource: return "current-source";
    }
    return "?";
}

JsDcResult solve_dc(const std::string& netlist) {
    const komvos::DcResult r = komvos::solve_dc(netlist);

    val diagnostics = val::array();
    for (const auto& d : r.diagnostics) {
        val item = val::object();
        item.set("severity", std::string(d.severity == komvos::Severity::Error ? "error" : "warning"));
        item.set("code", std::string(to_string(d.code)));
        item.set("message", d.message);
        item.set("line", d.line);
        item.set("parts", to_js(d.parts));
        item.set("nodes", to_js(d.nodes));
        diagnostics.call<void>("push", item);
    }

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
    out.set("diagnostics", diagnostics);
    out.set("nodes", to_js(nodes));
    out.set("voltages", to_js(voltages));
    out.set("parts", to_js(parts));
    out.set("kinds", to_js(kinds));
    out.set("currents", to_js(currents));
    out.set("unknowns", static_cast<double>(r.unknowns));
    out.set("equationError", r.equation_error);
    out.set("kclError", r.kcl_error);
    out.set("estimatedError", r.estimated_error);
    return JsDcResult(out);
}

}  // namespace

EMSCRIPTEN_BINDINGS(komvos) {
    emscripten::register_optional<double>();
    // Lets the tests check that the page reads values exactly as the solver does.
    emscripten::function("parseValue", +[](const std::string& text) { return komvos::parse_value(text); });

    // Volts are relative to ground. Amperes are positive from a part's first
    // node to its second. nodes[i] goes with voltages[i], parts[i] with currents[i].
    emscripten::register_type<JsDcResult>("DcResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  kinds: ("resistor" | "voltage-source" | "current-source")[];
  currents: Float64Array<ArrayBuffer>;
  unknowns: number;
  equationError: number;
  kclError: number;
  estimatedError: number;
})");
    emscripten::function("solveDc", &solve_dc);
}
