#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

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

// True for source descriptions that later milestones will add.
bool is_waveform(std::string_view token) {
    const std::string word = lower(token.substr(0, token.find('(')));
    return word == "sin" || word == "pulse" || word == "ac" || word == "pwl" || word == "exp" ||
           word == "sffm" || word == "am";
}

std::string quoted(std::string_view s) { return "'" + std::string(s) + "'"; }

class Parser {
public:
    ParseResult run(std::string_view text) {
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
            if (tokens[0].front() == '.')
                ended = read_command(tokens);
            else
                read_part(tokens);
        }
        if (result_.circuit.parts.empty() && result_.errors.empty()) {
            line_ = 0;
            error(Code::EmptyCircuit, "the circuit has no parts");
        }
        return std::move(result_);
    }

private:
    void error(Code code, std::string message, std::vector<std::string> parts = {}) {
        result_.errors.push_back({Severity::Error, code, std::move(message), line_, std::move(parts), {}});
    }

    // Returns true for ".end".
    bool read_command(const std::vector<std::string_view>& tokens) {
        const std::string command = lower(tokens[0]);
        if (tokens.size() == 1 && command == ".end") return true;
        if (tokens.size() == 1 && command == ".op") return false;
        error(Code::Unsupported, quoted(tokens[0]) + " is not supported: only .op and .end are");
        return false;
    }

    void read_part(const std::vector<std::string_view>& tokens) {
        const std::string name(tokens[0]);
        Part part;
        switch (lower(name).front()) {
            case 'r': part.kind = PartKind::Resistor; break;
            case 'v': part.kind = PartKind::VoltageSource; break;
            case 'i': part.kind = PartKind::CurrentSource; break;
            case 'c': case 'l': case 'd': case 'q':
                return error(Code::Unsupported,
                             name + ": capacitors, inductors, diodes and transistors are not supported yet", {name});
            default:
                return error(Code::Syntax, quoted(name) + " is not a known part: names start with R, V or I");
        }
        if (name.size() < 2 || !is_name(name))
            return error(Code::Syntax, quoted(name) + " is not a valid part name: use a letter for the type, then "
                                       "letters, digits or '_', as in R1");
        if (const auto [it, added] = part_lines_.emplace(lower(name), line_); !added)
            return error(Code::DuplicateName, name + " is already used on line " + std::to_string(it->second), {name});
        const bool source = part.kind != PartKind::Resistor;

        std::size_t value_at = 3;
        if (source && tokens.size() > 3 && lower(tokens[3]) == "dc") value_at = 4;
        for (std::size_t i = 3; source && i < tokens.size(); ++i)
            if (is_waveform(tokens[i]))
                return error(Code::Unsupported, name + ": only DC sources are supported so far", {name});
        if (tokens.size() != value_at + 1)
            return error(Code::Syntax, name + ": expected '" + name + " node node " +
                                       (source ? "[DC] value'" : "value'"), {name});
        for (std::size_t i : {std::size_t{1}, std::size_t{2}})
            if (!is_name(tokens[i]))
                return error(Code::Syntax, name + ": " + quoted(tokens[i]) +
                                           " is not a valid node name: use letters, digits or '_'", {name});

        const auto value = parse_value(tokens[value_at]);
        if (!value)
            return error(Code::InvalidValue, name + ": " + quoted(tokens[value_at]) +
                                             " is not a valid value: use forms like 100, 4.7k, 10m or 1meg", {name});
        // The second test catches resistances so small that 1/R overflows.
        if (!source && (*value <= 0.0 || !std::isfinite(1.0 / *value)))
            return error(Code::InvalidValue, name + ": resistance must be greater than zero (for a plain "
                                             "connection use the same node name, or a 0 V source)", {name});

        part.name = name;
        part.a = node(tokens[1]);
        part.b = node(tokens[2]);
        part.value = *value;
        part.line = line_;
        result_.circuit.parts.push_back(std::move(part));
    }

    NodeId node(std::string_view name) {
        auto& nodes = result_.circuit.nodes;
        const auto [it, added] = node_ids_.emplace(lower(name), nodes.size());
        if (added) nodes.emplace_back(name);
        return it->second;
    }

    ParseResult result_;
    std::map<std::string, NodeId> node_ids_{{"0", ground}, {"gnd", ground}};
    std::map<std::string, int> part_lines_;
    int line_ = 0;
};

}  // namespace

ParseResult parse_netlist(std::string_view text) { return Parser().run(text); }

}  // namespace komvos
