#include "komvos/import.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "komvos/netlist.hpp"
#include "komvos/value.hpp"

namespace komvos {
namespace {

constexpr std::size_t most_text = 2'000'000, most_models = 2'000, most_netlist = 200'000;  // characters, parts, characters

// Why a part cannot be used.
struct Refused : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Words = std::vector<std::string>;

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

std::string number(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.12g", value);
    return text;
}

std::string join(const Words& words, const char* between) {
    std::string out;
    for (const auto& w : words) out += (out.empty() ? "" : between) + w;
    return out;
}

bool one_of(std::string_view word, std::initializer_list<std::string_view> all) { return std::find(all.begin(), all.end(), word) != all.end(); }

// Words, with = as one of its own. Brackets and commas only separate.
Words split(std::string_view line) {
    Words out;
    bool fresh = true;
    for (char c : line) {
        if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == ',') fresh = true;
        else if (c == '=') {
            out.emplace_back("=");
            fresh = true;
        } else {
            if (fresh) out.emplace_back();
            out.back() += c;
            fresh = false;
        }
    }
    return out;
}

// Gives everything a name of letters, digits and _, and no two things the same one.
class Names {
public:
    // The name for something in the file, the same every time.
    const std::string& of(const std::string& original) {
        const auto [it, added] = names_.try_emplace(upper(original));
        if (added) it->second = fresh(original);
        return it->second;
    }
    void fix(const std::string& original, const std::string& name) {
        names_[upper(original)] = name;
        used_.insert(upper(name));
    }
    std::string fresh(const std::string& wanted) {
        std::string plain;
        for (char c : wanted) plain += (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ? c : '_';
        std::string out = plain;
        for (int i = 2; !used_.insert(upper(out)).second; ++i) out = plain + "_" + std::to_string(i);
        return out;
    }

private:
    std::map<std::string, std::string> names_;
    std::set<std::string> used_;
};

struct RawModel {
    std::string name, type;
    std::vector<std::pair<std::string, std::string>> settings;  // in capitals, and as written
    std::string problem;
};

struct Block {  // a .subckt, or the file itself
    std::string name;
    Words pins;
    std::vector<Words> parts;
    std::map<std::string, RawModel> models;
    std::map<std::string, std::size_t> blocks;  // by name in capitals
    std::size_t outer = 0;
    std::string problem;
};

struct File {
    std::vector<Block> blocks{1};
    // In the order of the file: a block, or if that is 0 a model of the file itself.
    std::vector<std::pair<std::size_t, std::string>> order;
    std::string notice;
};

// One line for each statement: without comments, and with its continuations.
Words statements(std::string_view text, std::string& notice) {
    Words out;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const std::size_t start = line.find_first_not_of(" \t\r");
        if (start == line.npos) continue;
        line = line.substr(start, line.find_last_not_of(" \t\r") + 1 - start);
        if (line.front() == '*' || line.front() == ';') {
            const std::string loud = upper(line);
            if ((loud.find("COPYRIGHT") != loud.npos || loud.find("(C)") != loud.npos || loud.find("RIGHTS RESERVED") != loud.npos || loud.find("LICENSE") != loud.npos) && notice.size() < 300) {
                const std::size_t words = line.find_first_not_of("*; \t");
                if (words != line.npos) notice += (notice.empty() ? "" : " ") + std::string(line.substr(words, 200));
            }
            continue;
        }
        line = line.substr(0, line.find(';'));
        // Some programs start a comment with $. It is also a letter in names such as N$1.
        for (std::size_t i = line.find('$'); i != line.npos; i = line.find('$', i + 1))
            if (i > 0 && (line[i - 1] == ' ' || line[i - 1] == '\t') && (i + 1 == line.size() || line[i + 1] == ' ')) line = line.substr(0, i);
        if (line.front() == '+') {
            if (!out.empty()) out.back() += " " + std::string(line.substr(1));
        } else {
            out.emplace_back(line);
        }
    }
    return out;
}

// The settings of a .model line, from word "first" on.
void read_settings(const Words& words, std::size_t first, RawModel& out) {
    for (std::size_t i = first; i < words.size(); ++i) {
        if (i + 2 < words.size() && words[i + 1] == "=") {
            out.settings.emplace_back(upper(words[i]), words[i + 2]);
            i += 2;
        } else if (out.settings.empty() || !one_of(out.settings.back().first, {"MFG", "MFR", "TYPE"})) {  // a name of several words
            out.problem = "'" + words[i] + "' is not a setting with a value";
            return;
        }
    }
}

File read_file(std::string_view text) {
    File file;
    std::vector<std::size_t> open{0};
    for (const std::string& line : statements(text, file.notice)) {
        const Words words = split(line);
        if (words.empty()) continue;
        const std::string first = upper(words[0]);
        Block& block = file.blocks[open.back()];
        if (first == ".SUBCKT") {
            if (words.size() < 2) continue;
            Block inner;
            inner.name = words[1];
            inner.outer = open.back();
            for (std::size_t i = 2; i < words.size(); ++i) {
                if (upper(words[i]) == "PARAMS:" || upper(words[i]) == "OPTIONAL:" || words[i] == "=") {
                    inner.problem = "it has settings of its own (PARAMS), which Komvos cannot pass on";
                    break;
                }
                inner.pins.push_back(words[i]);
            }
            const std::size_t index = file.blocks.size();
            if (block.blocks.emplace(upper(inner.name), index).second && open.back() == 0) file.order.emplace_back(index, inner.name);
            file.blocks.push_back(std::move(inner));
            open.push_back(index);
        } else if (first == ".ENDS") {
            if (open.size() > 1) open.pop_back();
        } else if (first == ".MODEL") {
            if (words.size() < 3) continue;
            RawModel model{words[1], upper(words[2]), {}, {}};
            if (model.type == "AKO:") model.problem = "it is based on another model (AKO), which Komvos cannot read";
            else read_settings(words, 3, model);
            if (block.models.emplace(upper(model.name), model).second && open.back() == 0) file.order.emplace_back(0, model.name);
        } else if (open.back() != 0) {
            if (first.front() == '.') {
                if (!one_of(first, {".IC", ".NODESET", ".OPTIONS"}) && block.problem.empty()) block.problem = "it has a " + first + " line, which Komvos cannot read";
            } else if (line.find_first_of("{}'\"") != line.npos) {
                if (block.problem.empty()) block.problem = words[0] + " has a formula, which Komvos cannot read";
            } else {
                block.parts.push_back(words);
            }
        }
    }
    for (std::size_t i = 1; i < open.size(); ++i) file.blocks[open[i]].problem = "it is cut off: there is no .ends line";
    return file;
}

// Writes one part of the file in our format.
class Writer {
public:
    explicit Writer(const File& file) : file_(file) {}

