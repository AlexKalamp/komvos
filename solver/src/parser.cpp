#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <utility>

#include "coils.hpp"
#include "komvos/formula.hpp"
#include "komvos/netlist.hpp"
#include "komvos/value.hpp"

namespace komvos {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

bool is_name(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::vector<std::string_view> split(std::string_view line) {
    constexpr std::string_view blanks = " \t\r";
    std::vector<std::string_view> tokens;
    std::size_t start = line.find_first_not_of(blanks);
    while (start != std::string_view::npos) {
        const std::size_t end = std::min(line.find_first_of(blanks, start), line.size());
        tokens.push_back(line.substr(start, end - start));
        start = line.find_first_not_of(blanks, end);
    }
    return tokens;
}

struct ChipType {
    const char* name;  // in a .model line
    ChipKind kind;
    std::vector<const char*> inputs, outputs;  // in the order of the pins; not for a timer
};
const std::vector<ChipType>& chip_types() {
    static const std::vector<ChipType> all{
        {"NOT", ChipKind::Not, {"a"}, {"q"}},           {"SCHMITT", ChipKind::Schmitt, {"a"}, {"q"}},
        {"AND", ChipKind::And, {"a", "b"}, {"q"}},      {"OR", ChipKind::Or, {"a", "b"}, {"q"}},
        {"NAND", ChipKind::Nand, {"a", "b"}, {"q"}},    {"NOR", ChipKind::Nor, {"a", "b"}, {"q"}},
        {"XOR", ChipKind::Xor, {"a", "b"}, {"q"}},      {"DFF", ChipKind::DFlipFlop, {"d", "clk", "r"}, {"q", "nq"}},
        {"JKFF", ChipKind::JkFlipFlop, {"j", "k", "clk", "r"}, {"q", "nq"}},
        {"COUNTER", ChipKind::Counter, {"clk", "r"}, {"q0", "q1", "q2", "q3"}},
        {"TIMER", ChipKind::Timer, {"gnd", "trig", "out", "reset", "ctrl", "thr", "dis", "vcc"}, {}}};
    return all;
}

std::string quoted(std::string_view s) { return "'" + std::string(s) + "'"; }

class Parser {
public:
    ParseResult run(std::string_view text) {
        read_structure(text);
        read_content(circuits_.front());
        if (result_.circuit.parts.empty() && wanted_chips_.empty() && result_.errors.empty()) {
            line_ = 0;
            error(Code::EmptyCircuit, "the circuit has no parts");
        }
        if (four_line_ != 0 && !result_.tran) {
            line_ = four_line_;
            error(Code::Syntax, ".four needs a .tran line, whose waves it takes apart");
        }
        attach_models();
        attach_couplings();
        attach_sweeps();
        attach_changes();
        attach_controls();
        add_series_resistance();
        add_chips();
        std::stable_sort(result_.errors.begin(), result_.errors.end(),
                         [](const Diagnostic& p, const Diagnostic& q) { return p.line < q.line; });
        return std::move(result_);
    }

private:
    struct Line {
        std::string_view text;  // without its comment
        int number;
    };
    // What a netlist consists of: the circuit itself and its subcircuits.
    struct Definition {
        std::string name;
        std::vector<std::string> pins;
        std::vector<Line> lines;
        std::size_t outer = 0;  // the one it was written in, as an index in circuits_
        bool read = false;      // whether its models are
        int line = 0;
    };
    // Where the lines being read end up. A subcircuit is read again for each part that uses it.
    struct Place {
        std::size_t definition = 0;
        std::string prefix;  // of the names of parts and nodes, such as "X1."
        std::map<std::string, NodeId> nodes{{"0", ground}, {"gnd", ground}};
    };

    // Sorts the lines by the subcircuit they belong to.
    void read_structure(std::string_view text) {
        circuits_.emplace_back();
        std::vector<std::size_t> open{0};
        bool ended = false;
        while (!text.empty()) {
            const std::size_t end = std::min(text.find('\n'), text.size());
            std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            ++line_;
            line = line.substr(0, line.find(';'));
            const auto tokens = split(line);
            if (tokens.empty() || tokens[0].front() == '*') continue;
            if (ended) {
                error(Code::Syntax, "text after .end would be ignored: move it above .end or remove it");
                break;
            }
            const std::string command = lower(tokens[0]);
            if (command == ".subckt") {
                circuits_.push_back({tokens.size() > 1 ? std::string(tokens[1]) : "", {}, {}, open.back(), false, line_});
                open.push_back(circuits_.size() - 1);
                read_pins(tokens);
            } else if (command == ".ends") {
                if (open.size() == 1) error(Code::Syntax, ".ends without a .subckt before it");
                else if (tokens.size() > 1 && lower(tokens[1]) != lower(circuits_[open.back()].name))
                    error(Code::Syntax, ".ends " + std::string(tokens[1]) + ": the subcircuit that ends here is " + circuits_[open.back()].name);
                if (open.size() > 1) open.pop_back();
            } else if (command == ".end" && tokens.size() == 1) {
                ended = true;
            } else {
                circuits_[open.back()].lines.push_back({line, line_});
            }
        }
        for (std::size_t i = 1; i < open.size(); ++i) {
            line_ = circuits_[open[i]].line;
            error(Code::Syntax, "subcircuit " + circuits_[open[i]].name + " has no .ends line");
        }
    }

    void read_pins(const std::vector<std::string_view>& tokens) {
        Definition& d = circuits_.back();
        if (tokens.size() < 3 || !is_name(tokens[1])) return error(Code::Syntax, "expected '.subckt name pin pin ...', as in .subckt FILTER in out");
        for (std::size_t i = 1; i + 1 < circuits_.size(); ++i)
            if (circuits_[i].outer == d.outer && lower(circuits_[i].name) == lower(d.name))
                return error(Code::DuplicateName, "subcircuit " + d.name + " is already defined on line " + std::to_string(circuits_[i].line));
        for (std::size_t i = 2; i < tokens.size(); ++i) {
            if (!is_name(tokens[i]) || lower(tokens[i]) == "0" || lower(tokens[i]) == "gnd")
                return error(Code::Syntax, "subcircuit " + d.name + ": " + quoted(tokens[i]) + " is not a valid pin name: use letters, digits or '_', and not 0 or gnd, which is ground everywhere");
            if (std::any_of(d.pins.begin(), d.pins.end(), [&](const std::string& pin) { return lower(pin) == lower(tokens[i]); }))
                return error(Code::Syntax, "subcircuit " + d.name + " has the pin " + std::string(tokens[i]) + " twice");
            d.pins.emplace_back(tokens[i]);
        }
    }

    // Into the place at hand.
    void read_content(Definition& d) {
        const bool inside = place_.definition != 0, first = !std::exchange(d.read, true);
        for (const Line& l : d.lines) {
            line_ = l.number;
            const auto tokens = split(l.text);
            if (tokens[0].front() != '.') read_part(tokens, l.text);
            else if (!inside) read_command(tokens, l.text);
            else if (lower(tokens[0]) != ".model") error(Code::Unsupported, quoted(tokens[0]) + " cannot be used inside a subcircuit: only .model and .subckt can");
            else if (first) read_model(l.text);
            if (full_) return;
        }
    }

    // The nearest subcircuit of this name, from the one being read outwards. 0 for none.
    std::size_t find_circuit(std::string_view name) const {
        for (std::size_t scope = place_.definition;; scope = circuits_[scope].outer) {
            for (std::size_t i = 1; i < circuits_.size(); ++i)
                if (circuits_[i].outer == scope && lower(circuits_[i].name) == lower(name)) return i;
            if (scope == 0) return 0;
        }
    }

    // X1 a b NAME: everything in the subcircuit once more, under names that begin with "X1.".
    void read_call(const std::string& name, const std::vector<std::string_view>& tokens, std::size_t index) {
        const Definition& d = circuits_[index];
        const std::size_t given = tokens.size() - 2;
        if (given != d.pins.size()) {
            std::string pins;
            for (const std::string& pin : d.pins) pins += (pins.empty() ? "" : " ") + pin;
            return error(Code::Syntax, name + ": " + d.name + " has " + std::to_string(d.pins.size()) + (d.pins.size() == 1 ? " pin (" : " pins (") + pins + "), and " +
                                       std::to_string(given) + (given == 1 ? " node is given" : " nodes are given"), {name});
        }
        for (const std::size_t open : calls_)
            if (open == index) return error(Code::InvalidValue, name + ": subcircuit " + d.name + " contains itself, so it would never end", {name});
        if (calls_.size() >= most_levels) return give_up("the circuit has more than " + std::to_string(most_levels) + " subcircuits inside each other");
        Place inner{index, name + ".", {{"0", ground}, {"gnd", ground}}};
        for (std::size_t i = 0; i < given; ++i) {
            if (!is_name(tokens[i + 1])) return error(Code::Syntax, name + ": " + quoted(tokens[i + 1]) + " is not a valid node name: use letters, digits or '_'", {name});
            NodeId at = node(tokens[i + 1]);
            if (calls_.empty()) {  // drawn by the user, who wants to know its currents
                Part pin;
                pin.kind = PartKind::Pin;
                pin.name = inner.prefix + d.pins[i];
                pin.a = at;
                pin.b = at = result_.circuit.nodes.size();
                pin.line = line_;
                result_.circuit.nodes.push_back(pin.name);
                result_.circuit.parts.push_back(std::move(pin));
            }
            inner.nodes[lower(d.pins[i])] = at;
        }
        const int line = line_;
        std::swap(place_, inner);
        calls_.push_back(index);
        read_content(circuits_[index]);
        calls_.pop_back();
        std::swap(place_, inner);
        line_ = line;
    }

    // A subcircuit of two of the next, which has two of the next, and so on.
    bool too_large() {
        constexpr std::size_t most = 20'000;
        if (result_.circuit.parts.size() < most) return false;
        give_up("the circuit has more than " + std::to_string(most) + " parts, counting those in its subcircuits");
        return true;
    }

    // Reads no further, and says only why.
    void give_up(const std::string& why) {
        if (std::exchange(full_, true)) return;
        result_.errors.clear();
        error(Code::TooLarge, why);
    }

    struct Sweep {  // or .change
        std::string command;
        std::vector<std::string_view> words;  // what follows it
        int line;
        std::string_view text = {};  // the whole line
    };

    void error(Code code, std::string message, std::vector<std::string> parts = {}) {
        result_.errors.push_back({Severity::Error, code, std::move(message), line_, std::move(parts), {}});
    }

    void read_command(const std::vector<std::string_view>& tokens, std::string_view line) {
        const std::string command = lower(tokens[0]);
        if (tokens.size() == 1 && command == ".op") return;
        if (command == ".tran") return read_tran(tokens);
        if (command == ".ac") return read_ac(tokens);
        if (command == ".dc" || command == ".step" || command == ".mc") {
            const auto same = [&](const Sweep& s) { return s.command == command || (s.command != ".dc" && command != ".dc"); };
            if (std::any_of(sweeps_.begin(), sweeps_.end(), same))
                error(Code::Syntax, command == ".dc" ? "use one .dc line only; .step repeats it for other values" : "use one .step or .mc line only");
            else
                sweeps_.push_back({command, {tokens.begin() + 1, tokens.end()}, line_});
            return;
        }
        if (command == ".change") {
            changes_.push_back({command, {tokens.begin() + 1, tokens.end()}, line_, line});
            return;
        }
        if (command == ".four") {
            if (four_line_ != 0) error(Code::Syntax, "use one .four line only");
            four_line_ = line_;
            const auto frequency = tokens.size() == 2 ? parse_value(tokens[1]) : std::nullopt;
            if (tokens.size() != 2) error(Code::Syntax, "expected '.four frequency', as in .four 1k");
            else if (!frequency || !(*frequency > 0.0)) error(Code::InvalidValue, ".four: the frequency must be greater than zero, as in .four 1k");
            else result_.four = *frequency;
            return;
        }
        if (command == ".model") return read_model(line);
        error(Code::Unsupported, quoted(tokens[0]) + " is not supported: only .model, .tran, .four, .ac, .dc, .step, .mc, .change, .subckt, .ends, .op and .end are");
    }

    void read_tran(const std::vector<std::string_view>& tokens) {
        const bool uic = tokens.size() == 4 && lower(tokens[3]) == "uic";
        if (tokens.size() != 3 && !uic) return error(Code::Syntax, "expected '.tran step stop' or '.tran step stop uic'");
        const auto step = parse_value(tokens[1]), stop = parse_value(tokens[2]);
        if (!step || !stop || *step <= 0.0 || *stop <= 0.0)
            return error(Code::InvalidValue, ".tran: the step and stop time must be greater than zero, as in .tran 1u 5m");
        if (result_.ac) return error(Code::Syntax, "use either .tran or .ac, not both");
        result_.tran = TranCommand{*step, *stop, uic};
    }

    void read_ac(const std::vector<std::string_view>& tokens) {
        const std::string spacing = tokens.size() == 5 ? lower(tokens[1]) : "";
        if (spacing != "dec" && spacing != "oct" && spacing != "lin")
            return error(Code::Syntax, "expected '.ac dec points start stop', with dec, oct or lin");
        const auto points = parse_value(tokens[2]), start = parse_value(tokens[3]), stop = parse_value(tokens[4]);
        if (!points || *points < 1.0 || *points > 1e9 || *points != std::floor(*points))
            return error(Code::InvalidValue, ".ac: " + quoted(tokens[2]) + " is not a whole number of points");
        if (!start || !stop || *start <= 0.0 || *stop < *start)
            return error(Code::InvalidValue, ".ac: the frequencies must be greater than zero and rising, as in .ac dec 10 1 1meg");
        if (result_.tran) return error(Code::Syntax, "use either .tran or .ac, not both");
        result_.ac = AcCommand{spacing == "dec"   ? AcCommand::Spacing::Decade
                               : spacing == "oct" ? AcCommand::Spacing::Octave
                                                  : AcCommand::Spacing::Linear,
                               static_cast<std::size_t>(*points), *start, *stop};
    }

    // .model name type(key=value key=value), where the brackets are optional.
    void read_model(std::string_view line) {
        const std::string form = "expected '.model name D(IS=value N=value ...)', '.model name NPN(IS=value BF=value BR=value ...)', '.model name NMOS(VTO=value KP=value LAMBDA=value ...)', the same with PNP or PMOS, '.model name OPAMP(GAIN=value LOW=value HIGH=value ...)', or '.model name NAND(VDD=value ROUT=value TD=value)' and the same for other logic";
        const auto words = split(line);
        if (words.size() < 2 || !is_name(words[1])) return error(Code::Syntax, ".model: " + form);
        const std::string name(words[1]);
        const auto [it, added] = models_.emplace(std::pair(place_.definition, lower(name)), NamedModel{});
        if (!added) return error(Code::DuplicateName, "model " + name + " is already defined on line " + std::to_string(it->second.line));
        NamedModel& model = it->second;
        model.line = line_;

        const std::size_t open = line.find('('), close = line.find(')');
        const bool brackets = open != line.npos || close != line.npos;
        if (brackets && (open == line.npos || close == line.npos || close < open || !split(line.substr(close + 1)).empty() ||
                         line.find('(', open + 1) != line.npos))
            return error(Code::Syntax, "model " + name + ": " + form);
        std::string text;
        for (char c : line) {
            if (c == '(' || c == ')' || c == ',') text += ' ';
            else if (c == '=') text += " = ";
            else text += c;
        }
        const auto tokens = split(text);
        if (tokens.size() < 3) return error(Code::Syntax, "model " + name + ": " + form);
        const std::string type = lower(tokens[2]);
        const bool diode = type == "d", transistor = type == "npn" || type == "pnp", opamp = type == "opamp", mosfet = type == "nmos" || type == "pmos";
        const auto chip = std::find_if(chip_types().begin(), chip_types().end(), [&](const ChipType& t) { return lower(t.name) == type; });
        const bool logic = chip != chip_types().end(), timer = logic && chip->kind == ChipKind::Timer;
        if (!diode && !transistor && !opamp && !mosfet && !logic) {
            std::string known;
            for (const ChipType& t : chip_types()) known += std::string(&t == &chip_types().back() ? " and " : ", ") + t.name;
            return error(Code::Unsupported, "model " + name + ": " + quoted(tokens[2]) + " is not supported: only D, NPN, PNP, NMOS, PMOS, OPAMP" + known + " are");
        }
        if (logic) model.chip = &*chip;
        if (timer) model.delay = 100e-9, model.resistance = 10.0;
        else if (logic) model.resistance = 50.0;
        if (!logic) model.kind = diode ? PartKind::Diode : type == "npn" ? PartKind::Npn : type == "pnp" ? PartKind::Pnp : opamp ? PartKind::OpAmp : type == "nmos" ? PartKind::Nmos : PartKind::Pmos;
        Model& v = model.values;
        if (transistor) {
            v.saturation = 1e-16;
            v.junction = v.collector_junction = {0.0, 0.75, 0.33};
        }
        enum class Allowed { Positive, NotNegative, Any, Grading, Corner };
        struct Parameter {
            const char* key;
            double* target;
            Allowed allowed;
        };
        const std::vector<Parameter> parameters =
            timer ? std::vector<Parameter>{{"ROUT", &model.resistance, Allowed::Positive}, {"TD", &model.delay, Allowed::Positive}}
            : logic ? std::vector<Parameter>{{"VDD", &model.supply, Allowed::Positive}, {"ROUT", &model.resistance, Allowed::Positive}, {"TD", &model.delay, Allowed::Positive}}
            : diode ? std::vector<Parameter>{{"IS", &v.saturation, Allowed::Positive}, {"N", &v.emission, Allowed::Positive},
                                           {"RS", &model.resistance, Allowed::NotNegative}, {"BV", &v.breakdown, Allowed::Positive},
                                           {"IBV", &v.breakdown_current, Allowed::Positive},
                                           {"TT", &v.transit, Allowed::NotNegative}, {"CJO", &v.junction.capacitance, Allowed::NotNegative},
                                           {"VJ", &v.junction.potential, Allowed::Positive}, {"M", &v.junction.grading, Allowed::Grading},
                                           {"FC", &v.junction.corner, Allowed::Corner}}
            : transistor ? std::vector<Parameter>{{"IS", &v.saturation, Allowed::Positive}, {"BF", &v.forward_gain, Allowed::Positive},
                                                  {"BR", &v.reverse_gain, Allowed::Positive},
                                                  {"NF", &v.forward_emission, Allowed::Positive}, {"NR", &v.reverse_emission, Allowed::Positive},
                                                  {"VAF", &v.forward_early, Allowed::NotNegative}, {"VAR", &v.reverse_early, Allowed::NotNegative},
                                                  {"IKF", &v.forward_knee, Allowed::NotNegative}, {"IKR", &v.reverse_knee, Allowed::NotNegative},
                                                  {"ISE", &v.emitter_leak, Allowed::NotNegative}, {"NE", &v.emitter_leak_emission, Allowed::Positive},
                                                  {"ISC", &v.collector_leak, Allowed::NotNegative}, {"NC", &v.collector_leak_emission, Allowed::Positive},
                                                  {"RB", &model.base_resistance, Allowed::NotNegative}, {"RC", &model.collector_resistance, Allowed::NotNegative},
                                                  {"RE", &model.emitter_resistance, Allowed::NotNegative},
                                                  {"XTF", &v.transit_growth, Allowed::NotNegative}, {"VTF", &v.transit_voltage, Allowed::NotNegative},
                                                  {"ITF", &v.transit_current, Allowed::NotNegative}, {"FC", &v.junction.corner, Allowed::Corner},
                                                  {"TF", &v.transit, Allowed::NotNegative}, {"TR", &v.reverse_transit, Allowed::NotNegative},
                                                  {"CJE", &v.junction.capacitance, Allowed::NotNegative},
                                                  {"VJE", &v.junction.potential, Allowed::Positive}, {"MJE", &v.junction.grading, Allowed::Grading},
                                                  {"CJC", &v.collector_junction.capacitance, Allowed::NotNegative},
                                                  {"VJC", &v.collector_junction.potential, Allowed::Positive}, {"MJC", &v.collector_junction.grading, Allowed::Grading}}
            : mosfet ? std::vector<Parameter>{{"VTO", &v.threshold, Allowed::Any}, {"KP", &v.transconductance, Allowed::Positive},
                                              {"LAMBDA", &v.modulation, Allowed::NotNegative},
                                              {"CGS", &v.gate_source, Allowed::NotNegative}, {"CGD", &v.gate_drain, Allowed::NotNegative}}
                     : std::vector<Parameter>{{"GAIN", &v.gain, Allowed::Positive}, {"LOW", &v.low, Allowed::Any}, {"HIGH", &v.high, Allowed::Any},
                                              {"GBW", &v.bandwidth, Allowed::Positive}, {"SR", &v.slew, Allowed::Positive},
                                              {"ROUT", &model.resistance, Allowed::NotNegative}, {"IMAX", &v.most_current, Allowed::Positive},
                                              {"VOS", &v.offset, Allowed::Any}};
        if (tokens.size() % 3 != 0) return error(Code::Syntax, "model " + name + ": " + form);
        for (std::size_t i = 3; i < tokens.size(); i += 3) {
            if (tokens[i + 1] != "=") return error(Code::Syntax, "model " + name + ": " + form);
            const std::string key = lower(tokens[i]) == "cj0" ? "cjo" : lower(tokens[i]);
            const auto wanted = std::find_if(parameters.begin(), parameters.end(), [&](const Parameter& p) { return lower(p.key) == key; });
            if (wanted == parameters.end()) {
                std::string known;
                for (const Parameter& p : parameters) known += (known.empty() ? "" : &p == &parameters.back() ? " and " : ", ") + std::string(p.key);
                return error(Code::Unsupported, "model " + name + ": " + quoted(tokens[i]) + " is not supported: only " + known + " are");
            }
            const auto value = parse_value(tokens[i + 2]);
            if (!value) return error(Code::InvalidValue, "model " + name + ": " + quoted(tokens[i + 2]) + " is not a valid value: use forms like 100, 10f or 1.5");
            const auto refuse = [&](const char* why) { return error(Code::InvalidValue, "model " + name + ": " + wanted->key + why); };
            if (wanted->allowed == Allowed::Positive && (*value <= 0.0 || !std::isfinite(1.0 / *value))) return refuse(" must be greater than zero");
            if (wanted->allowed == Allowed::NotNegative && *value < 0.0) return refuse(" cannot be negative");
            if (wanted->allowed == Allowed::Grading && !(*value >= 0.0 && *value <= 0.9)) return refuse(" must be from 0 to 0.9");
            if (wanted->allowed == Allowed::Corner && !(*value >= 0.0 && *value <= 0.95)) return refuse(" must be from 0 to 0.95");
            *wanted->target = *value;
        }
        v.collector_junction.corner = v.junction.corner;
        if (opamp && !(model.values.low < model.values.high))
            error(Code::InvalidValue, "model " + name + ": LOW must be below HIGH; left out, they are -15 and 15");
        if (v.slew > 0.0 && v.bandwidth == 0.0) error(Code::InvalidValue, "model " + name + ": SR needs GBW, the gain-bandwidth, as well");
        if (v.most_current > 0.0 && model.resistance == 0.0) error(Code::InvalidValue, "model " + name + ": IMAX needs ROUT, the output resistance, as well");
    }

    // After the last line, because the source may come after the part that follows it.
    void attach_controls() {
        auto& parts = result_.circuit.parts;
        for (const auto& [index, source] : wanted_controls_) {
            line_ = parts[index].line;
            const auto it = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return lower(p.name) == lower(source); });
            if (it != parts.end() && it->kind == PartKind::VoltageSource) {
                parts[index].control = static_cast<std::size_t>(it - parts.begin());
                continue;
            }
            const std::string name = parts[index].name.substr(0, parts[index].name.find(".i"));  // of the source that has it in a formula
            if (it != parts.end()) error(Code::UnknownPart, name + ": it can only follow the current through a voltage source, not " + it->name + "; put a source of 0 V in series and use that", {name});
            else if (part_lines_.count(lower(source)) == 0) error(Code::UnknownPart, name + ": there is no voltage source " + quoted(source), {name});
        }
    }

