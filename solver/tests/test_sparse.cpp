#include <algorithm>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <map>
#include <random>

#include "komvos/ac.hpp"
#include "komvos/sparse.hpp"
#include "komvos/transient.hpp"

using namespace komvos;

namespace {

template <class T>
using Places = std::map<std::pair<std::size_t, std::size_t>, T>;

template <class T>
BasicSparseMatrix<T> make(std::size_t n, const Places<T>& places) {
    Pattern pattern{n, {0}, {}};
    auto next = places.begin();
    for (std::size_t i = 0; i < n; ++i) {
        for (; next != places.end() && next->first.first == i; ++next) pattern.column.push_back(next->first.second);
        pattern.row_start.push_back(pattern.column.size());
    }
    BasicSparseMatrix<T> a(std::make_shared<const Pattern>(std::move(pattern)));
    std::size_t k = 0;
    for (const auto& [at, value] : places) a.value(k++) = value;
    return a;
}

std::mt19937 rng(11);
double any() { return std::uniform_real_distribution<double>(-1.0, 1.0)(rng); }
template <class T>
T number() {
    if constexpr (std::is_same_v<T, Complex>) return {any(), any()};
    else return any();
}

// A few numbers per row, and none of the diagonal in places, so it must swap.
template <class T>
Places<T> scattered(std::size_t n) {
    Places<T> places;
    for (std::size_t i = 0; i < n; ++i) {
        places[{i, (i * 7 + 3) % n}] = number<T>() + 2.0;  // n is no multiple of 7: one in every column
        for (int k = 0; k < 3; ++k) places[{i, rng() % n}] = number<T>();
    }
    return places;
}

template <class T>
std::vector<T> times(const BasicSparseMatrix<T>& a, const std::vector<T>& x, bool transposed) {
    std::vector<T> b(a.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t k = a.begin(i); k < a.end(i); ++k)
            transposed ? b[a.column(k)] += a.value(k) * x[i] : b[i] += a.value(k) * x[a.column(k)];
    return b;
}

template <class T>
void check_recovers(const BasicSparseLu<T>& lu, const BasicSparseMatrix<T>& a) {
    std::vector<T> x(a.size());
    for (T& v : x) v = number<T>();
    const auto y = lu.solve(times(a, x, false)), z = lu.solve_transposed(times(a, x, true));
    double worst = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) worst = std::max({worst, std::abs(y[i] - x[i]), std::abs(z[i] - x[i])});
    CHECK(worst < 1e-9);
}

}  // namespace

TEMPLATE_TEST_CASE("sparse LU recovers x from A x and A^T x", "", double, Complex) {
    for (std::size_t n : {1u, 2u, 5u, 40u, 300u}) {
        CAPTURE(n);
        const auto a = make<TestType>(n, scattered<TestType>(n));
        BasicSparseLu<TestType> lu;
        REQUIRE(lu.factor(a));
        check_recovers(lu, a);
    }
}

TEST_CASE("the order is reused for new numbers, and replaced when a pivot fades") {
    auto a = make<double>(150, scattered<double>(150));
    SparseLu lu;
    REQUIRE(lu.factor(a));
    CHECK(lu.orders_chosen() == 1);
    for (std::size_t k = 0; k < a.pattern().column.size(); ++k) a.value(k) *= 1.0 + 0.01 * any();
    REQUIRE(lu.factor(a));
    CHECK(lu.orders_chosen() == 1);
    check_recovers(lu, a);

    // The pivots were the ones on the diagonal. Now they are all but gone.
    auto b = make<double>(2, {{{0, 0}, 1.0}, {{0, 1}, 0.5}, {{1, 0}, 0.5}, {{1, 1}, 1.0}});
    SparseLu small;
    REQUIRE(small.factor(b));
    b.value(0) = b.value(3) = 1e-20;
    REQUIRE(small.factor(b));
    CHECK(small.orders_chosen() == 2);
    check_recovers(small, b);
}

TEST_CASE("sparse LU refuses singular and non-finite matrices, and recovers") {
    SparseLu lu;
    CHECK_FALSE(lu.factor(make<double>(2, {{{0, 0}, 1.0}, {{0, 1}, 2.0}, {{1, 0}, 2.0}, {{1, 1}, 4.0}})));
    CHECK_FALSE(lu.factor(make<double>(2, {{{0, 0}, 1.0}, {{1, 0}, 1.0}})));  // an empty column
    CHECK_FALSE(lu.factor(make<double>(2, {{{0, 0}, 0.0}, {{1, 1}, 1.0}})));  // stored, but zero
    CHECK_FALSE(lu.factor(make<double>(1, {{{0, 0}, std::nan("")}})));
    CHECK_FALSE(lu.factor(make<double>(1, {{{0, 0}, INFINITY}})));
    const auto good = make<double>(1, {{{0, 0}, 2.0}});
    REQUIRE(lu.factor(good));
    CHECK(lu.solve({3.0})[0] == 1.5);
}

