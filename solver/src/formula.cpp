#include "komvos/formula.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

#include "komvos/value.hpp"

namespace komvos {
namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c == '#'; }

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

std::string_view trim(std::string_view s) {
    const std::size_t first = s.find_first_not_of(" \t\r\n");
    return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(" \t\r\n") + 1 - first);
}

double sign_of(double x) { return x > 0.0 ? 1.0 : x < 0.0 ? -1.0 : 0.0; }

// What a function of one operand gives.
struct Bent {
    double value, slope;
    bool defined = true;
};
// A slope that is infinite at one point, such as that of a root at zero, is taken this close to it instead.
constexpr double close = 1e-24;
// Beyond this an exponential soon no longer fits in a number. It goes on as a straight line, so that 1/(1+exp(x)) is still zero.
constexpr double most_exponent = 700.0;

Bent exponential(double x) {
    const double largest = std::exp(most_exponent);
    return x > most_exponent ? Bent{largest * (1.0 + x - most_exponent), largest} : Bent{std::exp(x), std::exp(x)};
}
Bent logarithm(double x) { return x > 0.0 ? Bent{std::log(x), 1.0 / std::max(x, 1e-300)} : Bent{std::log(1e-30), 1.0, false}; }

// x to the power of y, with both slopes.
struct Powered {
    double value, by_x, by_y;
    bool defined = true;
};
Powered power(double x, double y) {
    const bool whole = y == std::floor(y);
    if (x < 0.0 && !whole) return {0.0, 0.0, 0.0, false};
    if (x == 0.0 && y < 0.0) return {0.0, 0.0, 0.0, false};
    const double value = std::pow(x, y);
    const double by_x = y == 0.0 ? 0.0 : x == 0.0 && y < 1.0 ? y * std::pow(close, y - 1.0) : y * std::pow(x, y - 1.0);
    return {value, by_x, x > 0.0 ? value * std::log(x) : 0.0};
}

}  // namespace

std::string exact_number(double value) {
    char text[40];
    for (int digits : {6, 12, 15, 16, 17}) {
        std::snprintf(text, sizeof text, "%.*g", digits, value);
        if (std::strtod(text, nullptr) == value) break;
    }
    return text;
}

const std::vector<Formula::Function>& Formula::functions() {
    // The first name of each is the one written out.
    static const std::vector<Function> all{
        {"if", Op::If, 3}, {"limit", Op::Limit, 3}, {"min", Op::Min, 2}, {"max", Op::Max, 2}, {"pow", Op::Power, 2}, {"pwr", Op::Pwr, 2}, {"pwrs", Op::Pwrs, 2},
        {"atan2", Op::Atan2, 2}, {"hypot", Op::Hypot, 2}, {"abs", Op::Abs, 1}, {"sqrt", Op::Sqrt, 1}, {"exp", Op::Exp, 1}, {"ln", Op::Ln, 1}, {"log", Op::Ln, 1}, {"log10", Op::Log10, 1},
        {"sin", Op::Sin, 1}, {"cos", Op::Cos, 1}, {"tan", Op::Tan, 1}, {"asin", Op::Asin, 1}, {"acos", Op::Acos, 1}, {"atan", Op::Atan, 1},
        {"arcsin", Op::Asin, 1}, {"arccos", Op::Acos, 1}, {"arctan", Op::Atan, 1},
        {"sinh", Op::Sinh, 1}, {"cosh", Op::Cosh, 1}, {"tanh", Op::Tanh, 1}, {"asinh", Op::Asinh, 1}, {"acosh", Op::Acosh, 1}, {"atanh", Op::Atanh, 1},
        {"sgn", Op::Sign, 1}, {"stp", Op::Step, 1}, {"u", Op::Step, 1}, {"uramp", Op::Ramp, 1}, {"buf", Op::Buffer, 1}, {"inv", Op::Invert, 1},
        {"int", Op::Whole, 1}, {"floor", Op::Floor, 1}, {"ceil", Op::Ceiling, 1}, {"round", Op::Round, 1}, {"nint", Op::Round, 1}};
    return all;
}

std::size_t Formula::operands(Op op) {
    switch (op) {
        case Op::Number: case Op::Input: return 0;
        case Op::Negate: case Op::Not: case Op::Table: return 1;
        case Op::Add: case Op::Subtract: case Op::Multiply: case Op::Divide: case Op::Power:
        case Op::Less: case Op::LessEqual: case Op::Greater: case Op::GreaterEqual: case Op::Equal: case Op::NotEqual: case Op::And: case Op::Or: return 2;
        default: break;
    }
    for (const Function& f : functions())
        if (f.op == op) return f.operands;
    return 0;
}

