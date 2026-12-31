#include "mna.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace komvos {
namespace {

// Parts whose line passes through a known point close to the solution, so that
// only the change matters and not the size of the voltages.
bool follows_change(const Part& p) { return p.kind == PartKind::Capacitor || p.kind == PartKind::Diode || p.kind == PartKind::OutputStage; }


}  // namespace

template <class T>
double Mna::row_scale(T slope) {
    return 1.0 / std::max(1.0, std::abs(slope));
}
template double Mna::row_scale(double);
template double Mna::row_scale(Complex);

double largest_magnitude(const std::vector<double>& values) {
    double largest = 0.0;
    for (double v : values) largest = std::max(largest, std::abs(v));
    return largest;
}

std::vector<CurrentName> current_names(const Circuit& circuit) {
    std::vector<CurrentName> names;
    for (const Part& p : circuit.parts) {
        if (!is_transistor(p)) names.push_back({p.name, p.kind});
        else if (is_mosfet(p)) for (const char* terminal : {".d", ".g", ".s"}) names.push_back({p.name + terminal, p.kind});
        else for (const char* terminal : {".c", ".b", ".e"}) names.push_back({p.name + terminal, p.kind});
    }
    return names;
}

Shown::Shown(const Circuit& circuit) {
    for (NodeId n = 1; n < circuit.nodes.size(); ++n) {
        if (is_internal(circuit.nodes[n])) continue;
        node_names.push_back(circuit.nodes[n]);
        nodes.push_back(n);
    }
    std::size_t current = 0;
    const std::vector<CurrentName> all = komvos::current_names(circuit);
    for (const Part& p : circuit.parts)
        for (std::size_t i = 0; i < (is_transistor(p) ? 3u : 1u); ++i, ++current) {
            if (is_internal(p)) continue;
            current_names.push_back(all[current]);
            currents.push_back(current);
        }
}

std::vector<double> volts_across(const Circuit& circuit, const std::vector<double>& node_volts) {
    std::vector<double> out;
    for (const Part& p : circuit.parts) {
        double low = INFINITY, high = -INFINITY;
        for (NodeId n : terminals(p)) {
            low = std::min(low, node_volts[n]);
            high = std::max(high, node_volts[n]);
        }
        out.push_back(high - low);
    }
    return out;
}

std::vector<Diagnostic> unrealistic_junctions(const Circuit& circuit, const std::vector<double>& amperes,
                                              const std::vector<double>& volts) {
    constexpr double most_amperes = 1e4, most_volts = 1e3;
    std::vector<Diagnostic> out;
    std::size_t current = 0;
    for (std::size_t k = 0; k < circuit.parts.size(); ++k) {
        const Part& p = circuit.parts[k];
        const std::size_t count = is_transistor(p) ? 3 : 1;
        double largest = 0.0;
        for (std::size_t i = 0; i < count; ++i) largest = std::max(largest, std::abs(amperes[current + i]));
        current += count;
        if (p.kind != PartKind::Diode && !is_transistor(p)) continue;
        char text[32];
        if (largest > most_amperes) {
            std::snprintf(text, sizeof text, "%.1e", largest);
            out.push_back({Severity::Warning, Code::Unrealistic,
                           p.name + " would carry " + text + " A, because nothing limits its current; add a resistor in series",
                           p.line, {p.name}, {}});
        } else if (volts[k] > most_volts && p.model.breakdown == 0.0) {
            std::snprintf(text, sizeof text, "%.0f", volts[k]);
            out.push_back({Severity::Warning, Code::Unrealistic,
                           p.name + " would have " + text + " V across it, where a real one breaks down; "
                           "if a coil is being switched off, add a diode across the coil",
                           p.line, {p.name}, {}});
        }
    }
    return out;
}