    // As for a subcircuit: the nearest one.
    auto find_model(const std::string& name, std::size_t scope) const {
        for (;; scope = circuits_[scope].outer) {
            const auto it = models_.find({scope, lower(name)});
            if (it != models_.end() || scope == 0) return it;
        }
    }

    // After the last line, because a model may come after the parts that use it.
    void attach_models() {
        for (const auto& [index, model, scope] : wanted_models_) {
            Part& part = result_.circuit.parts[index];
            const char* wanted = part.kind == PartKind::Diode ? "a diode (D)" : is_bipolar(part) ? "a transistor (NPN or PNP)" : part.kind == PartKind::OpAmp ? "an op-amp (OPAMP)" : "a MOSFET (NMOS or PMOS)";
            const auto it = find_model(model, scope);
            line_ = part.line;
            // Only the model says which kind of MOSFET or bipolar transistor this is.
            if (is_mosfet(part) && it != models_.end() && it->second.kind == PartKind::Pmos) part.kind = PartKind::Pmos;
            if (is_bipolar(part) && it != models_.end() && it->second.kind == PartKind::Pnp) part.kind = PartKind::Pnp;
            if (it == models_.end())
                error(Code::UnknownModel, part.name + ": there is no .model line for " + quoted(model), {part.name});
            else if (it->second.chip || (it->second.kind && *it->second.kind != part.kind))
                error(Code::UnknownModel, part.name + ": " + quoted(model) + " is not " + wanted + " model",
                      {part.name});
            else {
                part.model = it->second.values;
                const NamedModel& m = it->second;
                if (m.resistance > 0.0) series_.push_back({index, m.resistance});
                if (m.base_resistance > 0.0) series_.push_back({index, m.base_resistance, 'b'});
                if (m.collector_resistance > 0.0) series_.push_back({index, m.collector_resistance, 'c'});
                if (m.emitter_resistance > 0.0) series_.push_back({index, m.emitter_resistance, 'e'});
            }
        }
    }