std::optional<double> Formula::constant() const {
    if (!inputs_.empty()) return std::nullopt;
    return run(steps_, {}, nullptr).value;
}

Formula::Result Formula::evaluate(const std::vector<double>& values, std::vector<double>* slopes) const { return run(steps_, values, slopes); }

Formula::Result Formula::run(const std::vector<Step>& steps, const std::vector<double>& values, std::vector<double>* slopes) {
    const std::size_t n = slopes ? values.size() : 0;
    std::vector<Result> stack;
    std::vector<double> rows;  // the slopes of each, one row after another
    for (const Step& s : steps) {
        const std::size_t count = operands(s.op), first = stack.size() - count;
        // Replaces the operands by a result with these slopes for each of them.
        const auto give = [&](double value, bool defined, std::initializer_list<double> by) {
            double size = std::abs(value);
            for (std::size_t k = first; double b : by) {
                if (b != 0.0) size += std::abs(b) * stack[k].size;
                ++k;
            }
            for (std::size_t j = 0; j < n; ++j) {
                double slope = 0.0;
                std::size_t k = first;
                for (double b : by) {
                    // Zero times something that ran off to infinity is still nothing.
                    if (b != 0.0 && rows[k * n + j] != 0.0) slope += b * rows[k * n + j];
                    ++k;
                }
                rows[first * n + j] = slope;
            }
            stack.resize(first);
            rows.resize(first * n + n);
            stack.push_back({value, defined, size});
        };
        if (count == 0) {
            const double value = s.op == Op::Number ? s.number : values[s.input];
            stack.push_back({value, true, std::abs(value)});
            rows.resize(rows.size() + n, 0.0);
            if (s.op == Op::Input && n > 0) rows[first * n + s.input] = 1.0;
            continue;
        }
        const double x = stack[first].value, y = count > 1 ? stack[first + 1].value : 0.0, z = count > 2 ? stack[first + 2].value : 0.0;
        bool all = true;
        for (std::size_t k = first; k < stack.size(); ++k) all = all && stack[k].defined;
        const auto one = [&](Bent b) { give(b.value, all && b.defined, {b.slope}); };
        const auto truth = [&](bool b) { give(b ? 1.0 : 0.0, all, {0.0, 0.0}); };
        switch (s.op) {
            case Op::Number: case Op::Input: break;
            case Op::Add: give(x + y, all, {1.0, 1.0}); break;
            case Op::Subtract: give(x - y, all, {1.0, -1.0}); break;
            case Op::Multiply: give(x * y, all, {y, x}); break;
            case Op::Divide: {
                if (y == 0.0 || !std::isfinite(1.0 / y)) {
                    const double by = std::copysign(1e12, y);
                    give(x * by, false, {by, 0.0});
                } else {
                    give(x / y, all, {1.0 / y, -(x / y) / y});
                }
                break;
            }
            case Op::Power: {
                const Powered p = power(x, y);
                give(p.value, all && p.defined, {p.by_x, p.by_y});
                break;
            }
            case Op::Pwr: {
                const Powered p = power(std::abs(x), y);
                give(p.value, all && p.defined, {x < 0.0 ? -p.by_x : p.by_x, p.by_y});
                break;
            }
            case Op::Pwrs: {
                const Powered p = power(std::abs(x), y);
                const double sign = sign_of(x);
                give(sign * p.value, all && p.defined, {p.by_x, sign * p.by_y});
                break;
            }
            case Op::Less: truth(x < y); break;
            case Op::LessEqual: truth(x <= y); break;
            case Op::Greater: truth(x > y); break;
            case Op::GreaterEqual: truth(x >= y); break;
            case Op::Equal: truth(x == y); break;
            case Op::NotEqual: truth(x != y); break;
            case Op::And: truth(x != 0.0 && y != 0.0); break;
            case Op::Or: truth(x != 0.0 || y != 0.0); break;
            case Op::Not: one({x == 0.0 ? 1.0 : 0.0, 0.0}); break;
            case Op::Negate: one({-x, -1.0}); break;
            case Op::If:
                // The branch that is not taken need not have a value.
                give(x != 0.0 ? y : z, stack[first].defined && stack[first + (x != 0.0 ? 1 : 2)].defined, {0.0, x != 0.0 ? 1.0 : 0.0, x != 0.0 ? 0.0 : 1.0});
                break;
            case Op::Limit: {
                const bool turned = y > z;
                const double low = turned ? z : y, high = turned ? y : z;
                const bool below = x < low, above = x > high;
                give(below ? low : above ? high : x, all, {below || above ? 0.0 : 1.0, (turned ? above : below) ? 1.0 : 0.0, (turned ? below : above) ? 1.0 : 0.0});
                break;
            }
            case Op::Min: give(std::min(x, y), all, {x <= y ? 1.0 : 0.0, x <= y ? 0.0 : 1.0}); break;
            case Op::Max: give(std::max(x, y), all, {x >= y ? 1.0 : 0.0, x >= y ? 0.0 : 1.0}); break;
            case Op::Table: {
                const Points& p = *s.points;
                if (x <= p.front().first || p.size() == 1) one({p.front().second, 0.0});
                else if (x >= p.back().first) one({p.back().second, 0.0});
                else {
                    const auto right = std::upper_bound(p.begin(), p.end(), x, [](double v, const auto& q) { return v < q.first; }), left = right - 1;
                    const double slope = (right->second - left->second) / (right->first - left->first);
                    one({left->second + slope * (x - left->first), slope});
                }
                break;
            }
            case Op::Atan2: {
                const double r = x * x + y * y;
                give(std::atan2(x, y), all && r > 0.0, {r > 0.0 ? y / r : 0.0, r > 0.0 ? -x / r : 0.0});
                break;
            }
            case Op::Hypot: {
                const double r = std::hypot(x, y);
                give(r, all, {r > 0.0 ? x / r : 0.0, r > 0.0 ? y / r : 0.0});
                break;
            }
            case Op::Abs: one({std::abs(x), x < 0.0 ? -1.0 : 1.0}); break;
            case Op::Sqrt: one(x >= 0.0 ? Bent{std::sqrt(x), 0.5 / std::sqrt(std::max(x, close))} : Bent{0.0, 0.0, false}); break;
            case Op::Exp: one(exponential(x)); break;
            case Op::Ln: one(logarithm(x)); break;
            case Op::Log10: {
                const Bent b = logarithm(x);
                one({b.value / std::numbers::ln10, b.slope / std::numbers::ln10, b.defined});
                if (b.defined) stack.back().value = std::log10(x);
                break;
            }
            case Op::Sin: one({std::sin(x), std::cos(x)}); break;
            case Op::Cos: one({std::cos(x), -std::sin(x)}); break;
            case Op::Tan: one({std::tan(x), 1.0 + std::tan(x) * std::tan(x)}); break;
            case Op::Asin: case Op::Acos: {
                const double c = std::clamp(x, -1.0, 1.0), slope = 1.0 / std::sqrt(std::max(1.0 - c * c, close));
                one(s.op == Op::Asin ? Bent{std::asin(c), slope, c == x} : Bent{std::acos(c), -slope, c == x});
                break;
            }
            case Op::Atan: one({std::atan(x), 1.0 / (1.0 + x * x)}); break;
            case Op::Sinh: case Op::Cosh: {
                const double c = std::clamp(x, -most_exponent, most_exponent), sinh = std::sinh(c), cosh = std::cosh(c), inside = c == x ? 1.0 : 0.0;
                one(s.op == Op::Sinh ? Bent{sinh, inside * cosh} : Bent{cosh, inside * sinh});
                break;
            }
            case Op::Tanh: {
                const double c = std::cosh(std::clamp(x, -350.0, 350.0));
                one({std::tanh(x), 1.0 / c / c});
                break;
            }
            case Op::Asinh: one({std::asinh(x), 1.0 / std::hypot(1.0, x)}); break;
            case Op::Acosh: one(x >= 1.0 ? Bent{std::acosh(x), 1.0 / std::sqrt(std::max(x * x - 1.0, close))} : Bent{0.0, 0.0, false}); break;
            case Op::Atanh: {
                const double c = std::clamp(x, -1.0 + 1e-15, 1.0 - 1e-15);
                one({std::atanh(c), 1.0 / ((1.0 - c) * (1.0 + c)), std::abs(x) < 1.0});
                break;
            }
            case Op::Sign: one({sign_of(x), 0.0}); break;
            case Op::Step: one({x > 0.0 ? 1.0 : 0.0, 0.0}); break;
            case Op::Ramp: one({std::max(x, 0.0), x > 0.0 ? 1.0 : 0.0}); break;
            case Op::Buffer: one({x > 0.5 ? 1.0 : 0.0, 0.0}); break;
            case Op::Invert: one({x > 0.5 ? 0.0 : 1.0, 0.0}); break;
            case Op::Whole: one({std::trunc(x), 0.0}); break;
            case Op::Floor: one({std::floor(x), 0.0}); break;
            case Op::Ceiling: one({std::ceil(x), 0.0}); break;
            case Op::Round: one({std::round(x), 0.0}); break;
        }
    }
    Result out = stack.back();
    if (!std::isfinite(out.value)) out = {0.0, false, 0.0};
    if (slopes) {
        slopes->assign(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(n));
        for (double& v : *slopes)
            if (!std::isfinite(v)) {
                v = 0.0;
                out.defined = false;
            }
    }
    return out;
}