Mna::Mna(const Circuit& circuit, bool capacitor_branches)
    : circuit_(circuit), capacitor_branches_(capacitor_branches), voltages_(circuit.nodes.size() - 1), size_(voltages_) {
    std::size_t currents = 0;
    for (const Part& p : circuit.parts) {
        branch_row_.push_back(has_branch(p) ? size_++ : 0);
        first_current_.push_back(currents);
        currents += is_transistor(p) ? 3 : 1;
    }

    // Where the parts put their numbers does not depend on the values.
    std::vector<std::vector<std::size_t>> columns(size_);
    for (std::size_t i = 0; i < voltages_; ++i) columns[i].push_back(i);
    const std::vector<double> any(circuit.parts.size(), 1.0);
    const std::vector<TransistorLine> lines(static_cast<std::size_t>(
        std::count_if(circuit.parts.begin(), circuit.parts.end(), [](const Part& p) { return is_transistor(p); })));
    std::vector<FormulaLine> formulas;
    for (const Part& p : circuit.parts)
        if (follows_formula(p)) formulas.push_back({0.0, 1.0, std::vector<double>(p.follows.size(), 0.0), std::vector<double>(p.follows.size(), 1.0)});
    const std::vector<double> mutual(circuit.couplings.size(), 1.0);
    stamp(any, lines, formulas, mutual, true, [&](std::size_t, std::size_t row, std::size_t col, double) { columns[row].push_back(col); });
    Pattern pattern{size_, {0}, {}};
    for (auto& row : columns) {
        std::sort(row.begin(), row.end());
        row.erase(std::unique(row.begin(), row.end()), row.end());
        pattern.column.insert(pattern.column.end(), row.begin(), row.end());
        pattern.row_start.push_back(pattern.column.size());
    }
    const auto place = [&](std::size_t row, std::size_t col) {
        const auto first = pattern.column.begin() + static_cast<std::ptrdiff_t>(pattern.row_start[row]);
        const auto last = pattern.column.begin() + static_cast<std::ptrdiff_t>(pattern.row_start[row + 1]);
        return static_cast<std::size_t>(std::lower_bound(first, last, col) - pattern.column.begin());
    };
    stamp(any, lines, formulas, mutual, true, [&](std::size_t, std::size_t row, std::size_t col, double) { places_.push_back(place(row, col)); });
    for (std::size_t i = 0; i < voltages_; ++i) diagonal_.push_back(place(i, i));
    pattern_ = std::make_shared<const Pattern>(std::move(pattern));
}

Terms Mna::dc_terms() const {
    Terms terms;
    terms.mutual.assign(circuit_.couplings.size(), 0.0);
    for (const Part& p : circuit_.parts) {
        terms.slope.push_back(p.kind == PartKind::Resistor ? 1.0 / p.value : p.kind == PartKind::Switch || p.kind == PartKind::LogicOutput || is_controlled(p) ? p.value : 0.0);
        terms.start.push_back(0.0);
        terms.offset.push_back(is_driven(p) ? value_at(p.waveform, 0.0) : 0.0);
    }
    return terms;
}

