#include "komvos/import.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "komvos/formula.hpp"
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

// Words, with = as one of its own, and whatever is between { and } too. Brackets and commas only separate.
// starts: where each begins.
Words split(std::string_view line, std::vector<std::size_t>* starts = nullptr) {
    Words out;
    bool fresh = true;
    int depth = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (depth > 0 || c == '{') {
            if (depth == 0) out.emplace_back();
            out.back() += c;
            depth += c == '{' ? 1 : c == '}' ? -1 : 0;
            fresh = true;
            if (starts && starts->size() < out.size()) starts->push_back(i);
            continue;
        }
        if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == ',') fresh = true;
        else if (c == '=') {
            out.emplace_back("=");
            fresh = true;
        } else {
            if (fresh) out.emplace_back();
            out.back() += c;
            fresh = false;
        }
        if (starts && starts->size() < out.size()) starts->push_back(i);
    }
    return out;
}

std::string_view trim(std::string_view s) {
    const std::size_t first = s.find_first_not_of(" \t\r,");
    return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(" \t\r,") + 1 - first);
}

// "a = 1 b = {2*a} f(x) = x*a": names, with what is after each =.
struct Assignment {
    std::string name;
    Words arguments;  // of a function
    std::string value;
};
struct Assignments {
    std::string before;  // the first name
    std::vector<Assignment> all;
};
Assignments assignments(std::string_view text) {
    const auto in_name = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c == '#' || c == '.'; };
    Assignments out;
    std::size_t value = 0;  // where the last one begins
    int depth = 0;
    const auto finish = [&](std::size_t end) {
        const std::string last(trim(text.substr(value, end - value)));
        (out.all.empty() ? out.before : out.all.back().value) = last;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        depth += c == '{' || c == '(' ? 1 : c == '}' || c == ')' ? -1 : 0;
        if (c != '=' || depth != 0) continue;
        if (i + 1 < text.size() && text[i + 1] == '=') {
            ++i;
            continue;
        }
        if (i > 0 && (text[i - 1] == '<' || text[i - 1] == '>' || text[i - 1] == '!')) continue;
        std::size_t end = i;
        const auto skip_blanks = [&] { while (end > value && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end; };
        skip_blanks();
        Assignment next;
        if (end > value && text[end - 1] == ')') {
            const std::size_t open = text.rfind('(', end - 1);
            if (open == text.npos || open < value) continue;
            next.arguments = split(text.substr(open, end - open));
            end = open;
            skip_blanks();
        }
        std::size_t start = end;
        while (start > value && in_name(text[start - 1])) --start;
        if (start == end) continue;
        next.name = std::string(text.substr(start, end - start));
        finish(start);
        out.all.push_back(std::move(next));
        value = i + 1;
    }
    finish(text.size());
    return out;
}

// SPICE takes no notice of letters after a number and its power of ten: 10A, 5Volts.
std::optional<double> parse_number(std::string_view text) {
    if (const auto v = parse_value(text)) return v;
    // 4K99 is 4.99K in LTspice.
    const std::size_t digits = text.find_last_not_of("0123456789");
    if (digits != text.npos && digits > 0 && digits + 1 < text.size() && std::string_view("TGKMUNPtgkmunp").find(text[digits]) != std::string_view::npos &&
        text.substr(0, digits).find_first_not_of("+-0123456789") == text.npos && text[digits - 1] >= '0')
        return parse_value(std::string(text.substr(0, digits)) + "." + std::string(text.substr(digits + 1)) + text[digits]);
    std::size_t end = text.size();
    while (end > 0 && ((text[end - 1] >= 'a' && text[end - 1] <= 'z') || (text[end - 1] >= 'A' && text[end - 1] <= 'Z'))) --end;
    if (end == 0 || !(text[end - 1] == '.' || (text[end - 1] >= '0' && text[end - 1] <= '9'))) return std::nullopt;
    const std::string letters = upper(text.substr(end));
    const std::size_t power = letters.starts_with("MEG") ? 3 : !letters.empty() && std::string_view("TGKMUNPF").find(letters[0]) != std::string_view::npos ? 1 : 0;
    if (letters.starts_with("MIL")) return std::nullopt;
    return parse_value(std::string(text.substr(0, end)) + letters.substr(0, power));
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
    struct Line {
        Words words;
        std::string text;
        std::vector<std::size_t> starts;  // of the words in it
    };
    std::vector<Line> parts;
    std::map<std::string, std::string> settings;  // PARAMS and .param, by name in capitals, as written
    Words offered;                                // the names in PARAMS, as written
    std::map<std::string, FormulaNames::Function> functions;
    Words text;  // every line, for a circuit that is not inside another
    std::map<std::string, RawModel> models;
    std::map<std::string, std::size_t> blocks;  // by name in capitals
    std::size_t outer = 0;
    std::string problem;
};

struct File {
    std::vector<Block> blocks{1};
    // In the order of the file: a block, or if that is 0 a model of the file itself.
    std::vector<std::pair<std::size_t, std::string>> order;
    std::map<std::string, std::string> model_text;  // lines, of the models in the file itself
    std::string notice;
};

