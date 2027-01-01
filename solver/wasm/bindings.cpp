// Browser bindings: turns results into JavaScript objects. No solver logic
// belongs here. Numbers are passed as Float64Array, not as text.
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <optional>
#include <string>
#include <vector>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/fourier.hpp"
#include "komvos/import.hpp"
#include "komvos/live.hpp"
#include "komvos/sweep.hpp"
#include "komvos/transient.hpp"
#include "komvos/value.hpp"

using emscripten::val;

EMSCRIPTEN_DECLARE_VAL_TYPE(JsDcResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsTransientResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsAcResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsEquations);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsRuns);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsDcSweepResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsFourierResult);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsImportedModels);
EMSCRIPTEN_DECLARE_VAL_TYPE(JsStrings);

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
        case komvos::PartKind::LogicOutput: return "logic-output";
        case komvos::PartKind::OutputStage: return "output-stage";
        case komvos::PartKind::VoltageByVoltage: return "voltage-by-voltage";
        case komvos::PartKind::CurrentByVoltage: return "current-by-voltage";
        case komvos::PartKind::CurrentByCurrent: return "current-by-current";
        case komvos::PartKind::VoltageByCurrent: return "voltage-by-current";
        case komvos::PartKind::Pin: return "pin";
        case komvos::PartKind::VoltageByFormula: return "voltage-by-formula";
        case komvos::PartKind::CurrentByFormula: return "current-by-formula";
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

// Every pin of every chip, with the times at which it turned over.
val to_js(const std::vector<komvos::LogicTrace>& traces) {
    val out = val::array();
    for (const auto& t : traces) {
        val item = val::object();
        item.set("pin", t.part + "." + t.pin);
        item.set("first", t.first);
        item.set("changes", to_js(t.changes));
        out.call<void>("push", item);
    }
    return out;
}

JsImportedModels to_js(const komvos::ImportedModels& all) {
    static constexpr const char* kinds[] = {"diode", "npn", "pnp", "nmos", "pmos", "opamp", "circuit"};
    val models = val::array();
    for (const auto& m : all.models) {
        val item = val::object(), settings = val::array();
        for (const auto& [name, value] : m.settings) {
            val setting = val::object();
            setting.set("name", name);
            setting.set("value", value);
            settings.call<void>("push", setting);
        }
        item.set("settings", settings);
        item.set("source", m.source);
        item.set("name", m.name);
        item.set("original", m.original);
        item.set("kind", std::string(kinds[static_cast<int>(m.kind)]));
        item.set("circuit", m.circuit);
        item.set("pins", to_js(m.pins));
        item.set("netlist", m.netlist);
        item.set("problem", m.problem);
        item.set("missing", to_js(m.missing));
        item.set("unused", to_js(m.unused));
        item.set("notice", m.notice);
        models.call<void>("push", item);
    }
    val out = val::object();
    out.set("models", models);
    out.set("note", all.note);
    return JsImportedModels(out);
}

JsImportedModels read_models(const std::string& text) { return to_js(komvos::read_models(text)); }

// changes: name, value, name, value and so on.
JsImportedModels read_model(const std::string& text, const std::string& original, const JsStrings& changes) {
    const auto words = emscripten::vecFromJSArray<std::string>(changes);
    std::vector<std::pair<std::string, std::string>> settings;
    for (std::size_t i = 0; i + 1 < words.size(); i += 2) settings.emplace_back(words[i], words[i + 1]);
    return to_js(komvos::ImportedModels{{komvos::read_model(text, original, settings)}, ""});
}

// Reads a netlist and gives it the part values of one of its runs. See komvos/sweep.hpp.
komvos::ParseResult parse_run(const std::string& netlist, double run) {
    komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    if (!parsed.ok()) return parsed;
    const auto all = komvos::runs(parsed);
    parsed.circuit = komvos::with_run(parsed.circuit, all.at(static_cast<std::size_t>(run)));
    return parsed;
}