template <class T, class Add>
void Mna::stamp(const std::vector<T>& slope, const std::vector<TransistorLineOf<T>>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<T>& mutual, bool scaled, Add&& add_entry) const {
    // Ground has no row or column: its voltage is 0 by definition and its
    // current balance follows from all the others.
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const auto add = [&](NodeId row, NodeId col, T value) {
            if (row != ground && col != ground) add_entry(k, row - 1, col - 1, value);
        };
        if (is_transistor(p)) {
            const TransistorLineOf<T>& t = transistors[transistor++];
            // Slopes of the current into one terminal, with p.a = collector,
            // p.b = base and p.c = emitter.
            const auto terminal = [&](NodeId row, T vbe, T vbc) {
                add(row, p.b, vbe + vbc);
                add(row, p.c, -vbe);
                add(row, p.a, -vbc);
            };
            terminal(p.a, t.collector_vbe, t.collector_vbc);
            terminal(p.b, t.base_vbe, t.base_vbc);
            terminal(p.c, -t.collector_vbe - t.base_vbe, -t.collector_vbc - t.base_vbc);
        } else if (p.kind == PartKind::OpAmp) {
            // The current leaves c, and ground takes it.
            const std::size_t row = branch_row_[k];
            const double scale = scaled ? row_scale(slope[k]) : 1.0;
            if (p.c != ground) {
                add_entry(k, p.c - 1, row, T(1.0));
                add_entry(k, row, p.c - 1, T(scale));
            }
            if (p.a != ground) add_entry(k, row, p.a - 1, -slope[k] * scale);
            if (p.b != ground) add_entry(k, row, p.b - 1, slope[k] * scale);
        } else if (p.kind == PartKind::CurrentByVoltage) {
            add(p.a, p.c, slope[k]);
            add(p.a, p.d, -slope[k]);
            add(p.b, p.c, -slope[k]);
            add(p.b, p.d, slope[k]);
        } else if (p.kind == PartKind::CurrentByCurrent) {
            const std::size_t followed = branch_row_[p.control];
            if (p.a != ground) add_entry(k, p.a - 1, followed, slope[k]);
            if (p.b != ground) add_entry(k, p.b - 1, followed, -slope[k]);
        } else if (p.kind == PartKind::CurrentByFormula) {
            const FormulaLine& f = formulas[formula++];
            for (std::size_t j = 0; j < p.follows.size(); ++j) {
                add(p.a, p.follows[j].plus, f.slopes[j]);
                add(p.a, p.follows[j].minus, -f.slopes[j]);
                add(p.b, p.follows[j].plus, -f.slopes[j]);
                add(p.b, p.follows[j].minus, f.slopes[j]);
            }
        } else if (has_branch(p)) {
            // The current leaves a and enters b.
            const std::size_t row = branch_row_[k];
            const FormulaLine* f = p.kind == PartKind::VoltageByFormula ? &formulas[formula++] : nullptr;
            const double scale = scaled ? f ? row_scale(f->steepest) : row_scale(slope[k]) : 1.0;
            if (p.a != ground) {
                add_entry(k, p.a - 1, row, T(1.0));
                add_entry(k, row, p.a - 1, T(scale));
            }
            if (p.b != ground) {
                add_entry(k, p.b - 1, row, T(-1.0));
                add_entry(k, row, p.b - 1, T(-scale));
            }
            // On its own current, or on what it follows.
            if (f) {
                for (std::size_t j = 0; j < p.follows.size(); ++j) {
                    if (p.follows[j].plus != ground) add_entry(k, row, p.follows[j].plus - 1, T(-f->slopes[j] * scale));
                    if (p.follows[j].minus != ground) add_entry(k, row, p.follows[j].minus - 1, T(f->slopes[j] * scale));
                }
            } else if (p.kind == PartKind::VoltageByVoltage) {
                if (p.c != ground) add_entry(k, row, p.c - 1, -slope[k] * scale);
                if (p.d != ground) add_entry(k, row, p.d - 1, slope[k] * scale);
            } else {
                add_entry(k, row, p.kind == PartKind::VoltageByCurrent ? branch_row_[p.control] : row, -slope[k] * scale);
            }
        } else if (p.kind != PartKind::CurrentSource) {
            // Current leaving a is slope * (Va - Vb); leaving b, the opposite.
            add(p.a, p.a, slope[k]);
            add(p.b, p.b, slope[k]);
            add(p.a, p.b, -slope[k]);
            add(p.b, p.a, -slope[k]);
        }
    }
    for (std::size_t c = 0; c < circuit_.couplings.size(); ++c) {
        const Coupling& coupling = circuit_.couplings[c];
        const std::size_t first = branch_row_[coupling.first], second = branch_row_[coupling.second];
        add_entry(circuit_.parts.size() + c, first, second, -mutual[c] * (scaled ? row_scale(slope[coupling.first]) : 1.0));
        add_entry(circuit_.parts.size() + c, second, first, -mutual[c] * (scaled ? row_scale(slope[coupling.second]) : 1.0));
    }
}

SparseMatrix Mna::matrix(const Terms& terms) const {
    SparseMatrix a(pattern_);
    auto place = places_.begin();
    stamp(terms.slope, terms.transistors, terms.formulas, terms.mutual, true, [&](std::size_t, std::size_t, std::size_t, double value) { a.value(*place++) += value; });
    for (std::size_t k : diagonal_) a.value(k) += terms.shunt;
    return a;
}

