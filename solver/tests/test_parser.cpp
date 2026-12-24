#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <string>

#include "komvos/netlist.hpp"

using namespace komvos;

TEST_CASE("reads resistors and sources") {
    const auto r = parse_netlist("* comment\n\nV1 in GND DC 10\r\nr2 in out 4.7k ; load\nI3 0 OUT 2m\n.op\n.END\n");
    REQUIRE(r.ok());
    const auto& c = r.circuit;
    REQUIRE(c.nodes == std::vector<std::string>{"0", "in", "out"});
    REQUIRE(c.parts.size() == 3);
    CHECK(c.parts[0].kind == PartKind::VoltageSource);
    CHECK(c.parts[0].name == "V1");
    CHECK(c.parts[0].a == 1);
    CHECK(c.parts[0].b == ground);
    CHECK(c.parts[0].value == 10.0);
    CHECK(c.parts[0].line == 3);
    CHECK(c.parts[1].kind == PartKind::Resistor);
    CHECK(c.parts[1].value == 4.7e3);
    CHECK(c.parts[2].kind == PartKind::CurrentSource);
    CHECK(c.parts[2].b == 2);  // "OUT" and "out" are the same node
}

TEST_CASE("the first line is not a title") {
    const auto r = parse_netlist("R1 a 0 1k");
    REQUIRE(r.ok());
    CHECK(r.circuit.parts.size() == 1);
}

TEST_CASE("a wrong line gives one error with its line number") {
    const auto [line, code] = GENERATE(table<std::string, Code>({
        {"R2 a 0", Code::Syntax}, {"R2 a 0 1k 2k", Code::Syntax}, {"V2 a 0 DC", Code::Syntax}, {"R a 0 1k", Code::Syntax},
        {"R2 a! 0 1k", Code::Syntax}, {"X1 a 0 1k", Code::Syntax}, {"+ 5", Code::Syntax}, {"R$ a 0 1k", Code::Syntax},
        {"R2 a 0 zero", Code::InvalidValue}, {"R2 a 0 0", Code::InvalidValue}, {"R2 a 0 -5", Code::InvalidValue},
        {"R2 a 0 1e-320", Code::InvalidValue}, {"r1 a 0 1k", Code::DuplicateName},
        {"C1 a 0 1u", Code::Unsupported}, {"L1 a 0 1u", Code::Unsupported}, {"D1 a 0 dx", Code::Unsupported},
        {"Q1 a b c qx", Code::Unsupported}, {".tran 1u 1m", Code::Unsupported},
        {"V2 a 0 SIN(0 1 1k)", Code::Unsupported}, {"V2 a 0 pulse (0 1)", Code::Unsupported},
        {"V2 a 0 DC 5 AC 1", Code::Unsupported}}));
    CAPTURE(line);
    const auto r = parse_netlist("* title\nR1 a 0 1k\n" + line + "\n");
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0].code == code);
    CHECK(r.errors[0].line == 3);
}

TEST_CASE("every error is reported, not just the first") {
    CHECK(parse_netlist("R1 a 0 bad\nR2 a 0\nR3 a 0 0\n").errors.size() == 3);
}

TEST_CASE("a repeated name is reported even if its first line was invalid") {
    const auto r = parse_netlist("R1 a 0 0\nR1 a 0 1k\n");
    REQUIRE(r.errors.size() == 2);
    CHECK(r.errors[0].code == Code::InvalidValue);
    CHECK(r.errors[1].code == Code::DuplicateName);
}

TEST_CASE("parts after .end are an error, not silently ignored") {
    const auto r = parse_netlist("R1 a 0 1k\n.end\n\n* fine\nR2 a 0 1k\n");
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0].line == 5);
}

TEST_CASE("an empty netlist is an error") {
    const std::string text = GENERATE("", "\n\n", "* only a comment\n.end\n");
    const auto r = parse_netlist(text);
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0].code == Code::EmptyCircuit);
}
