#!/usr/bin/env python3
"""Compares Komvos frequency responses with exact formulas and with saved ngspice results.

Usage: python3 validation/validate_ac.py [--komvos PATH] [--write]
--write saves the table to validation/results-ac.md. Exits with 1 on any miss.

Answers are complex numbers, so the error is the distance between two of them. It
covers amplitude and phase together: 0.1% is at most 0.0087 dB or 0.057 degrees.
"""

import argparse
import json
import sys
from pathlib import Path

from exact_ac import EXACT
from validate import EXACT_FLOOR, EXACT_RELATIVE, NGSPICE_FLOOR, NGSPICE_RELATIVE, solve
from ngspice_deck import fingerprint, has_current

HERE = Path(__file__).resolve().parent

# As in validate.py: they stay in the table as misses, and the run fails if one gets worse than "worst" or starts to pass.
KNOWN_MISSES = {
    "61-imported-switch-half-way": {
        "worst": 2.01,
        "reason": "ngspice takes the conductance of a half-open VSWITCH with the wrong sign, in AC only. Its answer is 1.46 V out "
                  "of a divider that is fed with 1 V. With the sign flipped the formula gives ngspice's V(out) to 1e-15, and the slope "
                  "between ngspice's own DC answers is 0.7597, as here. Komvos agrees with the exact formula above.",
    },
}


class Worst:
    def __init__(self, relative, floor):
        self.relative, self.floor = relative, floor
        self.passed, self.share, self.where, self.count = True, 0.0, "", 0

    def add(self, name, unit, f, ours, reference):
        error = abs(ours - reference)
        self.count += 1
        if not error <= max(self.relative * abs(reference), self.floor[unit]):
            self.passed = False
        # Values under the floor have no meaningful relative error.
        if abs(reference) > self.floor[unit] and error / abs(reference) > self.share:
            self.share, self.where = error / abs(reference), f"{name} at {f:.3g} Hz"

    def acceptable(self, known):
        """Passes, or is a known miss that still misses and is no worse."""
        return self.passed if known is None else not self.passed and self.share <= known["worst"]

    def cells(self, known=None):
        verdict = "pass" if self.passed else "**MISS** (known)" if self.acceptable(known) else "**FAIL**"
        return f"{self.count} | {self.share:.1e} | {self.where} | {verdict}"


def lower(d):
    return {k.lower(): v for k, v in d.items()}


def same_names(ours, theirs):
    if ours.keys() != theirs.keys():
        sys.exit(f"names differ: {sorted(ours.keys() ^ theirs.keys())}")


def against_formula(result, formula):
    worst = Worst(EXACT_RELATIVE, EXACT_FLOOR)
    for k, f in enumerate(result["frequencies"]):
        volts, amps = formula(f)
        for unit, letter, ours, exact in (("V", "V", result["voltages"], volts), ("A", "I", result["currents"], amps)):
            same_names(ours, exact)
            for name, value in exact.items():
                worst.add(f"{letter}({name})", unit, f, complex(*ours[name][k]), value)
    return worst


def against_ngspice(result, reference, text):
    worst = Worst(NGSPICE_RELATIVE, NGSPICE_FLOOR)
    frequencies = result["frequencies"]
    if len(frequencies) != len(reference["frequencies"]) or any(
            abs(a / b - 1) > 1e-9 for a, b in zip(frequencies, reference["frequencies"])):
        sys.exit("ngspice solved other frequencies")
    # ngspice saves the currents of sources of voltage, inductors and op-amps only.
    ours_i = {k.lower(): v for k, v in result["currents"].items() if has_current(k, text)}
    for unit, letter, ours, theirs in (("V", "V", lower(result["voltages"]), reference["voltages"]),
                                       ("A", "I", ours_i, reference["currents"])):
        same_names(ours, theirs)
        for name, values in theirs.items():
            for f, mine, value in zip(frequencies, ours[name], values):
                worst.add(f"{letter}({name})", unit, f, complex(*mine), complex(*value))
    return worst


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results-ac.md")
    options = options.parse_args()

    ok, exact_rows, ngspice_rows, versions = True, [], [], set()
    for path in sorted((HERE / "ac").glob("*.cir")):
        result = solve(options.komvos, path)
        if result["status"] == "failed":
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | **FAIL** |")
            continue
        row = f"| {path.stem} | {result['status']} | {len(result['frequencies'])} |"
        if path.stem in EXACT:
            worst = against_formula(result, EXACT[path.stem])
            exact_rows.append(f"{row} {worst.cells()} |")
            ok &= worst.passed
        else:
            exact_rows.append(f"{row} | | | no formula |")
        reference = json.loads((HERE / "ac" / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != fingerprint(path.read_text()):
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_ac_reference.py")
        versions.add(reference["ngspice_version"])
        worst = against_ngspice(result, reference, path.read_text())
        known = KNOWN_MISSES.get(path.stem)
        ngspice_rows.append(f"{row} {worst.cells(known)} |")
        ok &= worst.acceptable(known)
        if known and worst.passed:
            print(f"{path.stem} now passes: remove it from KNOWN_MISSES")

    header = ("| Circuit | Status | Frequencies | Values compared | Worst relative error | Where | Result |\n"
              "|---|---|---|---|---|---|---|\n")
    report = f"""# Validation results: AC

Generated by `validation/validate_ac.py --write`. Do not edit by hand.
Every circuit in `validation/ac` is listed, whether it passes or not.

Voltages and currents are complex numbers. The error is the distance between ours and
the reference, relative to the reference, so it covers amplitude and phase together.

## Against exact formulas

Limit: {EXACT_RELATIVE:g} relative, or {EXACT_FLOOR['V']:g} V / {EXACT_FLOOR['A']:g} A for values near zero. Every voltage and current.

{header}{chr(10).join(exact_rows)}

## Against ngspice {', '.join(sorted(versions))}

Limit: {100 * NGSPICE_RELATIVE:g}% relative, or {NGSPICE_FLOOR['V']:g} V / {NGSPICE_FLOOR['A']:g} A for values near zero.

{header}{chr(10).join(ngspice_rows)}

{chr(10).join(f"Known miss, {name}: {miss['reason']}" for name, miss in KNOWN_MISSES.items())}
"""
    print(report)
    if options.write:
        (HERE / "results-ac.md").write_text(report)
    print("OK: no unexpected results" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
