// Manufacturers' model files. See import.hpp.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "komvos/dc.hpp"
#include "komvos/import.hpp"
#include "komvos/netlist.hpp"

using namespace komvos;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinRel;

namespace {

ImportedModel only(const std::string& text) {
    const auto all = read_models(text);
    REQUIRE(all.models.size() == 1);
    return all.models[0];
}
std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    return out;
}
double current(const std::string& netlist, const std::string& part) {
    const auto r = solve_dc(netlist);
    for (const auto& d : r.diagnostics) UNSCOPED_INFO(d.message);
    UNSCOPED_INFO(netlist);
    REQUIRE(r.status != Status::Failed);
    for (const auto& c : r.currents)
        if (c.part == part) return c.amperes;
    FAIL("no current " << part);
    return 0;
}

}  // namespace

TEST_CASE("a diode line becomes a part", "[import]") {
    const auto m = only("* A comment\n.MODEL D1N-X/2 D (IS = 2.5E-9, RS=.5 N=1.75\n+ TT=6N CJO=4PF VJ=.6 M=.33 BV=100 IBV=5UA\n+ EG=1.11 XTI=3 KF=0 AF=1)\n");
    CHECK(m.problem == "");
    CHECK(m.name == "D1N_X_2");
    CHECK(m.kind == ImportedKind::Diode);
    CHECK(m.pins == std::vector<std::string>{"a", "k"});
    CHECK(m.missing.empty());
    CHECK_THAT(joined(m.unused), ContainsSubstring("EG") && ContainsSubstring("XTI") && !ContainsSubstring("KF"));
    // The same as our own diode with the same numbers.
    const std::string rest = "V1 in 0 5\nR1 in a 100\n";
    CHECK_THAT(current(rest + "X1 a 0 " + m.name + "\n" + m.netlist, "V1"), WithinRel(current(rest + "D1 a 0 M\n.model M D(IS=2.5n RS=0.5 N=1.75 TT=6n CJO=4p VJ=0.6 M=0.33 BV=100 IBV=5u)", "V1"), 1e-12));
}

TEST_CASE("transistor lines, with other names for the same numbers", "[import]") {
    const auto all = read_models(".model N1 NPN IS=1F BF=200 VA=80 IK=.1 PE=.7 ME=.3 CJE=5P\n.model P1 PNP(IS=2F VAF=30 VB=9)");
    REQUIRE(all.models.size() == 2);
    CHECK(all.models[0].kind == ImportedKind::Npn);
    CHECK(all.models[0].pins == std::vector<std::string>{"c", "b", "e"});
    CHECK(all.models[0].problem == "");
    CHECK_THAT(all.models[0].netlist, ContainsSubstring("VAF=80") && ContainsSubstring("IKF=0.1") && ContainsSubstring("VJE=0.7") && ContainsSubstring("MJE=0.3"));
    CHECK(all.models[1].kind == ImportedKind::Pnp);
    CHECK_THAT(all.models[1].netlist, ContainsSubstring("VAR=9"));
}

TEST_CASE("what is missing is said, unless it changes nothing", "[import]") {
    const auto m = only(".model Q NPN(IS=1f RB=100 RBM=10 IRB=1m CJS=2p PTF=25 CJC=1p XCJC=0.6 XTB=1.5 KF=1f VCEO=45 MFG=ACME)");
    CHECK(m.problem == "");
    const std::string missing = joined(m.missing);
    for (const char* name : {"RBM", "IRB", "CJS", "PTF", "XCJC"}) CHECK_THAT(missing, ContainsSubstring(name));
    for (const char* name : {"XTB", "KF", "VCEO", "MFG"}) CHECK_THAT(missing, !ContainsSubstring(name));
    const auto none = only(".model Q NPN(IS=1f RB=100 RBM=100 IRB=0 CJS=0 PTF=0 XCJC=1 VAF=0)");
    CHECK(none.missing.empty());
    // A setting that nobody has heard of may matter.
    CHECK_THAT(joined(only(".model D D(IS=1f WHAT=3)").missing), ContainsSubstring("WHAT"));
    // Numbers measured at another temperature are not those at ours, 27 degrees.
    CHECK_THAT(joined(only(".model D D(IS=1f TNOM=25)").missing), ContainsSubstring("TNOM"));
    CHECK(only(".model D D(IS=1f TNOM=27)").missing.empty());
    CHECK_THAT(joined(only(".model D D(IS=1f IKF=10m ISR=1n NR=2)").missing), ContainsSubstring("IKF") && ContainsSubstring("ISR"));
}

