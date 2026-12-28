#pragma once
// Problems found while reading, checking or solving a circuit.

#include <string>
#include <vector>

namespace komvos {

enum class Severity { Warning, Error };

enum class Code {
    // Reading the netlist
    Syntax,
    InvalidValue,
    DuplicateName,
    Unsupported,
    UnknownModel,
    UnknownPart,
    EmptyCircuit,
    // Checking the circuit
    NoGround,
    FloatingNode,
    VoltageSourceLoop,
    TooLarge,
    InvalidTime,
    InvalidFrequency,
    NoAcSource,
    // Solving
    NoConvergence,
    SingularMatrix,
    Inaccurate,
    Sensitive,
    StepTooSmall,
    TooManySteps,
    Unrealistic,
    SeveralStates,
    NotSettled,         // a wave whose last two periods differ
    NoSteadyState,
};

const char* to_string(Code code);

struct Diagnostic {
    Severity severity = Severity::Error;
    Code code = Code::Syntax;
    std::string message;
    int line = 0;  // 1-based netlist line, or 0 when no single line applies
    std::vector<std::string> parts;  // names of the parts involved
    std::vector<std::string> nodes;  // names of the nodes involved
};

}  // namespace komvos