    void write(ImportedModel& out, std::size_t block, const std::string& model) {
        try {
            if (block == 0) write_model(out, file_.blocks[0].models.at(upper(model)));
            else write_circuit(out, block);
            if (netlist_.size() > most_netlist) throw Refused("it is too large");
            out.netlist = netlist_;
            check(out);
        } catch (const Refused& reason) {
            out.problem = reason.what();
            out.netlist.clear();
        }
        out.missing = std::move(missing_);
        if (!temperature_.empty()) out.unused.push_back(join({temperature_.begin(), temperature_.end()}, ", ") + ": only for other temperatures than 27 °C, which is what Komvos works at");
        if (!noise_.empty()) out.unused.push_back(join({noise_.begin(), noise_.end()}, ", ") + ": only for noise, which Komvos does not work out");
        if (!idle_.empty()) out.unused.push_back(join({idle_.begin(), idle_.end()}, ", ") + ": without effect here");
    }

private:
    // ---- Settings of a model

    // Takes settings one by one. Whatever is left at the end is missing.
    class Settings {
    public:
        Settings(const RawModel& m, Writer& writer) : model_(m), writer_(writer) {
            if (!m.problem.empty()) throw Refused(m.name + ": " + m.problem);
            for (const auto& [key, value] : m.settings) values_[key] = value;
        }
        std::optional<double> take(std::initializer_list<const char*> names) {
            std::optional<double> out;
            for (const char* name : names) {
                const auto it = values_.find(name);
                if (it == values_.end()) continue;
                out = parse_value(it->second);
                if (!out) throw Refused(model_.name + ": " + name + " = " + it->second + " is not a number that Komvos can read");
                values_.erase(it);
            }
            return out;
        }
        double take(std::initializer_list<const char*> names, double otherwise) { return take(names).value_or(otherwise); }
        // Something that we do not have. It is not missed at its neutral value.
        void miss(std::initializer_list<const char*> names, double neutral, const char* what) {
            for (const char* name : names)
                if (const auto value = take({name}); value && *value != neutral) writer_.miss(model_.name, std::string(name) + ": " + what);
        }
        // Something that means nothing without another setting, which is not there.
        void ignore(std::initializer_list<const char*> names) {
            for (const char* name : names)
                if (values_.erase(name)) writer_.idle_.insert(name);
        }
        void finish() {
            if (const auto level = take({"LEVEL"}); level && *level != 1.0) throw Refused(model_.name + " is a level " + number(*level) + " model; Komvos has level 1 only");
            for (const char* name : {"TNOM", "TREF", "T_MEASURED"})
                if (const auto at = take({name}); at && *at != 27.0) writer_.miss(model_.name, std::string(name) + ": its numbers are for " + number(*at) + " °C, and Komvos takes them as they are at 27 °C");
            const auto noise = take({"KF"}, 0.0);
            for (const char* name : {"AF", "EF"}) values_.erase(name);
            if (noise != 0.0) writer_.noise_.insert("KF");
            for (const auto& [key, value] : values_) {
                static const std::set<std::string> temperature{"EG", "XTI", "XTB", "TRS", "TRS1", "TRS2", "TBV1", "TBV2", "TIKF", "TCV", "TTT1", "TTT2", "TM1", "TM2", "TRE1", "TRE2",
                    "TRB1", "TRB2", "TRM1", "TRM2", "TRC1", "TRC2", "TC1", "TC2", "CTA", "CTP", "CTC", "CTE", "CTS", "TVJ", "TPB", "TPBSW", "BEX", "TCJ", "TCJSW", "T_ABS", "T_REL_GLOBAL", "T_REL_LOCAL", "TLEV", "TLEVC"};
                static const std::set<std::string> description{"MFG", "MFR", "TYPE", "VCEO", "ICRATING", "IAVE", "VPK", "IPK", "VDS", "RON", "QG", "PKG"};
                if (temperature.contains(key)) writer_.temperature_.insert(key);
                else if (!description.contains(key)) writer_.miss(model_.name, key + ": Komvos does not have it");
            }
        }