ComplexSparseMatrix Mna::ac_matrix(const std::vector<Complex>& slope, const std::vector<ComplexTransistorLine>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<Complex>& mutual) const {
    ComplexSparseMatrix a(pattern_);
    auto place = places_.begin();
    stamp(slope, transistors, formulas, mutual, true, [&](std::size_t, std::size_t, std::size_t, Complex value) { a.value(*place++) += value; });
    return a;
}

std::vector<Mna::Entry> Mna::entries(const std::vector<Complex>& slope, const std::vector<ComplexTransistorLine>& transistors, const std::vector<FormulaLine>& formulas, const std::vector<Complex>& mutual) const {
    std::vector<Entry> out;
    stamp(slope, transistors, formulas, mutual, false, [&](std::size_t part, std::size_t row, std::size_t col, Complex value) {
        const std::size_t parts = circuit_.parts.size();
        if (value != 0.0) out.push_back({part < parts ? circuit_.parts[part].name : circuit_.couplings[part - parts].name, row, col, value});
    });
    return out;
}

Mna::RightSide Mna::right_side(const std::vector<double>& guess, const Terms& terms) const {
    RightSide b{std::vector<double>(size_, 0.0), std::vector<double>(size_, 0.0)};
    const auto volts = [&](NodeId node) { return node == ground ? 0.0 : guess[node - 1]; };
    const auto leave = [&](NodeId node, double amperes, double size) {
        if (node == ground) return;
        b.values[node - 1] -= amperes;
        b.size[node - 1] += size;
    };
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[transistor++];
            const double e = volts(p.b) - volts(p.c) - t.vbe, c = volts(p.b) - volts(p.a) - t.vbc;
            const double collector = t.collector + t.collector_vbe * e + t.collector_vbc * c;
            const double base = t.base + t.base_vbe * e + t.base_vbc * c;
            const double collector_size = std::abs(t.collector_vbe * e) + std::abs(t.collector_vbc * c);
            const double base_size = std::abs(t.base_vbe * e) + std::abs(t.base_vbc * c);
            leave(p.a, collector, collector_size);
            leave(p.b, base, base_size);
            leave(p.c, -collector - base, collector_size + base_size);
            continue;
        }
        const double slope = terms.slope[k], v = volts(p.a) - volts(p.b);
        double leaving = 0.0, size = 0.0;  // current along its path that the guess gives
        if (follows_formula(p)) {
            const FormulaLine& f = terms.formulas[formula++];
            double line = f.value;
            size = std::abs(f.value);
            for (std::size_t j = 0; j < p.follows.size(); ++j) {
                const double u = volts(p.follows[j].plus), w = volts(p.follows[j].minus);
                line += f.slopes[j] * (u - w - f.at[j]);
                size += std::abs(f.slopes[j]) * (std::abs(u) + std::abs(w) + std::abs(f.at[j]));
            }
            leaving = line;
            if (p.kind == PartKind::VoltageByFormula) {
                const std::size_t row = branch_row_[k];
                b.values[row] = (line - v) * row_scale(f.steepest);
                b.size[row] = (size + std::abs(v)) * row_scale(f.steepest);
                leaving = guess[row];
                size = std::abs(leaving);
            }
        } else if (p.kind == PartKind::OpAmp) {
            const std::size_t row = branch_row_[k];
            const double rise = slope * (v - terms.start[k]);
            b.values[row] = (terms.offset[k] - (volts(p.c) - rise)) * row_scale(slope);
            b.size[row] = (std::abs(slope * v) + std::abs(rise) + std::abs(volts(p.c))) * row_scale(slope);
            leaving = guess[row];
            size = std::abs(leaving);
        } else if (p.kind == PartKind::CurrentByVoltage || p.kind == PartKind::CurrentByCurrent) {
            leaving = p.kind == PartKind::CurrentByVoltage ? slope * (volts(p.c) - volts(p.d)) : slope * guess[branch_row_[p.control]];
            size = std::abs(leaving);
        } else if (has_branch(p)) {
            const std::size_t row = branch_row_[k];
            const double i = guess[row];
            const double drop = p.kind == PartKind::VoltageByVoltage ? slope * (volts(p.c) - volts(p.d))
                                : p.kind == PartKind::VoltageByCurrent ? slope * guess[branch_row_[p.control]] : slope * (i - terms.start[k]);
            b.values[row] = (terms.offset[k] - (v - drop)) * row_scale(slope);
            const bool subtracted = p.a != ground && p.b != ground;
            b.size[row] = ((subtracted ? std::abs(v) : 0.0) + std::abs(drop)) * row_scale(slope);
            leaving = i;
            size = std::abs(i);
        } else {
            const double line = slope * (v - terms.start[k]);
            leaving = line + terms.offset[k];
            size = std::abs(line);
        }
        const auto [from, to] = current_path(p);
        leave(from, leaving, size);
        leave(to, -leaving, size);
    }
    for (std::size_t c = 0; c < circuit_.couplings.size(); ++c) {
        const auto add = [&](std::size_t coil, std::size_t other) {
            const double drop = terms.mutual[c] * (guess[branch_row_[other]] - terms.start[other]) * row_scale(terms.slope[coil]);
            b.values[branch_row_[coil]] += drop;
            b.size[branch_row_[coil]] += std::abs(drop);
        };
        add(circuit_.couplings[c].first, circuit_.couplings[c].second);
        add(circuit_.couplings[c].second, circuit_.couplings[c].first);
    }
    if (terms.shunt > 0.0)
        for (std::size_t i = 0; i < voltages_; ++i) b.values[i] -= terms.shunt * (guess[i] - (terms.shunt_to.empty() ? 0.0 : terms.shunt_to[i]));
    return b;
}