TEST_CASE("a chain needs no fill, and an arrow only if taken the wrong way round") {
    // Chain: every row touches its neighbours. Arrow: one node joined to all others.
    const std::size_t n = 200;
    Places<double> chain, arrow;
    for (std::size_t i = 0; i < n; ++i) {
        chain[{i, i}] = arrow[{i, i}] = 4.0;
        if (i > 0) chain[{i, i - 1}] = chain[{i - 1, i}] = arrow[{0, i}] = arrow[{i, 0}] = -1.0;
    }
    arrow[{0, 0}] = 500.0;
    for (const auto& places : {chain, arrow}) {
        SparseLu lu;
        REQUIRE(lu.factor(make<double>(n, places)));
        CHECK(lu.stored() == places.size());
    }
}

TEST_CASE("both methods estimate the same error bound") {
    const auto a = make<double>(60, scattered<double>(60));
    std::vector<double> w(60), scale(60);
    for (std::size_t i = 0; i < 60; ++i) {
        w[i] = 1e-16 * std::abs(any());
        scale[i] = std::abs(any());
    }
    Factors dense(LinearSolver::Dense), sparse(LinearSolver::Sparse);
    REQUIRE(dense.factor(a));
    REQUIRE(sparse.factor(a));
    const double want = dense.error_bound(w, scale);
    CHECK(std::abs(sparse.error_bound(w, scale) - want) <= 1e-9 * want);
}

namespace {

// Sections of series resistor and inductor, capacitor and diode to ground.
Circuit ladder(int sections) {
    std::string text = "V1 n0 0 SIN(1 2 1k) AC 1\n.model DX D(IS=10f N=1)\n";
    for (int i = 0; i < sections; ++i) {
        const std::string k = std::to_string(i), from = "n" + k, to = "n" + std::to_string(i + 1);
        text += "R" + k + " " + from + " m" + k + " 100\nL" + k + " m" + k + " " + to + " 1m\nC" + k + " " + to + " 0 10n\n";
        text += "RP" + k + " " + to + " 0 10k\n";
        if (i % 5 == 0) text += "D" + k + " " + to + " 0 DX\n";
    }
    const auto parsed = parse_netlist(text);
    REQUIRE(parsed.ok());
    return parsed.circuit;
}

}  // namespace

TEST_CASE("every analysis gives the same answer with either method") {
    const Circuit circuit = ladder(25);
    DcSettings dense, sparse;
    dense.linear = LinearSolver::Dense;
    sparse.linear = LinearSolver::Sparse;

    const DcResult a = solve_dc(circuit, dense), b = solve_dc(circuit, sparse);
    REQUIRE((a.status == Status::Solved && b.status == Status::Solved));
    CHECK(a.unknowns > 60);
    for (std::size_t i = 0; i < a.voltages.size(); ++i) CHECK(std::abs(a.voltages[i].volts - b.voltages[i].volts) < 1e-9);
    for (std::size_t i = 0; i < a.currents.size(); ++i) CHECK(std::abs(a.currents[i].amperes - b.currents[i].amperes) < 1e-11);

    AcSettings sweep;
    sweep.sweep = {AcCommand::Spacing::Decade, 5, 10.0, 1e6};
    sweep.checks = dense;
    const AcResult c = solve_ac(circuit, sweep);
    sweep.checks = sparse;
    const AcResult d = solve_ac(circuit, sweep);
    REQUIRE((c.status == Status::Solved && d.status == Status::Solved));
    double worst = 0.0;
    for (std::size_t n = 0; n < c.voltages.size(); ++n)
        for (std::size_t f = 0; f < c.frequencies.size(); ++f) worst = std::max(worst, std::abs(c.voltages[n][f] - d.voltages[n][f]));
    CHECK(worst < 1e-9);

    TransientSettings run;
    run.stop = 2e-4;
    run.fixed = FixedStep{1e-6, Method::Trapezoidal};  // the same times in both
    run.checks = dense;
    const TransientResult e = solve_transient(circuit, run);
    run.checks = sparse;
    const TransientResult f = solve_transient(circuit, run);
    REQUIRE((e.status == Status::Solved && f.status == Status::Solved));
    REQUIRE(e.times == f.times);
    worst = 0.0;
    for (std::size_t n = 0; n < e.voltages.size(); ++n)
        for (std::size_t t = 0; t < e.times.size(); ++t) worst = std::max(worst, std::abs(e.voltages[n][t] - f.voltages[n][t]));
    CHECK(worst < 1e-6);
}