    private:
        const RawModel& model_;
        Writer& writer_;
        std::map<std::string, std::string> values_;
    };

    void miss(const std::string& model, const std::string& what) {
        const std::string line = several_ ? model + ", " + what : what;
        if (std::find(missing_.begin(), missing_.end(), line) == missing_.end()) missing_.push_back(line);
    }

    // The slope of a capacitance is limited, as in SPICE.
    static std::string junction(const char* c, const char* v, const char* m, double capacitance, double potential, double grading) {
        return capacitance == 0.0 ? "" : std::string(" ") + c + "=" + number(capacitance) + " " + v + "=" + number(potential) + " " + m + "=" + number(std::min(grading, 0.9));
    }
    static std::string given(const char* name, double value) { return value == 0.0 ? "" : std::string(" ") + name + "=" + number(value); }

    // area: how many of the model's own size it is, or how many side by side.
    std::string diode(const RawModel& m, double area = 1.0) {
        Settings s(m, *this);
        std::string out = "D(IS=" + number(s.take({"IS", "JS"}, 1e-14) * area) + " N=" + number(s.take({"N"}, 1.0)) + given("RS", s.take({"RS"}, 0.0) / area);
        const double breakdown = s.take({"BV", "VB", "VRB"}, 0.0), at = s.take({"IBV", "IB"}, 1e-3) * area;
        if (breakdown != 0.0) out += " BV=" + number(std::abs(breakdown)) + " IBV=" + number(at);
        out += given("TT", s.take({"TT"}, 0.0));
        const double c = s.take({"CJO", "CJ0", "CJ"}, 0.0) * area, v = s.take({"VJ", "PB"}, 1.0), g = s.take({"M", "MJ"}, 0.5), corner = s.take({"FC"}, 0.5);
        out += junction("CJO", "VJ", "M", c, v, g) + (c == 0.0 ? "" : " FC=" + number(std::clamp(corner, 0.0, 0.95)));
        s.miss({"IKF", "IK", "IKR"}, 0.0, "less current than here once it conducts strongly");
        if (const auto extra = s.take({"ISR"}); extra && *extra != 0.0) {
            miss(m.name, "ISR: a little more current at low voltage and backwards");
            s.take({"NR"});
        } else {
            s.ignore({"NR"});
        }
        s.miss({"NBV"}, 1.0, "breakdown sets in less sharply");
        if (s.take({"IBVL"}, 0.0) != 0.0) miss(m.name, "IBVL: a little current before breakdown");
        s.ignore({"NBVL"});
        s.miss({"JSW"}, 0.0, "current along the edge of the junction");
        s.miss({"CJSW", "CJP"}, 0.0, "capacitance along the edge of the junction");
        s.ignore({"MJSW", "VJSW", "PHP", "NS", "FCS"});
        s.finish();
        return out + ")";
    }

    std::string bipolar(const RawModel& m, double area = 1.0) {
        Settings s(m, *this);
        std::string out = m.type + "(IS=" + number(s.take({"IS"}, 1e-16) * area) + " BF=" + number(s.take({"BF"}, 100.0)) + " BR=" + number(s.take({"BR"}, 1.0));
        const double nf = s.take({"NF"}, 1.0), nr = s.take({"NR"}, 1.0), base = s.take({"RB"}, 0.0);
        out += (nf == 1.0 ? "" : " NF=" + number(nf)) + (nr == 1.0 ? "" : " NR=" + number(nr));
        out += given("VAF", s.take({"VAF", "VA"}, 0.0)) + given("VAR", s.take({"VAR", "VB"}, 0.0)) + given("IKF", s.take({"IKF", "IK"}, 0.0) * area) + given("IKR", s.take({"IKR"}, 0.0) * area);
        const double ise = s.take({"ISE"}, 0.0) * area, ne = s.take({"NE"}, 1.5), isc = s.take({"ISC"}, 0.0) * area, nc = s.take({"NC"}, 2.0);
        out += (ise == 0.0 ? "" : given("ISE", ise) + given("NE", ne)) + (isc == 0.0 ? "" : given("ISC", isc) + given("NC", nc));
        out += given("RB", base / area) + given("RC", s.take({"RC"}, 0.0) / area) + given("RE", s.take({"RE"}, 0.0) / area);
        const double tf = s.take({"TF"}, 0.0), xtf = s.take({"XTF"}, 0.0), vtf = s.take({"VTF"}, 0.0), itf = s.take({"ITF"}, 0.0) * area;
        out += given("TF", tf) + (tf == 0.0 || xtf == 0.0 ? "" : given("XTF", xtf) + given("VTF", vtf) + given("ITF", itf)) + given("TR", s.take({"TR"}, 0.0));
        const double cje = s.take({"CJE"}, 0.0) * area, vje = s.take({"VJE", "PE"}, 0.75), mje = s.take({"MJE", "ME"}, 0.33);
        const double cjc = s.take({"CJC"}, 0.0) * area, vjc = s.take({"VJC", "PC"}, 0.75), mjc = s.take({"MJC", "MC"}, 0.33), corner = s.take({"FC"}, 0.5);
        out += junction("CJE", "VJE", "MJE", cje, vje, mje) + junction("CJC", "VJC", "MJC", cjc, vjc, mjc);
        if (cje != 0.0 || cjc != 0.0) out += " FC=" + number(std::clamp(corner, 0.0, 0.95));
        s.miss({"RBM"}, base, "its base resistance falls to this at high current");
        s.miss({"IRB"}, 0.0, "its base resistance falls from about this current on");
        s.miss({"CJS", "CCS", "CSUB"}, 0.0, "capacitance from the collector to the chip around it");
        s.ignore({"VJS", "PS", "MJS", "MS", "NS"});
        if (cjc == 0.0) s.ignore({"XCJC"});
        s.miss({"XCJC"}, 1.0, "part of the base-collector capacitance is on the other side of the base resistance");
        s.miss({"PTF"}, 0.0, "extra phase shift at very high frequency");
        s.miss({"NK", "NKF"}, 0.5, "how fast the gain falls at high current");
        s.miss({"ISS"}, 0.0, "current from the collector to the chip around it");
        if (s.take({"RCO"}, 0.0) != 0.0) miss(m.name, "RCO: slow saturation of a power transistor");
        s.ignore({"QCO", "VO", "GAMMA"});
        s.finish();
        return out + ")";
    }