// The sign for micro as a u: one of two letters in UTF-8, or a byte of its own in older files.
std::string with_plain_micro(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::string_view two = text.substr(i, 2);
        if (two == "\xC2\xB5" || two == "\xCE\xBC") {
            out += 'u';
            ++i;
        } else {
            const bool alone = text[i] == '\xB5' && (i == 0 || static_cast<unsigned char>(text[i - 1]) < 0x80);
            out += alone ? 'u' : text[i];
        }
    }
    return out;
}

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
    // 'x' and "x" are other ways to write {x}.
    for (std::string& line : out)
        for (const char quote : {'\'', '"'})
            if (std::count(line.begin(), line.end(), quote) % 2 == 0) {
                bool open = true;
                for (char& c : line)
                    if (c == quote) c = std::exchange(open, !open) ? '{' : '}';
            }
    return out;
}

// name(a,b) = {body}, or without the =.
void read_function(std::string_view text, Block& block) {
    const std::size_t open = text.find('('), close = text.find(')');
    if (open == text.npos || close == text.npos || close < open) return;
    std::string_view body = trim(text.substr(close + 1));
    if (body.starts_with("=")) body = trim(body.substr(1));
    block.functions.emplace(upper(trim(text.substr(0, open))), FormulaNames::Function{split(text.substr(open, close - open)), std::string(body)});
}
void read_assignments(std::string_view text, Block& block, bool offered) {
    for (Assignment& a : assignments(text).all) {
        if (!a.arguments.empty()) {
            block.functions.emplace(upper(a.name), FormulaNames::Function{std::move(a.arguments), std::move(a.value)});
        } else if (block.settings.emplace(upper(a.name), std::move(a.value)).second && offered) {
            block.offered.push_back(a.name);
        }
    }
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
    for (std::string& line : statements(with_plain_micro(text), file.notice)) {
        // PARAMS:A=1
        for (std::size_t at = upper(line).find("PARAMS:"); at != line.npos; at = line.npos) line.replace(at, 7, " PARAMS: ");
        // X1 a b NAME {A=1 B=2} is how IsSpice writes them.
        if (const std::string loud = upper(line); loud.front() == 'X' || loud.starts_with(".SUBCKT"))
            if (const std::size_t open_at = line.find('{'), shut = line.find('}'), sign = line.find('='); open_at < shut && shut != line.npos && sign > open_at && sign < shut) {
                line[shut] = ' ';
                line.replace(open_at, 1, " PARAMS: ");
            }
        std::vector<std::size_t> starts;
        const Words words = split(line, &starts);
        if (words.empty()) continue;
        const std::string first = upper(words[0]);
        if (open.size() > 1) file.blocks[open[1]].text.push_back(line);
        Block& block = file.blocks[open.back()];
        const auto rest = [&](std::size_t word) { return word < words.size() ? std::string_view(line).substr(starts[word]) : std::string_view{}; };
        if (first == ".SUBCKT") {
            if (words.size() < 2) continue;
            Block inner;
            inner.name = words[1];
            inner.outer = open.back();
            for (std::size_t i = 2; i < words.size(); ++i) {
                const std::string word = upper(words[i]);
                if (one_of(word, {"OPTIONAL:", "TEXT:"})) {
                    inner.problem = "it has pins or texts that may be left out (" + word + "), which Komvos cannot read";
                    break;
                }
                if (word == "PARAMS:" || (i + 1 < words.size() && words[i + 1] == "=")) {
                    if (upper(line).find("TEXT:") != line.npos) inner.problem = "it has texts as settings (TEXT:), which Komvos cannot read";
                    read_assignments(rest(word == "PARAMS:" ? i + 1 : i), inner, true);
                    break;
                }
                inner.pins.push_back(words[i]);
            }
            const std::size_t index = file.blocks.size();
            if (block.blocks.emplace(upper(inner.name), index).second && open.back() == 0) file.order.emplace_back(index, inner.name);
            if (open.size() == 1) inner.text.push_back(line);
            file.blocks.push_back(std::move(inner));
            open.push_back(index);
        } else if (first == ".ENDS") {
            if (open.size() > 1) open.pop_back();
        } else if (first == ".MODEL") {
            if (words.size() < 3) continue;
            RawModel model{words[1], upper(words[2]), {}, {}};
            if (model.type == "AKO:") model.problem = "it is based on another model (AKO), which Komvos cannot read";
            else read_settings(words, 3, model);
            if (block.models.emplace(upper(model.name), model).second && open.back() == 0) {
                file.order.emplace_back(0, model.name);
                file.model_text.emplace(upper(model.name), line);
            }
        } else if (first == ".PARAM" || first == ".PARAMS") {
            read_assignments(rest(1), block, false);
        } else if (first == ".FUNC") {
            read_function(rest(1), block);
        } else if (open.back() != 0) {
            if (first.front() == '.') {
                if (!one_of(first, {".IC", ".NODESET", ".OPTIONS"}) && block.problem.empty()) block.problem = "it has a " + first + " line, which Komvos cannot read";
            } else {
                block.parts.push_back({words, line, std::move(starts)});
            }
        }
    }
    for (std::size_t i = 1; i < open.size(); ++i) file.blocks[open[i]].problem = "it is cut off: there is no .ends line";
    return file;
}

// The settings that hold inside one circuit. What it does not have itself may be in the one around it in the file.
struct Scope {
    const File& file;
    std::size_t block = 0;
    const Scope* outer = nullptr;
    std::map<std::string, double> given;  // by whoever uses the circuit
    mutable std::map<std::string, double> known{};  // worked out before
    mutable std::set<std::string> busy{};
};

// What a part needs from the file itself, and how much work it was.
struct Needs {
    std::set<std::size_t> blocks{};
    std::set<std::string> settings{}, functions{}, models{};
    std::size_t circuits = 0;
    int depth = 0;  // of settings that need other settings
};