TEST_CASE("a MOSFET line gets its body diode and resistances", "[import]") {
    const auto m = only(".model FET NMOS(LEVEL=1 VTO=2 KP=0.1 LAMBDA=0.01 RD=1 RS=0.5 IS=1p CBD=50p PB=0.7 MJ=0.4 CGSO=1u CGDO=0.1u TOX=0)");
    CHECK(m.problem == "");
    CHECK(m.kind == ImportedKind::Nmos);
    CHECK(m.pins == std::vector<std::string>{"d", "g", "s"});
    // Without a size SPICE takes 100 um for the length and the width.
    CHECK_THAT(m.netlist, ContainsSubstring("CGS=1e-10") && ContainsSubstring("CGD=1e-11"));
    // Backwards the diode conducts.
    CHECK(current("V1 d 0 -1\nX1 d 0 0 FET\n" + m.netlist, "X1.s") > 0.1);
    // And forwards, KP / 2 (vgs - VTO)^2 with 0.5 ohms at the source.
    const double i = current("V1 d 0 10\nV2 g 0 4\nX1 d g 0 FET\n" + m.netlist, "X1.d"), over = 2 - 0.5 * i;
    CHECK_THAT(i, WithinRel(0.05 * over * over * (1 + 0.01 * (10 - 1.5 * i)), 1e-6));
}

TEST_CASE("the size of a MOSFET inside a circuit scales it", "[import]") {
    const auto m = only(".subckt F d g s\nM1 d g s s MM L=2u W=1000u\n.model MM PMOS(VTO=-1 KP=10u CGSO=1n IS=0)\n.ends");
    CHECK(m.problem == "");
    CHECK_THAT(m.netlist, ContainsSubstring("KP=0.005") && ContainsSubstring("CGS=1e-12"));
}

TEST_CASE("a small circuit, with linear sources written as POLY", "[import]") {
    const std::string file = ".SUBCKT AMP$X 1 2 PARTIAL 99\n* inside\nE1 5 0 POLY(2) (1,0) (2,0) 0.5 2 -3\nR1 5 PARTIAL 1K\n"
                             "V8 1 6 DC 0\nV9 2 7 0\nR6 6 0 1K\nR7 7 0 1K\nF1 0 99 POLY(2) V8 V9 1M 2 3\nG1 0 99 POLY(1) 1 2 0 1M\nH1 9 0 POLY(1) V8 0 1K\nR9 9 0 1K\n.ENDS AMP$X\n";
    const auto m = only(file);
    CHECK(m.problem == "");
    CHECK(m.name == "AMP_X");
    CHECK(m.pins == std::vector<std::string>{"1", "2", "PARTIAL", "99"});
    const std::string netlist = "V1 a 0 4\nV2 b 0 1\nX1 a b c d AMP_X\nR1 c 0 1K\nR2 d 0 1K\n" + m.netlist;
    // 0.5 + 2 * 4 - 3 * 1 = 5.5 V behind 1k, and 1 mA + 2 * 4 mA + 3 * 1 mA + 1 mS * 3 V = 15 mA.
    CHECK_THAT(current(netlist, "R1"), WithinRel(2.75e-3, 1e-9));
    CHECK_THAT(current(netlist, "R2"), WithinRel(15e-3, 1e-9));
}

TEST_CASE("what cannot be read is refused, with the reason", "[import]") {
    const auto problem = [](const std::string& inside) { return only(".subckt S a b\n" + inside + "\n.ends").problem; };
    CHECK_THAT(problem("E1 a b VALUE={V(a)*TIME}"), ContainsSubstring("E1") && ContainsSubstring("time"));
    CHECK_THAT(problem("E1 a b LAPLACE {V(a)} = {1/(1+s)}"), ContainsSubstring("E1") && ContainsSubstring("frequency"));
    CHECK_THAT(problem("B1 a b I=ddt(V(a))"), ContainsSubstring("time"));
    CHECK_THAT(problem("B1 a b I=V(a)*V(elsewhere)"), ContainsSubstring("elsewhere"));
    CHECK_THAT(problem("B1 a b I=V(a)^V(b)\nR1 a b 1"), ContainsSubstring("exclusive"));
    CHECK_THAT(problem("B1 a b I=I(Q1)\nQ1 a b b QX\n.model QX NPN"), ContainsSubstring("two ends"));
    CHECK_THAT(problem("R1 a b {A}\n.param A={B} B={A}"), ContainsSubstring("itself"));
    CHECK_THAT(problem("X1 a b T M=2\n.subckt T p q\nR1 p q 1\n.ends"), ContainsSubstring("side by side"));
    CHECK_THAT(problem("J1 a b b JX\n.model JX NJF"), ContainsSubstring("J1") && ContainsSubstring("JFET"));
    CHECK_THAT(problem("S1 a b a b SX\n.model SX D"), ContainsSubstring("S1"));
    CHECK_THAT(problem("R1 a b {R}"), ContainsSubstring("R1"));
    CHECK_THAT(problem("D1 a b MISSING"), ContainsSubstring("MISSING"));
    CHECK_THAT(problem("X1 a b MISSING"), ContainsSubstring("MISSING"));
    CHECK_THAT(problem("X1 a b S"), ContainsSubstring("itself"));
    CHECK_THAT(only(".subckt S a b OPTIONAL: c=0\nR1 a b 1\n.ends").problem, ContainsSubstring("left out"));
    CHECK_THAT(only(".model M NMOS(LEVEL=3 VTO=1)").problem, ContainsSubstring("level 3"));
    CHECK_THAT(only(".model M VDMOS(Vto=1)").problem, ContainsSubstring("VDMOS"));
    CHECK_THAT(only(".model D D(IS=lots)").problem, ContainsSubstring("IS"));
    CHECK_THAT(only(".subckt S a b\nR1 a b 1").problem, ContainsSubstring(".ends"));
}

