// Formulas. See formula.hpp.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <map>
#include <numbers>
#include <random>
#include <string>

#include "komvos/dc.hpp"
#include "komvos/formula.hpp"
#include "komvos/netlist.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

double number(const std::string& text) {
    INFO(text);
    const Formula f = parse_formula(text);
    REQUIRE(f.constant());
    return *f.constant();
}
// By the names of what it looks at.
Formula::Result at(const std::string& text, const std::vector<double>& values, std::vector<double>* slopes = nullptr) { return parse_formula(text).evaluate(values, slopes); }
double node(const DcResult& r, const std::string& name) {
    for (const auto& v : r.voltages)
        if (v.node == name) return v.volts;
    FAIL("no node " << name);
    return 0.0;
}

}  // namespace

TEST_CASE("formulas follow the usual order", "[formula]") {
    CHECK(number("1+2*3") == 7);
    CHECK(number("(1+2)*3") == 9);
    CHECK(number("2-3-4") == -5);
    CHECK(number("12/3/2") == 2);
    CHECK(number("2^3^2") == 512);
    CHECK(number("2**-1") == 0.5);
    CHECK(number("-2^2") == -4);
    CHECK(number("(-2)^3") == -8);
    CHECK(number("1+2 > 2 & 3 <= 3") == 1);
    CHECK(number("1 > 2 | !0") == 1);
    CHECK(number("1 ? 2 : 0 ? 3 : 4") == 2);
    CHECK(number("0 ? 2 : 0 ? 3 : 4") == 4);
    CHECK(number("{2*{3+1}}") == 8);
    CHECK_THAT(number("4.7k + 1meg/1MEG + 10mV"), WithinRel(4701.01, 1e-15));
    CHECK(number("1e-3*1e3") == 1);
    CHECK_THAT(number("2*pi"), WithinRel(2 * std::numbers::pi, 1e-15));
    CHECK(number("TEMP") == 27);
}

TEST_CASE("the functions of a formula", "[formula]") {
    CHECK(number("max(1, min(5, 3))") == 3);
    CHECK(number("limit(7, 0, 5)") == 5);
    CHECK(number("limit(7, 5, 0)") == 5);
    CHECK_THAT(number("ln(exp(1))+log(exp(1))+log10(100)"), WithinRel(4.0, 1e-15));
    CHECK(number("pwr(-2,2)+pwrs(-2,2)") == 0);
    CHECK_THAT(number("pwr(-4,1.5)"), WithinRel(8.0, 1e-15));
    CHECK_THAT(number("pwrs(-4,1.5)"), WithinRel(-8.0, 1e-15));
    CHECK(number("pwrs(-2,3)") == -8);
    CHECK(number("table(1.5, 1,10, 2,20, 3,0)") == 15);
    CHECK(number("table(-1, 1,10, 2,20)") == 10);
    CHECK(number("table(9, 1,10, 2,20)") == 20);
    CHECK(number("sgn(-3)+stp(2)+uramp(4)+int(-2.5)+floor(-2.5)+ceil(2.5)+abs(-1)+hypot(3,4)") == -1 + 1 + 4 - 2 - 3 + 3 + 1 + 5);
    CHECK(number("if(1>2, 1/0, 3)") == 3);
}

TEST_CASE("a formula looks at voltages and currents", "[formula]") {
    const Formula f = parse_formula("V(a)*V(a, B) + i(V1) - v(A)");
    REQUIRE(f.inputs().size() == 3);
    CHECK(f.inputs()[1].minus == "B");
    CHECK(f.inputs()[2].current);
    CHECK_FALSE(f.constant());
    std::vector<double> slopes;
    CHECK(f.evaluate({2, 3, 5}, &slopes).value == 2 * 3 + 5 - 2);
    CHECK(slopes == std::vector<double>{3 - 1, 2, 1});
}

TEST_CASE("names and functions of your own", "[formula]") {
    std::map<std::string, FormulaNames::Function> functions{{"PAR", {{"a", "b"}, "a*b/(a+b)"}}, {"TWICE", {{"x"}, "par(x,x)*4*k"}}, {"LOOP", {{"x"}, "loop(x)"}}};
    const FormulaNames names{[](const std::string& n) { return n == "K" ? std::optional(3.0) : std::nullopt; },
                             [&](const std::string& n) { const auto it = functions.find(n); return it == functions.end() ? nullptr : &it->second; }};
    CHECK(parse_formula("par(2,2)+k", names).constant() == 4);
    CHECK(parse_formula("twice(V(a)+1)", names).evaluate({1}).value == 12);
    CHECK_THROWS_MATCHES(parse_formula("loop(1)", names), FormulaError, MessageMatches(ContainsSubstring("LOOP") || ContainsSubstring("loop")));
}