Solution Mna::unpack(const std::vector<double>& guess, const std::vector<double>& change, const Terms& terms) const {
    Solution s;
    s.volts.assign(circuit_.nodes.size(), 0.0);
    for (std::size_t i = 0; i < voltages_; ++i) s.volts[i + 1] = guess[i] + change[i];
    const auto in = [](const std::vector<double>& x, NodeId node) { return node == ground ? 0.0 : x[node - 1]; };
    constexpr double epsilon = std::numeric_limits<double>::epsilon();
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[transistor++];
            const auto distance = [&](NodeId minus, double start) {
                return in(guess, p.b) - in(guess, minus) - start + (in(change, p.b) - in(change, minus));
            };
            const double e = distance(p.c, t.vbe), c = distance(p.a, t.vbc);
            const double collector = t.collector + t.collector_vbe * e + t.collector_vbc * c;
            const double base = t.base + t.base_vbe * e + t.base_vbc * c;
            s.amperes.insert(s.amperes.end(), {collector, base, -collector - base});
            const double size = std::abs(in(change, p.a)) + std::abs(in(change, p.b)) + std::abs(in(change, p.c));
            const double slope = t.steepness();
            s.line_rounding = std::max(s.line_rounding, slope * size * epsilon);
            continue;
        }
        double amperes = terms.offset[k];  // all there is for a current source
        const FormulaLine* f = follows_formula(p) ? &terms.formulas[formula++] : nullptr;
        if (p.kind == PartKind::CurrentByFormula) {
            amperes = f->value;
            double size = std::abs(f->value);
            for (std::size_t j = 0; j < p.follows.size(); ++j) {
                const auto [plus, minus] = p.follows[j];
                const double before = in(guess, plus) - in(guess, minus) - f->at[j];
                amperes += f->slopes[j] * (before + (in(change, plus) - in(change, minus)));
                size += std::abs(f->slopes[j]) * (std::abs(before) + std::abs(in(change, plus)) + std::abs(in(change, minus)));
            }
            s.line_rounding = std::max(s.line_rounding, size * epsilon);
        } else if (has_branch(p)) {
            amperes = guess[branch_row_[k]] + change[branch_row_[k]];
        } else if (p.kind == PartKind::Resistor) {
            amperes = (s.volts[p.a] - s.volts[p.b]) / p.value;
            const double size = std::abs(s.volts[p.a]) + std::abs(s.volts[p.b]);
            s.line_rounding = std::max(s.line_rounding, size / p.value * epsilon);
        } else if (p.kind == PartKind::CurrentByVoltage) {
            amperes = p.value * (s.volts[p.c] - s.volts[p.d]);
            s.line_rounding = std::max(s.line_rounding, std::abs(p.value) * (std::abs(s.volts[p.c]) + std::abs(s.volts[p.d])) * epsilon);
        } else if (p.kind == PartKind::CurrentByCurrent) {
            amperes = p.value * (guess[branch_row_[p.control]] + change[branch_row_[p.control]]);
            s.line_rounding = std::max(s.line_rounding, std::abs(amperes) * epsilon);
        } else if (follows_change(p)) {
            // From the change itself, not from the new voltages.
            const double before = in(guess, p.a) - in(guess, p.b) - terms.start[k];
            amperes += terms.slope[k] * (before + (in(change, p.a) - in(change, p.b)));
            const double size = std::abs(before) + std::abs(in(change, p.a)) + std::abs(in(change, p.b));
            s.line_rounding = std::max(s.line_rounding, terms.slope[k] * size * epsilon);
        }
        s.amperes.push_back(amperes);
    }
    return s;
}