// A .tran line overrides the other two. A stop of 0 lets the solver choose, for all runs together.
komvos::TransientSettings transient_settings(const komvos::ParseResult& parsed, double stop, bool steady) {
    komvos::TransientSettings settings;
    if (const auto from_netlist = komvos::transient_settings(parsed)) {
        settings = *from_netlist;
    } else {
        settings.stop = stop == 0.0 ? komvos::suggest_stop_time(parsed.circuit, komvos::runs(parsed)) : stop;
        settings.start = steady ? komvos::Start::SteadyState : komvos::Start::InitialConditions;
    }
    settings.max_points = 200'000;    // a few seconds
    // 40 MB, copied once on its way to the page. Several runs share twice that.
    const std::size_t count = komvos::runs(parsed).size();
    settings.max_values = count == 1 ? 5'000'000 : 10'000'000 / count;
    return settings;
}

JsAcResult solve_ac(const std::string& netlist, double start, double stop, double run) {
    const komvos::ParseResult parsed = parse_run(netlist, run);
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
JsEquations explain(const std::string& netlist, double run, Explain&& how) {
    const komvos::ParseResult parsed = parse_run(netlist, run);
    if (parsed.ok()) return to_js(how(parsed));
    komvos::Equations failed;
    failed.diagnostics = parsed.errors;
    return to_js(failed);
}

// value: of what a .dc line sweeps, to look at one point of it. It is reached as in the sweep.
JsEquations explain_dc(const std::string& netlist, double value, double run) {
    return explain(netlist, run, [&](const auto& parsed) {
        return parsed.dc ? komvos::explain_dc_sweep(parsed.circuit, *parsed.dc, value) : komvos::explain_dc(parsed.circuit);
    });
}
JsEquations explain_ac(const std::string& netlist, double frequency, double run) {
    return explain(netlist, run, [&](const auto& parsed) { return komvos::explain_ac(parsed.circuit, frequency); });
}
JsEquations explain_transient(const std::string& netlist, double stop, bool steady, double time, double run) {
    return explain(netlist, run, [&](const auto& parsed) {
        return komvos::explain_transient(parsed.circuit, transient_settings(parsed, stop, steady), time);
    });
}

JsTransientResult to_js(const komvos::TransientResult& r, double stop) {
    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("stop", stop);
    out.set("times", to_js(r.times));
    out.set("nodes", to_js(r.nodes));
    out.set("voltages", to_js(r.voltages));
    out.set("parts", to_js(r.parts));
    out.set("currents", to_js(r.currents));
    out.set("logic", to_js(r.logic));
    out.set("kclError", r.kcl_error);
    out.set("voltageError", r.voltage_error);
    out.set("currentError", r.current_error);
    return JsTransientResult(out);
}

// See komvos/live.hpp.
class Live {
public:
    Live(const std::string& netlist, double span, bool steady) {
        const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
        if (!parsed.ok()) {
            refused_ = parsed.errors;
            return;
        }
        komvos::TransientSettings settings;
        span_ = settings.stop = span == 0.0 ? komvos::suggest_stop_time(parsed.circuit) : span;
        settings.start = steady ? komvos::Start::SteadyState : komvos::Start::InitialConditions;
        run_.emplace(parsed.circuit, settings);
    }

    JsTransientResult advance(double until, double tries) {
        if (run_) return to_js(run_->advance(until, static_cast<std::size_t>(tries)), span_);
        komvos::TransientResult failed;
        failed.diagnostics = refused_;
        return to_js(failed, span_);
    }

    bool change(const std::string& netlist) {
        const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
        return run_ && parsed.ok() && run_->change(parsed.circuit);
    }

    void set_span(double seconds) {
        span_ = seconds;
        if (run_) run_->set_span(seconds);
    }

    double time() const { return run_ ? run_->time() : 0.0; }

private:
    std::optional<komvos::LiveRun> run_;
    std::vector<komvos::Diagnostic> refused_;
    double span_ = 0.0;
};

JsTransientResult solve_transient(const std::string& netlist, double stop, bool steady, double run) {
    const komvos::ParseResult parsed = parse_run(netlist, run);
    komvos::TransientResult r;
    komvos::TransientSettings settings;
    if (!parsed.ok()) {
        r.diagnostics = parsed.errors;
    } else {
        settings = transient_settings(parsed, stop, steady);
        r = komvos::solve_transient(parsed.circuit, settings);
    }
    return to_js(r, settings.stop);
}

JsFourierResult solve_fourier(const std::string& netlist, double stop, bool steady, double frequency) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    komvos::FourierResult r;
    if (!parsed.ok()) {
        r.diagnostics = parsed.errors;
    } else {
        komvos::TransientSettings settings;
        settings.stop = stop;
        settings.start = steady ? komvos::Start::SteadyState : komvos::Start::InitialConditions;
        // None of the points leaves for the page, so there can be more of them than in a transient.
        settings.max_points = 400'000;
        settings.max_values = 15'000'000;
        komvos::FourierSettings wanted;
        wanted.frequency = frequency;
        r = komvos::solve_fourier(parsed.circuit, settings, wanted);
    }
    std::vector<std::vector<komvos::Complex>> volts, amperes;
    std::vector<double> distortions, errors, shares;
    const auto take = [&](const std::vector<komvos::Spectrum>& all, std::vector<std::vector<komvos::Complex>>& into) {
        for (const auto& s : all) {
            into.push_back(s.harmonics);
            distortions.push_back(s.distortion);
            errors.push_back(s.distortion_error);
            shares.insert(shares.end(), s.errors.begin(), s.errors.end());
        }
    };
    take(r.voltages, volts);
    take(r.currents, amperes);
    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("fundamental", r.frequency);
    out.set("from", r.from);
    out.set("to", r.to);
    out.set("nodes", to_js(r.nodes));
    out.set("voltages", to_js(volts));
    out.set("parts", to_js(r.parts));
    out.set("currents", to_js(amperes));
    out.set("errors", to_js(shares));
    out.set("distortions", to_js(distortions));
    out.set("distortionErrors", to_js(errors));
    return JsFourierResult(out);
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
    out.set("logic", to_js(r.logic));
    out.set("unknowns", static_cast<double>(r.unknowns));
    out.set("equationError", r.equation_error);
    out.set("kclError", r.kcl_error);
    out.set("estimatedError", r.estimated_error);
    out.set("iterations", r.iterations);
    return JsDcResult(out);
}