TEST_CASE("every slope is that of the curve", "[formula]") {
    // Against differences, with four points so that they are good to about 1e-9.
    const std::vector<std::string> all{"V(a)*V(b)", "V(a)/V(b)", "V(a)^V(b)", "V(a)^3", "pwr(V(a),V(b))", "pwrs(-V(a),1.7)", "sqrt(V(a))", "exp(V(a)-V(b))", "ln(V(a))", "log10(V(a))",
        "sin(V(a))", "cos(V(a))", "tan(V(a)/3)", "asin(V(a)/5)", "acos(V(a)/5)", "atan(V(a))", "atan2(V(a),V(b))", "sinh(V(a))", "cosh(V(a))", "tanh(V(a))", "asinh(V(a))", "acosh(V(a)+1)",
        "atanh(V(a)/5)", "abs(-V(a))", "max(V(a),V(b))", "min(V(a),V(b))", "limit(V(a),0,V(b))", "if(V(a)>V(b),V(a)^2,V(b)^2)", "table(V(a),0,0,1,3,10,4)*V(b)", "hypot(V(a),V(b))", "uramp(V(a)-V(b))", "(V(a)+2)*exp(-V(b)^2)/(1+V(a)^2)"};
    std::mt19937 dice(7);
    std::uniform_real_distribution<double> volts(0.3, 2.9);
    for (const auto& text : all)
        for (int i = 0; i < 20; ++i) {
            const Formula f = parse_formula(text);
            std::vector<double> x(f.inputs().size()), slopes;
            for (double& v : x) v = volts(dice);
            if (x.size() == 2 && std::abs(x[0] - x[1]) < 0.01) continue;
            INFO(text << " at " << x[0]);
            REQUIRE(f.evaluate(x, &slopes).defined);
            for (std::size_t k = 0; k < x.size(); ++k) {
                const auto moved = [&](double by) { auto y = x; y[k] += by; return f.evaluate(y).value; };
                const double h = 1e-3, slope = (8 * (moved(h) - moved(-h)) - (moved(2 * h) - moved(-2 * h))) / (12 * h);
                CHECK_THAT(slopes[k], WithinAbs(slope, 1e-7 * (1 + std::abs(slope))));
            }
        }
}

TEST_CASE("a formula says where it has no value, and stays finite", "[formula]") {
    std::vector<double> slopes;
    for (const char* text : {"sqrt(V(a))", "ln(V(a))", "log10(V(a))", "1/(V(a)+1)", "V(a)^0.5", "acosh(V(a))", "asin(V(a)-1)", "atanh(V(a))"}) {
        INFO(text);
        const auto r = at(text, {-1}, &slopes);
        CHECK_FALSE(r.defined);
        CHECK(std::isfinite(r.value));
        CHECK(std::isfinite(slopes[0]));
    }
    CHECK(at("if(V(a)>0, sqrt(V(a)), 0)", {-1}).defined);
    const auto large = at("1/(1+exp(200*V(a)))", {50}, &slopes);
    CHECK(large.defined);
    CHECK_THAT(large.value, WithinAbs(0, 1e-100));
    CHECK(std::isfinite(slopes[0]));
    CHECK_FALSE(at("exp(V(a))*exp(V(a))", {600}).defined);
}

TEST_CASE("a formula written out reads back as the same", "[formula]") {
    const auto name = [](const Formula::Input& i) { return i.current ? "I(" + i.plus + ")" : "V(" + i.plus + (i.minus.empty() ? "" : "," + i.minus) + ")"; };
    for (const char* text : {"V(a)-(V(b)-V(c))", "V(a)/(V(b)*V(c))", "(V(a)^V(b))^V(c)", "-(V(a)+1)^2", "(-V(a))^2", "V(a)>1 ? V(b) : V(c)>0.1", "!(V(a)>0 & V(b)>0 | V(c)>0)", "table(V(a),0,0,1,0.1)*limit(V(b),-1,1)", "V(a)-(-3)", "2^(-V(a))", "I(V1)*1e-15"}) {
        const Formula f = parse_formula(text), again = parse_formula(f.text(name));
        INFO(text << " became " << f.text(name));
        CHECK(f.same(again));
    }
}

TEST_CASE("formulas that cannot be read say why", "[formula]") {
    const auto why = [](const std::string& text) {
        try { parse_formula(text); } catch (const FormulaError& e) { return std::string(e.what()); }
        return std::string();
    };
    CHECK_THAT(why(""), ContainsSubstring("empty"));
    CHECK_THAT(why("1+"), ContainsSubstring("ends"));
    CHECK_THAT(why("(1+2"), ContainsSubstring(")"));
    CHECK_THAT(why("foo(1)"), ContainsSubstring("foo"));
    CHECK_THAT(why("bar+1"), ContainsSubstring("bar"));
    CHECK_THAT(why("sin(1,2)"), ContainsSubstring("sin"));
    CHECK_THAT(why("ddt(V(a))"), ContainsSubstring("time"));
    CHECK_THAT(why("V(a)*time"), ContainsSubstring("time"));
    CHECK_THAT(why("1/0"), ContainsSubstring("no value"));
    CHECK_THAT(why("I(R1)*2"), ContainsSubstring("voltage source"));
    CHECK_THAT(why("table(1,2,1,1,1)"), ContainsSubstring("rise"));
    CHECK_THAT(why("1 2"), ContainsSubstring("2"));
    // Neither deep nor long ones overflow anything.
    CHECK(why(std::string(100000, '(')) != "");
    CHECK(why(std::string(100000, '-') + "1") != "");
    std::string sum = "V(a)";
    for (int i = 0; i < 50000; ++i) sum += "+V(a)";
    CHECK(why(sum) != "");
}