    // The channel of a MOSFET as one of our models, and what lies around it as parts. width and length in metres.
    // many: how many of them side by side.
    void mosfet(const std::string& name, const Words& nodes, const RawModel& m, std::optional<double> width, std::optional<double> length, double many = 1.0) {
        Settings s(m, *this);
        // SPICE's own size for a MOSFET that has none.
        const double w = width.value_or(s.take({"W"}, 1e-4)), l = length.value_or(s.take({"L"}, 1e-4));
        s.take({"W"});
        s.take({"L"});
        if (!(w > 0.0 && l > 0.0)) throw Refused(name + ": its width and length must be greater than zero");
        const double cgs = s.take({"CGSO"}, 0.0) * w * many, cgd = s.take({"CGDO"}, 0.0) * w * many, cgb = s.take({"CGBO"}, 0.0) * l * many;
        std::string text = m.type + "(VTO=" + number(s.take({"VTO", "VT0"}, 0.0)) + " KP=" + number(s.take({"KP"}, 2e-5) * w / l * many) + " LAMBDA=" + number(s.take({"LAMBDA"}, 0.0)) +
                           given("CGS", cgs) + given("CGD", cgd) + ")";
        const double rd = s.take({"RD"}, 0.0) / many, rs = s.take({"RS"}, 0.0) / many, is = s.take({"IS"}, 1e-14) * many;
        const double cbd = s.take({"CBD"}, 0.0) * many, pb = s.take({"PB"}, 0.8), mj = s.take({"MJ"}, 0.5), corner = s.take({"FC"}, 0.5);
        s.ignore({"CBS", "PHI", "JS", "CJ", "CJSW", "MJSW", "PBSW", "JSW"});  // between body and source, or per area, which nobody gives
        if (rs == 0.0) s.ignore({"GAMMA"});
        s.miss({"GAMMA"}, 0.0, "its threshold rises a little with the voltage across RS");
        s.miss({"TOX"}, 0.0, "the capacitance of its channel");
        s.miss({"RSH"}, 0.0, "more resistance at drain and source");
        s.miss({"LD"}, 0.0, "its channel is shorter than drawn");
        s.finish();
        const std::string drain = rd == 0.0 ? nodes[0] : nodes_.fresh(name + "_d"), source = rs == 0.0 ? nodes[2] : nodes_.fresh(name + "_s");
        add(name + " " + drain + " " + nodes[1] + " " + source + " " + model_named(m.name, text));
        if (rd != 0.0) add(parts_.fresh("R" + name + "_d") + " " + nodes[0] + " " + drain + " " + number(rd));
        if (rs != 0.0) add(parts_.fresh("R" + name + "_s") + " " + nodes[2] + " " + source + " " + number(rs));
        if (cgb != 0.0) add(parts_.fresh("C" + name + "_b") + " " + nodes[1] + " " + nodes[2] + " " + number(cgb));
        if (is == 0.0 && cbd == 0.0) return;
        // The junction between body and drain conducts backwards. The body is joined to the source outside RS.
        const std::string body = "D(IS=" + number(is == 0.0 ? 1e-40 : is) + " N=1" + junction("CJO", "VJ", "M", cbd, pb, mj) + (cbd == 0.0 ? "" : " FC=" + number(std::clamp(corner, 0.0, 0.95))) + ")";
        const std::string ends = m.type == "NMOS" ? nodes[2] + " " + drain : drain + " " + nodes[2];
        add(parts_.fresh("D" + name + "_b") + " " + ends + " " + model_named(m.name + "_body", body));
    }

    // The name of a model with this text, written once.
    std::string model_named(const std::string& wanted, const std::string& text) {
        const auto [it, added] = texts_.try_emplace(text);
        if (added) {
            it->second = models_.fresh(wanted);
            tail_ += ".model " + it->second + " " + text + "\n";
        }
        return it->second;
    }

