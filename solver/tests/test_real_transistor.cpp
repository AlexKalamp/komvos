// What a real bipolar transistor does beyond Ebers and Moll (the Gummel-Poon model of SPICE):
//   F = IS (exp(vbe / (NF Vt)) - 1),  R = IS (exp(vbc / (NR Vt)) - 1)
//   q1 = 1 / (1 - vbc / VAF - vbe / VAR),  q2 = F / IKF + R / IKR,  qb = q1 / 2 (1 + sqrt(1 + 4 q2))
//   ic = (F - R) / qb - R / BR - ISC (exp(vbc / (NC Vt)) - 1)
//   ib = F / BF + ISE (exp(vbe / (NE Vt)) - 1) + R / BR + ISC (exp(vbc / (NC Vt)) - 1)
// The reference answers come from these lines, not from the solver.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <map>
#include <numbers>
#include <string>

#include "komvos/ac.hpp"
#include "komvos/dc.hpp"
#include "komvos/transient.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr double vt = 1.380649e-23 * 300.15 / 1.602176634e-19;

struct Numbers {
    double is = 1e-16, bf = 100, br = 1, nf = 1, nr = 1, vaf = INFINITY, var = INFINITY, ikf = INFINITY, ikr = INFINITY, ise = 0, ne = 1.5, isc = 0, nc = 2;
};
struct Currents {
    double c, b;
};
Currents formula(const Numbers& n, double vbe, double vbc) {
    const auto junction = [](double is, double scale, double v) { return is * (std::exp(v / (scale * vt)) - 1.0); };
    const double f = junction(n.is, n.nf, vbe), r = junction(n.is, n.nr, vbc);
    const double q1 = 1.0 / (1.0 - vbc / n.vaf - vbe / n.var), q2 = f / n.ikf + r / n.ikr;
    const double qb = q1 / 2.0 * (1.0 + std::sqrt(1.0 + 4.0 * q2));
    const double lost_e = junction(n.ise, n.ne, vbe), lost_c = junction(n.isc, n.nc, vbc);
    return {(f - r) / qb - r / n.br - lost_c, f / n.bf + lost_e + r / n.br + lost_c};
}

double amperes(const DcResult& r, const std::string& part) {
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no current " << part);
    return 0;
}
DcResult solved(const std::string& netlist) {
    auto r = solve_dc(netlist);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(r.status != Status::Failed);
    return r;
}
std::string number(double v) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", v);
    return text;
}
// The transistor alone, with both junction voltages given.
void check(const std::string& options, const Numbers& n, double vbe, double vbc) {
    INFO(options << " at vbe = " << vbe << ", vbc = " << vbc);
    const Currents want = formula(n, vbe, vbc);
    for (const double sign : {1.0, -1.0}) {
        const auto r = solved("V1 b 0 " + number(sign * vbe) + "\nV2 b c " + number(sign * vbc) + "\nQ1 c b 0 QX\n.model QX " + (sign > 0 ? "NPN(" : "PNP(") + options + ")");
        CHECK_THAT(sign * amperes(r, "Q1.c"), WithinRel(want.c, 1e-7) || WithinAbs(want.c, 1e-10));
        CHECK_THAT(sign * amperes(r, "Q1.b"), WithinRel(want.b, 1e-7) || WithinAbs(want.b, 1e-10));
    }
}

}  // namespace

TEST_CASE("Early effect, in both directions", "[gummel]") {
    check("IS=1e-14 VAF=50", {.is = 1e-14, .vaf = 50}, 0.65, -10);
    check("IS=1e-14 VAF=50 VAR=5", {.is = 1e-14, .vaf = 50, .var = 5}, 0.65, -3);
    check("IS=1e-14 VAF=50 VAR=5", {.is = 1e-14, .vaf = 50, .var = 5}, -4, 0.6);
}

TEST_CASE("the gain falls at high current", "[gummel]") {
    check("IS=1e-14 IKF=10m", {.is = 1e-14, .ikf = 0.01}, 0.85, -5);
    check("IS=1e-14 IKF=10m IKR=1m BR=3", {.is = 1e-14, .br = 3, .ikf = 0.01, .ikr = 1e-3}, 0.8, 0.78);
    // Far above IKF the current grows half as fast: 120 mV for a decade instead of 60.
    const Numbers n{.is = 1e-14, .ikf = 1e-3};
    CHECK_THAT(formula(n, 0.9, -5).c / formula(n, 0.9 - 2 * vt * std::numbers::ln10, -5).c, WithinRel(10.0, 0.05));
}