    // A timer is three equal resistors that divide its supply, two comparators, and three switches:
    // from the output to either supply pin, and from the discharge pin to ground.
    void add_timer(Chip& chip, const std::vector<NodeId>& pin, double ohms) {
        const NodeId gnd = pin[0], trig = pin[1], out = pin[2], reset = pin[3], ctrl = pin[4], thr = pin[5], dis = pin[6], vcc = pin[7];
        Circuit& circuit = result_.circuit;
        const NodeId third = circuit.nodes.size();
        circuit.nodes.push_back(chip.name + ".third");
        const auto add = [&](PartKind kind, const char* name, NodeId a, NodeId b, double value) {
            Part p;
            p.kind = kind;
            p.name = chip.name + "." + name;
            p.a = a;
            p.b = b;
            p.value = value;
            p.line = chip.line;
            circuit.parts.push_back(std::move(p));
            return circuit.parts.size() - 1;
        };
        constexpr double divider = 5e3, off = 1e12;  // ohms
        add(PartKind::Resistor, "top", vcc, ctrl, divider);
        add(PartKind::Resistor, "middle", ctrl, third, divider);
        add(PartKind::Resistor, "bottom", third, gnd, divider);
        const std::size_t up = add(PartKind::Switch, "up", vcc, out, off), down = add(PartKind::Switch, "down", out, gnd, ohms);
        const std::size_t discharge = add(PartKind::Switch, "discharge", dis, gnd, ohms);
        // The first two compare with the divider. A reset is any voltage below about 0.7 V, as in a real one.
        chip.inputs = {{"trig", trig, third, 0.0, 0.0}, {"thr", thr, ctrl, 0.0, 0.0}, {"reset", reset, gnd, 0.7, 0.7}};
        chip.outputs = {{"out", {{up, ohms, off}, {down, off, ohms}, {discharge, off, ohms}}}};
        chip.supply = 0.0;
    }