    static void need_known(const RawModel& m) {
        if (!m.problem.empty()) throw Refused(m.name + ": " + m.problem);
        if (one_of(m.type, {"NJF", "PJF"})) throw Refused(m.name + " is a JFET, which Komvos does not have");
        if (m.type == "VDMOS") throw Refused(m.name + " is a VDMOS model, made for LTspice only; look for a .subckt version");
        if (!one_of(m.type, {"D", "NPN", "PNP", "NMOS", "PMOS"})) throw Refused(m.name + " is of type " + m.type + ", which Komvos does not have");
    }

    // ---- What a file offers

    void write_model(ImportedModel& out, const RawModel& m) {
        out.kind = m.type == "D" ? ImportedKind::Diode : m.type == "NPN" ? ImportedKind::Npn : m.type == "PNP" ? ImportedKind::Pnp : m.type == "PMOS" ? ImportedKind::Pmos : ImportedKind::Nmos;
        const bool bjt = m.type == "NPN" || m.type == "PNP";
        out.pins = m.type == "D" ? Words{"a", "k"} : bjt ? Words{"c", "b", "e"} : Words{"d", "g", "s"};
        need_known(m);
        for (const auto& pin : out.pins) nodes_.fix(pin, pin);
        if (m.type == "D") add("D1 a k " + model_named(m.name, diode(m)));
        else if (bjt) add("Q1 c b e " + model_named(m.name, bipolar(m)));
        else mosfet(parts_.fresh("M1"), out.pins, m, {}, {});
        netlist_ = ".subckt " + out.name + " " + join(out.pins, " ") + "\n" + body_ + tail_ + ".ends\n";
    }

    void write_circuit(ImportedModel& out, std::size_t index) {
        const Block& block = file_.blocks[index];
        several_ = true;
        guess(out, block);
        for (const auto& pin : block.pins) out.pins.push_back(pin);
        netlist_ = circuit(out.name, index, &out.pins);
    }

    // From what is inside, for files that follow the usual order of pins.
    void guess(ImportedModel& out, const Block& block) const {
        std::set<std::string> types;
        std::size_t transistors = 0;
        bool nested = false;
        for (const Words& p : block.parts) {
            nested = nested || upper(p.front()).front() == 'X';
            for (const auto& word : p)
                if (const RawModel* m = find_model(word, static_cast<std::size_t>(&block - file_.blocks.data()))) {
                    if (m->type != "D") ++transistors;
                    types.insert(m->type);
                }
        }
        const std::size_t pins = block.pins.size();
        if (pins == 2 && types == std::set<std::string>{"D"}) out.kind = ImportedKind::Diode;
        if (pins == 5 && (types.contains("NPN") || types.contains("PNP") || types.contains("NMOS") || types.contains("PMOS"))) out.kind = ImportedKind::OpAmp;
        types.erase("D");
        // Regulators and references have three pins too, but more inside. Two bipolar ones make a Darlington pair.
        if (pins != 3 || nested || types.size() != 1) return;
        if (types.contains("NPN") && transistors <= 2) out.kind = ImportedKind::Npn;
        if (types.contains("PNP") && transistors <= 2) out.kind = ImportedKind::Pnp;
        if (types.contains("NMOS")) out.kind = ImportedKind::Nmos;
        if (types.contains("PMOS")) out.kind = ImportedKind::Pmos;
    }

    // The nearest one with this name, from this block outwards.
    const RawModel* find_model(const std::string& name, std::size_t scope) const {
        for (;; scope = file_.blocks[scope].outer) {
            const auto it = file_.blocks[scope].models.find(upper(name));
            if (it != file_.blocks[scope].models.end()) return &it->second;
            if (scope == 0) return nullptr;
        }
    }
    const RawModel& model_of(const std::string& part, const std::string& name) const {
        const RawModel* m = find_model(name, block_);
        if (!m) throw Refused(part + " needs a model called " + name + ", which is not in this file");
        return *m;
    }

    // Everything between .subckt and .ends, with the circuits that it uses inside it.
    std::string circuit(const std::string& name, std::size_t index, Words* pins) {
        const Block& block = file_.blocks[index];
        if (std::find(open_.begin(), open_.end(), index) != open_.end()) throw Refused(block.name + " contains itself");
        if (open_.size() >= most_levels) throw Refused("it has more than " + std::to_string(most_levels) + " circuits inside each other");
        if (!block.problem.empty()) throw Refused(open_.empty() ? block.problem : block.name + ": " + block.problem);
        if (block.pins.empty()) throw Refused(block.name + " has no pins");
        open_.push_back(index);
        // A circuit of its own, with names of its own.
        Writer inner(file_);
        inner.open_ = open_;
        inner.block_ = index;
        inner.several_ = true;
        Words named;
        for (const auto& pin : block.pins) {
            if (is_ground(pin)) throw Refused(block.name + " has ground as a pin");
            const std::string plain = inner.nodes_.fresh(pin);
            if (upper(plain) == "GND") throw Refused(block.name + " has ground as a pin");
            inner.nodes_.fix(pin, plain);
            named.push_back(plain);
        }
        if (pins) *pins = named;
        for (const Words& p : block.parts) {
            if (p[0].size() == 1) inner.parts_.fix(p[0], inner.parts_.fresh(p[0] + "1"));  // SPICE takes a letter alone as a name
            inner.parts_.of(p[0]);
        }
        for (const Words& p : block.parts) inner.part(p);
        open_.pop_back();
        for (const auto& m : inner.missing_)
            if (std::find(missing_.begin(), missing_.end(), m) == missing_.end()) missing_.push_back(m);
        temperature_.merge(inner.temperature_);
        noise_.merge(inner.noise_);
        idle_.merge(inner.idle_);
        const std::string out = ".subckt " + name + " " + join(named, " ") + "\n" + inner.body_ + inner.tail_ + ".ends\n";
        if (out.size() > most_netlist) throw Refused("it is too large");
        return out;
    }