TEST_CASE("a part without its circuit is no reason to refuse the others", "[import]") {
    const auto all = read_models(".model A D(IS=1f)\n.model B NJF(VTO=1)\n.model R1 RES(R=1)\n.subckt C x y\nD1 x y A\n.ends");
    REQUIRE(all.models.size() == 3);
    CHECK(all.models[0].problem == "");
    CHECK(all.models[1].problem != "");
    CHECK(all.models[2].problem == "");
    // Each stands on its own: C brings A along.
    CHECK(current("V1 a 0 0.7\nX1 a 0 C\n" + all.models[2].netlist, "X1.x") > 0);
}

TEST_CASE("circuits inside circuits come along", "[import]") {
    const auto all = read_models(".subckt OUT a b\nXA a m IN-1\nXB m b IN-1\n.ends\n.subckt IN-1 a b\nR1 a b 1k\n.ends");
    REQUIRE(all.models.size() == 2);
    CHECK(all.models[0].problem == "");
    CHECK_THAT(current("V1 a 0 2\nX1 a 0 OUT\n" + all.models[0].netlist, "X1.a"), WithinRel(1e-3, 1e-9));
}

TEST_CASE("resistors with a model of their own", "[import]") {
    const auto m = only(".subckt S a b\nR1 a m RMOD 2k\nR2 m b 1k TC=1m,2u\n.model RMOD RES(R=1.5 TC1=1m)\n.ends");
    CHECK(m.problem == "");
    CHECK_THAT(current("V1 a 0 4\nX1 a 0 S\n" + m.netlist, "X1.a"), WithinRel(1e-3, 1e-9));
    CHECK_THAT(joined(m.unused), ContainsSubstring("temperature"));
}

TEST_CASE("strange files do no harm", "[import]") {
    CHECK(read_models("").models.empty());
    CHECK(read_models("hello, this is a letter\nwith two lines").models.empty());
    CHECK(read_models(std::string("\0\1\2.model\0", 11)).models.empty());
    CHECK_THAT(read_models("<html><body>").note, ContainsSubstring("no models"));
    CHECK_THAT(read_models(std::string(3'000'000, 'x')).note, ContainsSubstring("large"));
    CHECK(read_models(".model").models.empty());
    CHECK(only(".subckt A 1 2\nR1 = 5\n.ends").problem != "");  // a part's name is no setting
    CHECK(read_models("+ + +\n.subckt\n.ends\n.ends\n.model X").models.size() <= 2);
    // Windows line ends, tabs and a mark at the start.
    CHECK(only("\xEF\xBB\xBF.MODEL\tA\tD(IS=1f\r\n+\tN=2)\r\n").problem == "");
    // Two parts whose names look the same to us.
    const auto twins = read_models(".model A-1 D(IS=1f)\n.model A+1 D(IS=2f)");
    REQUIRE(twins.models.size() == 2);
    CHECK(twins.models[0].name != twins.models[1].name);
}

TEST_CASE("a copyright note stays with the model", "[import]") {
    const std::string note = "* Copyright (c) 2001 Acme Semiconductor\n";
    CHECK_THAT(only(note + ".model A D(IS=1f)").notice, ContainsSubstring("Acme"));
    CHECK(only("* Nothing of note\n.model A D(IS=1f)").notice == "");
}