JsDcSweepResult solve_dc_sweep(const std::string& netlist, double run) {
    const komvos::ParseResult parsed = parse_run(netlist, run);
    komvos::DcSweepResult r;
    if (!parsed.ok()) r.diagnostics = parsed.errors;
    else if (parsed.dc) r = komvos::solve_dc_sweep(parsed.circuit, *parsed.dc);
    val out = val::object();
    out.set("status", std::string(to_string(r.status)));
    out.set("diagnostics", to_js(r.diagnostics));
    out.set("values", to_js(r.values));
    out.set("failed", static_cast<double>(r.failed));
    out.set("nodes", to_js(r.nodes));
    out.set("voltages", to_js(r.voltages));
    out.set("parts", to_js(r.parts));
    out.set("currents", to_js(r.currents));
    out.set("estimatedError", r.estimated_error);
    return JsDcSweepResult(out);
}

JsRuns list_runs(const std::string& netlist) {
    const komvos::ParseResult parsed = komvos::parse_netlist(netlist);
    std::vector<std::string> names;
    std::vector<double> values;
    std::size_t count = 1;
    if (parsed.ok()) {
        const auto all = komvos::runs(parsed);
        count = all.size();
        for (const auto& [target, value] : all.back().values) names.push_back(target.name);
        for (const auto& run : all)
            for (const auto& [target, value] : run.values) values.push_back(value);
    }
    val out = val::object();
    out.set("count", static_cast<double>(count));
    out.set("names", to_js(names));
    out.set("values", to_js(values));
    return JsRuns(out);
}

}  // namespace

