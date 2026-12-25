#pragma once
// Coils that share a core. Private to the solver.

#include <cstddef>
#include <vector>

#include "komvos/netlist.hpp"

namespace komvos {

// The coils on one core, with v = L di/dt for all of them together. L is the
// matrix with their own inductances on the diagonal and the mutual ones beside it.
struct CoilGroup {
    std::vector<std::size_t> coils;  // indices in Circuit::parts, rising
    std::vector<double> inductance;  // henries, row by row
    std::vector<double> factor;      // lower triangle G with L = G G^T, after Cholesky; empty if there is none

    // Whether such coils can exist. The energy i^T L i / 2 of their field cannot be negative.
    bool possible() const { return !factor.empty(); }
    // The rise of each current, in amperes per second, that these voltages cause.
    std::vector<double> rates(std::vector<double> volts) const;
    // Flux through each coil, in volt-seconds: L times the currents.
    std::vector<double> flux(const std::vector<double>& amperes) const;
};

// One group for each core with coupled coils. A coil on its own is in none.
std::vector<CoilGroup> coupled_coils(const Circuit& circuit);

}  // namespace komvos