TEST_CASE("microohms inside a part do not spoil a small current", "[import]") {
    // The diode blocks behind 24 V, while 10 uA is all that flows.
    const auto r = solve_dc("V1 a 0 24\nR1 a b 1\nX1 b F\n.subckt F p\nR1 p 0 2.4meg\nR2 p m 1\nD1 0 m MD\n.model MD D(IS=1e-10 N=0.4 RS=3e-6)\n.ends");
    REQUIRE(r.status == Status::Solved);
    CHECK(r.estimated_error < DcSettings{}.warn_error);
    // Nor do nanoohms that a file writes as a resistor, as thermistor models do.
    const auto m = only(".subckt S a b\nR1 a m 1n\nR2 m b 1T\nR3 m b 1k\n.ends");
    const auto small = solve_dc("V1 a 0 5\nR1 a b 1k\nX1 b 0 S\n" + m.netlist);
    REQUIRE(small.status == Status::Solved);
    CHECK(small.estimated_error < 1e-12);
}

TEST_CASE("damaged files are read or refused, but never do harm", "[import]") {
    // Whatever read_models accepts must also be a netlist that our parser accepts, and get an answer or a clear refusal.
    std::vector<std::string> files;
    for (const char* name : {"small-signal.lib", "power-mos.spi", "bipolar-opamp.sub", "regulator.lib", "behavioural.lib", "behavioural.lib"}) {
        std::ifstream in(std::string(KOMVOS_MODELS) + "/" + name);
        std::ostringstream text;
        text << in.rdbuf();
        REQUIRE(text.str().size() > 100);
        files.push_back(text.str());
    }
    std::mt19937 random(77);
    const auto below = [&](std::size_t n) { return n ? random() % n : 0; };
    const std::vector<std::string> words = {".subckt ", ".ends\n", ".model ", "\n+", "poly(2) ", "(", ")", "=", " 1e999 ", " -1 ", " 0 ", "{x}", "*", ";", "\n", " NPN(", "\0", "\xff", "x1 1 2 3 KREG-5\n", " nan ", "1e-320", "e1 1 2 3 4 ", "{", "}", "PARAMS: ", "a={a} ", "V(1,2)", "**", "if(", ".param x=1\n", ".func f(x) {f(x)}\n", "'", "I(R1)"};
    std::size_t accepted = 0;
    for (int round = 0; round < 2500; ++round) {
        std::string text = files[below(files.size())];
        for (std::size_t changes = 1 + below(6); changes > 0; --changes) {
            const std::size_t at = below(text.size()), length = below(below(8) == 0 ? 400 : 12);
            switch (below(4)) {
                case 0: text.erase(at, length); break;
                case 1: text.insert(at, words[below(words.size())]); break;
                case 2: text.insert(at, text.substr(below(text.size()), length)); break;
                default:
                    if (at < text.size()) text[at] = static_cast<char>(32 + below(95));
            }
        }
        for (const auto& m : read_models(text).models) {
            if (!m.problem.empty()) continue;
            ++accepted;
            std::string call = "X1";
            std::string circuit = "V1 supply 0 5\n";
            for (std::size_t k = 0; k < m.pins.size(); ++k) {
                call += " p" + std::to_string(k);
                circuit += "R" + std::to_string(k + 1) + " p" + std::to_string(k) + (k % 2 ? " 0 1k\n" : " supply 1k\n");
            }
            circuit += call + " " + m.name + "\n" + m.netlist;
            const auto parsed = parse_netlist(circuit);
            for (const auto& e : parsed.errors) UNSCOPED_INFO(e.message);
            UNSCOPED_INFO(circuit);
            REQUIRE(parsed.ok());
            if (accepted % 5 == 0) {
                const auto r = solve_dc(circuit);
                REQUIRE((r.status != Status::Failed || !r.diagnostics.empty()));
            }
        }
    }
    CHECK(accepted > 1000);
}

TEST_CASE("A circuit is shown as a transistor only if it is one", "[import]") {
    const auto kind = [](const std::string& inside, const char* pins = "1 2 3") {
        const auto all = read_models(std::string(".subckt PART ") + pins + "\n" + inside +
                                     "\n.ends\n.model N NPN(IS=1f)\n.model P PNP(IS=1f)\n.model MN NMOS(VTO=1)\n.model MP PMOS(VTO=-1)\n.model D D(IS=1f)\n.subckt OTHER a b c\nR1 a b 1\nR2 b c 1\n.ends\n");
        return all.models.at(0).kind;
    };
    CHECK(kind("Q1 1 2 3 N") == ImportedKind::Npn);
    CHECK(kind("Q1 1 2 4 N\nQ2 1 4 3 N") == ImportedKind::Npn);  // a Darlington pair
    CHECK(kind("Q1 1 2 3 P\nD1 3 1 D") == ImportedKind::Pnp);
    CHECK(kind("M1 1 2 3 3 MN\nD1 3 1 D") == ImportedKind::Nmos);
    CHECK(kind("M1 1 2 3 3 MP") == ImportedKind::Pmos);
    CHECK(kind("Q1 1 4 3 N\nX1 4 1 3 OTHER\nR1 2 3 1k") == ImportedKind::Circuit);     // a regulator
    CHECK(kind("Q1 1 2 3 N\nQ2 1 4 3 N\nQ3 4 4 2 N") == ImportedKind::Circuit);         // a reference
    CHECK(kind("M1 1 2 4 4 MN\nQ1 3 4 1 P") == ImportedKind::Circuit);                   // an IGBT
    CHECK(kind("Q1 1 2 5 N\nQ2 4 3 5 N\nR1 5 4 1", "1 2 3 4 5") == ImportedKind::OpAmp);
}