TEST_CASE("the gain falls at low current", "[gummel]") {
    check("IS=1e-14 BF=200 ISE=1p NE=2", {.is = 1e-14, .bf = 200, .ise = 1e-12, .ne = 2}, 0.45, -5);
    check("IS=1e-14 ISC=2p NC=1.7", {.is = 1e-14, .isc = 2e-12, .nc = 1.7}, 0.6, 0.5);
}

TEST_CASE("emission coefficients of a transistor", "[gummel]") {
    check("IS=1e-14 NF=1.2 NR=1.1", {.is = 1e-14, .nf = 1.2, .nr = 1.1}, 0.7, 0.6);
}

TEST_CASE("everything at once", "[gummel]") {
    check("IS=6.7f BF=416 NF=1.01 VAF=74 IKF=66m ISE=6.7f NE=1.26 BR=0.74 NR=1.02 VAR=20 IKR=100m ISC=1f NC=2",
          {.is = 6.7e-15, .bf = 416, .br = 0.74, .nf = 1.01, .nr = 1.02, .vaf = 74, .var = 20, .ikf = 0.066, .ikr = 0.1, .ise = 6.7e-15, .ne = 1.26, .isc = 1e-15, .nc = 2}, 0.8, 0.75);
}

TEST_CASE("a value of zero switches an effect off, as in SPICE", "[gummel]") {
    check("IS=1e-14 VAF=0 VAR=0 IKF=0 IKR=0 ISE=0 ISC=0 RB=0 RC=0 RE=0", {.is = 1e-14}, 0.7, -2);
}

TEST_CASE("resistances inside a transistor", "[gummel]") {
    // The voltages at the junctions are what is left after RB, RC and RE.
    const auto r = solved("V1 b 0 1\nV2 c 0 2\nQ1 c b 0 QX\n.model QX NPN(IS=1e-14 BF=50 RB=20 RC=2 RE=0.5)");
    const double c = amperes(r, "Q1.c"), b = amperes(r, "Q1.b"), e = amperes(r, "Q1.e");
    CHECK_THAT(c + b + e, WithinAbs(0.0, 1e-12));
    const double emitter = -e * 0.5, vbe = 1 - 20 * b - emitter, vbc = 1 - 20 * b - (2 - 2 * c);
    const Currents want = formula({.is = 1e-14, .bf = 50}, vbe, vbc);
    CHECK_THAT(c, WithinRel(want.c, 1e-7));
    CHECK_THAT(b, WithinRel(want.b, 1e-7));
    // Nobody drew them, so the answer has only what was drawn.
    CHECK(r.voltages.size() == 2);
    CHECK(r.currents.size() == 5);
}

TEST_CASE("Early effect as output resistance", "[gummel][ac]") {
    // With a voltage at the base, dic/dvce = ic at vbc = 0, divided by VAF.
    const auto parsed = parse_netlist("V1 b 0 0.65\nV2 c 0 10 AC 1\nQ1 c b 0 QX\n.model QX NPN(IS=1e-14 VAF=50)\n.ac lin 1 100 100");
    REQUIRE(parsed.ok());
    const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
    REQUIRE(r.status != Status::Failed);
    const double at_zero = 1e-14 * std::expm1(0.65 / vt);
    for (std::size_t k = 0; k < r.parts.size(); ++k)
        if (r.parts[k] == "Q1.c") CHECK_THAT(r.currents[k][0].real(), WithinRel(at_zero / 50, 1e-6));
}

TEST_CASE("the transit time grows with current and voltage", "[gummel][ac]") {
    // The charge under the base:  q = TF F (1 + XTF (F / (F + ITF))^2 exp(vbc / (1.44 VTF))) / qb.
    // Its slopes make the current into the base at high frequency.
    const auto charge = [](double vbe, double vbc) {
        const double f = 1e-14 * std::expm1(vbe / vt), x = f / (f + 0.05);
        const double qb = 1 / (1 - vbc / 60) / 2 * (1 + std::sqrt(1 + 4 * f / 0.02));
        return 300e-12 * f * (1 + 3 * x * x * std::exp(vbc / (1.44 * 4))) / qb;
    };
    const double h = 1e-6, vbe = 0.75, vbc = -2;
    const double by_vbe = (charge(vbe + h, vbc) - charge(vbe - h, vbc)) / (2 * h), by_vbc = (charge(vbe, vbc + h) - charge(vbe, vbc - h)) / (2 * h);
    const std::string model = "\nQ1 c b 0 QX\n.model QX NPN(IS=1e-14 VAF=60 IKF=20m TF=300p XTF=3 VTF=4 ITF=50m)\n.ac lin 1 1meg 1meg";
    const double w = 2 * std::numbers::pi * 1e6;
    const auto base = [&](const std::string& sources) {
        const auto parsed = parse_netlist(sources + model);
        REQUIRE(parsed.ok());
        const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
        REQUIRE(r.status != Status::Failed);
        for (std::size_t k = 0; k < r.parts.size(); ++k)
            if (r.parts[k] == "Q1.b") return r.currents[k][0].imag();
        return 0.0;
    };
    // Moving the collector up lowers vbc.
    CHECK_THAT(base("V1 b 0 0.75\nV2 c 0 2.75 AC 1"), WithinRel(-w * by_vbc, 1e-5));
    CHECK_THAT(base("V1 b 0 0.75 AC 1\nV2 c b 2"), WithinRel(w * by_vbe, 1e-5));
}