    // Last, because the parts of a chip go after all others.
    void add_chips() {
        for (const WantedChip& w : wanted_chips_) {
            line_ = w.line;
            const auto it = models_.find({0, lower(w.model)});
            if (it == models_.end()) {
                error(Code::UnknownModel, w.name + ": there is no .model line for " + quoted(w.model), {w.name});
                continue;
            }
            const NamedModel& model = it->second;
            if (!model.chip) {
                if (model.kind) error(Code::UnknownModel, w.name + ": " + quoted(w.model) + " is not a logic model, such as NAND", {w.name});
                continue;  // a model with an error of its own has been reported
            }
            const ChipType& type = *model.chip;
            if (w.pins.size() != type.inputs.size() + type.outputs.size()) {
                std::string form = w.name;
                for (const auto* pins : {&type.inputs, &type.outputs})
                    for (const char* pin : *pins) form += std::string(" ") + pin;
                error(Code::Syntax, w.name + ": expected '" + form + " " + w.model + "', because " + w.model + " is a " + type.name, {w.name});
                continue;
            }
            Chip chip;
            chip.name = w.name;
            chip.kind = type.kind;
            chip.delay = model.delay;
            chip.pins = w.pins;
            chip.line = w.line;
            if (type.kind == ChipKind::Timer) {
                add_timer(chip, w.pins, model.resistance);
            } else {
                chip.supply = model.supply;
                const bool remembers = type.kind == ChipKind::Schmitt;
                for (std::size_t i = 0; i < type.inputs.size(); ++i)
                    chip.inputs.push_back({type.inputs[i], w.pins[i], ground, chip.supply * (remembers ? 2.0 / 3.0 : 0.5), chip.supply * (remembers ? 1.0 / 3.0 : 0.5)});
                for (std::size_t i = 0; i < type.outputs.size(); ++i) {
                    Part p;
                    p.kind = PartKind::LogicOutput;
                    p.name = w.name + "." + type.outputs[i];
                    p.a = w.pins[type.inputs.size() + i];
                    p.value = model.resistance;
                    p.line = w.line;
                    chip.outputs.push_back({type.outputs[i], {{result_.circuit.parts.size(), chip.supply, 0.0}}});
                    result_.circuit.parts.push_back(std::move(p));
                }
            }
            result_.circuit.chips.push_back(std::move(chip));
        }
    }

    // Also after the last line, because the coils may come after their coupling.
    void attach_couplings() {
        Circuit& circuit = result_.circuit;
        const auto fits = result_.errors.size();
        for (const WantedCoupling& w : wanted_couplings_) {
            line_ = w.line;
            const auto find = [&](const std::string& coil) -> std::optional<std::size_t> {
                for (std::size_t k = 0; k < circuit.parts.size(); ++k)
                    if (circuit.parts[k].kind == PartKind::Inductor && lower(circuit.parts[k].name) == lower(coil)) return k;
                error(Code::UnknownPart, w.name + ": there is no coil " + quoted(coil), {w.name});
                return std::nullopt;
            };
            const auto first = find(w.first), second = find(w.second);
            if (!first || !second) continue;
            const auto same = std::find_if(circuit.couplings.begin(), circuit.couplings.end(), [&](const Coupling& c) {
                return std::minmax(c.first, c.second) == std::minmax(*first, *second);
            });
            if (same != circuit.couplings.end()) {
                error(Code::DuplicateName, w.name + ": " + w.first + " and " + w.second + " are already coupled on line " + std::to_string(same->line), {w.name});
                continue;
            }
            const double mutual = w.strength * std::sqrt(circuit.parts[*first].value) * std::sqrt(circuit.parts[*second].value);
            circuit.couplings.push_back({w.name, *first, *second, mutual, w.line});
        }
        if (result_.errors.size() != fits) return;
        for (const auto& group : coupled_coils(circuit)) {
            if (group.possible()) continue;
            std::vector<std::string> names;
            std::string list;
            for (const Coupling& c : circuit.couplings)
                if (std::find(group.coils.begin(), group.coils.end(), c.first) != group.coils.end()) {
                    list += (names.empty() ? "" : ", ") + c.name;
                    names.push_back(c.name);
                    line_ = c.line;
                }
            error(Code::InvalidValue, "the couplings " + list + " contradict each other: two coils that are both close to a third must be close to "
                                      "each other as well; couple every pair", std::move(names));
        }
    }