std::string Formula::text(const std::function<std::string(const Input&)>& name) const {
    // Each with how strongly it holds together: 9 for something that never needs brackets.
    struct Piece {
        std::string text;
        int strength;
    };
    std::vector<Piece> stack;
    const auto bracket = [](const Piece& p, int least) { return p.strength >= least ? p.text : "(" + p.text + ")"; };
    for (const Step& s : steps_) {
        const std::size_t count = operands(s.op), first = stack.size() - count;
        Piece out{"", 9};
        // Two comparisons in a row need brackets too.
        const auto between = [&](const char* sign, int strength, bool left_first = true) {
            out = {bracket(stack[first], left_first && strength != 3 ? strength : strength + 1) + sign + bracket(stack[first + 1], strength + 1), strength};
        };
        switch (s.op) {
            case Op::Number: out = {exact_number(s.number), std::signbit(s.number) ? 0 : 9}; break;
            case Op::Input: out.text = name(inputs_[s.input]); break;
            case Op::Or: between("|", 1); break;
            case Op::And: between("&", 2); break;
            case Op::Less: between("<", 3); break;
            case Op::LessEqual: between("<=", 3); break;
            case Op::Greater: between(">", 3); break;
            case Op::GreaterEqual: between(">=", 3); break;
            case Op::Equal: between("==", 3); break;
            case Op::NotEqual: between("!=", 3); break;
            case Op::Add: between("+", 4); break;
            case Op::Subtract: between("-", 4); break;
            case Op::Multiply: between("*", 5); break;
            case Op::Divide: between("/", 5); break;
            case Op::Negate: out = {"-" + bracket(stack[first], 7), 6}; break;
            case Op::Not: out = {"!" + bracket(stack[first], 7), 6}; break;
            case Op::Power: between("^", 7, false); break;
            case Op::Table:
                out.text = "table(" + stack[first].text;
                for (const auto& [x, y] : *s.points) out.text += "," + exact_number(x) + "," + exact_number(y);
                out.text += ")";
                break;
            default:
                for (const Function& f : functions())
                    if (f.op == s.op) {
                        out.text = f.name;
                        break;
                    }
                for (std::size_t k = first; k < stack.size(); ++k) out.text += (k == first ? "(" : ",") + stack[k].text;
                out.text += ")";
        }
        stack.resize(first);
        stack.push_back(std::move(out));
    }
    return stack.back().text;
}