TEST_CASE("Circuits inside each other are read down to a limit", "[import]") {
    const auto tower = [](std::size_t levels) {
        std::string text = ".subckt L1 a b\nR1 a b 1k\n.ends\n";
        for (std::size_t i = 2; i <= levels; ++i) text += ".subckt L" + std::to_string(i) + " a b\nX1 a b L" + std::to_string(i - 1) + "\n.ends\n";
        return text;
    };
    const auto deepest = read_models(tower(most_levels)).models.back();
    CHECK(deepest.problem == "");
    const std::string use = "V1 n 0 5\nX1 n 0 L" + std::to_string(most_levels);
    CHECK_THAT(current(use + "\n" + tower(most_levels), "V1"), WithinRel(-5e-3, 1e-9));
    CHECK_THAT(current(use + "\n" + deepest.netlist, "V1"), WithinRel(-5e-3, 1e-9));
    CHECK_THAT(read_models(tower(most_levels + 1)).models.back().problem, ContainsSubstring("inside each other"));
    CHECK_THAT(read_models(tower(3000)).models.back().problem, ContainsSubstring("inside each other"));
    const auto refused = solve_dc("V1 n 0 5\nX1 n 0 L3000\n" + tower(3000));
    CHECK(refused.status == Status::Failed);
    CHECK_THAT(refused.diagnostics.at(0).message, ContainsSubstring("inside each other"));
}

TEST_CASE("A part of three times the size is three side by side", "[import]") {
    const std::string models = "\n.model N NPN(IS=1e-14 BF=80 VAF=40 IKF=20m ISE=1e-13 NE=1.6 RB=90 RC=3 RE=1 TF=1n XTF=2 VTF=3 ITF=50m CJE=4p CJC=3p)"
                               "\n.model D1N D(IS=1n N=1.7 RS=2 BV=9 IBV=1m CJO=4p TT=5n)\n.model MN NMOS(VTO=1 KP=20m RD=2 RS=1 CGSO=1u CGDO=1u CBD=20p IS=1p)\n.ends\n";
    const auto pick = [&](const std::string& text) {
        const auto all = read_models(".subckt PART 1 2 3\n" + text + models);
        REQUIRE(all.models.at(0).problem == "");
        return all.models.at(0).netlist;
    };
    struct Pair { const char *large, *three; std::vector<const char*> drives; };
    const Pair pairs[] = {
        {"Q1 1 2 3 N 3", "Q1 1 2 3 N\nQ2 1 2 3 N\nQ3 1 2 3 N", {"0.6", "0.75", "0.9"}},
        {"Q1 1 2 3 N AREA=3", "Q1 1 2 3 N\nQ2 1 2 3 N\nQ3 1 2 3 N", {"0.75"}},
        {"D1 2 3 D1N 3\nR1 1 2 1k", "D1 2 3 D1N\nD2 2 3 D1N\nD3 2 3 D1N\nR1 1 2 1k", {"0.4", "0.9", "-9.3"}},
        {"D1 2 3 D1N M=3\nR1 1 2 1k", "D1 2 3 D1N\nD2 2 3 D1N\nD3 2 3 D1N\nR1 1 2 1k", {"0.7"}},
        {"M1 1 2 3 3 MN M=3", "M1 1 2 3 3 MN\nM2 1 2 3 3 MN\nM3 1 2 3 3 MN", {"0.5", "2", "5"}},
    };
    for (const auto& [large, three, drives] : pairs)
        for (const char* drive : drives) {
            const std::string around = std::string("V1 c 0 4\nV2 b 0 ") + drive + "\nX1 c b 0 PART\n";
            for (const char* pin : {"X1.1", "X1.2"}) {
                const double one = current(around + pick(large), pin), many = current(around + pick(three), pin);
                INFO(large << " at " << drive << " V, " << pin);
                // The solver lets 1 pS leak across each junction. Two more parts leak at two junctions each, at 4 V: 16 pA.
                CHECK_THAT(one, WithinRel(many, 1e-7) || Catch::Matchers::WithinAbs(many, 1.7e-11));
            }
        }
    // What stores charge grows as well.
    CHECK_THAT(pick("Q1 1 2 3 N 3"), ContainsSubstring("CJE=1.2e-11") && ContainsSubstring("CJC=9e-12") && ContainsSubstring("ITF=0.15") && ContainsSubstring("TF=1e-09"));
    CHECK_THAT(pick("D1 1 2 D1N 3\nR1 2 3 1"), ContainsSubstring("CJO=1.2e-11") && ContainsSubstring("TT=5e-09"));
    CHECK_THAT(pick("M1 1 2 3 3 MN M=3"), ContainsSubstring("CGS=3e-10") && ContainsSubstring("CJO=6e-11"));
    CHECK_THAT(read_models(".subckt PART 1 2 3\nQ1 1 2 3 N 0" + models).models.at(0).problem, ContainsSubstring("greater than zero"));
}

