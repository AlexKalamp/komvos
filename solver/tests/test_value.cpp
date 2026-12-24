#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <string>
#include <utility>

#include "komvos/value.hpp"

using Catch::Matchers::WithinRel;

TEST_CASE("values in engineering notation") {
    const auto [text, expected] = GENERATE(table<std::string, double>({
        {"10", 10}, {"-2.5", -2.5}, {"+3", 3}, {".5", 0.5}, {"5.", 5}, {"1e3", 1e3}, {"1.5E-3", 1.5e-3},
        {"4.7k", 4.7e3}, {"1meg", 1e6}, {"1MEG", 1e6}, {"2g", 2e9}, {"3T", 3e12},
        {"5m", 5e-3}, {"5M", 5e-3}, {"10u", 10e-6}, {"1n", 1e-9}, {"1p", 1e-12}, {"1f", 1e-15},
        {"1e3k", 1e6}, {"0", 0},
        {"10ohm", 10}, {"4.7kOhm", 4.7e3}, {"1megohm", 1e6}, {"5V", 5}, {"10mV", 10e-3}, {"3mA", 3e-3}}));
    CAPTURE(text);
    const auto value = komvos::parse_value(text);
    REQUIRE(value.has_value());
    CHECK_THAT(*value, WithinRel(expected, 1e-15));
}

TEST_CASE("malformed values are rejected") {
    // "10A": ngspice reads the A as atto (1e-18), so refuse to guess.
    const std::string text = GENERATE("", "k", "-", ".", "1e", "1e+", "4k7", "10x", "1mil", "1..2", "0x10",
                                      "nan", "inf", "1e999", "1e308k", "5 ", "10A", "1,5");
    CAPTURE(text);
    CHECK_FALSE(komvos::parse_value(text).has_value());
}
