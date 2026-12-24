#pragma once
// Solves the circuit equations at one instant, with or without diodes and
// transistors. Private to the solver.

#include <optional>
#include <vector>

#include "devices.hpp"
#include "komvos/dc.hpp"
#include "komvos/lu.hpp"
#include "mna.hpp"

namespace komvos {

// Newton-Raphson. Replace every curve by its tangent at the present junction
// voltages, solve the resulting linear circuit, and repeat from the voltages
// it gives, until the tangents agree with the curves.
class Newton {
public:
    Newton(const Circuit& circuit, const Mna& mna, const NewtonSettings& settings)
        : circuit_(circuit), mna_(mna), settings_(settings), devices_(circuit) {}

    const Devices& devices() const { return devices_; }

    // On success the members below describe the solution. guess is the point
    // that changes are measured from (see Mna) and stays the same throughout.
    // On failure, failure says why.
    //   from: junction voltages for the first tangents
    //   help: if plain iteration fails, reach the circuit in easy stages
    bool solve(const Terms& terms, const std::vector<double>& guess, const std::vector<double>& from, bool help);
    // The same, but only by letting the circuit settle from the guess.
    bool solve_by_settling(const Terms& terms, const std::vector<double>& guess);

    Code failure = Code::NoConvergence;
    Terms terms;  // with the tangents filled in
    Matrix matrix{0};
    std::optional<Lu> lu;
    Mna::RightSide right_side;
    std::vector<double> change;
    Solution solution;
    // What the last tangents miss, in amperes: an error in each node's equation.
    Devices::Mismatch mismatch;
    int iterations = 0;  // in total, over all attempts
    Help used = Help::None;

    // Explains a NoConvergence failure, naming the parts to look at.
    Diagnostic explain(const std::string& when = "") const;

    // Adds the mismatch to the checks, so that error estimates include it.
    void add_mismatch(Mna::Checks& checks) const;

private:
    bool iterate(const Terms& base, const std::vector<double>& guess, std::vector<double> at);
    bool step_gmin(const Terms& base, const std::vector<double>& guess);
    bool step_sources(const Terms& base, const std::vector<double>& guess);

    bool settle(const Terms& base, const std::vector<double>& guess);

    const Circuit& circuit_;
    const Mna& mna_;
    const NewtonSettings& settings_;
    Devices devices_;
    std::vector<double> asked_;  // node voltages where plain iteration gave up
};

}  // namespace komvos
