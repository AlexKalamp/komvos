#pragma once
#include <optional>
#include <string_view>

namespace komvos {

// Reads a number in SPICE engineering notation, ignoring upper/lower case:
//   t=1e12 g=1e9 meg=1e6 k=1e3 m=1e-3 u=1e-6 n=1e-9 p=1e-12 f=1e-15
// "m" and "M" both mean milli. A unit may follow, as in "4.7kohm" or "10mV".
//
// Stricter than SPICE, which silently ignores trailing text: "4k7" and "10x"
// are rejected, and so is "10A", which ngspice reads as 10 atto. Returns
// nullopt for anything that is not a finite number.
std::optional<double> parse_value(std::string_view text);

}  // namespace komvos
