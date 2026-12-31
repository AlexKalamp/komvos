#include "komvos/topology.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <queue>

namespace komvos {
namespace {

// Tracks which nodes are joined together (union-find).
class Groups {
public:
    explicit Groups(std::size_t n) : parent_(n) { std::iota(parent_.begin(), parent_.end(), std::size_t{0}); }
    std::size_t find(std::size_t i) {
        while (parent_[i] != i) i = parent_[i] = parent_[parent_[i]];
        return i;
    }
    // Returns false if a and b were already joined.
    bool join(std::size_t a, std::size_t b) {
        a = find(a);
        b = find(b);
        parent_[a] = b;
        return a != b;
    }

private:
    std::vector<std::size_t> parent_;
};

// Leaves out nodes and resistors inside a part, which nobody drew.
void add_name(std::vector<std::string>& names, const std::string& name) {
    if (!is_internal(name)) names.push_back(name);
}
// The part that was drawn, for one inside a subcircuit: X1 for "X1.R1".
std::string drawn(const std::string& name) { return name.front() == 'X' || name.front() == 'x' ? name.substr(0, name.find('.')) : name; }
void add_part(std::vector<std::string>& names, const std::string& name) {
    if (std::find(names.begin(), names.end(), drawn(name)) == names.end()) add_name(names, drawn(name));
}
// Sets the voltage between its ends.
bool fixes_voltage(const Part& p) {
    return p.kind == PartKind::VoltageSource || p.kind == PartKind::OpAmp || p.kind == PartKind::VoltageByVoltage || p.kind == PartKind::VoltageByCurrent || p.kind == PartKind::VoltageByFormula || p.kind == PartKind::Pin;
}

std::string list(const std::vector<std::string>& names) {
    constexpr std::size_t shown = 8;
    std::string out;
    for (std::size_t i = 0; i < std::min(names.size(), shown); ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > shown) out += " and " + std::to_string(names.size() - shown) + " more";
    return out;
}

void find_floating_nodes(const Circuit& circuit, Analysis analysis, std::vector<Diagnostic>& out) {
    // A current source fixes a current, not a voltage, so it does not join
    // nodes. Neither does a capacitor in DC, where it carries no current. A controlled current may well set a
    // voltage, by way of what it follows. If it does not, the equations have no solution, and that is reported.
    const auto joins = [analysis](const Part& p) {
        return p.kind != PartKind::CurrentSource && !(p.kind == PartKind::Capacitor && analysis == Analysis::Dc);
    };
    // An op-amp fixes its output against ground, and its inputs connect to nothing. Nor does
    // a MOSFET's gate.
    Groups groups(circuit.nodes.size());
    for (const Part& p : circuit.parts)
        if (p.kind == PartKind::OpAmp) groups.join(p.c, ground);
        else if (is_mosfet(p)) groups.join(p.a, p.c);
        else if (joins(p))
            for (NodeId n : terminals(p)) groups.join(p.a, n);

    struct Island {
        std::vector<std::string> nodes, parts;
        bool has_current_source = false;
        bool has_capacitor = false;
        bool has_opamp = false;
        bool has_follower = false;  // what a controlled source looks at
        std::string inside;  // a part drawn by the user that has such nodes inside
        bool has_winding = false;  // of a transformer
        bool has_logic = false;  // the input of a chip
        bool has_gate = false;  // of a MOSFET that is not itself part of the island
    };
    std::map<std::size_t, Island> islands;  // by group
    for (NodeId n = 1; n < circuit.nodes.size(); ++n)
        if (groups.find(n) != groups.find(ground)) {
            Island& island = islands[groups.find(n)];
            add_name(island.nodes, circuit.nodes[n]);
            if (is_internal(circuit.nodes[n])) island.inside = drawn(circuit.nodes[n]);
        }
    for (const Part& p : circuit.parts) {
        const auto add = [&](std::size_t group) {
            const auto it = islands.find(group);
            if (it == islands.end()) return;
            add_part(it->second.parts, p.name);
            it->second.has_winding |= std::any_of(circuit.couplings.begin(), circuit.couplings.end(), [&](const Coupling& c) {
                return &p == &circuit.parts[c.first] || &p == &circuit.parts[c.second];
            });
            it->second.has_current_source |= !joins(p) && p.kind != PartKind::Capacitor && (groups.find(p.a) == group || groups.find(p.b) == group);
            it->second.has_follower |= (follows_voltage(p) || follows_formula(p)) && groups.find(p.a) != group && groups.find(p.b) != group;
            it->second.has_capacitor |= !joins(p) && p.kind == PartKind::Capacitor;
            it->second.has_opamp |= p.kind == PartKind::OpAmp;
            it->second.has_gate |= is_mosfet(p) && groups.find(p.a) != group;
        };
        std::vector<std::size_t> touched;
        for (NodeId n : terminals(p)) touched.push_back(groups.find(n));
        if (follows_voltage(p)) touched.insert(touched.end(), {groups.find(p.c), groups.find(p.d)});
        for (const auto& [plus, minus] : p.follows) touched.insert(touched.end(), {groups.find(plus), groups.find(minus)});
        std::sort(touched.begin(), touched.end());
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
        for (std::size_t group : touched) add(group);
    }
    // The inputs of a logic chip connect to nothing either.
    for (const Chip& chip : circuit.chips)
        for (NodeId n : chip.pins) {
            const auto it = islands.find(groups.find(n));
            if (it == islands.end()) continue;
            it->second.has_logic = true;
            if (std::find(it->second.parts.begin(), it->second.parts.end(), chip.name) == it->second.parts.end()) it->second.parts.push_back(chip.name);
        }
    for (auto& [group, island] : islands) {
        std::string message = (island.nodes.empty() ? "a node inside " + island.inside : (island.nodes.size() == 1 ? "node " : "nodes ") + list(island.nodes)) +
                              (island.nodes.size() <= 1 ? " has" : " have") + " no path to ground";
        message += island.has_current_source
                       ? " except through a current source, which does not set a voltage; add a resistor to ground"
                   : island.has_follower && !island.has_gate && !island.has_logic
                       ? ", because a controlled source looks at a voltage without setting it; connect the node to something that does"
                   : island.has_gate
                       ? ", because the gate of a MOSFET carries no current; connect it to something that sets its voltage"
                   : island.has_logic
                       ? ", because the inputs of a logic chip carry no current; connect them to something that sets their voltage, such as ground for 0"
                   : island.has_capacitor
                       ? " for steady current, which capacitors block; add a resistor to ground"
                   : island.has_winding
                       ? ", because a transformer passes no current from one side to the other; both sides of a transformer need a ground"
                   : island.has_opamp
                       ? ", because the inputs of an op-amp carry no current; connect them to something that sets their voltage"
                       : "; connect them to the rest of the circuit";
        message += " (parts: " + list(island.parts) + ")";
        out.push_back({Severity::Error, Code::FloatingNode, std::move(message), 0, std::move(island.parts),
                       std::move(island.nodes)});
    }
}

void find_voltage_loops(const Circuit& circuit, Analysis analysis, std::vector<Diagnostic>& out) {
    // In DC an inductor is a plain wire, which fixes its voltage at zero, so it
    // counts as a source here. Add the sources one by one. A source whose ends are already joined by
    // earlier sources closes a loop; that path plus the source is the loop.
    Groups groups(circuit.nodes.size());
    std::vector<std::vector<std::pair<NodeId, const Part*>>> links(circuit.nodes.size());
    for (const Part& source : circuit.parts) {
        if (!fixes_voltage(source) &&
            !(source.kind == PartKind::Inductor && analysis == Analysis::Dc))
            continue;
        const auto [from, to] = current_path(source);
        if (groups.join(from, to)) {
            links[from].emplace_back(to, &source);
            links[to].emplace_back(from, &source);
            continue;
        }
        // Breadth-first search from a, remembering how each node was reached.
        std::map<NodeId, std::pair<NodeId, const Part*>> reached{{from, {from, nullptr}}};
        std::queue<NodeId> queue({from});
        while (!queue.empty() && !reached.contains(to)) {
            const NodeId n = queue.front();
            queue.pop();
            for (const auto& [next, part] : links[n])
                if (reached.emplace(next, std::pair{n, part}).second) queue.push(next);
        }
        std::vector<std::string> parts{source.name}, nodes;
        add_name(nodes, circuit.nodes[to]);
        for (NodeId n = to; n != from; n = reached.at(n).first) {
            parts.push_back(reached.at(n).second->name);
            add_name(nodes, circuit.nodes[reached.at(n).first]);
        }
        // List the sources in netlist order, which is how people think of them.
        std::vector<std::string> ordered;
        bool has_inductor = false, has_opamp = false;
        for (const Part& p : circuit.parts) {
            if (std::find(parts.begin(), parts.end(), p.name) == parts.end()) continue;
            add_part(ordered, p.name);
            has_inductor |= p.kind == PartKind::Inductor;
            has_opamp |= p.kind == PartKind::OpAmp;
        }
        parts = std::move(ordered);
        std::string message =
            parts.size() == 1 && has_opamp
                ? "the output of " + source.name + " is connected to ground, so it cannot set its voltage"
            : parts.size() == 1
                ? is_internal(source.name) ? parts[0] + " sets the voltage between two of its pins, and they are joined"
                                           : source.name + " has both ends on node " + nodes[0]
            : has_inductor
                ? list(parts) + " form a loop with no resistance, because inductors are plain wires in DC; add a "
                  "resistor in series"
            : has_opamp
                ? list(parts) + " fix the same voltage twice, because the output of an op-amp is a voltage source to ground; "
                  "remove one or add a resistor in series"
                : "voltage sources " + list(parts) + " form a loop, so their currents cannot be determined; "
                  "remove one or add a resistor in series";
        out.push_back({Severity::Error, Code::VoltageSourceLoop, std::move(message), source.line,
                       std::move(parts), std::move(nodes)});
    }
}

}  // namespace

std::vector<Diagnostic> check_topology(const Circuit& circuit, Analysis analysis) {
    std::vector<Diagnostic> problems;
    const bool grounded = std::any_of(circuit.parts.begin(), circuit.parts.end(),
                                      [](const Part& p) {
                                          const auto nodes = terminals(p);
                                          return std::find(nodes.begin(), nodes.end(), ground) != nodes.end();
                                      });
    if (grounded)
        find_floating_nodes(circuit, analysis, problems);
    else
        problems.push_back({Severity::Error, Code::NoGround,
                            "no part is connected to ground; name one node 0 or gnd", 0, {}, {}});
    find_voltage_loops(circuit, analysis, problems);
    return problems;
}

}  // namespace komvos
