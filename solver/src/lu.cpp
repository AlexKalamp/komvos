#include "komvos/lu.hpp"
namespace komvos {
std::optional<Lu> Lu::factor(Matrix a) { return Lu(std::move(a), {}); }
std::vector<double> Lu::solve(std::vector<double> b) const { return b; }
std::vector<double> Lu::solve_transposed(std::vector<double> b) const { return b; }
double Lu::error_bound(const std::vector<double>&, const std::vector<double>&) const { return 0; }
}
