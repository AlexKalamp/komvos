#include "komvos/dc.hpp"
namespace komvos {
const char* to_string(Status) { return ""; }
DcResult solve_dc(const Circuit&, const DcSettings&) { return {}; }
DcResult solve_dc(std::string_view, const DcSettings&) { return {}; }
}