TEST_CASE("charge that goes in over time is the charge of the formula", "[gummel][transient]") {
    // From 0 V to 0.75 V at the base. What went in, less what the base current of the DC formula took.
    const auto parsed = parse_netlist("V1 b 0 PULSE(0 0.75 0 10n 10n 1 2)\nV2 c 0 3\nQ1 c b 0 QX\nC1 x 0 1\nF1 0 x V1 -1\nR1 x 0 1g\n"
                                      ".model QX NPN(IS=1e-14 BF=1e12 VAF=60 IKF=20m TF=300p XTF=3 VTF=4 ITF=50m)\n.tran 0.1n 40n uic");
    for (const auto& e : parsed.errors) UNSCOPED_INFO(e.message);
    REQUIRE(parsed.ok());
    const auto r = solve_transient(parsed.circuit, *transient_settings(parsed));
    REQUIRE(r.status != Status::Failed);
    const double f = 1e-14 * std::expm1(0.75 / vt), x = f / (f + 0.05), vbc = -2.25;
    const double qb = 1 / (1 - vbc / 60) / 2 * (1 + std::sqrt(1 + 4 * f / 0.02));
    const double want = 300e-12 * f * (1 + 3 * x * x * std::exp(vbc / (1.44 * 4))) / qb;
    for (std::size_t n = 0; n < r.nodes.size(); ++n)
        if (r.nodes[n] == "x") CHECK_THAT(r.voltages[n].back(), WithinRel(want, 1e-3));
}

TEST_CASE("where a forward capacitance leaves its formula", "[gummel][ac]") {
    // C = CJO (1 - v / VJ)^-M up to v = FC VJ, and along the tangent from there.
    const auto capacitance = [](const std::string& fc, double v) {
        const auto parsed = parse_netlist("V1 a 0 " + number(v) + " AC 1\nD1 a 0 DX\n.model DX D(IS=1e-30 CJO=10p VJ=0.8 M=0.4" + fc + ")\n.ac lin 1 1meg 1meg");
        REQUIRE(parsed.ok());
        const auto r = solve_ac(parsed.circuit, *ac_settings(parsed));
        REQUIRE(r.status != Status::Failed);
        return -r.currents[0][0].imag() / (2 * std::numbers::pi * 1e6);
    };
    const auto formula = [](double fc, double v) {
        const double corner = fc * 0.8, u = std::min(v, corner), c = 10e-12 * std::pow(1 - u / 0.8, -0.4);
        return c + std::max(0.0, v - corner) * 0.4 * c / (0.8 - corner);
    };
    CHECK_THAT(capacitance("", 0.6), WithinRel(formula(0.5, 0.6), 1e-9));
    CHECK_THAT(capacitance(" FC=0.1", 0.6), WithinRel(formula(0.1, 0.6), 1e-9));
    CHECK_THAT(capacitance(" FC=0.9", 0.6), WithinRel(formula(0.9, 0.6), 1e-9));
    CHECK_THAT(capacitance(" FC=0", 0.2), WithinRel(formula(0.0, 0.2), 1e-9));
}

TEST_CASE("wrong settings of a transistor are refused", "[gummel]") {
    const auto message = [](const std::string& options) {
        const auto r = solve_dc("V1 b 0 1\nQ1 b b 0 QX\n.model QX NPN(" + options + ")");
        REQUIRE(r.status == Status::Failed);
        return r.diagnostics.at(0).message;
    };
    CHECK_THAT(message("VAF=-5"), ContainsSubstring("VAF cannot be negative"));
    CHECK_THAT(message("NF=0"), ContainsSubstring("NF must be greater than zero"));
    CHECK_THAT(message("FC=0.99"), ContainsSubstring("FC must be from 0 to 0.95"));
    CHECK_THAT(message("CJS=1p"), ContainsSubstring("not supported"));
}