    static bool is_ground(const std::string& node) { return node == "0" || upper(node) == "GND"; }
    std::string node(const std::string& original) {
        if (is_ground(original)) return "0";
        if (original.starts_with("$G_")) throw Refused("it uses " + original + ", a node of the circuit around it");
        return nodes_.of(original);
    }
    void add(const std::string& line) { body_ += line + "\n"; }

    static double value(const std::string& part, const std::string& text) {
        const auto v = parse_value(text);
        if (!v) throw Refused(part + ": '" + text + "' is not a value that Komvos can read");
        return *v;
    }

    // ---- The lines of a circuit

    void part(const Words& all) {
        const std::string& name = all[0];
        const char letter = upper(name).front();
        switch (letter) {
            case 'B': throw Refused(name + " follows a formula, which Komvos cannot read");
            case 'J': throw Refused(name + " is a JFET, which Komvos does not have");
            case 'S': case 'W': throw Refused(name + " is a switch controlled by the circuit, which Komvos does not have");
            case 'T': throw Refused(name + " is a transmission line, which Komvos does not have");
            default: break;
        }
        // Settings such as W=1 at the end are kept apart.
        Words words{name};
        std::map<std::string, std::string> options;
        for (std::size_t i = 1; i < all.size(); ++i) {
            if (i + 1 < all.size() && all[i + 1] == "=") {
                if (i + 2 >= all.size()) throw Refused(name + ": '" + all[i] + " =' has no value");
                options[upper(all[i])] = all[i + 2];
                i += 2;
            } else if (options.empty()) {
                words.push_back(all[i]);
            } else if (options.size() == 1 && options.begin()->first == "TC") {
                continue;  // TC=1m,2u
            } else {
                throw Refused(name + ": '" + all[i] + "' is in an unexpected place");
            }
        }
        for (const auto& [key, unused] : options)
            if (one_of(key, {"VALUE", "TABLE", "LAPLACE", "FREQ", "CHEBYSHEV", "VOL", "CUR", "I", "V"})) throw Refused(name + " has a formula (" + key + "), which Komvos cannot read");
        const auto need = [&](std::size_t least, std::size_t most) {
            if (words.size() < least || words.size() > most) throw Refused(name + ": Komvos cannot read this line");
        };
        const auto only = [&](std::initializer_list<std::string_view> allowed) {
            for (const auto& [key, unused] : options)
                if (!one_of(key, allowed)) throw Refused(name + " has the setting " + key + ", which Komvos does not have");
        };
        const auto positive = [&](const std::string& text) {
            const double v = value(name, text);
            if (!(v > 0.0)) throw Refused(name + ": its size must be greater than zero");
            return v;
        };
        // A part made larger or smaller than its model: Q1 c b e MODEL 2, or AREA=2, or M=2 for two side by side.
        const auto area = [&](std::size_t place) {
            double times = words.size() > place ? positive(words[place]) : 1.0;
            for (const char* key : {"AREA", "M"})
                if (options.contains(key)) times *= positive(options[key]);
            return times;
        };
        const std::string own = parts_.of(name);
        switch (letter) {
            case 'R': case 'C': case 'L': return passive(letter, own, words, options, need, only);
            case 'V': case 'I': {
                only({"DC"});
                if (options.contains("DC")) words.push_back(options["DC"]);
                if (words.size() > 3 && upper(words[3]) == "DC") words.erase(words.begin() + 3);
                need(3, 4);
                return add(own + " " + node(words[1]) + " " + node(words[2]) + " " + number(words.size() == 4 ? value(name, words[3]) : 0.0));
            }
            case 'D': {
                need(4, 5);
                only({"AREA", "M"});
                const RawModel& m = typed(name, words[3], {"D"});
                return add(own + " " + node(words[1]) + " " + node(words[2]) + " " + model_named(m.name, diode(m, area(4))));
            }
            case 'Q': {
                need(5, 7);
                only({"AREA", "M"});
                // The fourth node, if there is one, is the chip around it.
                const std::size_t at = find_model(words[4], block_) || words.size() == 5 ? 4 : 5;
                need(at + 1, at + 2);
                const RawModel& m = typed(name, words[at], {"NPN", "PNP"});
                return add(own + " " + node(words[1]) + " " + node(words[2]) + " " + node(words[3]) + " " + model_named(m.name, bipolar(m, area(at + 1))));
            }
            case 'M': {
                need(6, 6);
                only({"W", "L", "M", "AD", "AS", "PD", "PS", "NRD", "NRS"});
                const RawModel& m = typed(name, words[5], {"NMOS", "PMOS"});
                if (node(words[3]) != node(words[4])) throw Refused(name + " has its body joined to another node than its source, which Komvos cannot do");
                for (const char* key : {"AD", "AS", "PD", "PS"})
                    for (const auto& [setting, unused] : m.settings)
                        if (options.contains(key) && one_of(setting, {"JS", "CJ", "CJSW", "JSW"})) miss(m.name, setting + ": more current and capacitance at its drain");
                const auto size = [&](const char* key) { return options.contains(key) ? std::optional(value(name, options[key])) : std::nullopt; };
                return mosfet(own, {node(words[1]), node(words[2]), node(words[3])}, m, size("W"), size("L"), area(6));
            }
            case 'E': case 'G': case 'F': case 'H': return controlled(letter, own, words, only);
            case 'K':
                need(4, 4);
                only({});
                return add(own + " " + part_named(name, words[1]) + " " + part_named(name, words[2]) + " " + number(value(name, words[3])));
            case 'X': return call(own, words, options);
            default: throw Refused(name + " is a kind of part that Komvos does not have");
        }
    }

