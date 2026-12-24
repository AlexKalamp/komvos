#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "komvos/waveform.hpp"

using namespace komvos;
using Catch::Matchers::WithinAbs;

TEST_CASE("sine") {
    const Waveform s = Sine{1, 2, 50};
    CHECK(value_at(s, 0) == 1.0);
    CHECK_THAT(value_at(s, 0.005), WithinAbs(3.0, 1e-12));
    CHECK_THAT(value_at(s, 0.015), WithinAbs(-1.0, 1e-12));
    CHECK_FALSE(next_corner(s, 0, 0));
}

TEST_CASE("pulse") {
    const Waveform p = Pulse{1, 5, 10, 2, 4, 3, 20};
    CHECK(value_at(p, 0) == 1.0);
    CHECK(value_at(p, 10) == 1.0);
    CHECK(value_at(p, 11) == 3.0);
    CHECK(value_at(p, 12) == 5.0);
    CHECK(value_at(p, 14) == 5.0);
    CHECK(value_at(p, 17) == 3.0);
    CHECK(value_at(p, 25) == 1.0);
    CHECK(value_at(p, 31) == 3.0);  // the next period
    double t = 0;
    for (double corner : {10., 12., 15., 19., 30., 32., 35., 39., 50.}) {
        const auto next = next_corner(p, t, 1e-9);
        REQUIRE(next);
        CHECK(*next == corner);
        t = *next;
    }
}

TEST_CASE("corners of a long pulse train are never skipped or repeated") {
    const Waveform p = Pulse{0, 1, 0, 1e-9, 1e-9, 1e-7, 3e-7};
    double t = 0;
    for (int i = 0; i < 40000; ++i) {
        const auto next = next_corner(p, t, 1e-13);
        REQUIRE(next);
        REQUIRE(*next > t);
        t = *next;
    }
    // Four corners per period, starting after the one at zero.
    CHECK_THAT(t, WithinAbs(10000 * 3e-7, 1e-12));
}
