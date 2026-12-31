#pragma once
// Reads manufacturers' model files, which are written for SPICE and PSpice.
//
// Our own netlists are strict: whatever the solver would not honour is refused. Such a file may ask for things that we
// do not have. So this reads it, says what is missing, and writes each part anew as a subcircuit in our own format.
//
// It understands .model lines for diodes, bipolar transistors and level 1 MOSFETs, and .subckt circuits made of those, of
// R, C, L, K, steady V and I, of the controlled sources E, F, G and H, of sources that follow a formula (B, and E and G
// with VALUE, TABLE or POLY) and of switches controlled by the circuit (S and W). Settings (.param, PARAMS:, {...}) and
// functions (.func) become numbers. Anything else in a circuit is refused, with the reason.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace komvos {

enum class ImportedKind { Diode, Npn, Pnp, Nmos, Pmos, OpAmp, Circuit };

struct ImportedModel {
    std::string name;  // letters, digits and _ only, and different from all others in the file
    std::string original;
    // For a .subckt a guess, from the number of its pins and what is inside. Its author chose the order of the pins.
    ImportedKind kind = ImportedKind::Circuit;
    bool circuit = false;           // whether it is a .subckt
    std::vector<std::string> pins;  // a k, c b e or d g s for a .model line
    std::string netlist;            // ".subckt name pins ... .ends", to add to a circuit that has "X1 nodes name"
    std::string problem;            // why it cannot be used; empty if it can
    std::vector<std::string> missing;  // settings that would change the results, and that we do not have
    std::vector<std::string> unused;   // settings that change nothing here
    // What a circuit lets you choose (PARAMS), with the value that it has here.
    std::vector<std::pair<std::string, double>> settings;
    // If there are any: the part of the file that it needs, for read_model() with other values.
    std::string source;
    std::string notice;  // what the file says about copyright, shortened
};

struct ImportedModels {
    std::vector<ImportedModel> models;
    std::string note;  // set if there are none: why
};

ImportedModels read_models(std::string_view text);

// One of them again, by the name it has in the file, with some settings changed. Values are as in the file: 4.7k or {2*pi}.
ImportedModel read_model(std::string_view text, const std::string& original, const std::vector<std::pair<std::string, std::string>>& settings);

}  // namespace komvos