    const RawModel& typed(const std::string& part, const std::string& name, std::initializer_list<std::string_view> types) const {
        const RawModel& m = model_of(part, name);
        need_known(m);
        if (!one_of(m.type, types)) throw Refused(part + " uses " + name + ", which is a model for another kind of part");
        return m;
    }

    // Another part of the same circuit.
    std::string part_named(const std::string& user, const std::string& name) {
        for (const Words& p : file_.blocks[block_].parts)
            if (upper(p[0]) == upper(name)) return parts_.of(name);
        throw Refused(user + " needs " + name + ", which is not there");
    }

    template <class Need, class Only>
    void passive(char letter, const std::string& own, Words& words, std::map<std::string, std::string>& options, Need&& need, Only&& only) {
        const std::string& name = words[0];
        double times = 1.0;
        if (letter == 'R') {
            // R1 a b MODEL 1k, where the model says how it changes with temperature.
            if (words.size() == 5) {
                // Or R1 a b 1k MODEL.
                if (parse_value(words[3]) && !find_model(words[3], block_)) std::swap(words[3], words[4]);
                const RawModel& m = model_of(name, words[3]);
                if (m.type != "RES" && m.type != "R") throw Refused(name + " uses " + words[3] + ", which is a model for another kind of part");
                Settings s(m, *this);
                times = s.take({"R"}, 1.0);
                s.finish();
                words.erase(words.begin() + 3);
            }
            only({"TC", "TC1", "TC2", "R"});
            if (options.contains("R")) words.push_back(options["R"]);
            for (const char* key : {"TC", "TC1", "TC2"})
                if (options.contains(key)) temperature_.insert(key);
        } else {
            // What a real capacitor or coil has besides, as LTspice writes it.
            if (letter == 'C') only({"IC", "RSER", "LSER", "RPAR", "CPAR"});
            else only({"IC", "RSER", "RPAR", "CPAR"});
        }
        need(4, 4);
        const double v = value(name, words[3]) * times;
        std::string from = node(words[1]);
        const std::string to = node(words[2]);
        for (const char* key : {"RPAR", "CPAR"})
            if (const double extra = options.contains(key) ? value(name, options[key]) : 0.0; extra != 0.0) add(parts_.fresh(key[0] + own + "_par") + " " + from + " " + to + " " + number(extra));
        for (const char* key : {"RSER", "LSER"})
            if (const double extra = options.contains(key) ? value(name, options[key]) : 0.0; extra != 0.0) {
                const std::string next = nodes_.fresh(own + "_ser");
                add(parts_.fresh(key[0] + own + "_ser") + " " + from + " " + next + " " + number(extra));
                from = next;
            }
        const std::string ends = " " + from + " " + to + " ";
        if (v == 0.0 && letter == 'C') return;  // nothing at all
        if (v == 0.0) return add(parts_.fresh("V" + own) + ends + "0");  // a wire
        add(own + ends + number(v) + (options.contains("IC") ? " IC=" + number(value(name, options["IC"])) : ""));
    }

