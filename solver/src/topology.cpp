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

std::string list(const std::vector<std::string>& names) {
    constexpr std::size_t shown = 8;
    std::string out;
    for (std::size_t i = 0; i < std::min(names.size(), shown); ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > shown) out += " and " + std::to_string(names.size() - shown) + " more";
    return out;
}

void find_floating_nodes(const Circuit& circuit, std::vector<Diagnostic>& out) {
    // A current source fixes a current, not a voltage, so it does not join nodes.
    Groups groups(circuit.nodes.size());
    for (const Part& p : circuit.parts)
        if (p.kind != PartKind::CurrentSource) groups.join(p.a, p.b);

    struct Island {
        std::vector<std::string> nodes, parts;
        bool has_current_source = false;
    };
    std::map<std::size_t, Island> islands;  // by group
    for (NodeId n = 1; n < circuit.nodes.size(); ++n)
        if (groups.find(n) != groups.find(ground)) islands[groups.find(n)].nodes.push_back(circuit.nodes[n]);
    for (const Part& p : circuit.parts) {
        const auto add = [&](std::size_t group) {
            const auto it = islands.find(group);
            if (it == islands.end()) return;
            it->second.parts.push_back(p.name);
            it->second.has_current_source |= p.kind == PartKind::CurrentSource;
        };
        const std::size_t group_a = groups.find(p.a), group_b = groups.find(p.b);
        add(group_a);
        if (group_b != group_a) add(group_b);
    }
    for (auto& [group, island] : islands) {
        std::string message = (island.nodes.size() == 1 ? "node " : "nodes ") + list(island.nodes) +
                              (island.nodes.size() == 1 ? " has" : " have") + " no path to ground";
        message += island.has_current_source
                       ? " except through a current source, which does not set a voltage; add a resistor to ground"
                       : "; connect them to the rest of the circuit";
        message += " (parts: " + list(island.parts) + ")";
        out.push_back({Severity::Error, Code::FloatingNode, std::move(message), 0, std::move(island.parts),
                       std::move(island.nodes)});
    }
}

void find_voltage_source_loops(const Circuit& circuit, std::vector<Diagnostic>& out) {
    // Add the sources one by one. A source whose ends are already joined by
    // earlier sources closes a loop; that path plus the source is the loop.
    Groups groups(circuit.nodes.size());
    std::vector<std::vector<std::pair<NodeId, const Part*>>> links(circuit.nodes.size());
    for (const Part& source : circuit.parts) {
        if (source.kind != PartKind::VoltageSource) continue;
        if (groups.join(source.a, source.b)) {
            links[source.a].emplace_back(source.b, &source);
            links[source.b].emplace_back(source.a, &source);
            continue;
        }
        // Breadth-first search from a, remembering how each node was reached.
        std::map<NodeId, std::pair<NodeId, const Part*>> reached{{source.a, {source.a, nullptr}}};
        std::queue<NodeId> queue({source.a});
        while (!queue.empty() && !reached.contains(source.b)) {
            const NodeId n = queue.front();
            queue.pop();
            for (const auto& [next, part] : links[n])
                if (reached.emplace(next, std::pair{n, part}).second) queue.push(next);
        }
        std::vector<std::string> parts{source.name}, nodes{circuit.nodes[source.b]};
        for (NodeId n = source.b; n != source.a; n = reached.at(n).first) {
            parts.push_back(reached.at(n).second->name);
            nodes.push_back(circuit.nodes[reached.at(n).first]);
        }
        // List the sources in netlist order, which is how people think of them.
        std::vector<std::string> ordered;
        for (const Part& p : circuit.parts)
            if (std::find(parts.begin(), parts.end(), p.name) != parts.end()) ordered.push_back(p.name);
        parts = std::move(ordered);
        std::string message =
            parts.size() == 1
                ? source.name + " has both ends on node " + nodes[0]
                : "voltage sources " + list(parts) + " form a loop, so their currents cannot be determined; "
                  "remove one or add a resistor in series";
        out.push_back({Severity::Error, Code::VoltageSourceLoop, std::move(message), source.line,
                       std::move(parts), std::move(nodes)});
    }
}

}  // namespace

std::vector<Diagnostic> check_topology(const Circuit& circuit) {
    std::vector<Diagnostic> problems;
    const bool grounded = std::any_of(circuit.parts.begin(), circuit.parts.end(),
                                      [](const Part& p) { return p.a == ground || p.b == ground; });
    if (grounded)
        find_floating_nodes(circuit, problems);
    else
        problems.push_back({Severity::Error, Code::NoGround,
                            "no part is connected to ground; name one node 0 or gnd", 0, {}, {}});
    find_voltage_source_loops(circuit, problems);
    return problems;
}

}  // namespace komvos