std::vector<double> Mna::next_guess(const Solution& solution) const {
    std::vector<double> x(solution.volts.begin() + 1, solution.volts.end());
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k)
        if (has_branch(circuit_.parts[k]))
            x.push_back(circuit_.parts[k].kind == PartKind::Inductor ? solution.amperes[first_current_[k]] : 0.0);
    return x;
}

Mna::Checks Mna::check(const SparseMatrix& a, const RightSide& b, const std::vector<double>& change,
                       const Solution& solution, const Terms& terms, double tolerance,
                       double peak_voltage, double peak_current) const {
    Checks checks;
    checks.passed = true;
    const double rounding = static_cast<double>(size_ + 1) * std::numeric_limits<double>::epsilon();
    const double floor = 16.0 * rounding;  // elimination adds a little to each operation's rounding
    double volts_change = 0.0;
    for (std::size_t i = 0; i < voltages_; ++i) volts_change = std::max(volts_change, std::abs(change[i]));

    // Kirchhoff's current law, part by part.
    const std::size_t nodes = circuit_.nodes.size();
    std::vector<double> net(nodes, 0.0);        // current leaving each node
    std::vector<double> term_size(nodes, 0.0);  // size of the terms behind it
    std::vector<double> noise(nodes, floor * peak_current);      // size of rounding, at most
    std::size_t transistor = 0, formula = 0;
    for (std::size_t k = 0; k < circuit_.parts.size(); ++k) {
        const Part& p = circuit_.parts[k];
        const double amperes = solution.amperes[first_current_[k]];
        if (is_transistor(p)) {
            const TransistorLine& t = terms.transistors[transistor++];
            const double slope = t.steepness();
            const NodeId nodes_of_part[] = {p.a, p.b, p.c};
            for (std::size_t i = 0; i < 3; ++i) {
                net[nodes_of_part[i]] += solution.amperes[first_current_[k] + i];
                term_size[nodes_of_part[i]] += std::abs(solution.amperes[first_current_[k] + i]);
                noise[nodes_of_part[i]] += floor * slope * (volts_change + std::max(std::abs(t.vbe), std::abs(t.vbc)));
            }
            continue;
        }
        double size = std::abs(amperes), part_noise = peak_current;
        const FormulaLine* f = follows_formula(p) ? &terms.formulas[formula++] : nullptr;
        if (p.kind == PartKind::CurrentByFormula) {
            size += std::abs(f->value);
            part_noise = std::abs(f->value);
            for (std::size_t j = 0; j < p.follows.size(); ++j) part_noise += std::abs(f->slopes[j]) * (volts_change + std::abs(f->at[j]));
        } else if (p.kind == PartKind::Resistor) {
            size = terms.slope[k] * (std::abs(solution.volts[p.a]) + std::abs(solution.volts[p.b]));
            part_noise = terms.slope[k] * peak_voltage;
        } else if (p.kind == PartKind::CurrentByVoltage) {
            size = std::abs(p.value) * (std::abs(solution.volts[p.c]) + std::abs(solution.volts[p.d]));
            part_noise = std::abs(p.value) * peak_voltage;
        } else if (p.kind == PartKind::CurrentByCurrent) {
            part_noise = std::abs(p.value) * peak_current;
        } else if (follows_change(p) && !has_branch(p)) {
            size += std::abs(terms.offset[k]);
            // A tangent touches its curve at start, away from the guess.
            part_noise = terms.slope[k] * (volts_change + (p.kind == PartKind::Capacitor ? 0.0 : std::abs(terms.start[k])));
        }
        const auto [from, to] = current_path(p);
        net[from] += amperes;
        net[to] -= amperes;
        term_size[from] += size;
        term_size[to] += size;
        noise[from] += floor * part_noise;
        noise[to] += floor * part_noise;
    }
    // Ground has no equation of its own: its imbalance is the sum of the
    // rounding left at all the other nodes, so its allowance is the sum of theirs.
    for (NodeId node = 1; node < nodes; ++node) {
        term_size[ground] += term_size[node];
        noise[ground] += noise[node];
    }
    for (NodeId node = 0; node < nodes; ++node) {
        checks.kcl_error = std::max(checks.kcl_error, std::abs(net[node]));
        // Written so that a NaN fails the check.
        if (!(std::abs(net[node]) <= std::max(tolerance * term_size[node], noise[node]))) checks.passed = false;
    }

    // The mismatch left in each equation, relative to its terms.
    checks.equation_bound.resize(size_);
    for (std::size_t i = 0; i < size_; ++i) {
        double mismatch = -b.values[i], size = std::abs(b.values[i]);
        double row_noise = floor * (b.size[i] + (i < voltages_ ? peak_current : 0.0));
        for (std::size_t k = a.begin(i); k < a.end(i); ++k) {
            const std::size_t j = a.column(k);
            mismatch += a.value(k) * change[j];
            size += std::abs(a.value(k) * change[j]);
            // A node row holds C / step, which acts only on the change.
            const double largest = j >= voltages_ ? peak_current : i < voltages_ ? volts_change : peak_voltage;
            row_noise += floor * std::abs(a.value(k)) * largest;
        }
        if (size > 0.0) checks.equation_error = std::max(checks.equation_error, std::abs(mismatch) / size);
        if (!(std::abs(mismatch) <= std::max(tolerance * size, row_noise))) checks.passed = false;
        checks.equation_bound[i] = std::abs(mismatch) + rounding * (size + b.size[i]);
    }
    return checks;
}