TEST_CASE("Other ways to write ordinary lines", "[import]") {
    const auto drawn = [](const std::string& inside) {
        const auto all = read_models(".subckt PART 1 2\n" + inside + "\n.model RT RES(TC1=1m)\n.ends\n");
        REQUIRE(all.models.at(0).problem == "");
        return -current("V1 a 0 6\nX1 a 0 PART\n" + all.models.at(0).netlist, "V1");
    };
    CHECK_THAT(drawn("R 1 2 2k"), WithinRel(3e-3, 1e-9));                        // a letter alone
    CHECK_THAT(drawn("R 1 3 1k\nR1 3 2 2k"), WithinRel(2e-3, 1e-9));
    CHECK_THAT(drawn("R1 1 2 2k RT"), WithinRel(3e-3, 1e-9));                    // the value before its model
    CHECK_THAT(drawn("R1 1 2 RT 2k"), WithinRel(3e-3, 1e-9));
    CHECK_THAT(drawn("I1 1 2 DC=5m"), WithinRel(5e-3, 1e-9));
    CHECK_THAT(drawn("L1 1 2 1m Rser=1.5k Rpar=3k Cpar=1p"), WithinRel(6e-3, 1e-9));
    CHECK_THAT(drawn("C1 1 2 1u Rser=1 Lser=1n Rpar=6k"), WithinRel(1e-3, 1e-9));
    const auto m = read_models(".subckt PART 1 2\nC1 1 2 1u Rser=1 Lser=2n Rpar=6k Cpar=3p\n.ends\n").models.at(0);
    CHECK(m.netlist == ".subckt PART 1 2\nRC1_par 1 2 6000\nCC1_par 1 2 3e-12\nRC1_ser 1 C1_ser 1\nLC1_ser C1_ser C1_ser_2 2e-09\nC1 C1_ser_2 2 1e-06\n.ends\n");
}

namespace {

// The current into the first pin of a part with two pins, at this voltage.
double current_at(const std::string& file, double volts) {
    const auto all = read_models(file);
    REQUIRE_FALSE(all.models.empty());
    INFO(all.models[0].problem);
    REQUIRE(all.models[0].problem.empty());
    return -current("V1 a 0 " + std::to_string(volts) + "\nX1 a 0 " + all.models[0].name + "\n" + all.models[0].netlist, "V1");
}

}  // namespace

TEST_CASE("settings are worked out where they are used", "[import]") {
    // Its own, those of the file, those that it passes on, and functions.
    CHECK_THAT(current_at(".param k=2 R0={k*100}\n.subckt S a b PARAMS: N=2\n.param R1={N*R0}\nR1 a b {R1}\n.ends", 4), WithinRel(4.0 / 400, 1e-12));
    CHECK_THAT(current_at(".subckt S a b\nX1 a b T PARAMS: R={2*10}\nX2 a b T R=5\nX3 a b T\n.ends\n.subckt T p q R=1k\nR1 p q {R}\n.ends", 1), WithinRel(1.0 / 20 + 1.0 / 5 + 1e-3, 1e-12));
    CHECK_THAT(current_at(".func par(x,y) {x*y/(x+y)}\n.subckt S a b\nR1 a b {par(30,60)}\n.ends", 1), WithinRel(1.0 / 20, 1e-12));
    CHECK_THAT(current_at(".subckt S a b\n.param f(x) = x*x\nR1 a b 'f(3)'\n.ends", 1), WithinRel(1.0 / 9, 1e-12));
    // The way of IsSpice, and one that is defined after its use, in capitals or not.
    CHECK_THAT(current_at(".subckt S a b\nX1 a b T {R=1+3 }\n.ends\n.subckt T p q\nR1 p q {2*r}\n.ends", 1), WithinRel(1.0 / 8, 1e-12));
    // In a model too, where a circuit inside sees what is around it.
    CHECK_THAT(current_at(".subckt S a b PARAMS: IS=1p\nX1 a b T\n.subckt T p q\nD1 p q DX\n.ends\n.model DX D(IS={IS*2})\n.ends", -1), WithinRel(-2e-12 - 1e-12, 1e-6));
}