    // Puts a resistor inside each part that has one. New parts go last, so that indices stay valid.
    void add_series_resistance() {
        Circuit& circuit = result_.circuit;
        for (const auto& [index, ohms, terminal] : series_) {
            // Behind the cathode of a diode, the second end of a coil, the output of an op-amp or a terminal of a transistor.
            Part& part = circuit.parts[index];
            NodeId& end = part.kind == PartKind::OpAmp || terminal == 'e' ? part.c : terminal == 'c' ? part.a : part.b;
            Part resistor;
            resistor.name = part.name + ".r" + terminal;
            resistor.line = part.line;
            resistor.value = ohms;
            // Some files give microohms. That current would drown in the rounding of two almost equal voltages,
            // so solve for it, as for a closed switch: see Mna.
            if (ohms < 1e-3) resistor.kind = PartKind::Switch;
            resistor.a = circuit.nodes.size();
            resistor.b = end;
            if (part.model.most_current > 0.0) {
                resistor.kind = PartKind::OutputStage;
                resistor.model.most_current = part.model.most_current;
            }
            circuit.nodes.push_back(resistor.name);
            end = resistor.a;
            circuit.parts.push_back(std::move(resistor));
        }
    }

    // Also after the last line, for the same reason.
    void attach_sweeps() {
        // .dc first: the others may not change the same part.
        std::stable_sort(sweeps_.begin(), sweeps_.end(), [](const Sweep& p, const Sweep& q) { return p.command == ".dc" && q.command != ".dc"; });
        for (const Sweep& s : sweeps_) {
            line_ = s.line;
            if (s.command == ".dc") attach_dc(s.words);
            else if (s.command == ".step") attach_step(s.words);
            else attach_tolerance(s.words);
        }
    }

    void attach_changes() {
        for (const Sweep& c : changes_) {
            line_ = c.line;
            attach_change(c);
        }
        std::stable_sort(result_.changes.begin(), result_.changes.end(), [](const Change& p, const Change& q) { return p.time < q.time; });
    }

    void attach_change(const Sweep& c) {
        const char* const form = "expected '.change time name=value', as in .change 2m R1=4.7k or .change 2m S1=CLOSED";
        // The value of a source may have spaces, so work with the line itself.
        const std::string_view rest = c.words.size() < 2 ? "" : c.text.substr(static_cast<std::size_t>(c.words[1].data() - c.text.data()));
        const std::size_t equals = rest.find('=');
        if (equals == rest.npos || split(rest.substr(0, equals)).size() != 1 || split(rest.substr(equals + 1)).empty()) return error(Code::Syntax, form);
        if (!result_.tran) return error(Code::Syntax, ".change needs a .tran line: only there does time pass");
        Change out;
        const auto time = parse_value(c.words[0]);
        if (!time) return error(Code::InvalidValue, ".change: " + quoted(c.words[0]) + " is not a valid time: use forms like 100u or 2m");
        if (!(*time > 0.0 && *time < result_.tran->stop)) return error(Code::InvalidValue, ".change: the time must be after the start and before the stop time");
        out.time = *time;
        const auto t = target(".change", split(rest.substr(0, equals))[0], false);
        if (!t) return;
        out.target = *t;
        const Part& part = result_.circuit.parts[t->part];
        const std::string_view text = rest.substr(equals + 1);
        const auto words = split(text);
        if (part.kind == PartKind::Switch) {
            const std::string position = words.size() == 1 ? lower(words[0]) : "";
            if (position != "open" && position != "closed") return error(Code::InvalidValue, ".change: " + part.name + " is a switch, so it can become OPEN or CLOSED", {part.name});
            out.closed = position == "closed";
        } else if (part.kind == PartKind::VoltageSource || part.kind == PartKind::CurrentSource) {
            if (!read_waveform(part.name, text, part.name + "=value", out.waveform)) return;
        } else {
            const auto value = words.size() == 1 ? parse_value(words[0]) : std::nullopt;
            if (!value) {
                const std::string_view shown(words.front().data(), static_cast<std::size_t>(words.back().data() + words.back().size() - words.front().data()));
                return error(Code::InvalidValue, ".change: " + quoted(shown) + " is not a valid value: use forms like 100, 4.7k, 10m or 1meg");
            }
            if (!fits(".change", *t, *value)) return;
            out.value = *value;
        }
        result_.changes.push_back(std::move(out));
    }