    // E1 a b c d gain, F1 a b V1 gain, or with POLY(n) a sum of n such terms and a constant.
    template <class Only>
    void controlled(char letter, const std::string& own, const Words& words, Only&& only) {
        const std::string& name = words[0];
        const bool by_voltage = letter == 'E' || letter == 'G';  // or by the current through a source
        const std::size_t width = by_voltage ? 2 : 1;            // words for each thing it follows
        only({});
        if (words.size() < 4) throw Refused(name + ": Komvos cannot read this line");
        const std::string kind = upper(words[3]);
        if (one_of(kind, {"VALUE", "TABLE", "LAPLACE", "FREQ", "CHEBYSHEV"})) throw Refused(name + " has a formula (" + kind + "), which Komvos cannot read");
        std::size_t terms = 1, at = 3;
        const bool poly = kind == "POLY";
        if (poly) {
            const auto n = words.size() > 4 ? parse_value(words[4]) : std::nullopt;
            if (!n || !(*n >= 1.0 && *n <= 100.0) || *n != std::floor(*n)) throw Refused(name + ": Komvos cannot read this line");
            terms = static_cast<std::size_t>(*n);
            at = 5;
        }
        const std::size_t first = at + width * terms;
        if (words.size() <= first || (!poly && words.size() != first + 1)) throw Refused(name + ": Komvos cannot read this line");
        std::vector<double> numbers;
        for (std::size_t i = first; i < words.size(); ++i) numbers.push_back(value(name, words[i]));
        // The first number of a POLY is the constant, unless there is only one.
        const bool constant_given = poly && !(terms == 1 && numbers.size() == 1);
        const double constant = constant_given ? numbers[0] : 0.0;
        if (constant_given) numbers.erase(numbers.begin());
        for (std::size_t i = terms; i < numbers.size(); ++i)
            if (numbers[i] != 0.0) throw Refused(name + " is not linear: it has products or powers (POLY), which Komvos does not have");
        numbers.resize(terms, 0.0);

        Words sources;  // what follows the two nodes of each
        Words names;
        for (std::size_t i = 0; i < terms; ++i) {
            if (numbers[i] == 0.0) continue;
            const std::size_t from = at + width * i;
            names.push_back(names.empty() ? own : parts_.fresh(own + "_" + std::to_string(i + 1)));
            sources.push_back((by_voltage ? node(words[from]) + " " + node(words[from + 1]) : followed(name, words[from])) + " " + number(numbers[i]));
        }
        const bool in_series = letter == 'E' || letter == 'H';
        if (constant != 0.0 || sources.empty()) {
            names.push_back(parts_.fresh((in_series ? "V" : "I") + own));
            sources.push_back(number(constant));
        }
        // Voltages add up in a chain, currents side by side.
        std::string a = node(words[1]);
        const std::string b = node(words[2]);
        for (std::size_t i = 0; i < sources.size(); ++i) {
            const std::string next = in_series && i + 1 < sources.size() ? nodes_.fresh(own + "_sum") : b;
            add(names[i] + " " + a + " " + next + " " + sources[i]);
            if (in_series) a = next;
        }
    }

    std::string followed(const std::string& user, const std::string& source) {
        if (upper(source).front() != 'V') throw Refused(user + " follows the current of " + source + ", and Komvos can only do that with a voltage source");
        return part_named(user, source);
    }

    void call(const std::string& own, const Words& words, const std::map<std::string, std::string>& options) {
        const std::string& name = words[0];
        if (!options.empty() || std::any_of(words.begin(), words.end(), [](const std::string& w) { return upper(w) == "PARAMS:"; }))
            throw Refused(name + " passes settings on (PARAMS), which Komvos cannot do");
        if (words.size() < 3) throw Refused(name + ": Komvos cannot read this line");
        for (std::size_t scope = block_;; scope = file_.blocks[scope].outer) {
            const auto it = file_.blocks[scope].blocks.find(upper(words.back()));
            if (it != file_.blocks[scope].blocks.end()) {
                auto [known, added] = circuits_.try_emplace(it->second);
                if (added) {
                    known->second = models_.fresh(words.back());
                    tail_ += circuit(known->second, it->second, nullptr);
                }
                std::string line = own;
                for (std::size_t i = 1; i + 1 < words.size(); ++i) line += " " + node(words[i]);
                return add(line + " " + known->second);
            }
            if (scope == 0) throw Refused(name + " needs a circuit called " + words.back() + ", which is not in this file");
        }
    }

    // Our own parser has the last word.
    static void check(const ImportedModel& m) {
        std::string trial = "X1";
        for (std::size_t i = 0; i < m.pins.size(); ++i) trial += " n" + std::to_string(i);
        const ParseResult parsed = parse_netlist(trial + " " + m.name + "\n" + m.netlist);
        if (parsed.ok()) return;
        std::string message = parsed.errors.front().message;
        for (std::size_t at; (at = message.find("X1.")) != message.npos;) message.erase(at, 3);
        throw Refused(message);
    }

    const File& file_;
    std::size_t block_ = 0;           // the circuit being written
    std::vector<std::size_t> open_;   // and those around it
    bool several_ = false;            // whether to say which model something is about
    Names nodes_, parts_, models_;    // of this circuit
    std::map<std::string, std::string> texts_;      // models already written
    std::map<std::size_t, std::string> circuits_;   // and circuits
    std::string body_, tail_, netlist_;
    Words missing_;
    std::set<std::string> temperature_, noise_, idle_;
};

}  // namespace

ImportedModels read_models(std::string_view text) {
    ImportedModels out;
    if (text.size() > most_text) {
        out.note = "This file is too large.";
        return out;
    }
    const File file = read_file(text);
    Names names;
    for (const auto& [block, name] : file.order) {
        // Only ever used by resistors and such inside a circuit.
        if (block == 0 && one_of(file.blocks[0].models.at(upper(name)).type, {"RES", "R", "CAP", "C", "IND", "L", "SW", "VSWITCH", "CSW", "ISWITCH", "CORE"})) continue;
        if (out.models.size() == most_models) break;
        ImportedModel model;
        model.original = name;
        model.name = names.fresh(name);
        model.circuit = block != 0;
        model.notice = file.notice;
        Writer(file).write(model, block, name);
        out.models.push_back(std::move(model));
    }
    if (out.models.empty()) out.note = "There are no models in this text. A model begins with .model or .subckt.";
    return out;
}

}  // namespace komvos
