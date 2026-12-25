#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <string>

#include "komvos/netlist.hpp"
#include "komvos/value.hpp"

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
    CHECK(value_at(c.parts[0].waveform, 0.0) == 10.0);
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
        {"D1 a 0 dx", Code::UnknownModel}, {"Q1 a b c qx", Code::UnknownModel}, {"M1 a b c nx", Code::UnknownModel}, {"M1 a b c d nx", Code::Unsupported}, {"J1 a b c nx", Code::Syntax}, {".ac dec 10 1k 1", Code::InvalidValue},
        {"C1 a 0 0", Code::InvalidValue}, {"L1 a 0 -1m", Code::InvalidValue}, {"C1 a 0 1u IC=x", Code::InvalidValue},
        {"C1 a 0 1u 5", Code::Syntax}, {"R2 a 0 1k IC=5", Code::Syntax}, {"C1 a 0", Code::Syntax},
        {"V2 a 0 SIN(0 1)", Code::Syntax}, {"V2 a 0 SIN(0 1 1k 5)", Code::Syntax}, {"V2 a 0 SIN(0 1 1k", Code::Syntax},
        {"V2 a 0 SIN(0 1 0)", Code::InvalidValue}, {"V2 a 0 SIN(0 x 1k)", Code::InvalidValue},
        {"V2 a 0 PULSE(0 5)", Code::Syntax}, {"V2 a 0 PULSE(0 5 0 0 1u 1m 2m)", Code::InvalidValue},
        {"V2 a 0 PULSE(0 5 0 1u 0 1m 2m)", Code::InvalidValue}, {"V2 a 0 PULSE(0 5 -1 1u 1u 1m 2m)", Code::InvalidValue},
        {"V2 a 0 PULSE(0 5 0 1u 1u 1m 1m)", Code::InvalidValue}, {"V2 a 0 PWL(0 0 1 1)", Code::Unsupported},
        {".tran 1u", Code::Syntax}, {".tran 0 1m", Code::InvalidValue}, {".tran 1u -1m", Code::InvalidValue},
        {".tran 1u 1m 0", Code::Syntax},
        {"V2 a 0 DC 5 AC x", Code::InvalidValue}}));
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

TEST_CASE("reads capacitors, inductors, waveforms and .tran") {
    const auto r = parse_netlist(
        "C1 a 0 1u ic=2.5\nL1 a b 10m\nV1 b 0 sin ( 1, 2 , 1k )\nI1 0 b PULSE(0 5m 1u 2u 3u 4u 20u)\n.TRAN 1u 5m UIC\n");
    REQUIRE(r.ok());
    const auto& p = r.circuit.parts;
    CHECK(p[0].kind == PartKind::Capacitor);
    CHECK(p[0].initial == 2.5);
    CHECK(p[1].kind == PartKind::Inductor);
    CHECK(p[1].value == 10e-3);
    CHECK_FALSE(p[1].initial.has_value());
    REQUIRE(std::holds_alternative<Sine>(p[2].waveform));
    CHECK(std::get<Sine>(p[2].waveform).frequency == 1000.0);
    REQUIRE(std::holds_alternative<Pulse>(p[3].waveform));
    CHECK(std::get<Pulse>(p[3].waveform).high == 5e-3);
    CHECK_THAT(std::get<Pulse>(p[3].waveform).period, Catch::Matchers::WithinRel(20e-6, 1e-15));
    REQUIRE(r.tran);
    CHECK(r.tran->stop == 5e-3);
    CHECK(r.tran->use_initial_conditions);
}

TEST_CASE("values are the nearest double to what was written") {
    CHECK(*parse_value("200u") == 200e-6);
    CHECK(*parse_value("4.7k") == 4700.0);
    CHECK(*parse_value("1.5e2n") == 150e-9);
    CHECK(*parse_value("3meg") == 3e6);
    CHECK_FALSE(parse_value("1e999"));
    CHECK_FALSE(parse_value("1e308k"));
}
