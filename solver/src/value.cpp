#include "komvos/value.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

namespace komvos {
namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Length of the plain decimal number at the start of text, or 0 if none.
// Checked by hand because strtod also accepts "nan", "inf" and hexadecimal.
std::size_t number_length(std::string_view text) {
    std::size_t i = 0;
    const auto digits = [&] {
        const std::size_t start = i;
        while (i < text.size() && is_digit(text[i])) ++i;
        return i - start;
    };
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
    std::size_t count = digits();
    if (i < text.size() && text[i] == '.') {
        ++i;
        count += digits();
    }
    if (count == 0) return 0;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        const std::size_t before_exponent = i++;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
        if (digits() == 0) return before_exponent;
    }
    return i;
}

bool is_unit(std::string_view s) {
    static constexpr std::array<std::string_view, 7> units{"", "ohm", "ohms", "v", "volt", "volts", "a"};
    return std::find(units.begin(), units.end(), s) != units.end();
}

}  // namespace

std::optional<double> parse_value(std::string_view text) {
    const std::size_t length = number_length(text);
    if (length == 0) return std::nullopt;
    const double number = std::strtod(std::string(text.substr(0, length)).c_str(), nullptr);

    std::string suffix(text.substr(length));
    for (char& c : suffix)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');

    // "meg" comes before "m" so that it is not read as milli.
    static constexpr std::array<std::pair<std::string_view, double>, 9> scales{{
        {"meg", 1e6}, {"t", 1e12}, {"g", 1e9}, {"k", 1e3}, {"m", 1e-3},
        {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}}};
    double scale = 1.0;
    std::string_view unit = suffix;
    for (const auto& [prefix, factor] : scales) {
        if (unit.starts_with(prefix)) {
            scale = factor;
            unit.remove_prefix(prefix.size());
            break;
        }
    }
    if (!is_unit(unit) || suffix == "a") return std::nullopt;  // "10A" is ambiguous

    const double value = number * scale;
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}

}  // namespace komvos
