#include "coils.hpp"

#include <algorithm>
#include <cmath>

namespace komvos {
namespace {

// Written as L = G G^T, which exists exactly if L is positive definite.
std::vector<double> cholesky(const std::vector<double>& l, std::size_t n) {
    std::vector<double> g(n * n, 0.0);
    for (std::size_t j = 0; j < n; ++j) {
        double rest = l[j * n + j];
        for (std::size_t k = 0; k < j; ++k) rest -= g[j * n + k] * g[j * n + k];
        // Less than this is rounding.
        if (!(rest > 1e-12 * l[j * n + j])) return {};
        g[j * n + j] = std::sqrt(rest);
        for (std::size_t i = j + 1; i < n; ++i) {
            double sum = l[i * n + j];
            for (std::size_t k = 0; k < j; ++k) sum -= g[i * n + k] * g[j * n + k];
            g[i * n + j] = sum / g[j * n + j];
        }
    }
    return g;
}

}  // namespace

std::vector<double> CoilGroup::rates(std::vector<double> v) const {
    const std::size_t n = coils.size();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < i; ++k) v[i] -= factor[i * n + k] * v[k];
        v[i] /= factor[i * n + i];
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t k = i + 1; k < n; ++k) v[i] -= factor[k * n + i] * v[k];
        v[i] /= factor[i * n + i];
    }
    return v;
}

std::vector<double> CoilGroup::flux(const std::vector<double>& amperes) const {
    const std::size_t n = coils.size();
    std::vector<double> out(n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) out[i] += inductance[i * n + j] * amperes[j];
    return out;
}

std::vector<CoilGroup> coupled_coils(const Circuit& circuit) {
    // Give every coil a number of its own, and both coils of a coupling the lower of theirs.
    std::vector<std::size_t> core(circuit.parts.size());
    for (std::size_t k = 0; k < core.size(); ++k) core[k] = k;
    for (const Coupling& c : circuit.couplings) {
        const auto [low, high] = std::minmax(core[c.first], core[c.second]);
        std::replace(core.begin(), core.end(), std::size_t{high}, std::size_t{low});
    }
    std::vector<CoilGroup> out;
    for (std::size_t first = 0; first < core.size(); ++first) {
        if (core[first] != first || std::count(core.begin(), core.end(), first) < 2) continue;
        CoilGroup group;
        for (std::size_t k = first; k < core.size(); ++k)
            if (core[k] == first) group.coils.push_back(k);
        const std::size_t n = group.coils.size();
        group.inductance.assign(n * n, 0.0);
        const auto place = [&](std::size_t part) {
            return static_cast<std::size_t>(std::lower_bound(group.coils.begin(), group.coils.end(), part) - group.coils.begin());
        };
        for (std::size_t i = 0; i < n; ++i) group.inductance[i * n + i] = circuit.parts[group.coils[i]].value;
        for (const Coupling& c : circuit.couplings) {
            if (core[c.first] != first) continue;
            const std::size_t i = place(c.first), j = place(c.second);
            group.inductance[i * n + j] = group.inductance[j * n + i] = c.mutual;
        }
        group.factor = cholesky(group.inductance, n);
        out.push_back(std::move(group));
    }
    return out;
}

}  // namespace komvos