TEST_CASE("sources that follow a formula", "[formula]") {
    // x = 3, and i = v^2 / 1000 against (10 - v) / 1000: v^2 + v - 10 = 0.
    const auto r = solve_dc("V1 in 0 10\nB1 x 0 V=V(in)*0.3\nR1 in out 1k\nB2 out 0 I = V(out)^2/1000\n");
    REQUIRE(r.status == Status::Solved);
    CHECK_THAT(node(r, "x"), WithinRel(3.0, 1e-12));
    CHECK_THAT(node(r, "out"), WithinRel((std::sqrt(41.0) - 1) / 2, 1e-9));
    // One that looks at nothing is an ordinary source.
    CHECK_THAT(node(solve_dc("B1 a 0 V=2*3\nR1 a 0 1k\n"), "a"), WithinRel(6.0, 1e-12));
    // The current through a source elsewhere, inside a subcircuit too.
    const auto i = solve_dc("V1 in 0 10\nX1 in out M\nR1 out 0 1k\n.subckt M a b\nVS a c 0\nR1 c 0 1k\nB1 0 b I=I(VS)^2*1000*0+I(VS)/2\n.ends\n");
    CHECK(i.status == Status::Solved);
    CHECK_THAT(node(i, "out"), WithinRel(5.0, 1e-9));
}

TEST_CASE("steep, bent and jumping formulas are solved", "[formula]") {
    // A comparator with negative feedback: Newton's method alone would swing between its limits.
    const auto limited = solve_dc("V1 in 0 1.2\nB1 out 0 V=limit(1e6*(V(in)-V(fb)),0,5)\nR1 out fb 2k\nR2 fb 0 1k\n");
    REQUIRE(limited.status == Status::Solved);
    CHECK_THAT(node(limited, "out"), WithinRel(1.2 / (1.0 / 3 + 1e-6), 1e-9));
    // A diode as a formula, from far away: nothing knows that this is a junction.
    const auto diode = solve_dc("V1 in 0 50\nR1 in a 100\nB1 a 0 I=1e-14*(exp(V(a)/0.02585)-1)\n");
    REQUIRE(diode.status == Status::Solved);
    const double v = node(diode, "a");
    CHECK_THAT(1e-14 * std::expm1(v / 0.02585), WithinRel((50 - v) / 100, 1e-7));
    CHECK_THAT(node(solve_dc("V1 a 0 3\nB1 b 0 V=V(a)>2.5 ? 5 : 0\nR1 b 0 1k\n"), "b"), WithinRel(5.0, 1e-12));
    // x = 1 + 0.3 x |x| has no solution near 1. The only one is on the other side of 0.
    const auto far = solve_dc("B1 x 0 V=1+0.3*pwrs(V(x),2)\nR1 x 0 1k\n");
    REQUIRE(far.status != Status::Failed);
    CHECK_THAT(node(far, "x"), WithinRel((-1 - std::sqrt(2.2)) / 0.6, 1e-9));
}

TEST_CASE("a formula without a value at the solution is never shown", "[formula]") {
    const auto r = solve_dc("V1 a 0 -4\nB1 b 0 V=sqrt(V(a))\nR1 b 0 1k\n");
    CHECK(r.status == Status::Failed);
    REQUIRE_FALSE(r.diagnostics.empty());
    CHECK_THAT(r.diagnostics[0].message, ContainsSubstring("B1") && ContainsSubstring("no value"));
}

TEST_CASE("mistakes in a line with a formula", "[formula]") {
    const auto first = [](const std::string& text) { const auto p = parse_netlist(text); return p.errors.empty() ? std::string() : p.errors[0].message; };
    CHECK_THAT(first("B1 a 0 5\n"), ContainsSubstring("V=formula"));
    CHECK_THAT(first("B1 a 0 V=\n"), ContainsSubstring("empty"));
    CHECK_THAT(first("B1 a 0 V=V(a\n"), ContainsSubstring("B1"));
    CHECK_THAT(first("B1 a 0 I=I(V9)\nR1 a 0 1\n"), ContainsSubstring("V9"));
    CHECK_THAT(first("B1 a 0 V=V(a-b)\n"), ContainsSubstring("node name"));
}