// Finds settings and functions for a formula.
class Lookup {
public:
    Lookup(const Scope& scope, Needs& needs) : scope_(scope), needs_(needs) {
        names_.number = [this](const std::string& name) { return number(name); };
        names_.function = [this](const std::string& name) { return function(name); };
        names_.caret_unclear = true;
        names_.any_current = true;
    }
    Lookup(const Lookup&) = delete;
    Lookup& operator=(const Lookup&) = delete;

    Formula read(const std::string& text) const {
        try {
            return parse_formula(text, names_);
        } catch (const FormulaError& e) {
            throw Refused(e.what());
        }
    }
    double value(const std::string& text) const {
        const auto v = read(text).constant();
        if (!v) throw Refused("a size that depends on a voltage or current, which Komvos cannot do here");
        return *v;
    }
    std::optional<double> number(const std::string& name) const {
        for (const Scope* s = &scope_; s; s = s->outer) {
            if (const auto it = s->given.find(name); it != s->given.end()) return it->second;
            if (s->block == 0) needs_.settings.insert(name);
            if (const auto it = s->known.find(name); it != s->known.end()) return it->second;
            const auto& settings = s->file.blocks[s->block].settings;
            const auto it = settings.find(name);
            if (it == settings.end()) continue;
            if (!s->busy.insert(name).second) throw Refused("the setting " + name + " depends on itself");
            if (++needs_.depth > 40) throw Refused("its settings depend on each other in too long a row");
            double v = 0.0;
            try {
                v = Lookup(*s, needs_).value(it->second);
            } catch (const Refused& e) {
                const std::string why = e.what();
                throw Refused(why.starts_with("the setting ") || why.starts_with("its settings ") ? why : "the setting " + name + ": " + why);
            }
            --needs_.depth;
            s->busy.erase(name);
            return s->known[name] = v;
        }
        if (name == "TNOM") return 27.0;
        if (name == "GMIN") return 1e-12;
        return std::nullopt;
    }

private:
    const FormulaNames::Function* function(const std::string& name) const {
        for (const Scope* s = &scope_; s; s = s->outer) {
            const auto& functions = s->file.blocks[s->block].functions;
            const auto it = functions.find(name);
            if (it == functions.end()) continue;
            if (s->block == 0) needs_.functions.insert(name);
            return &it->second;
        }
        return nullptr;
    }
    const Scope& scope_;
    Needs& needs_;
    FormulaNames names_;
};

// Writes one part of the file in our format.
class Writer {
public:
    Writer(const File& file, Needs& needs, const Scope& scope) : file_(file), needs_(needs), scope_(scope) {}