// Reads by descending from the weakest sign to the strongest.
class FormulaReader {
public:
    FormulaReader(std::string_view text, const FormulaNames& names) : text_(text), names_(names) {}

    Formula read() {
        if (trim(text_).empty()) throw FormulaError("the formula is empty");
        if (text_.size() > 20'000) throw FormulaError("the formula is too long");
        out_.steps_ = whole();
        if (out_.inputs_.empty() && !Formula::run(out_.steps_, {}, nullptr).defined) throw FormulaError("the formula has no value: it divides by zero, or takes a root or logarithm of a negative number");
        // Constants may have made some inputs superfluous.
        std::vector<std::size_t> place(out_.inputs_.size(), 0);
        std::vector<Formula::Input> used;
        for (std::size_t i = 0; i < place.size(); ++i)
            if (std::any_of(out_.steps_.begin(), out_.steps_.end(), [&](const Step& s) { return s.op == Op::Input && s.input == i; })) {
                place[i] = used.size();
                used.push_back(out_.inputs_[i]);
            }
        for (Step& s : out_.steps_)
            if (s.op == Op::Input) s.input = place[s.input];
        out_.inputs_ = std::move(used);
        return std::move(out_);
    }

private:
    using Op = Formula::Op;
    using Step = Formula::Step;
    using Steps = std::vector<Step>;

    // Brackets, functions and signs inside each other, of which a browser's small stack holds few.
    struct Deeper {
        explicit Deeper(FormulaReader& r) : reader(r) {
            if (++reader.depth_ > 80) throw FormulaError("the formula has too many brackets, signs or functions inside each other");
        }
        ~Deeper() { --reader.depth_; }
        Deeper(const Deeper&) = delete;
        Deeper& operator=(const Deeper&) = delete;
        FormulaReader& reader;
    };

    Steps whole() {
        Steps out = choice();
        if (peek() != '\0') throw FormulaError("'" + std::string(text_.substr(at_, 12)) + "' is in an unexpected place");
        return out;
    }

    char peek() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) ++at_;
        return at_ < text_.size() ? text_[at_] : '\0';
    }
    bool take(std::string_view sign) {
        peek();
        if (!text_.substr(at_).starts_with(sign)) return false;
        at_ += sign.size();
        return true;
    }
    void expect(char c) {
        if (peek() == c) ++at_;
        else if (at_ >= text_.size()) throw FormulaError("the formula ends where a '" + std::string(1, c) + "' is missing");
        else throw FormulaError("'" + std::string(text_.substr(at_, 12)) + "' stands where a '" + std::string(1, c) + "' is missing");
    }

    static bool is_number(const Steps& s) { return s.size() == 1 && s[0].op == Op::Number; }
    static bool is_condition(const Steps& s) { return s.back().op >= Op::Less && s.back().op <= Op::Not; }
    static Step number(double v) {
        Step s;
        s.number = v;
        return s;
    }
    // Adds what follows to the first operand, and works it out if it is all numbers.
    void apply(Steps& first, Op op, std::initializer_list<const Steps*> others = {}, std::shared_ptr<const Formula::Points> points = {}) {
        if (op == Op::If && is_number(first)) {
            Steps chosen = **(others.begin() + (first[0].number != 0.0 ? 0 : 1));
            first = std::move(chosen);
            return;
        }
        bool known = is_number(first);
        for (const Steps* s : others) {
            known = known && is_number(*s);
            first.insert(first.end(), s->begin(), s->end());
        }
        Step step;
        step.op = op;
        step.points = std::move(points);
        first.push_back(std::move(step));
        if (first.size() > 5'000) throw FormulaError("the formula is too long");
        if (!known) return;
        if (const auto r = Formula::run(first, {}, nullptr); r.defined) first = {number(r.value)};
    }

    Steps choice() {
        const Deeper deeper(*this);
        Steps out = either();
        if (!take("?")) return out;
        const Steps yes = choice();
        expect(':');
        const Steps no = choice();
        apply(out, Op::If, {&yes, &no});
        return out;
    }
    Steps either() {
        Steps out = both();
        while (take("||") || take("|")) {
            const Steps next = both();
            apply(out, Op::Or, {&next});
        }
        return out;
    }
    Steps both() {
        Steps out = comparison();
        while (take("&&") || take("&")) {
            const Steps next = comparison();
            apply(out, Op::And, {&next});
        }
        return out;
    }
    Steps comparison() {
        Steps out = sum();
        for (;;) {
            const auto op = take("<=") ? Op::LessEqual : take(">=") ? Op::GreaterEqual : take("==") ? Op::Equal : take("!=") ? Op::NotEqual : take("<") ? Op::Less : take(">") ? Op::Greater : Op::Number;
            if (op == Op::Number) return out;
            const Steps next = sum();
            apply(out, op, {&next});
            const char c = peek();
            if (c == '<' || c == '>' || c == '=' || text_.substr(at_).starts_with("!=")) throw FormulaError("two comparisons in a row: use brackets, and & between them");
        }
    }
    Steps sum() {
        Steps out = product();
        for (;;) {
            const auto op = take("+") ? Op::Add : take("-") ? Op::Subtract : Op::Number;
            if (op == Op::Number) return out;
            const Steps next = product();
            apply(out, op, {&next});
        }
    }
    Steps product() {
        Steps out = signed_one();
        for (;;) {
            const auto op = take("*") ? Op::Multiply : take("/") ? Op::Divide : Op::Number;
            if (op == Op::Number) return out;
            const Steps next = signed_one();
            apply(out, op, {&next});
        }
    }
    // Weaker than a power: -2^2 is -4.
    Steps signed_one() {
        const Deeper deeper(*this);
        const char c = peek();
        if (c == '-' || c == '!' || c == '~' || c == '+') {
            ++at_;
            Steps out = signed_one();
            if (c != '+') apply(out, c == '-' ? Op::Negate : Op::Not);
            return out;
        }
        Steps out = single();
        const bool stars = take("**");
        if (stars || take("^")) {
            const Steps exponent = signed_one();
            if (!stars && names_.caret_unclear) {
                if (is_condition(out) && is_condition(exponent)) {
                    apply(out, Op::NotEqual, {&exponent});
                    return out;
                }
                if (!is_number(exponent)) throw FormulaError("^ may be a power or an exclusive or here, which programs read differently");
            }
            apply(out, Op::Power, {&exponent});
        }
        return out;
    }

    Steps single() {
        if (++*work_ > 50'000) throw FormulaError("the formula is too long");
        const char c = peek();
        if (c == '\0') throw FormulaError("the formula ends too early");
        if (c == '(' || c == '{') {
            ++at_;
            Steps out = choice();
            expect(c == '(' ? ')' : '}');
            return out;
        }
        if (is_digit(c) || c == '.') return {read_number()};
        if (!is_letter(c)) throw FormulaError("'" + std::string(text_.substr(at_, 12)) + "' is in an unexpected place");
        const std::size_t start = at_;
        while (at_ < text_.size() && (is_letter(text_[at_]) || is_digit(text_[at_]) || text_[at_] == '.')) ++at_;
        const std::string name(text_.substr(start, at_ - start)), loud = upper(name);
        if (peek() == '(') {
            ++at_;
            return called(name, loud);
        }
        if (arguments_)
            for (const auto& [argument, value] : *arguments_)
                if (argument == loud) return value;
        if (names_.number)
            if (const auto v = names_.number(loud)) return {number(*v)};
        if (loud == "PI") return {number(std::numbers::pi)};
        if (loud == "TEMP" || loud == "TEMPER") return {number(27.0)};
        if (loud == "TIME" || loud == "HERTZ" || loud == "FREQ") throw FormulaError("the formula depends on " + std::string(loud == "TIME" ? "time" : "frequency") + ", which Komvos cannot follow");
        throw FormulaError("'" + name + "' has no value");
    }

    Step read_number() {
        const std::size_t start = at_;
        while (at_ < text_.size() && (is_digit(text_[at_]) || text_[at_] == '.')) ++at_;
        if (at_ + 1 < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
            const std::size_t next = text_[at_ + 1] == '-' || text_[at_ + 1] == '+' ? at_ + 2 : at_ + 1;
            if (next < text_.size() && is_digit(text_[next]))
                for (at_ = next; at_ < text_.size() && is_digit(text_[at_]);) ++at_;
        }
        while (at_ < text_.size() && (is_letter(text_[at_]) || is_digit(text_[at_]))) ++at_;
        const std::string_view word = text_.substr(start, at_ - start);
        const auto value = parse_value(word);
        if (!value) throw FormulaError("'" + std::string(word) + "' is not a number that Komvos can read");
        return number(*value);
    }

    // After its opening bracket.
    Steps called(const std::string& name, const std::string& loud) {
        const FormulaNames::Function* own = names_.function ? names_.function(loud) : nullptr;
        if (!own && (loud == "V" || loud == "I")) return look(loud == "I");
        std::vector<Steps> given;
        if (peek() == ')') ++at_;
        else
            for (;;) {
                given.push_back(choice());
                if (take(",")) continue;
                expect(')');
                break;
            }
        const auto wants = [&](std::size_t n) {
            if (given.size() != n) throw FormulaError(name + "() needs " + std::to_string(n) + (n == 1 ? " value" : " values") + " in its brackets, not " + std::to_string(given.size()));
        };
        if (own) {
            wants(own->arguments.size());
            const Deeper deeper(*this);
            std::vector<std::pair<std::string, Steps>> bound;
            for (std::size_t i = 0; i < given.size(); ++i) bound.emplace_back(upper(own->arguments[i]), std::move(given[i]));
            FormulaReader inner(own->body, names_);
            inner.depth_ = depth_;
            inner.work_ = work_;
            inner.arguments_ = &bound;
            inner.target_ = target_;
            try {
                return inner.whole();
            } catch (const FormulaError& e) {
                const std::string what = e.what();
                throw FormulaError(what.starts_with("in ") ? what : "in " + name + "(): " + what);
            }
        }
        if (loud == "TABLE" || loud == "TBL") return table(given);
        for (const Formula::Function& f : Formula::functions()) {
            if (upper(f.name) != loud) continue;
            // SPICE programs differ on whether these may have more than two.
            if ((f.op == Op::Min || f.op == Op::Max) && given.size() > 2) {
                for (std::size_t i = 1; i < given.size(); ++i) apply(given[0], f.op, {&given[i]});
                return std::move(given[0]);
            }
            wants(f.operands);
            Steps out = std::move(given[0]);
            if (f.operands == 1) apply(out, f.op);
            else if (f.operands == 2) apply(out, f.op, {&given[1]});
            else apply(out, f.op, {&given[1], &given[2]});
            return out;
        }
        if (loud == "DDT" || loud == "SDT" || loud == "IDT" || loud == "IDTMOD" || loud == "DELAY" || loud == "ABSDELAY") throw FormulaError(name + "() depends on time, which Komvos cannot follow");
        throw FormulaError(name + "() is a function that Komvos does not have");
    }

    Steps table(std::vector<Steps>& given) {
        if (given.size() < 3 || given.size() % 2 == 0) throw FormulaError("table() needs a value and then pairs of numbers");
        auto points = std::make_shared<Formula::Points>();
        for (std::size_t i = 1; i < given.size(); i += 2) {
            if (!is_number(given[i]) || !is_number(given[i + 1])) throw FormulaError("the pairs of a table() must be numbers");
            points->emplace_back(given[i][0].number, given[i + 1][0].number);
            if (points->size() > 1 && !(points->back().first > (points->end() - 2)->first)) throw FormulaError("the first numbers of the pairs of a table() must rise");
        }
        Steps out = std::move(given[0]);
        apply(out, Op::Table, {}, std::move(points));
        return out;
    }

    // V(a), V(a,b) or I(V1). Names of nodes may have any sign but brackets and commas.
    Steps look(bool current) {
        const std::size_t end = text_.find(')', at_);
        if (end == text_.npos) throw FormulaError("the formula ends where a ')' is missing");
        const std::string_view inside = text_.substr(at_, end - at_);
        at_ = end + 1;
        const std::size_t comma = inside.find(',');
        Formula::Input input{current, std::string(trim(inside.substr(0, comma))), comma == inside.npos ? "" : std::string(trim(inside.substr(comma + 1)))};
        if (input.plus.empty() || (comma != inside.npos && input.minus.empty()) || (current && comma != inside.npos) || input.minus.find(',') != std::string::npos)
            throw FormulaError(current ? "expected the name of a voltage source, as in I(V1)" : "expected one node or two, as in V(a) or V(a,b)");
        if (current && !names_.any_current && upper(input.plus).front() != 'V') throw FormulaError("I(" + input.plus + "): only the current through a voltage source can be used");
        auto& inputs = target_->inputs_;
        const auto same = [&](const Formula::Input& i) { return i.current == current && upper(i.plus) == upper(input.plus) && upper(i.minus) == upper(input.minus); };
        auto it = std::find_if(inputs.begin(), inputs.end(), same);
        if (it == inputs.end()) {
            if (inputs.size() >= 100) throw FormulaError("the formula looks at more than 100 voltages and currents");
            it = inputs.insert(inputs.end(), std::move(input));
        }
        Step s;
        s.op = Op::Input;
        s.input = static_cast<std::size_t>(it - inputs.begin());
        return {s};
    }

    std::string_view text_;
    const FormulaNames& names_;
    std::size_t at_ = 0;
    int depth_ = 0;
    std::size_t own_work_ = 0;
    std::size_t* work_ = &own_work_;  // shared with the functions it uses
    const std::vector<std::pair<std::string, Steps>>* arguments_ = nullptr;  // of the function being read
    Formula out_;
    Formula* target_ = &out_;
};

Formula parse_formula(std::string_view text, const FormulaNames& names) { return FormulaReader(text, names).read(); }

}  // namespace komvos