TEST_CASE("settings can be changed afterwards", "[import]") {
    const std::string file = "* (c) somebody\n.param unrelated=5 half=0.5\n.func twice(x) {2*x}\n.model OTHER D\n.model DX D(IS=1f)\n.subckt OTHER2 a b\nR1 a b 1\n.ends\n.subckt S-1 a b PARAMS: R=1k Share={half}\nX1 a b T PARAMS: R={twice(R)*Share}\nD1 b a DX\n.ends\n.subckt T p q PARAMS: R=1\nR1 p q {R}\n.ends";
    const auto all = read_models(file);
    const auto it = std::find_if(all.models.begin(), all.models.end(), [](const ImportedModel& m) { return m.original == "S-1"; });
    REQUIRE(it != all.models.end());
    REQUIRE(it->problem.empty());
    REQUIRE(it->settings == std::vector<std::pair<std::string, double>>{{"R", 1000.0}, {"Share", 0.5}});
    // Only what it needs.
    CHECK_THAT(it->source, ContainsSubstring("T p q") && ContainsSubstring("HALF") && ContainsSubstring("TWICE") && ContainsSubstring("DX"));
    CHECK_THAT(it->source, !ContainsSubstring("OTHER") && !ContainsSubstring("UNRELATED"));
    const auto again = read_model(it->source, "S-1", {{"r", "4.7k"}, {"SHARE", "{1/4}"}});
    INFO(again.problem);
    REQUIRE(again.problem.empty());
    CHECK(again.settings == std::vector<std::pair<std::string, double>>{{"R", 4700.0}, {"Share", 0.25}});
    CHECK_THAT(current("V1 a 0 1\nX1 a 0 S_1\n" + again.netlist, "V1"), WithinRel(-1.0 / 2350, 1e-8));
    CHECK(read_model(it->source, "S-1", {}).netlist == it->netlist);
    CHECK_THAT(read_model(it->source, "S-1", {{"X", "1"}}).problem, ContainsSubstring("no setting"));
    CHECK_THAT(read_model(it->source, "S-1", {{"R", "lots"}}).problem, ContainsSubstring("lots"));
    CHECK_THAT(read_model(it->source, "S-1", {{"R", "0"}}).problem, !ContainsSubstring("R1"));  // a wire is fine
    CHECK(read_model(it->source, "none", {}).problem != "");
}

TEST_CASE("sources with formulas, in all their spellings", "[import]") {
    for (const char* line : {"G1 a b VALUE={V(a,b)**2*1m}", "G1 a b VALUE = { pwr(V(a,b),2)/1k }", "G1 (a,b) value {v(A,B)*V(a)*1m}", "B1 a b I=V(a,b)^2*1m", "B1 a b I={1m}*V(a)*V(a,b)", "G1 a b POLY(1) (a,b) 0 0 1m",
                             "G1 a b POLY(2) (a,b) (b,a) 0 0 0 0 -1m", "G1 a b a b 0 0 1m", "G1 a b CUR='V(a,b)**2/1000'", "R1 a b R=1000/V(a,b)", "G1 a b TABLE {V(a,b)} = (0,0) (3,9m) (4,20m)"}) {
        INFO(line);
        CHECK_THAT(current_at(std::string(".subckt S a b\n") + line + "\n.ends", 3), WithinRel(9e-3, 1e-9));
    }
    // The current through a resistor that is not a source, twice, and what LTspice puts beside a source.
    CHECK_THAT(current_at(".subckt S a b\nR1 a b 10\nB1 a b I=I(R1)*2+I(r1) Rpar=5\n.ends", 1), WithinRel(0.4 + 0.2, 1e-12));
    CHECK_THAT(current_at(".subckt S a b\nV1 a c 0\nR1 c b 10\nF1 a b V1 2\nH1 d b POLY(1) V1 0 0 100\nR2 d b 1\nG1 a b d b 1\n.ends", 1), WithinRel(0.1 + 0.2 + 1.0, 1e-9));
    // Nothing is measured that nobody asks for.
    CHECK_THAT(only(".subckt S a b\nV1 a c 0\nR1 c b 10\nF1 a b V1 2\nH1 a d V1 3\nR2 d b 1\n.ends").netlist, !ContainsSubstring("_i"));
    // Whether ^ is a power or an exclusive or shows only between conditions.
    CHECK_THAT(current_at(".subckt S a b\nB1 a b I=if((V(a)>1)^(V(a)>2),1,3)\n.ends", 3), WithinRel(3.0, 1e-12));
}