double Mna::rounding_error(const Factors& lu, const std::vector<double>& equation_bound, double largest_voltage,
                           double largest_current) const {
    std::vector<double> scale(size_);
    for (std::size_t i = 0; i < size_; ++i) {
        const double largest = i < voltages_ ? largest_voltage : largest_current;
        scale[i] = largest > 0.0 ? 1.0 / largest : 1.0;
    }
    return lu.error_bound(equation_bound, scale);
}

Mna::Rounding Mna::rounding(const Factors& lu, const std::vector<double>& equation_bound, const Solution& solution) const {
    // Weighing one kind of unknown by zero leaves the largest error of the other.
    std::vector<double> scale(size_, 0.0);
    Rounding out;
    std::fill_n(scale.begin(), voltages_, 1.0);
    if (voltages_ > 0) out.volts = lu.error_bound(equation_bound, scale);
    std::fill(scale.begin(), scale.end(), 1.0);
    std::fill_n(scale.begin(), voltages_, 0.0);
    if (size_ > voltages_) out.amperes = lu.error_bound(equation_bound, scale);
    out.amperes = std::max(out.amperes, solution.line_rounding);
    return out;
}

Sizes sizes_that_matter(const Circuit& circuit, double largest_voltage, double largest_current, double volt_error, double ampere_error) {
    double least = INFINITY, most = 0.0;
    for (const Part& p : circuit.parts)
        if (p.kind == PartKind::Resistor) {
            least = std::min(least, p.value);
            most = std::max(most, p.value);
        }
    if (most == 0.0) least = most = 1e6;  // no resistors: a cautious guess
    if (largest_current <= ampere_error) return {largest_voltage, largest_voltage / most, false, true};
    if (largest_voltage <= volt_error) return {largest_current * least, largest_current, true, false};
    return {largest_voltage, largest_current};
}

}  // namespace komvos