EMSCRIPTEN_BINDINGS(komvos) {
    emscripten::register_optional<double>();
    // Lets the tests check that the page reads values exactly as the solver does.
    emscripten::function("parseValue", +[](const std::string& text) { return komvos::parse_value(text); });

    // Volts are relative to ground. Amperes are positive from a part's first
    // node to its second. A transistor has three entries, "Q1.c", "Q1.b" and
    // "Q1.e", each positive into its terminal. nodes[i] goes with voltages[i], parts[i] with currents[i].
    // logic has every pin of every chip, such as "U1.q": 0 or 1 at the start, and when it changed, in seconds.
    emscripten::register_type<JsDcResult>("DcResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  kinds: ("resistor" | "capacitor" | "inductor" | "voltage-source" | "current-source" | "diode" | "npn" | "pnp" | "nmos" | "pmos" | "opamp" | "switch" | "logic-output")[];
  currents: Float64Array<ArrayBuffer>;
  logic: { pin: string; first: boolean; changes: Float64Array<ArrayBuffer> }[];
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
  logic: { pin: string; first: boolean; changes: Float64Array<ArrayBuffer> }[];
  kclError: number;
  voltageError: number;
  currentError: number;
})");
    emscripten::function("solveTransient(netlist, stop, steady, run)", &solve_transient);

    // A transient without an end. span: how much time a screen shows, in seconds; 0 lets the solver choose, and
    // each piece says which as its stop. Call delete() when done.
    emscripten::class_<Live>("LiveRun")
        .constructor<const std::string&, double, bool>()
        // The new points up to a time, or after this many tries at a step.
        .function("advance(until, tries)", &Live::advance)
        // False if the run cannot go on with this circuit.
        .function("change(netlist)", &Live::change)
        .function("setSpan(seconds)", &Live::set_span)
        .function("time", &Live::time);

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
    emscripten::function("solveAc(netlist, start, stop, run)", &solve_ac);

    // A DC sweep, for a netlist with a .dc line. Signals as in a transient. NaN where there is no answer.
    emscripten::register_type<JsDcSweepResult>("DcSweepResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  values: Float64Array<ArrayBuffer>;
  failed: number;
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  currents: Float64Array<ArrayBuffer>;
  estimatedError: number;
})");
    emscripten::function("solveDcSweep(netlist, run)", &solve_dc_sweep);

    // The harmonics of one period of a transient, the last. fundamental is their basic frequency in hertz, and from and
    // to say which period, in seconds. A signal has one complex number for each multiple of that frequency,
    // from 0 (its average) on, written as in AcResult. errors has one number for each of those, the voltages first.
    // distortions and distortionErrors have one for each signal: a share, so 0.01 is 1%, and NaN without a wave.
    // stop 0 lets the solver choose.
    emscripten::register_type<JsFourierResult>("FourierResult", R"({
  status: "solved" | "warning" | "failed";
  diagnostics: { severity: "error" | "warning"; code: string; message: string; line: number; parts: string[]; nodes: string[] }[];
  fundamental: number;
  from: number;
  to: number;
  nodes: string[];
  voltages: Float64Array<ArrayBuffer>;
  parts: string[];
  currents: Float64Array<ArrayBuffer>;
  errors: Float64Array<ArrayBuffer>;
  distortions: Float64Array<ArrayBuffer>;
  distortionErrors: Float64Array<ArrayBuffer>;
})");
    emscripten::function("solveFourier(netlist, stop, steady, frequency)", &solve_fourier);

    // What a manufacturer's model file has in it. See komvos/import.hpp.
    emscripten::register_type<JsImportedModels>("ImportedModels", R"({
  models: {
    name: string;
    original: string;
    kind: "diode" | "npn" | "pnp" | "nmos" | "pmos" | "opamp" | "circuit";
    circuit: boolean;
    pins: string[];
    netlist: string;
    problem: string;
    missing: string[];
    unused: string[];
    settings: { name: string; value: number }[];
    source: string;
    notice: string;
  }[];
  note: string;
})");
    emscripten::register_type<JsStrings>("string[]");
    emscripten::function("readModels(text)", &read_models);
    emscripten::function("readModel(source, original, changes)", &read_model);

    // The runs that a .step or .mc line asks for; one without. The functions here take the number of a
    // run, from 0. values holds names.length numbers per run, but none for the first run of .mc, in which
    // every part is as given.
    emscripten::register_type<JsRuns>("Runs", R"({ count: number; names: string[]; values: Float64Array<ArrayBuffer> })");
    emscripten::function("listRuns(netlist)", &list_runs);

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
    emscripten::function("explainDc(netlist, value, run)", &explain_dc);
    emscripten::function("explainAc(netlist, frequency, run)", &explain_ac);
    emscripten::function("explainTransient(netlist, stop, steady, time, run)", &explain_transient);
}
