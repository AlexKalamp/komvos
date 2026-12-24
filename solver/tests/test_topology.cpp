#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>

#include "komvos/topology.hpp"

using namespace komvos;
using Names = std::vector<std::string>;

static std::vector<Diagnostic> check(const std::string& text) {
    const auto parsed = parse_netlist(text);
    REQUIRE(parsed.ok());
    return check_topology(parsed.circuit);
}
static Names sorted(Names n) {
    std::sort(n.begin(), n.end());
    return n;
}

TEST_CASE("a sound circuit has no problems") {
    CHECK(check("V1 in 0 5\nR1 in out 1k\nR2 out 0 1k\n").empty());
    // A resistor with one loose end is fine: no current flows in it.
    CHECK(check("V1 in 0 5\nR1 in loose 1k\n").empty());
    // A node held by a voltage source chain is not floating.
    CHECK(check("V1 a 0 5\nV2 b a 3\n").empty());
}

TEST_CASE("missing ground") {
    const auto e = check("V1 a b 5\nR1 a b 1k\n");
    REQUIRE(e.size() == 1);
    CHECK(e[0].code == Code::NoGround);
}

TEST_CASE("floating island names its nodes and parts") {
    const auto e = check("V1 in 0 5\nR1 in 0 1k\nR2 x y 1k\nR3 x y 2k\n");
    REQUIRE(e.size() == 1);
    CHECK(e[0].code == Code::FloatingNode);
    CHECK(sorted(e[0].nodes) == Names{"x", "y"});
    CHECK(sorted(e[0].parts) == Names{"R2", "R3"});
}

TEST_CASE("each separate island is reported") {
    CHECK(check("R1 a 0 1\nR2 w x 1\nR3 y z 1\n").size() == 2);
}

TEST_CASE("a node reached only through a current source floats") {
    const auto e = check("I1 0 x 1m\nR1 x y 1k\n");
    REQUIRE(e.size() == 1);
    CHECK(e[0].code == Code::FloatingNode);
    CHECK(sorted(e[0].nodes) == Names{"x", "y"});
    CHECK(sorted(e[0].parts) == Names{"I1", "R1"});
    CHECK(e[0].message.find("current source") != std::string::npos);
}

TEST_CASE("voltage source loops name exactly the sources in the loop") {
    SECTION("two equal sources in parallel") {
        const auto e = check("V1 a 0 5\nV2 a 0 5\nR1 a 0 1k\n");
        REQUIRE(e.size() == 1);
        CHECK(e[0].code == Code::VoltageSourceLoop);
        CHECK(e[0].parts == Names{"V1", "V2"});  // in netlist order
    }
    SECTION("three in a loop, with a fourth source hanging off it") {
        const auto e = check("V1 a 0 5\nV4 c a 1\nV2 b a 3\nV3 b 0 9\nR1 c 0 1k\n");
        REQUIRE(e.size() == 1);
        CHECK(e[0].parts == Names{"V1", "V2", "V3"});
    }
    SECTION("both ends on one node") {
        const auto e = check("V1 a a 5\nR1 a 0 1k\n");
        REQUIRE(e.size() == 1);
        CHECK(e[0].code == Code::VoltageSourceLoop);
        CHECK(e[0].parts == Names{"V1"});
    }
}

TEST_CASE("capacitors and inductors: DC and transient differ") {
    const auto count = [](const std::string& text, Analysis analysis) {
        const auto parsed = parse_netlist(text);
        REQUIRE(parsed.ok());
        return check_topology(parsed.circuit, analysis).size();
    };
    const std::string between_capacitors = "V1 a 0 5\nC1 a b 1u\nC2 b 0 1u\n";
    CHECK(count(between_capacitors, Analysis::Dc) == 1);
    CHECK(count(between_capacitors, Analysis::Transient) == 0);
    const std::string inductor_across_source = "V1 a 0 5\nL1 a 0 1m\n";
    CHECK(count(inductor_across_source, Analysis::Dc) == 1);
    CHECK(count(inductor_across_source, Analysis::Transient) == 0);
    // Only a current source: floating in both.
    CHECK(count("I1 0 a 1m\nR1 b 0 1\n", Analysis::Transient) == 1);
}