TEST_CASE("switches that the circuit controls", "[import]") {
    const auto ohms = [](const std::string& model, double control) {
        const auto m = only(".subckt S p c g\nS1 p g c g SX\nR1 c g 1k\n.ends\n" + model);
        INFO(m.problem);
        REQUIRE(m.problem.empty());
        return 1.0 / -current("V1 p 0 1\nV2 c 0 " + std::to_string(control) + "\nX1 p c 0 S\n" + m.netlist, "V1");
    };
    const std::string smooth = ".model SX VSWITCH(RON=1 ROFF=1meg VON=3 VOFF=1)";
    CHECK_THAT(ohms(smooth, 0), WithinRel(1e6, 1e-6));
    CHECK_THAT(ohms(smooth, 5), WithinRel(1.0, 1e-9));
    CHECK_THAT(ohms(smooth, 2), WithinRel(1e3, 1e-9));  // in the middle, of the logarithm
    CHECK_THAT(ohms(".model SX VSWITCH(RON=1 ROFF=1meg VON=1 VOFF=3)", 5), WithinRel(1e6, 1e-6));
    CHECK_THAT(ohms(".model SX SW(RON=2 ROFF=1k VT=2)", 2.5), WithinRel(2.0, 1e-9));
    CHECK_THAT(ohms(".model SX SW(RON=2 ROFF=1k VT=2)", 1.5), WithinRel(1e3, 1e-9));
    // Between them, along the curve of PSpice's manual: log R = m + 3 r t / 2 - 2 r t^3, with t from -1/2 to 1/2 and r = ln(RON / ROFF).
    const auto curve = [](double t) { return std::exp(std::log(std::sqrt(1.0 * 1e6)) + std::log(1e-6) * (1.5 * t - 2 * t * t * t)); };
    CHECK_THAT(ohms(smooth, 1.4), WithinRel(curve(-0.3), 1e-9));
    CHECK_THAT(ohms(smooth, 2.5), WithinRel(curve(0.25), 1e-9));
    // One that follows a current does the same.
    const auto follows = only(".subckt S p c g\nVS c x 0\nR1 x g 1k\nW1 p g VS SX\n.ends\n.model SX ISWITCH(RON=1 ROFF=1meg ION=3m IOFF=1m)");
    REQUIRE(follows.problem.empty());
    CHECK_THAT(-current("V1 p 0 1\nV2 c 0 1.4\nX1 p c 0 S\n" + follows.netlist, "V1"), WithinRel(1.0 / curve(-0.3), 1e-8));
    const auto late = only(".subckt S p c g\nS1 p g c g SX\n.ends\n.model SX SW(VT=2 VH=0.5)");
    CHECK_THAT(joined(late.missing), ContainsSubstring("VH"));
}

TEST_CASE("less usual lines", "[import]") {
    CHECK_THAT(current_at(".subckt S a b\nV1 a c DC 0 AC 0\nR1 c b 4k99\n.ends", 1), WithinRel(1.0 / 4990, 1e-12));
    CHECK_THAT(current_at(".subckt S a b\nR1 a b 10\nR2 a b -20\n.ends", 1), WithinRel(0.05, 1e-12));
    // The body of a MOSFET on a node of its own: the diode to the source conducts.
    CHECK(current_at(".subckt S a b\nM1 b b b a MM\n.model MM NMOS(VTO=1 IS=1e-14)\n.ends", 0.7) > 1e-3);
    // Three coils on one core.
    const auto coils = only(".subckt S a b c\nL1 a 0 1m\nL2 b 0 1m\nL3 c 0 1m\nK1 L1 L2 L3 1\n.ends");
    CHECK(coils.problem == "");
    CHECK_THAT(joined(coils.missing), ContainsSubstring("0.99999"));
    CHECK(std::count(coils.netlist.begin(), coils.netlist.end(), 'K') == 3);
}

TEST_CASE("the sign for micro is read, however the file writes it", "[import]") {
    for (const std::string micro : {"\xC2\xB5", "\xCE\xBC", "\xB5", "u"}) {
        const ImportedModel m = only(".subckt A 1 2\nC1 1 2 316" + micro + "F\nR1 1 2 {2*1" + micro + "*1Meg}\n.ends\n");
        CAPTURE(micro, m.problem);
        CHECK(m.problem.empty());
        CHECK_THAT(m.netlist, ContainsSubstring("0.000316") && ContainsSubstring("R1 1 2 2\n"));
    }
    // Any other letter outside ASCII after a number is refused, not skipped.
    CHECK_FALSE(only(".subckt A 1 2\nC1 1 2 316\xEF\xBF\xBD\n.ends\n").problem.empty());
}
