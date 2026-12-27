#pragma once
// Internal hooks that let "Show the maths" watch the solver at work.

#include <optional>
#include <vector>

#include "komvos/explain.hpp"
#include "logic.hpp"
#include "mna.hpp"
#include "newton.hpp"

namespace komvos {

// The working behind one solution.
struct Capture {
    Terms terms;
    Solution solution;
    std::vector<Iteration> iterations;
    double time = 0.0, step = 0.0;
    Method method = Method::BackwardEuler;
    bool capacitor_branches = false;  // how Mna was set up
    Logic::State logic;  // DC only
};

// solve_dc, saving its working.
//   from: node voltages, ground first, of a similar circuit to start from. A circuit that can rest in several
//   states then stays in the one it is in, if that still exists. Empty to start from nothing.
//   logic: likewise for its chips, and also null.
DcResult solve_dc(const Circuit& circuit, const DcSettings& settings, Capture* capture, const std::vector<double>& from = {}, const Logic::State* logic = nullptr);

// Runs until the first step that ends at capture.time or later, and saves that
// step. The result is only complete enough to tell whether it failed.
TransientResult solve_transient(const Circuit& circuit, const TransientSettings& settings, Capture* capture);

}  // namespace komvos
