#pragma once
// Solves the circuit equations at one instant, with or without diodes,
// transistors and op-amps. Private to the solver.

#include <optional>
#include <vector>

#include "devices.hpp"
#include "komvos/dc.hpp"
#include "komvos/explain.hpp"
#include "komvos/lu.hpp"
#include "komvos/sparse.hpp"
#include "mna.hpp"

namespace komvos {

// Newton-Raphson. Replace every curve by its tangent at the present
// voltages, solve the resulting linear circuit, and repeat from the voltages
// it gives, until the tangents agree with the curves.
class Newton {
public:
    Newton(const Circuit& circuit, const Mna& mna, const DcSettings& settings)
        : lu(settings.linear), solver_(settings.linear), circuit_(circuit), mna_(mna), settings_(settings.newton), devices_(circuit) {}

    const Devices& devices() const { return devices_; }

    // On success the members below describe the solution. guess is the point
    // that changes are measured from (see Mna) and stays the same throughout.
    // On failure, failure says why.
    //   from: voltages for the first tangents, as in Devices
    //   help: if plain iteration fails, reach the circuit in easy stages
    bool solve(const Terms& terms, const std::vector<double>& guess, const std::vector<double>& from, bool help);
    // The same, but only by letting the circuit settle from the guess.
    bool solve_by_settling(const Terms& terms, const std::vector<double>& guess);
    // After solve() succeeded: if transistors hold each other in balance, as in a latch
    // with both outputs half way, moves on to a state that lasts and returns true.
    // The members below then describe that one.
    bool leave_balance(const Terms& terms, const std::vector<double>& guess);
    // After solve() succeeded: solves the last linear equations again with iterative refinement, for the
    // rare case that elimination mixed rows of very different size and left more than rounding in one.
    void refine();

    Code failure = Code::NoConvergence;
    Terms terms;  // with the tangents filled in
    SparseMatrix matrix;
    Factors lu;
    Mna::RightSide right_side;
    std::vector<double> change;
    Solution solution;
    // What the last tangents miss: an error in each equation.
    Devices::Mismatch mismatch;
    int iterations = 0;  // in total, over all attempts
    Help used = Help::None;

    // Where to write down every iteration, if anyone wants to see them.
    std::vector<Iteration>* record = nullptr;

    // Explains a NoConvergence failure, naming the parts to look at.
    Diagnostic explain(const std::string& when = "") const;

    // The error the mismatch leaves in the solution: how far one more iteration
    // would move it. This keeps the signs, unlike an estimate of rounding. What
    // a diode's current misses at one end it misses at the other too, so it
    // cannot shift a section that is joined to ground only by a blocking diode.
    Mna::Rounding left_over() const;

private:
    // Iterates to a solution, and on to another if a real circuit would not stay there.
    bool converge(const Terms& base, const std::vector<double>& guess, const std::vector<double>& at);
    // Op-amps that would leave the present solution by themselves.
    std::vector<std::size_t> unstable() const;
    // A disturbance of the node voltages that would grow by itself.
    struct Growth {
        std::vector<double> volts;  // its shape, by unknown node; the largest is 1
        double shunt;               // siemens; see growing()
    };
    std::optional<Growth> growing();
    bool follow(const Terms& base, const std::vector<double>& guess, const Growth& growth, int side);
    bool iterate(const Terms& base, const std::vector<double>& guess, std::vector<double> at);
    bool step_gmin(const Terms& base, const std::vector<double>& guess);
    bool step_sources(const Terms& base, const std::vector<double>& guess);

    bool settle(const Terms& base, const std::vector<double>& guess);

    const LinearSolver solver_;
    const Circuit& circuit_;
    const Mna& mna_;
    const NewtonSettings& settings_;
    Devices devices_;
    std::vector<double> guess_;  // of the last iteration
    bool full_steps_ = false;    // see Limits
    std::vector<double> asked_;  // node voltages where plain iteration gave up
};

// The warning to give when leave_balance() returned true.
Diagnostic several_states();

}  // namespace komvos