    // A part, or POT(R1,R2). fixed: a sine or pulse has more than one number, so it cannot be changed.
    std::optional<SweepTarget> target(const std::string& command, std::string_view text, bool fixed) {
        const auto find = [&](std::string_view name) -> std::optional<std::size_t> {
            const auto& parts = result_.circuit.parts;
            const auto it = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return lower(p.name) == lower(name); });
            if (it != parts.end()) return static_cast<std::size_t>(it - parts.begin());
            const auto chip = std::find_if(wanted_chips_.begin(), wanted_chips_.end(), [&](const WantedChip& c) { return lower(c.name) == lower(name); });
            if (chip != wanted_chips_.end()) {
                error(Code::Unsupported, command + ": " + chip->name + " is a logic chip, and nothing about it can be changed here", {chip->name});
                return std::nullopt;
            }
            // Unless the part was there, but wrong: that has been reported.
            if (part_lines_.count(lower(name)) == 0) error(Code::UnknownPart, command + ": there is no part " + quoted(name));
            return std::nullopt;
        };
        if (lower(text.substr(0, 4)) == "pot(") {
            const std::size_t comma = text.find(',');
            if (text.back() != ')' || comma == text.npos) {
                error(Code::Syntax, command + ": expected 'POT(resistor,resistor)' without spaces");
                return std::nullopt;
            }
            const auto first = find(text.substr(4, comma - 4)), second = find(text.substr(comma + 1, text.size() - comma - 2));
            if (!first || !second) return std::nullopt;
            const auto& parts = result_.circuit.parts;
            if (*first == *second || parts[*first].kind != PartKind::Resistor || parts[*second].kind != PartKind::Resistor) {
                error(Code::Unsupported, command + ": a potentiometer is made of two resistors");
                return std::nullopt;
            }
            return SweepTarget{"POT(" + parts[*first].name + "," + parts[*second].name + ")", *first, *second};
        }
        const auto index = find(text);
        if (!index) return std::nullopt;
        const Part& part = result_.circuit.parts[*index];
        const bool source = part.kind == PartKind::VoltageSource || part.kind == PartKind::CurrentSource;
        if (command == ".change") {
            if (source || part.kind == PartKind::Resistor || part.kind == PartKind::Switch) return SweepTarget{part.name, *index, std::nullopt};
            error(Code::Unsupported, command + ": only resistors, potentiometers, switches and sources can change during a run, not " + part.name, {part.name});
            return std::nullopt;
        }
        if (!source && part.kind != PartKind::Resistor && part.kind != PartKind::Capacitor && part.kind != PartKind::Inductor) {
            error(Code::Unsupported, command + ": only resistors, capacitors, coils and sources can be changed, not " + part.name, {part.name});
            return std::nullopt;
        }
        if (source && fixed && !std::holds_alternative<Dc>(part.waveform)) {
            error(Code::Unsupported, command + ": " + part.name + " is a sine or pulse; only a source with a steady value can be changed", {part.name});
            return std::nullopt;
        }
        return SweepTarget{part.name, *index, std::nullopt};
    }

    // Whether the target can have this value. Reports it if not.
    bool fits(const std::string& command, const SweepTarget& t, double value) {
        const PartKind kind = result_.circuit.parts[t.part].kind;
        if (t.second ? value >= 0.0 && value <= 100.0 : kind == PartKind::VoltageSource || kind == PartKind::CurrentSource || (value > 0.0 && std::isfinite(1.0 / value)))
            return true;
        error(Code::InvalidValue, command + ": " + t.name + (t.second ? " must stay from 0 to 100 percent" : " must stay above zero"));
        return false;
    }

    void attach_dc(const std::vector<std::string_view>& words) {
        if (words.size() != 4) return error(Code::Syntax, "expected '.dc name start stop step', as in .dc V1 0 5 0.1");
        if (result_.tran || result_.ac) return error(Code::Syntax, "use only one of .dc, .tran and .ac");
        const auto t = target(".dc", words[0], false);
        if (!t) return;
        const auto start = parse_value(words[1]), stop = parse_value(words[2]), step = parse_value(words[3]);
        if (!start || !stop || !step) return error(Code::InvalidValue, ".dc: use values like 0, 5, 100m or 4.7k");
        if (*step == 0.0 || (*start != *stop && (*stop > *start) != (*step > 0.0)))
            return error(Code::InvalidValue, ".dc: the step must lead from the start to the stop, so it is negative if the stop is lower");
        if (fits(".dc", *t, *start) && fits(".dc", *t, *stop)) result_.dc = DcCommand{*t, *start, *stop, *step};
    }

    // Whether .dc already changes this part, or a part of this potentiometer.
    bool swept(const SweepTarget& t) const {
        if (!result_.dc) return false;
        const SweepTarget& d = result_.dc->target;
        return d.part == t.part || d.second == t.part || (t.second && (d.part == *t.second || d.second == t.second));
    }

    void attach_step(const std::vector<std::string_view>& words) {
        if (words.size() < 3 || lower(words[1]) != "list") return error(Code::Syntax, "expected '.step name list value value ...', as in .step R1 list 1k 2k 5k");
        const auto t = target(".step", words[0], true);
        if (!t) return;
        if (swept(*t)) return error(Code::Syntax, ".step: " + t->name + " is already swept by .dc");
        StepCommand out{*t, {}};
        for (std::size_t i = 2; i < words.size(); ++i) {
            const auto value = parse_value(words[i]);
            if (!value) return error(Code::InvalidValue, ".step: " + quoted(words[i]) + " is not a valid value: use forms like 100, 4.7k, 10m or 1meg");
            if (!fits(".step", *t, *value)) return;
            out.values.push_back(*value);
        }
        result_.step = std::move(out);
    }

    void attach_tolerance(const std::vector<std::string_view>& words) {
        if (words.size() < 3) return error(Code::Syntax, "expected '.mc runs seed name=percent ...', as in .mc 100 1 R1=5 C1=10");
        const auto runs = parse_value(words[0]), seed = parse_value(words[1]);
        if (!runs || *runs < 1.0 || *runs > 1e5 || *runs != std::floor(*runs)) return error(Code::InvalidValue, ".mc: the number of runs must be a whole number from 1 to 100000");
        if (!seed || *seed < 0.0 || *seed > 4294967295.0 || *seed != std::floor(*seed)) return error(Code::InvalidValue, ".mc: the seed must be a whole number, zero or more");
        ToleranceCommand out{static_cast<std::size_t>(*runs), static_cast<std::uint32_t>(*seed), {}};
        for (std::size_t i = 2; i < words.size(); ++i) {
            const std::size_t equals = words[i].find('=');
            if (equals == words[i].npos) return error(Code::Syntax, ".mc: expected name=percent, as in R1=5");
            const auto t = target(".mc", words[i].substr(0, equals), true);
            if (!t) return;
            std::string_view percent = words[i].substr(equals + 1);
            if (percent.ends_with('%')) percent.remove_suffix(1);
            const auto value = parse_value(percent);
            if (!value || !(*value > 0.0 && *value < 100.0)) return error(Code::InvalidValue, ".mc: the tolerance of " + t->name + " must be above 0 and below 100 percent");
            if (t->second) return error(Code::Unsupported, ".mc: a slider has no tolerance; its two resistors can have one");
            if (swept(*t)) return error(Code::Syntax, ".mc: " + t->name + " is already swept by .dc");
            if (std::any_of(out.parts.begin(), out.parts.end(), [&](const auto& p) { return p.target.name == t->name; }))
                return error(Code::DuplicateName, ".mc: " + t->name + " is listed twice");
            out.parts.push_back({*t, *value / 100.0});
        }
        result_.tolerance = std::move(out);
    }

    void read_coupling(const std::string& name, const std::vector<std::string_view>& tokens) {
        if (tokens.size() != 4) return error(Code::Syntax, name + ": expected '" + name + " coil coil coupling', as in K1 L1 L2 0.98", {name});
        const auto strength = parse_value(tokens[3]);
        if (!strength) return bad_value(name, tokens[3]);
        if (!(*strength > 0.0 && *strength < 1.0))
            return error(Code::InvalidValue, name + ": the coupling must be above 0 and below 1; a good transformer has about 0.99", {name});
        if (lower(tokens[1]) == lower(tokens[2])) return error(Code::InvalidValue, name + ": a coil cannot be coupled to itself", {name});
        wanted_couplings_.push_back({name, place_.prefix + std::string(tokens[1]), place_.prefix + std::string(tokens[2]), *strength, line_});
    }

    // What follows the nodes of a switch.
    bool read_switch(const std::string& name, const std::vector<std::string_view>& tokens, Part& out) {
        const std::string position = lower(tokens[3]);
        bool good = position == "open" || position == "closed";
        std::optional<double> at, on, off;
        for (std::size_t i = 4; i < tokens.size() && good; ++i) {
            const std::size_t equals = tokens[i].find('=');
            const std::string key = lower(tokens[i].substr(0, equals));
            std::optional<double>* const target = key == "at" ? &at : key == "ron" ? &on : key == "roff" ? &off : nullptr;
            good = target && !*target && equals != std::string_view::npos;
            if (!good) break;
            *target = parse_value(tokens[i].substr(equals + 1));
            if (!*target) {
                bad_value(name, tokens[i].substr(equals + 1));
                return false;
            }
        }
        if (!good) {
            error(Code::Syntax, name + ": expected '" + name + " node node OPEN|CLOSED [AT=seconds] [RON=ohms] [ROFF=ohms]'", {name});
            return false;
        }
        const double closed = on.value_or(10e-3), open = off.value_or(1e12);
        std::string problem;
        if (at && *at < 0.0) problem = "the time at which it flips cannot be negative";
        else if (!(closed > 0.0) || !std::isfinite(1.0 / closed)) problem = "the resistance when closed must be greater than zero";
        else if (!(open > closed)) problem = "the resistance when open must be larger than when closed";
        if (!problem.empty()) {
            error(Code::InvalidValue, name + ": " + problem, {name});
            return false;
        }
        out.value = position == "open" ? open : closed;
        out.flipped_value = position == "open" ? closed : open;
        out.flips_at = at;
        return true;
    }

    void read_chip(const std::string& name, const std::vector<std::string_view>& tokens) {
        if (tokens.size() < 4) return error(Code::Syntax, name + ": expected '" + name + " pins model', as in " + name + " a b q MYNAND", {name});
        WantedChip chip{name, {}, std::string(tokens.back()), line_};
        for (std::size_t i = 1; i + 1 < tokens.size(); ++i) {
            if (!is_name(tokens[i])) return error(Code::Syntax, name + ": " + quoted(tokens[i]) + " is not a valid node name: use letters, digits or '_'", {name});
            chip.pins.push_back(node(tokens[i]));
        }
        wanted_chips_.push_back(std::move(chip));
    }

    void read_part(const std::vector<std::string_view>& tokens, std::string_view line) {
        std::string name(tokens[0]);
        const char letter = lower(name).front();
        Part part;
        switch (letter) {
            case 'r': part.kind = PartKind::Resistor; break;
            case 'c': part.kind = PartKind::Capacitor; break;
            case 'l': part.kind = PartKind::Inductor; break;
            case 'v': part.kind = PartKind::VoltageSource; break;
            case 'i': part.kind = PartKind::CurrentSource; break;
            case 'd': part.kind = PartKind::Diode; break;
            case 'q': part.kind = PartKind::Npn; break;
            case 'm': part.kind = PartKind::Nmos; break;  // or PMOS: see attach_models
            case 'x': part.kind = PartKind::OpAmp; break;
            case 's': part.kind = PartKind::Switch; break;
            case 'e': part.kind = PartKind::VoltageByVoltage; break;
            case 'f': part.kind = PartKind::CurrentByCurrent; break;
            case 'g': part.kind = PartKind::CurrentByVoltage; break;
            case 'h': part.kind = PartKind::VoltageByCurrent; break;
            case 'b': part.kind = PartKind::VoltageByFormula; break;
            case 'k': break;  // a coupling: see below
            case 'u': break;  // a logic chip, likewise
            default:
                return error(Code::Syntax, quoted(name) + " is not a known part: names start with R, C, L, V, I, D, Q, M, X, S, U, K, E, F, G, H or B");
        }
        if (name.size() < 2 || !is_name(name))
            return error(Code::Syntax, quoted(name) + " is not a valid part name: use a letter for the type, then "
                                       "letters, digits or '_', as in R1");
        if (too_large()) return;
        name = place_.prefix + name;
        if (const auto [it, added] = part_lines_.emplace(lower(name), line_); !added)
            return error(Code::DuplicateName, name + " is already used on line " + std::to_string(it->second), {name});
        if (letter == 'k') return read_coupling(name, tokens);
        if (letter == 'u' && !place_.prefix.empty()) return error(Code::Unsupported, name + ": logic chips cannot be used inside a subcircuit", {name});
        if (letter == 'u') return read_chip(name, tokens);
        if (letter == 'b') return read_formula(name, tokens, line, std::move(part));
        if (letter == 'x' && tokens.size() > 1)
            if (const std::size_t index = find_circuit(tokens.back())) return read_call(name, tokens, index);

        const bool source = part.kind == PartKind::VoltageSource || part.kind == PartKind::CurrentSource;
        const bool stores = part.kind == PartKind::Capacitor || part.kind == PartKind::Inductor;
        const bool coil = part.kind == PartKind::Inductor, flips = part.kind == PartKind::Switch;
        const bool diode = part.kind == PartKind::Diode, transistor = part.kind == PartKind::Npn, opamp = part.kind == PartKind::OpAmp, mosfet = is_mosfet(part);
        const std::string form = diode        ? name + " anode cathode model"
                                 : transistor ? name + " collector base emitter model"
                                 : mosfet     ? name + " drain gate source [body] model"
                                 : opamp      ? name + " in+ in- out model"
                                 : follows_voltage(part) ? name + " node node node node gain"
                                 : follows_current(part) ? name + " node node source gain"
                                 : flips      ? name + " node node OPEN|CLOSED [AT=seconds]"
                                 : coil       ? name + " node node value [IC=value] [RS=value]"
                                              : name + " node node " + (source ? "[DC] value [AC amplitude [degrees]]" : stores ? "value [IC=value]" : "value");
        const std::size_t nodes = follows_voltage(part) ? 4 : transistor || opamp || mosfet ? 3 : 2;
        // Anything else that begins with X is meant to be a subcircuit.
        if (opamp && tokens.size() > 1 && tokens.size() != nodes + 2 && find_model(std::string(tokens.back()), place_.definition) == models_.end())
            return error(Code::Syntax, name + ": there is no .subckt line for " + quoted(tokens.back()) + "; for an op-amp write '" + form + "'", {name});
        if (tokens.size() < nodes + 2) return error(Code::Syntax, name + ": expected '" + form + "'", {name});
        for (std::size_t i = 1; i <= nodes; ++i)
            if (!is_name(tokens[i]))
                return error(Code::Syntax, name + ": " + quoted(tokens[i]) +
                                           " is not a valid node name: use letters, digits or '_'", {name});

        if (diode || transistor || opamp || mosfet) {
            const bool with_body = mosfet && tokens.size() == nodes + 3;
            if (tokens.size() != nodes + 2 && !with_body) return error(Code::Syntax, name + ": expected '" + form + "'", {name});
            const auto same_node = [](std::string_view a, std::string_view b) {
                const auto plain = [](std::string_view n) { return lower(n) == "gnd" ? std::string("0") : lower(n); };
                return plain(a) == plain(b);
            };
            if (with_body && !same_node(tokens[3], tokens[4]))
                return error(Code::Unsupported, name + ": the body must be joined to the source, so write the same node for both", {name});
            wanted_models_.push_back({result_.circuit.parts.size(), std::string(tokens.back()), place_.definition});
        } else if (is_controlled(part)) {
            if (tokens.size() != (follows_voltage(part) ? 6u : 5u)) return error(Code::Syntax, name + ": expected '" + form + "'", {name});
            const auto value = parse_value(tokens.back());
            if (!value) return bad_value(name, tokens.back());
            part.value = *value;
            if (follows_current(part)) wanted_controls_.push_back({result_.circuit.parts.size(), place_.prefix + std::string(tokens[3])});
        } else if (flips) {
            if (!read_switch(name, tokens, part)) return;
        } else if (source) {
            const std::size_t rest = static_cast<std::size_t>(tokens[3].data() - line.data());
            std::string_view waveform = line.substr(rest);
            const auto ac = std::find_if(tokens.begin() + 3, tokens.end(), [](std::string_view t) { return lower(t) == "ac"; });
            if (ac != tokens.end()) {
                if (!read_ac_value(name, {ac + 1, tokens.end()}, form, part)) return;
                waveform = line.substr(rest, static_cast<std::size_t>(ac->data() - tokens[3].data()));
            }
            if (ac == tokens.begin() + 3) part.waveform = Dc{0.0};
            else if (!read_waveform(name, waveform, form, part.waveform)) return;
        } else {
            if (tokens.size() > (coil ? 6u : stores ? 5u : 4u)) return error(Code::Syntax, name + ": expected '" + form + "'", {name});
            const auto value = parse_value(tokens[3]);
            if (!value) return bad_value(name, tokens[3]);
            // The second test catches values so small that 1/value overflows.
            if (*value <= 0.0 || !std::isfinite(1.0 / *value)) {
                const char* quantity = part.kind == PartKind::Resistor    ? "resistance"
                                       : part.kind == PartKind::Capacitor ? "capacitance"
                                                                          : "inductance";
                return error(Code::InvalidValue, name + ": " + quantity + " must be greater than zero", {name});
            }
            part.value = *value;
            std::optional<double> resistance;
            for (std::size_t i = 4; i < tokens.size(); ++i) {
                const std::string key = lower(tokens[i].substr(0, 3));
                auto& target = key == "rs=" ? resistance : part.initial;
                if ((key != "ic=" && !(coil && key == "rs=")) || target)
                    return error(Code::Syntax, name + ": expected '" + form + "'", {name});
                target = parse_value(tokens[i].substr(3));
                if (!target) return bad_value(name, tokens[i].substr(3));
            }
            if (resistance && (*resistance < 0.0 || (*resistance > 0.0 && !std::isfinite(1.0 / *resistance))))
                return error(Code::InvalidValue, name + ": the resistance cannot be negative", {name});
            if (resistance && *resistance > 0.0) series_.push_back({result_.circuit.parts.size(), *resistance});
        }

        part.name = name;
        part.a = node(tokens[1]);
        part.b = node(tokens[2]);
        if (nodes >= 3) part.c = node(tokens[3]);
        if (nodes == 4) part.d = node(tokens[4]);
        part.line = line_;
        result_.circuit.parts.push_back(std::move(part));
    }

    // B1 a b V=formula, or I=formula.
    void read_formula(const std::string& name, const std::vector<std::string_view>& tokens, std::string_view line, Part part) {
        const auto wrong = [&](const std::string& why) { error(Code::Syntax, name + ": " + why, {name}); };
        for (std::size_t i = 1; i < std::min<std::size_t>(3, tokens.size()); ++i)
            if (!is_name(tokens[i])) return wrong(quoted(tokens[i]) + " is not a valid node name: use letters, digits or '_'");
        std::string_view rest = tokens.size() > 3 ? line.substr(static_cast<std::size_t>(tokens[3].data() - line.data())) : std::string_view{};
        const char what = rest.empty() ? ' ' : lower(rest.substr(0, 1)).front();
        rest.remove_prefix(rest.empty() ? 0 : 1);
        rest.remove_prefix(std::min(rest.find_first_not_of(" \t"), rest.size()));
        if ((what != 'v' && what != 'i') || rest.empty() || rest.front() != '=') return wrong("expected '" + name + " node node V=formula' or 'I=formula'");
        rest.remove_prefix(1);
        std::shared_ptr<const Formula> formula;
        try {
            formula = std::make_shared<const Formula>(parse_formula(rest));
        } catch (const FormulaError& e) {
            return wrong(e.what());
        }
        for (const Formula::Input& input : formula->inputs())
            for (const std::string& n : {input.plus, input.minus})
                if (!n.empty() && !is_name(n)) return wrong(quoted(n) + " in its formula is not a valid " + (input.current ? "part" : "node") + " name: use letters, digits or '_'");
        part.name = name;
        part.line = line_;
        part.a = node(tokens[1]);
        part.b = node(tokens[2]);
        if (const auto constant = formula->constant()) {
            part.kind = what == 'v' ? PartKind::VoltageSource : PartKind::CurrentSource;
            part.waveform = Dc{*constant};
            result_.circuit.parts.push_back(std::move(part));
            return;
        }
        part.kind = what == 'v' ? PartKind::VoltageByFormula : PartKind::CurrentByFormula;
        part.formula = formula;
        std::vector<Part> meters;
        for (const Formula::Input& input : formula->inputs()) {
            if (!input.current) {
                const NodeId plus = node(input.plus);
                part.follows.push_back({plus, input.minus.empty() ? ground : node(input.minus)});
                continue;
            }
            // A node of 1 volt per ampere.
            Part meter;
            meter.kind = PartKind::VoltageByCurrent;
            meter.name = name + ".i" + std::to_string(meters.size() + 1);
            meter.line = line_;
            meter.a = result_.circuit.nodes.size();
            meter.value = 1.0;
            result_.circuit.nodes.push_back(meter.name);
            part.follows.push_back({meter.a, ground});
            wanted_controls_.push_back({result_.circuit.parts.size() + 1 + meters.size(), place_.prefix + input.plus});
            meters.push_back(std::move(meter));
        }
        result_.circuit.parts.push_back(std::move(part));
        for (Part& m : meters) result_.circuit.parts.push_back(std::move(m));
    }

    void bad_value(const std::string& name, std::string_view text) {
        error(Code::InvalidValue, name + ": " + quoted(text) + " is not a valid value: use forms like 100, 4.7k, 10m or 1meg",
              {name});
    }

    // What follows "AC" on the line of a source.
    bool read_ac_value(const std::string& name, const std::vector<std::string_view>& words, const std::string& form, Part& out) {
        if (words.empty() || words.size() > 2) {
            error(Code::Syntax, name + ": expected '" + form + "'", {name});
            return false;
        }
        for (const auto word : words)
            if (!parse_value(word)) {
                bad_value(name, word);
                return false;
            }
        out.ac_amplitude = *parse_value(words[0]);
        if (words.size() == 2) out.ac_phase = *parse_value(words[1]);
        if (out.ac_amplitude < 0.0) error(Code::InvalidValue, name + ": the AC amplitude cannot be negative; use a phase of 180", {name});
        return out.ac_amplitude >= 0.0;
    }

    // Reads "5", "DC 5", "SIN(...)" or "PULSE(...)". Reports any error itself
    // and returns false.
    bool read_waveform(const std::string& name, std::string_view text, const std::string& form, Waveform& out) {
        const std::size_t open = text.find('(');
        if (open == std::string_view::npos) {
            auto words = split(text);
            const std::string first = lower(words[0]);
            if (first == "pwl" || first == "exp" || first == "sffm" || first == "am") {
                error(Code::Unsupported, name + ": only DC, SIN and PULSE sources are supported so far", {name});
                return false;
            }
            if (first == "dc") words.erase(words.begin());
            if (words.size() != 1) {
                error(Code::Syntax, name + ": expected '" + form + "', SIN(...) or PULSE(...)", {name});
                return false;
            }
            const auto value = parse_value(words[0]);
            if (!value) {
                bad_value(name, words[0]);
                return false;
            }
            out = Dc{*value};
            return true;
        }

        const auto before = split(text.substr(0, open));
        const std::string kind = before.size() == 1 ? lower(before[0]) : "";
        const bool sine = kind == "sin", pulse = kind == "pulse";
        if (!sine && !pulse) {
            error(Code::Unsupported, name + ": only DC, SIN and PULSE sources are supported so far", {name});
            return false;
        }
        const char* expected = sine ? "SIN(offset amplitude frequency)" : "PULSE(low high delay rise fall width period)";
        const std::size_t close = text.find(')');
        const std::string_view after = close == std::string_view::npos ? "x" : text.substr(close + 1);
        std::string inside(text.substr(open + 1, close == std::string_view::npos ? close : close - open - 1));
        std::replace(inside.begin(), inside.end(), ',', ' ');
        const auto words = split(inside);
        if (!split(after).empty() || words.size() != (sine ? 3u : 7u)) {
            error(Code::Syntax, name + ": expected " + expected, {name});
            return false;
        }
        std::vector<double> v;
        for (const auto word : words) {
            const auto value = parse_value(word);
            if (!value) {
                bad_value(name, word);
                return false;
            }
            v.push_back(*value);
        }
        std::string problem;
        if (sine) {
            if (v[2] <= 0.0) problem = "the frequency must be greater than zero";
            out = Sine{v[0], v[1], v[2]};
        } else {
            const Pulse p{v[0], v[1], v[2], v[3], v[4], v[5], v[6]};
            if (p.delay < 0.0 || p.width < 0.0) problem = "the delay and width cannot be negative";
            else if (p.rise <= 0.0 || p.fall <= 0.0) problem = "the rise and fall times must be greater than zero, as in 1n";
            else if (p.period < p.rise + p.width + p.fall) problem = "the period is shorter than the rise, width and fall together";
            out = p;
        }
        if (!problem.empty()) error(Code::InvalidValue, name + ": " + problem, {name});
        return problem.empty();
    }

    NodeId node(std::string_view name) {
        auto& nodes = result_.circuit.nodes;
        const auto [it, added] = place_.nodes.emplace(lower(name), nodes.size());
        if (added) nodes.push_back(place_.prefix + std::string(name));
        return it->second;
    }

    ParseResult result_;
    std::vector<Definition> circuits_;  // the first is the circuit itself
    Place place_;
    std::vector<std::size_t> calls_;    // the subcircuits being read, from the outside in
    bool full_ = false;
    std::map<std::string, int> part_lines_;
    struct NamedModel {
        std::optional<PartKind> kind;  // empty if its line has an error of its own, or if it is a chip
        const ChipType* chip = nullptr;
        Model values;
        double resistance = 0.0;  // RS of a diode or ROUT of a chip, in ohms
        double base_resistance = 0.0, collector_resistance = 0.0, emitter_resistance = 0.0;  // likewise RB, RC and RE
        double supply = 5.0;      // VDD of a chip, in volts
        double delay = 10e-9;     // TD of a chip, in seconds
        int line = 0;
    };
    std::map<std::pair<std::size_t, std::string>, NamedModel> models_;  // by the subcircuit they are in, and name
    struct WantedModel {
        std::size_t part;  // index in Circuit::parts
        std::string model;
        std::size_t scope;  // the subcircuit it is used in
    };
    std::vector<WantedModel> wanted_models_;
    struct WantedControl {
        std::size_t part;  // index in Circuit::parts
        std::string source;
    };
    std::vector<WantedControl> wanted_controls_;
    struct WantedChip {
        std::string name;
        std::vector<NodeId> pins;
        std::string model;
        int line;
    };
    std::vector<WantedChip> wanted_chips_;
    struct WantedCoupling {
        std::string name, first, second;
        double strength;
        int line;
    };
    std::vector<WantedCoupling> wanted_couplings_;
    struct Series {
        std::size_t part;  // index in Circuit::parts
        double ohms;
        char terminal = 's';  // 'b', 'c' or 'e' of a transistor
    };
    std::vector<Series> series_;
    std::vector<Sweep> sweeps_, changes_;
    int four_line_ = 0;  // 0 for none
    int line_ = 0;
};

}  // namespace

ParseResult parse_netlist(std::string_view text) { return Parser().run(text); }

}  // namespace komvos