    // chosen: settings to change.
    void write(ImportedModel& out, std::size_t block, const std::string& model, const std::vector<std::pair<std::string, std::string>>& chosen) {
        try {
            for (const auto& [name, value] : chosen) {
                const auto& offered = file_.blocks[block].offered;
                if (std::none_of(offered.begin(), offered.end(), [&](const std::string& o) { return upper(o) == upper(name); })) throw Refused("it has no setting " + name);
                chosen_[upper(name)] = this->value(name, value);
            }
            if (block == 0) write_model(out, file_.blocks[0].models.at(upper(model)));
            else write_circuit(out, block);
            if (!out.settings.empty()) out.source = source(block);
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

    // The lines of the file that this circuit needs.
    std::string source(std::size_t block) const {
        std::string out;
        const Block& top = file_.blocks[0];
        for (const auto& name : needs_.settings)
            if (const auto it = top.settings.find(name); it != top.settings.end()) out += ".param " + name + "=" + it->second + "\n";
        for (const auto& name : needs_.functions) {
            const auto& f = top.functions.at(name);
            out += ".func " + name + "(" + join(f.arguments, ",") + ") " + f.body + "\n";
        }
        for (const auto& name : needs_.models) out += file_.model_text.at(name) + "\n";
        std::set<std::size_t> blocks = needs_.blocks;
        blocks.insert(block);
        for (const std::size_t b : blocks) out += join(file_.blocks[b].text, "\n") + "\n";
        return out;
    }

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
                const Scope* scope = &writer_.scope_;
                const auto owner = [&] { return scope->file.blocks[scope->block].models.find(upper(model_.name)); };
                while (scope->outer && (owner() == scope->file.blocks[scope->block].models.end() || &owner()->second != &model_)) scope = scope->outer;
                out = read_value(it->second, *scope, writer_.needs_);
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
        bool has(const char* name) const { return values_.contains(name); }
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
        if (rs == 0.0 && nodes[3] == nodes[2]) s.ignore({"GAMMA"});
        s.miss({"GAMMA"}, 0.0, "its threshold rises with the voltage between source and body");
        s.miss({"TOX"}, 0.0, "the capacitance of its channel");
        s.miss({"RSH"}, 0.0, "more resistance at drain and source");
        s.miss({"LD"}, 0.0, "its channel is shorter than drawn");
        s.finish();
        const std::string drain = rd == 0.0 ? nodes[0] : nodes_.fresh(name + "_d"), source = rs == 0.0 ? nodes[2] : nodes_.fresh(name + "_s");
        add(name + " " + drain + " " + nodes[1] + " " + source + " " + model_named(m.name, text));
        if (rd != 0.0) add(parts_.fresh("R" + name + "_d") + " " + nodes[0] + " " + drain + " " + number(rd));
        if (rs != 0.0) add(parts_.fresh("R" + name + "_s") + " " + nodes[2] + " " + source + " " + number(rs));
        if (cgb != 0.0) add(parts_.fresh("C" + name + "_b") + " " + nodes[1] + " " + nodes[3] + " " + number(cgb));
        if (is == 0.0 && cbd == 0.0) return;
        // The junction between body and drain conducts backwards. So does the one to the source, unless the body
        // is joined to that.
        const std::string body = "D(IS=" + number(is == 0.0 ? 1e-40 : is) + " N=1" + junction("CJO", "VJ", "M", cbd, pb, mj) + (cbd == 0.0 ? "" : " FC=" + number(std::clamp(corner, 0.0, 0.95))) + ")";
        const std::string model = model_named(m.name + "_body", body);
        const auto to = [&](const std::string& end) { return m.type == "NMOS" ? nodes[3] + " " + end : end + " " + nodes[3]; };
        add(parts_.fresh("D" + name + "_b") + " " + to(drain) + " " + model);
        if (nodes[3] != nodes[2]) add(parts_.fresh("D" + name + "_bs") + " " + to(source) + " " + model);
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
        else mosfet(parts_.fresh("M1"), {"d", "g", "s", "s"}, m, {}, {});
        netlist_ = ".subckt " + out.name + " " + join(out.pins, " ") + "\n" + body_ + tail_ + ".ends\n";
    }

    void write_circuit(ImportedModel& out, std::size_t index) {
        const Block& block = file_.blocks[index];
        several_ = true;
        guess(out, block);
        for (const auto& pin : block.pins) out.pins.push_back(pin);
        const Scope inside{file_, index, &scope_, chosen_};
        for (const auto& name : block.offered) {
            // One that cannot be worked out is only a problem if something needs it.
            try {
                out.settings.emplace_back(name, *Lookup(inside, needs_).number(upper(name)));
            } catch (const Refused&) {
                inside.busy.clear();
                needs_.depth = 0;
            }
        }
        netlist_ = circuit(out.name, index, chosen_, &out.pins);
    }

    // From what is inside, for files that follow the usual order of pins.
    void guess(ImportedModel& out, const Block& block) const {
        std::set<std::string> types;
        std::size_t transistors = 0;
        bool nested = false;
        for (const Block::Line& p : block.parts) {
            nested = nested || upper(p.words.front()).front() == 'X';
            for (const auto& word : p.words)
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
            if (it != file_.blocks[scope].models.end()) {
                if (scope == 0) needs_.models.insert(upper(name));
                return &it->second;
            }
            if (scope == 0) return nullptr;
        }
    }
    const RawModel& model_of(const std::string& part, const std::string& name) const {
        const RawModel* m = find_model(name, block_);
        if (!m) throw Refused(part + " needs a model called " + name + ", which is not in this file");
        return *m;
    }

    // Everything between .subckt and .ends, with the circuits that it uses inside it.
    std::string circuit(const std::string& name, std::size_t index, const std::map<std::string, double>& given, Words* pins) {
        const Block& block = file_.blocks[index];
        if (std::find(open_.begin(), open_.end(), index) != open_.end()) throw Refused(block.name + " contains itself");
        if (open_.size() >= most_levels) throw Refused("it has more than " + std::to_string(most_levels) + " circuits inside each other");
        if (!block.problem.empty()) throw Refused(open_.empty() ? block.problem : block.name + ": " + block.problem);
        if (block.pins.empty()) throw Refused(block.name + " has no pins");
        if (++needs_.circuits > 2'000) throw Refused("it is too large");
        if (block.outer == 0) needs_.blocks.insert(index);
        open_.push_back(index);
        // A circuit of its own, with names and settings of its own.
        const Scope* outer = &scope_;
        while (outer->block != block.outer) outer = outer->outer;
        const Scope scope{file_, index, outer, given};
        Writer inner(file_, needs_, scope);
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
        for (const Block::Line& p : block.parts) {
            const std::string& own = p.words[0];
            if (own.size() == 1) inner.parts_.fix(own, inner.parts_.fresh(own + "1"));  // SPICE takes a letter alone as a name
            inner.parts_.of(own);
        }
        for (const auto& pin : named) inner.used_.insert(upper(pin));
        inner.find_metered();
        for (const Block::Line& p : block.parts) {
            try {
                inner.part(p);
            } catch (const Refused& e) {
                // Say which part it is about.
                const std::string why = e.what();
                throw Refused(why.find(p.words[0]) == why.npos ? p.words[0] + ": " + why : why);
            }
        }
        for (const auto& [part, looked] : inner.looked_)
            if (!inner.used_.contains(upper(inner.nodes_.of(looked)))) throw Refused(part + " looks at the voltage of " + looked + ", a node that is not there");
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

    // Parts other than voltage sources whose current something asks for.
    void find_metered() {
        for (const Block::Line& line : file_.blocks[block_].parts) {
            const std::string text = upper(line.text);
            for (std::size_t at = text.find("I("); at != text.npos; at = text.find("I(", at + 1)) {
                if (at > 0 && ((text[at - 1] >= 'A' && text[at - 1] <= 'Z') || text[at - 1] == '_')) continue;
                metered_.insert(std::string(trim(std::string_view(text).substr(at + 2, text.find(')', at) - at - 2))));
            }
            if (text.front() == 'F' || text.front() == 'H')
                for (std::size_t i = 3; i < line.words.size(); ++i) metered_.insert(upper(line.words[i]));  // after its name and nodes
        }
    }

    static bool is_ground(const std::string& node) { return node == "0" || upper(node) == "GND"; }
    std::string node(const std::string& original) {
        if (is_ground(original)) return "0";
        if (original.starts_with("$G_")) throw Refused("it uses " + original + ", a node of the circuit around it");
        const std::string& plain = nodes_.of(original);
        used_.insert(upper(plain));
        return plain;
    }
    void add(const std::string& line) { body_ += line + "\n"; }

    // A number, or a formula of settings in { and }. Some files leave those out around a single name.
    static std::optional<double> read_value(const std::string& text, const Scope& scope, Needs& needs) {
        if (const auto v = parse_number(text)) return v;
        const Lookup lookup(scope, needs);
        if (text.starts_with("{") || (text.size() > 1 && one_of(text.substr(1, 1), {"{"}))) return lookup.value(text);
        return lookup.number(upper(text));
    }
    double value(const std::string& part, const std::string& text) const {
        try {
            if (const auto v = read_value(text, scope_, needs_)) return *v;
        } catch (const Refused& e) {
            throw Refused(part + ": " + e.what());
        }
        throw Refused(part + ": '" + text + "' is not a value that Komvos can read");
    }

    // A formula of the file in our own words, or a number if it looks at nothing.
    std::string formula(const std::string& part, const std::string& text) {
        try {
            return Lookup(scope_, needs_).read(text).text([&](const Formula::Input& input) {
                if (input.current) return "I(" + followed(part, input.plus) + ")";
                const auto look = [&](const std::string& original) -> std::string {
                    if (is_ground(original)) return "0";
                    looked_.emplace_back(part, original);
                    return nodes_.of(original);
                };
                return "V(" + look(input.plus) + (input.minus.empty() || is_ground(input.minus) ? "" : "," + look(input.minus)) + ")";
            });
        } catch (const Refused& e) {
            throw Refused(part + ": " + e.what());
        }
    }
    // A source that follows it. what: "V" or "I".
    void follow(const std::string& own, const std::string& ends, const char* what, const std::string& text) {
        add((own.front() == 'B' || own.front() == 'b' ? own : parts_.fresh("B" + own)) + " " + ends + " " + what + "=" + text);
    }

    // ---- The lines of a circuit

    void part(const Block::Line& given) {
        Block::Line line = given;
        const Words& all = line.words;
        const std::string& name = all[0];
        const char letter = upper(name).front();
        if (letter != 'V' && metered_.contains(upper(name)) && all.size() > 2) {
            // Put a source of 0 V in series, and take the current of that.
            if (!one_of(std::string_view(&letter, 1), {"R", "C", "L", "D", "E", "G", "B", "F", "H", "I"})) throw Refused("I(" + name + "): only the current through a part with two ends can be used");
            const std::string inside = nodes_.fresh(name + "_i");
            nodes_.fix(inside, inside);
            add(meter(name) + " " + node(all[1]) + " " + inside + " 0");
            line.words[1] = inside;
        }
        switch (letter) {
            case 'B': return behaviour(line);
            case 'E': case 'G':
                for (const auto& word : all)
                    if (one_of(upper(word), {"LAPLACE", "FREQ", "CHEBYSHEV"})) throw Refused(name + " depends on frequency (" + upper(word) + "), which Komvos cannot follow");
                if (formula_source(letter, line)) return;
                break;
            case 'R':
                for (const Assignment& a : assignments(line.text).all)
                    if (upper(a.name) == "R" && all.size() > 2 && a.value.find('(') != a.value.npos && following_resistor(parts_.of(name), all, a.value)) return;
                break;
            case 'X': return call(line);
            case 'J': throw Refused(name + " is a JFET, which Komvos does not have");
            case 'T': throw Refused(name + " is a transmission line, which Komvos does not have");
            default: break;
        }
        // Settings such as W=1 at the end are kept apart.
        Words words{name};
        std::map<std::string, std::string> options;
        std::string last;
        for (std::size_t i = 1; i < all.size(); ++i) {
            if (i + 1 < all.size() && all[i + 1] == "=") {
                if (i + 2 >= all.size()) throw Refused(name + ": '" + all[i] + " =' has no value");
                options[last = upper(all[i])] = all[i + 2];
                i += 2;
            } else if (options.empty()) {
                words.push_back(all[i]);
            } else if (last == "TC" || last == "IC") {
                continue;  // TC=1m,2u
            } else {
                throw Refused(name + ": '" + all[i] + "' is in an unexpected place");
            }
        }
        for (const auto& [key, unused] : options)
            if (one_of(key, {"I", "V", "Q"})) throw Refused(name + " has a formula (" + key + "=), which Komvos cannot read there");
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
        // A hint for where to begin, which Komvos does not need.
        if (one_of(std::string_view(&letter, 1), {"D", "Q", "M"})) {
            if (words.size() > 4 && upper(words.back()) == "OFF") words.pop_back();
            options.erase("IC");
        }
        if (letter == 'R' && words.size() > 4 && upper(words.back()) == "NOISELESS") words.pop_back();
        if (options.contains("TEMP")) {
            if (value(name, options["TEMP"]) != 27.0) miss(name, "TEMP: a temperature of its own. Komvos works at 27 °C");
            options.erase("TEMP");
        }
        for (const char* key : {"TC", "TC1", "TC2"})
            if (one_of(std::string_view(&letter, 1), {"R", "C", "L"}) && options.erase(key)) temperature_.insert(key);
        switch (letter) {
            case 'R': case 'C': case 'L': return passive(letter, own, words, options, need, only);
            case 'V': case 'I': {
                only({"DC"});
                if (options.contains("DC")) words.push_back(options["DC"]);
                // For AC analysis the file has its own idea of the input. In a circuit of yours that is your source.
                if (const auto ac = std::find_if(words.begin() + std::min<std::ptrdiff_t>(3, std::ssize(words)), words.end(), [](const std::string& w) { return upper(w) == "AC"; }); ac != words.end()) {
                    auto end = ac + 1;
                    while (end != words.end() && end - ac < 3 && parse_number(*end)) ++end;
                    words.erase(ac, end);
                }
                if (words.size() > 3 && upper(words[3]) == "DC") words.erase(words.begin() + 3);
                if (words.size() > 4) {
                    std::string kind = upper(words[words.size() > 10 && parse_number(words[3]) ? 4 : 3]);
                    const std::size_t first = kind == upper(words[3]) ? 4 : 5, count = words.size() - first;
                    if (!(kind == "PULSE" && count == 7) && !(one_of(kind, {"SIN", "SINE"}) && count == 3)) throw Refused(name + ": Komvos cannot read this line");
                    std::string text = own + " " + node(words[1]) + " " + node(words[2]) + (kind == "PULSE" ? " PULSE(" : " SIN(");
                    for (std::size_t i = first; i < words.size(); ++i) text += (i == first ? "" : " ") + number(value(name, words[i]));
                    return add(text + ")");
                }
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
                for (const char* key : {"AD", "AS", "PD", "PS"})
                    for (const auto& [setting, unused] : m.settings)
                        if (options.contains(key) && one_of(setting, {"JS", "CJ", "CJSW", "JSW"})) miss(m.name, setting + ": more current and capacitance at its drain");
                const auto size = [&](const char* key) { return options.contains(key) ? std::optional(value(name, options[key])) : std::nullopt; };
                return mosfet(own, {node(words[1]), node(words[2]), node(words[3]), node(words[4])}, m, size("W"), size("L"), area(6));
            }
            case 'E': case 'G': case 'F': case 'H': return controlled(letter, own, words, only);
            case 'K':
            {
                need(4, 30);
                only({});
                double strength = value(name, words.back());
                if (strength == 1.0) {
                    strength = 0.99999;
                    miss(name, "a perfect coupling of 1 is taken as 0.99999");
                }
                // Each coil with every other.
                for (std::size_t i = 1; i + 2 < words.size(); ++i)
                    for (std::size_t j = i + 1; j + 1 < words.size(); ++j)
                        add((i == 1 && j == 2 ? own : parts_.fresh(own + "_" + std::to_string(i) + std::to_string(j))) + " " + part_named(name, words[i]) + " " + part_named(name, words[j]) + " " + number(strength));
                return;
            }
            case 'S': case 'W':
                only({});
                return controlled_switch(letter, own, words);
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
        for (const Block::Line& p : file_.blocks[block_].parts)
            if (upper(p.words[0]) == upper(name)) return parts_.of(name);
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
                if ((words[3].front() == '{' || parse_number(words[3])) && !find_model(words[3], block_)) std::swap(words[3], words[4]);
                const RawModel& m = model_of(name, words[3]);
                if (m.type != "RES" && m.type != "R") throw Refused(name + " uses " + words[3] + ", which is a model for another kind of part");
                Settings s(m, *this);
                times = s.take({"R"}, 1.0);
                s.finish();
                words.erase(words.begin() + 3);
            }
            only({"R"});
            if (options.contains("R")) words.push_back(options["R"]);
            if (words.size() == 4 && !parse_number(words[3]) && following_resistor(own, words, words[3])) return;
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
        // A source whose current follows its own voltage can have a resistance below zero. A resistor cannot.
        if (v < 0.0 && letter == 'R') return add(parts_.fresh("G" + own) + ends + from + " " + to + " " + number(1.0 / v));
        // Across a nanoohm the voltage is lost in the rounding of its two ends. A closed switch has its current as an unknown.
        if (v < 1e-3 && letter == 'R') return add(parts_.fresh("S" + own) + ends + "CLOSED RON=" + number(v));
        add(own + ends + number(v) + (options.contains("IC") ? " IC=" + number(value(name, options["IC"])) : ""));
    }

    // A resistance that depends on the circuit is a source: its current is the voltage across it, divided by the formula.
    // Returns false if it is just a number.
    bool following_resistor(const std::string& own, const Words& words, const std::string& ohms) {
        const std::string text = formula(words[0], ohms);
        if (parse_value(text)) return false;
        const std::string a = node(words[1]), b = node(words[2]);
        follow(own, a + " " + b, "I", "V(" + a + "," + b + ")/(" + text + ")");
        return true;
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
        std::size_t terms = 1, at = 3;
        // Several numbers without the word are a POLY(1).
        const bool named = kind == "POLY", poly = named || words.size() > at + width + 1;
        if (named) {
            const auto n = words.size() > 4 ? parse_number(words[4]) : std::nullopt;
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
        if (std::any_of(numbers.begin() + static_cast<std::ptrdiff_t>(std::min(terms, numbers.size())), numbers.end(), [](double v) { return v != 0.0; })) {
            Words inputs;
            for (std::size_t i = 0; i < terms; ++i) inputs.push_back(by_voltage ? "V(" + words[at + 2 * i] + "," + words[at + 2 * i + 1] + ")" : "I(" + words[at + i] + ")");
            return follow(own, node(words[1]) + " " + node(words[2]), letter == 'E' || letter == 'H' ? "V" : "I", formula(name, polynomial(constant, numbers, inputs)));
        }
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

    // The source that has the current of this part.
    std::string followed(const std::string& user, const std::string& source) {
        const std::string own = part_named(user, source);
        return upper(source).front() == 'V' ? own : meter(source);
    }
    const std::string& meter(const std::string& part) {
        const auto [it, added] = meters_.try_emplace(upper(part));
        if (added) it->second = parts_.fresh("V" + part + "_i");
        return it->second;
    }

    // Its numbers belong to the products of ever more inputs, in the order of SPICE: x y, x x, x y, y y, x x x, x x y ...
    static std::string polynomial(double constant, const std::vector<double>& numbers, const Words& inputs) {
        std::string out = exact_number(constant);
        std::vector<std::size_t> product{0};
        for (const double v : numbers) {
            if (v != 0.0) {
                out += "+(" + exact_number(v) + ")";
                for (const std::size_t i : product) out += "*" + inputs[i];
            }
            // The next one, whose inputs never go down.
            std::size_t last = product.size();
            while (last > 0 && product[last - 1] + 1 == inputs.size()) --last;
            if (last == 0) product.assign(product.size() + 1, 0);
            else std::fill(product.begin() + static_cast<std::ptrdiff_t>(last - 1), product.end(), product[last - 1] + 1);
        }
        return out;
    }

    // B1 a b V=formula or I=formula, with things after it that LTspice allows.
    void behaviour(const Block::Line& line) {
        const Words& words = line.words;
        const std::string& name = words[0];
        const auto unreadable = [&] { return Refused(name + ": Komvos cannot read this line"); };
        if (words.size() < 6 || words[4] != "=") throw unreadable();
        const std::string what = upper(words[3]);
        if (what != "V" && what != "I") throw Refused(name + " gives " + words[3] + ", and Komvos has only voltages and currents");
        const Assignments all = assignments(std::string_view(line.text).substr(line.starts[3]));
        if (all.all.empty()) throw unreadable();
        const std::string ends = node(words[1]) + " " + node(words[2]), own = parts_.of(name);
        follow(own, ends, what.c_str(), formula(name, all.all.front().value));
        for (std::size_t i = 1; i < all.all.size(); ++i) {
            const std::string key = upper(all.all[i].name);
            if (one_of(key, {"TRIPDV", "TRIPDT"})) continue;  // hints for choosing time steps
            if (!one_of(key, {"RPAR", "CPAR"}) || what != "I") throw Refused(name + " has the setting " + key + ", which Komvos does not have");
            if (const double v = value(name, all.all[i].value); v != 0.0) add(parts_.fresh(key.substr(0, 1) + own + "_par") + " " + ends + " " + number(v));
        }
    }

    // E1 a b VALUE={formula}, or TABLE {formula} = (x,y) (x,y) ... Returns false if it is another kind of E or G.
    bool formula_source(char letter, const Block::Line& line) {
        const Words& words = line.words;
        const std::string& name = words[0];
        if (words.size() < 5) return false;
        const std::string kind = upper(words[3]);
        const bool table = kind == "TABLE";
        if (!table && !one_of(kind, {"VALUE", "VOL", "CUR"})) return false;
        const std::string ends = node(words[1]) + " " + node(words[2]);
        std::size_t at = words[4] == "=" ? 5 : 4;
        if (at >= words.size()) throw Refused(name + ": Komvos cannot read this line");
        std::string text = std::string(line.text.substr(line.starts[at]));
        if (table) {
            text = "table(" + words[at] + (words[at].front() == '{' ? "" : "?");
            if (words[at].front() != '{') throw Refused(name + ": Komvos cannot read this line");
            for (++at; at < words.size(); ++at)
                if (words[at] != "=") text += "," + exact_number(value(name, words[at]));
            text += ")";
        }
        follow(parts_.of(name), ends, letter == 'E' ? "V" : "I", formula(name, text));
        return true;
    }

    // A resistance that follows a voltage (S) or the current through a source (W).
    void controlled_switch(char letter, const std::string& own, Words& words) {
        const std::string& name = words[0];
        const std::size_t at = letter == 'S' ? 5 : 4;
        if (words.size() == at + 2 && one_of(upper(words.back()), {"ON", "OFF"})) words.pop_back();
        if (words.size() != at + 1) throw Refused(name + ": Komvos cannot read this line");
        const RawModel& m = model_of(name, words[at]);
        const bool smooth_type = one_of(m.type, {"VSWITCH", "ISWITCH"});
        if (!smooth_type && !one_of(m.type, {"SW", "CSW"})) throw Refused(name + " uses " + words[at] + ", which is a model for another kind of part");
        Settings s(m, *this);
        const std::string on = letter == 'S' ? "VON" : "ION", off = letter == 'S' ? "VOFF" : "IOFF";
        const char *threshold = letter == 'S' ? "VT" : "IT", *hysteresis = letter == 'S' ? "VH" : "IH";
        const double closed = s.take({"RON"}, 1.0), open = s.take({"ROFF"}, smooth_type ? 1e6 : 1e12);
        double from = 0.0, to = letter == 'S' ? 1.0 : 1e-3;  // PSpice's own: off below the first, on above the second
        if (smooth_type && !s.has(threshold)) {
            to = s.take({on.c_str()}, to);
            from = s.take({off.c_str()}, from);
        } else {
            const double middle = s.take({threshold}, 0.0), width = s.take({hysteresis}, 0.0);
            // Below zero, LTspice means a gradual change over twice this.
            from = middle - (width < 0.0 ? -width : 0.0);
            to = middle + (width < 0.0 ? -width : 0.0);
            if (width > 0.0) miss(m.name, std::string(hysteresis) + ": it opens at a lower value than it closes at. Here both happen at " + number(middle));
        }
        s.miss({"LSER", "VSER"}, 0.0, "in series when closed");
        s.miss({"ILIMIT"}, 0.0, "the largest current it lets through");
        s.ignore({"EPSILON", "TD"});
        s.finish();
        if (!(closed > 0.0 && open > 0.0)) throw Refused(m.name + ": RON and ROFF must be greater than zero");
        const std::string across = "V(" + words[1] + "," + words[2] + ")", control = letter == 'S' ? "V(" + words[3] + "," + words[4] + ")" : "I(" + words[3] + ")";
        std::string text;
        if (from == to) {
            text = across + "*if(" + control + ">" + exact_number(to) + "," + exact_number(1.0 / closed) + "," + exact_number(1.0 / open) + ")";
        } else {
            // As in PSpice, the logarithm of the resistance changes along an S-shaped curve. x goes from -0.5 to 0.5.
            const std::string x = "limit((" + control + "-(" + exact_number((to + from) / 2.0) + "))/(" + exact_number(to - from) + "),-0.5,0.5)";
            const double ratio = std::log(closed / open);
            text = across + "*exp(-(" + exact_number((std::log(closed) + std::log(open)) / 2.0) + "+(" + exact_number(1.5 * ratio) + ")*" + x + "-(" + exact_number(2.0 * ratio) + ")*" + x + "**3))";
        }
        const std::string ends = node(words[1]) + " " + node(words[2]);
        follow(own, ends, "I", formula(name, text));
    }

    // X1 nodes NAME, and what it chooses: PARAMS: A=1 B={2*C}, or without that word.
    void call(const Block::Line& line) {
        Words words = line.words;
        const std::string name = words[0], own = parts_.of(name);
        std::map<std::string, double> given;
        for (std::size_t i = 1; i < words.size(); ++i) {
            const bool word = upper(words[i]) == "PARAMS:";
            if (!word && !(i + 1 < words.size() && words[i + 1] == "=")) continue;
            const std::size_t first = word ? i + 1 : i;
            if (first < words.size())
                for (const Assignment& a : assignments(std::string_view(line.text).substr(line.starts[first])).all) given[upper(a.name)] = parse_number(a.value) ? *parse_number(a.value) : value(name, "{" + a.value + "}");
            words.resize(i);
            break;
        }
        if (words.size() < 3) throw Refused(name + ": Komvos cannot read this line");
        for (std::size_t scope = block_;; scope = file_.blocks[scope].outer) {
            const auto it = file_.blocks[scope].blocks.find(upper(words.back()));
            if (it != file_.blocks[scope].blocks.end()) {
                if (given.contains("M") && !file_.blocks[it->second].settings.contains("M")) throw Refused(name + " stands for several side by side (M), which Komvos cannot do");
                auto [known, added] = circuits_.try_emplace({it->second, given});
                if (added) {
                    known->second = models_.fresh(words.back());
                    tail_ += circuit(known->second, it->second, given, nullptr);
                }
                std::string text = own;
                for (std::size_t i = 1; i + 1 < words.size(); ++i) text += " " + node(words[i]);
                return add(text + " " + known->second);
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
    Needs& needs_;
    const Scope& scope_;
    std::map<std::string, double> chosen_;  // settings, by whoever imports it
    std::set<std::string> metered_;                             // in capitals
    std::map<std::string, std::string> meters_;                 // the sources that measure them
    std::set<std::string> used_;                                // nodes that a part is connected to, in capitals
    std::vector<std::pair<std::string, std::string>> looked_;   // parts, and nodes in their formulas
    std::size_t block_ = 0;           // the circuit being written
    std::vector<std::size_t> open_;   // and those around it
    bool several_ = false;            // whether to say which model something is about
    Names nodes_, parts_, models_;    // of this circuit
    std::map<std::string, std::string> texts_;      // models already written
    std::map<std::pair<std::size_t, std::map<std::string, double>>, std::string> circuits_;  // and circuits, with what was chosen for them
    std::string body_, tail_, netlist_;
    Words missing_;
    std::set<std::string> temperature_, noise_, idle_;
};

}  // namespace

namespace {

ImportedModel read_one(const File& file, std::size_t block, const std::string& original, const std::string& name, const std::vector<std::pair<std::string, std::string>>& chosen) {
    ImportedModel model;
    model.original = original;
    model.name = name;
    model.circuit = block != 0;
    model.notice = file.notice;
    Needs needs;
    const Scope scope{file, 0, nullptr, {}};
    Writer(file, needs, scope).write(model, block, original, chosen);
    return model;
}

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
        out.models.push_back(read_one(file, block, name, names.fresh(name), {}));
    }
    if (out.models.empty()) out.note = "There are no models in this text. A model begins with .model or .subckt.";
    return out;
}

ImportedModel read_model(std::string_view text, const std::string& original, const std::vector<std::pair<std::string, std::string>>& settings) {
    if (text.size() <= most_text) {
        const File file = read_file(text);
        for (const auto& [block, name] : file.order)
            if (block != 0 && upper(name) == upper(original)) return read_one(file, block, name, Names().fresh(name), settings);
    }
    ImportedModel none;
    none.original = original;
    none.problem = "there is no circuit called " + original;
    return none;
}

}  // namespace komvos
