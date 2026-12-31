#pragma once
// Formulas of voltages and currents, as in "V(a)*V(b)/5" or "if(V(in)>2, 5, 0)".
//
//   + - * / and ^ or ** (a power), brackets
//   < <= > >= == !=, which give 1 or 0, and & | ! (also && and ||), for which anything but 0 is true
//   condition ? this : that, the same as if(condition, this, that)
//   V(node), V(node,node) and I(source), the current through a voltage source
//   abs sqrt exp ln log (natural, as in SPICE) log10 sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh
//   min max limit(x,low,high) table(x,x1,y1,x2,y2,...) pow(x,y) pwr(x,y)=|x|^y pwrs(x,y)=the same with the sign of x
//   sgn stp(x) or u(x) (1 above 0) uramp(x)=max(x,0) buf inv int floor ceil round hypot
//   pi, temp (27) and numbers such as 4.7k
//
// Two comparisons in a row, as in 1 < x < 2, are refused: they do not mean what they seem to.
// A negative number has a power only if the exponent is a whole number.
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace komvos {

struct FormulaError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Formula {
public:
    // Something that the formula looks at: V(plus,minus), where minus may be empty, or I(plus).
    struct Input {
        bool current = false;
        std::string plus, minus;  // as written
    };
    const std::vector<Input>& inputs() const { return inputs_; }
    // The number that it is, if it looks at nothing.
    std::optional<double> constant() const;

    struct Result {
        double value = 0.0;
        // False where the formula has no value, as for the root of a negative number. The value and slopes are then
        // those of something that leads back to where it has one.
        bool defined = true;
        // The size of the numbers behind it, each of which was rounded: a millionth less a millionth is only known to
        // some 1e-22.
        double size = 0.0;
    };
    // values: one per input. slopes: if given, becomes how much the result changes with each input.
    Result evaluate(const std::vector<double>& values, std::vector<double>* slopes = nullptr) const;

    // Writes it out, with other names for what it looks at.
    std::string text(const std::function<std::string(const Input&)>& name) const;

    // Whether both always give the same. The names of the inputs may differ.
    bool same(const Formula& other) const { return steps_ == other.steps_; }

private:
    friend class FormulaReader;
    enum class Op : unsigned char {
        Number, Input,
        Add, Subtract, Multiply, Divide, Power, Negate,
        Less, LessEqual, Greater, GreaterEqual, Equal, NotEqual, And, Or, Not,
        If, Limit, Min, Max, Table,
        Pwr, Pwrs, Atan2, Hypot,
        Abs, Sqrt, Exp, Ln, Log10, Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh, Asinh, Acosh, Atanh,
        Sign, Step, Ramp, Buffer, Invert, Whole, Floor, Ceiling, Round
    };
    using Points = std::vector<std::pair<double, double>>;
    // Reverse Polish notation: each step takes its operands from the top of a stack and leaves its result there.
    struct Step {
        Op op = Op::Number;
        double number = 0.0;
        std::size_t input = 0;
        std::shared_ptr<const Points> points{};
        bool operator==(const Step& o) const { return op == o.op && number == o.number && input == o.input && (points == o.points || (points && o.points && *points == *o.points)); }
    };
    struct Function {
        const char* name;
        Op op;
        std::size_t operands;
    };
    static const std::vector<Function>& functions();
    static std::size_t operands(Op op);
    static Result run(const std::vector<Step>& steps, const std::vector<double>& values, std::vector<double>* slopes);

    std::vector<Step> steps_;
    std::vector<Input> inputs_;
};

// What names in a formula stand for, beyond those above. These go first.
struct FormulaNames {
    std::function<std::optional<double>(const std::string&)> number;
    struct Function {
        std::vector<std::string> arguments;
        std::string body;
    };
    std::function<const Function*(const std::string&)> function;
    // In some programs ^ is a power, and in others an exclusive or. If this is set, it is the second between two
    // conditions, and refused where nothing tells which one is meant.
    bool caret_unclear = false;
    bool any_current = false;  // I(R1) too, for whoever puts a source there afterwards
};

// Throws FormulaError, with a sentence that says what is wrong.
Formula parse_formula(std::string_view text, const FormulaNames& names = {});

// A number as short as possible that reads back as the same one.
std::string exact_number(double value);

}  // namespace komvos
