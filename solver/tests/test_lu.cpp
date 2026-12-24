#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <random>

#include "komvos/lu.hpp"

using namespace komvos;
using Catch::Matchers::WithinRel;

static Matrix make(std::size_t n, std::initializer_list<double> values) {
    Matrix m(n);
    std::size_t k = 0;
    for (double v : values) {
        m(k / n, k % n) = v;
        ++k;
    }
    return m;
}

TEST_CASE("solves a small system") {
    const auto lu = Lu::factor(make(2, {2, 1, 1, 3}));
    REQUIRE(lu);
    const auto x = lu->solve({3, 5});
    CHECK_THAT(x[0], WithinRel(0.8, 1e-15));
    CHECK_THAT(x[1], WithinRel(1.4, 1e-15));
}

TEST_CASE("swaps rows when the diagonal is zero or tiny") {
    auto lu = Lu::factor(make(2, {0, 1, 1, 0}));
    REQUIRE(lu);
    CHECK(lu->solve({3, 5}) == std::vector<double>{5, 3});
    // Without pivoting, 1e-20 wipes out the other entries and gives x = 0.
    lu = Lu::factor(make(2, {1e-20, 1, 1, 1}));
    REQUIRE(lu);
    const auto x = lu->solve({1, 2});
    CHECK_THAT(x[0], WithinRel(1.0, 1e-14));
    CHECK_THAT(x[1], WithinRel(1.0, 1e-14));
}

TEST_CASE("singular and non-finite matrices are refused") {
    CHECK_FALSE(Lu::factor(make(2, {1, 2, 2, 4})));
    CHECK_FALSE(Lu::factor(make(2, {0, 0, 0, 0})));
    CHECK_FALSE(Lu::factor(make(2, {std::nan(""), 1, 1, 1})));
    CHECK_FALSE(Lu::factor(make(2, {1, INFINITY, 1, 1})));
}

TEST_CASE("random systems: A x = b and A^T x = b both recover x") {
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> uniform(-1, 1);
    for (std::size_t n : {1u, 3u, 10u, 60u}) {
        CAPTURE(n);
        Matrix a(n);
        std::vector<double> x(n), b(n, 0.0), bt(n, 0.0);
        for (auto& v : x) v = uniform(rng);
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j) {
                a(i, j) = uniform(rng);
                b[i] += a(i, j) * x[j];
                bt[j] += a(i, j) * x[i];
            }
        const auto lu = Lu::factor(a);
        REQUIRE(lu);
        const auto y = lu->solve(b), yt = lu->solve_transposed(bt);
        for (std::size_t i = 0; i < n; ++i) {
            CHECK(std::abs(y[i] - x[i]) < 1e-10);
            CHECK(std::abs(yt[i] - x[i]) < 1e-10);
        }
    }
}

TEST_CASE("error bound matches the true |A^-1| w") {
    // Hilbert matrix: a standard badly conditioned example.
    const std::size_t n = 6;
    Matrix a(n);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) a(i, j) = 1.0 / static_cast<double>(i + j + 1);
    const auto lu = Lu::factor(a);
    REQUIRE(lu);
    const std::vector<double> w(n, 1e-16), scale{1, 2, 1, 1, 0.5, 1};
    std::vector<double> sum(n, 0.0);
    for (std::size_t j = 0; j < n; ++j) {
        std::vector<double> e(n, 0.0);
        e[j] = 1;
        const auto column = lu->solve(e);
        for (std::size_t i = 0; i < n; ++i) sum[i] += std::abs(column[i]) * w[j];
    }
    double exact = 0;
    for (std::size_t i = 0; i < n; ++i) exact = std::max(exact, sum[i] * scale[i]);
    const double estimate = lu->error_bound(w, scale);
    CHECK(estimate <= exact * 1.0001);
    CHECK(estimate >= exact / 3);
}
