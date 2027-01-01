#!/usr/bin/env python3
"""Compares Komvos with exact formulas and with saved ngspice results.

Usage: python3 validation/validate.py [--komvos PATH] [--write]
--write saves the table to validation/results.md. Exits with 1 on any miss.
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

from exact import EXACT
from ngspice_deck import fingerprint, has_current

HERE = Path(__file__).resolve().parent

# Against ngspice, set before any result was seen: within 0.1%, or within a floor for
# values near zero. Against exact formulas: a much stricter limit.
NGSPICE_RELATIVE, NGSPICE_FLOOR = 1e-3, {"V": 1e-6, "A": 1e-9}
EXACT_RELATIVE, EXACT_FLOOR = 1e-9, {"V": 1e-12, "A": 1e-15}

# Misses that Alex has reviewed and accepted. They stay in the table as misses
# and their limit stays the same. The run still fails if one gets worse than
# "worst", or starts to pass, so that this list cannot go stale.
KNOWN_MISSES = {
    ("10-extreme-values", "exact"): {
        "worst": 2e-7,
        "reason": "V1's 20 nA is the difference between terms of 10 A. Neighbouring double-precision "
                  "voltages near 10 V are 1.8e-15 V apart, which across 1 ohm is 1.8e-15 A, or 9e-8 of "
                  "the answer. Komvos reports this circuit with a warning. Accepted on 2026-12-24.",
    },
    ("62-high-voltage-breakdown", "ngspice"): {
        "worst": 2.1e-3,
        "reason": "ngspice replaces the breakdown current given here, IBV = 5 uA at 1000 V. It judges it too small "
                  "for a diode with IS = 1 nA, and lets breakdown start from IS instead, which moves the voltage by "
                  "0.4 V in 1000. Komvos uses the numbers as given and agrees with the exact formula above.",
    },
}

# What each circuit in errors/ must report.
EXPECTED_ERRORS = {
    "no-ground": {"no-ground"},
    "floating-island": {"floating-node"},
    "floating-current-source": {"floating-node"},
    "parallel-sources": {"voltage-source-loop"},
    "source-loop": {"voltage-source-loop"},
    "missing-model": {"unknown-model"},
    "opamp-outputs-tied": {"voltage-source-loop"},
    "opamp-input-floating": {"floating-node"},
    "mosfet-gate-floating": {"floating-node"},
    "mosfet-body": {"unsupported"},
    "coupling-too-strong": {"invalid-value", "unknown-part"},
    "couplings-contradict": {"invalid-value"},
    "transformer-floating": {"floating-node"},
    "controlled-by-nothing": {"unknown-part"},
    "subcircuit-inside-itself": {"invalid-value"},
    "subcircuit-pins": {"syntax"},
    "formula-without-value": {"no-convergence"},
    "formula-that-jumps": {"no-convergence"},
    "bad-switch": {"syntax", "invalid-value"},
    "bad-values": {"invalid-value", "duplicate-name", "unsupported"},
}


def solve(komvos, path):
    done = subprocess.run([komvos, "--json", path], capture_output=True, text=True, timeout=300)
    if done.returncode not in (0, 1):
        raise RuntimeError(f"komvos crashed on {path.name}:\n{done.stderr}")
    return json.loads(done.stdout)


class Comparison:
    """Worst error over all values, and whether every value is within limits."""

    def __init__(self, ours, reference, relative, floor):
        self.count, self.passed = 0, True
        self.worst = {"V": 0.0, "A": 0.0}
        self.worst_relative = 0.0
        for unit, mine, theirs in zip("VA", ours, reference):
            theirs = {name.lower(): value for name, value in theirs.items()}
            if mine.keys() != theirs.keys():
                raise ValueError(f"names differ: {sorted(mine.keys() ^ theirs.keys())}")
            for name, value in theirs.items():
                error = float(abs(type(value)(mine[name]) - value))
                self.count += 1
                self.worst[unit] = max(self.worst[unit], error)
                # Values under the floor have no meaningful relative error.
                if abs(value) > floor[unit]:
                    self.worst_relative = max(self.worst_relative, error / float(abs(value)))
                if not error <= max(relative * float(abs(value)), floor[unit]):
                    self.passed = False

    def acceptable(self, known):
        """Passes, or is a known miss that still misses and is no worse."""
        if known is None:
            return self.passed
        return not self.passed and self.worst_relative <= known["worst"]

    def cells(self, known=None):
        verdict = "pass" if self.passed else "**MISS** (known)" if self.acceptable(known) else "**FAIL**"
        return (f"{self.worst['V']:.1e} V | {self.worst['A']:.1e} A | {self.worst_relative:.1e} | "
                f"{verdict}")


def misses(kind):
    return "\n".join(f"Known miss, {name}: {miss['reason']}" for (name, against), miss in KNOWN_MISSES.items() if against == kind)


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results.md")
    options = options.parse_args()

    ok = True
    exact_rows, ngspice_rows, versions = [], [], set()
    circuits = sorted((HERE / "circuits").glob("*.cir"))
    for path in circuits:
        result, text = solve(options.komvos, path), path.read_text()
        status = result["status"]  # "warning" is usable: it must meet the same limits
        if status == "failed":
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | **FAIL** |")
            continue
        ours = ({k.lower(): v for k, v in result["voltages"].items()},
                {k.lower(): v for k, v in result["currents"].items() if has_current(k, text)})

        if path.stem in EXACT:
            c = Comparison(ours, EXACT[path.stem](), EXACT_RELATIVE, EXACT_FLOOR)
            known = KNOWN_MISSES.get((path.stem, "exact"))
            exact_rows.append(f"| {path.stem} | {status} | {c.count} | {c.cells(known)} |")
            ok &= c.acceptable(known)
            if known and c.passed:
                print(f"{path.stem} now passes: remove it from KNOWN_MISSES")
        else:
            exact_rows.append(f"| {path.stem} | {status} | | | | | no formula |")

        reference = json.loads((HERE / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != fingerprint(text):
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_reference.py")
        versions.add(reference["ngspice_version"])
        c = Comparison(ours, (reference["voltages"], reference["currents"]), NGSPICE_RELATIVE, NGSPICE_FLOOR)
        known = KNOWN_MISSES.get((path.stem, "ngspice"))
        ngspice_rows.append(f"| {path.stem} | {status} | {c.count} | {c.cells(known)} |")
        ok &= c.acceptable(known)
        if known and c.passed:
            print(f"{path.stem} now passes: remove it from KNOWN_MISSES")

    error_rows = []
    for path in sorted((HERE / "errors").glob("*.cir")):
        result = solve(options.komvos, path)
        codes = {d["code"] for d in result["diagnostics"]}
        good = result["status"] == "failed" and codes == EXPECTED_ERRORS[path.stem] and not result["voltages"]
        error_rows.append(f"| {path.stem} | {', '.join(sorted(codes))} | {'pass' if good else '**FAIL**'} |")
        ok &= good

    header = "| Circuit | Status | Values | Worst voltage error | Worst current error | Worst relative error | Result |\n|---|---|---|---|---|---|---|\n"
    report = f"""# Validation results: DC

Generated by `validation/validate.py --write`. Do not edit by hand.
Every circuit in `validation/circuits` is listed, whether it passes or not.

## Against exact formulas

Limit: relative error {EXACT_RELATIVE:g}, or {EXACT_FLOOR['V']:g} V / {EXACT_FLOOR['A']:g} A for values near zero.

{header}{chr(10).join(exact_rows)}

{misses("exact")}

## Against ngspice {', '.join(sorted(versions))}

Limit: relative error {NGSPICE_RELATIVE:g}, or {NGSPICE_FLOOR['V']:g} V / {NGSPICE_FLOOR['A']:g} A for values near zero.

{header}{chr(10).join(ngspice_rows)}

{misses("ngspice")}

## Circuits that must be refused

| Circuit | Reported | Result |
|---|---|---|
{chr(10).join(error_rows)}
"""
    print(report)
    if options.write:
        (HERE / "results.md").write_text(report)
    print("OK: no unexpected results" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
