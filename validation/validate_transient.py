#!/usr/bin/env python3
"""Compares Komvos waveforms with exact formulas and with saved ngspice results.

Usage: python3 validation/validate_transient.py [--komvos PATH] [--write]
--write saves the table to validation/results-transient.md. Exits with 1 on any miss.

An error is given as a share of the range (highest minus lowest) of the
waveform it belongs to. Waveforms that stay constant have no range, so for them
only the fixed limit applies.
"""

import argparse
import bisect
import hashlib
import json
import sys
from pathlib import Path

from exact_transient import EXACT
from validate import solve

HERE = Path(__file__).resolve().parent

# Against ngspice: set before any result was seen. Against exact formulas: ten times stricter.
NGSPICE_LIMIT, EXACT_LIMIT = 1e-2, 1e-3
FLOOR = {"V": 1e-6, "A": 1e-9}


def interpolate(times, values, t):
    """Straight line between our points, as on the plot."""
    i = min(max(bisect.bisect_right(times, t), 1), len(times) - 1)
    share = (t - times[i - 1]) / (times[i] - times[i - 1])
    return values[i - 1] + share * (values[i] - values[i - 1])


class Worst:
    def __init__(self, limit):
        self.limit, self.passed, self.share = limit, True, 0.0
        self.where, self.count = "", 0

    def add(self, name, unit, spread, pairs):
        """pairs: (time, ours, reference)"""
        for t, ours, reference in pairs:
            error = abs(ours - reference)
            self.count += 1
            if not error <= max(self.limit * spread, FLOOR[unit]):
                self.passed = False
            if spread > FLOOR[unit] and error / spread > self.share:
                self.share, self.where = error / spread, f"{name} at {t:.3g} s"

    def cells(self):
        return f"{self.count} | {100 * self.share:.2g}% | {self.where} | {'pass' if self.passed else '**FAIL**'}"


def against_formula(result, formula):
    worst = Worst(EXACT_LIMIT)
    exact = [formula(t) for t in result["times"]]
    for unit, kind, ours in (("V", 0, result["voltages"]), ("A", 1, result["currents"])):
        if ours.keys() != exact[0][kind].keys():
            sys.exit(f"names differ: {sorted(ours.keys() ^ exact[0][kind].keys())}")
        for name, values in ours.items():
            reference = [point[kind][name] for point in exact]
            worst.add(f"{unit[0].replace('A', 'I')}({name})", unit, max(reference) - min(reference),
                      zip(result["times"], values, reference))
    return worst


def against_ngspice(result, reference):
    worst = Worst(NGSPICE_LIMIT)
    ours_v = {k.lower(): v for k, v in result["voltages"].items()}
    # ngspice saves the currents of voltage sources and inductors only.
    ours_i = {k.lower(): v for k, v in result["currents"].items() if k[0] in "vVlL"}
    for unit, ours, theirs in (("V", ours_v, reference["voltages"]), ("A", ours_i, reference["currents"])):
        if ours.keys() != theirs.keys():
            sys.exit(f"names differ: {sorted(ours.keys() ^ theirs.keys())}")
        for name, wave in theirs.items():
            mine = [interpolate(result["times"], ours[name], t) for t in reference["times"]]
            worst.add(f"{unit[0].replace('A', 'I')}({name})", unit, wave["high"] - wave["low"],
                      zip(reference["times"], mine, wave["values"]))
    return worst


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results-transient.md")
    options = options.parse_args()

    ok, exact_rows, ngspice_rows, versions = True, [], [], set()
    for path in sorted((HERE / "transient").glob("*.cir")):
        result = solve(options.komvos, path)
        status = result["status"]
        if status == "failed":
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | **FAIL** |")
            continue
        row = f"| {path.stem} | {status} | {len(result['times'])} |"
        if path.stem in EXACT:
            worst = against_formula(result, EXACT[path.stem])
            exact_rows.append(f"{row} {worst.cells()} |")
            ok &= worst.passed
        else:
            exact_rows.append(f"{row} | | | no formula |")
        reference = json.loads((HERE / "transient" / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != hashlib.sha256(path.read_bytes()).hexdigest():
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_transient_reference.py")
        versions.add(reference["ngspice_version"])
        worst = against_ngspice(result, reference)
        ngspice_rows.append(f"{row} {worst.cells()} |")
        ok &= worst.passed

    header = ("| Circuit | Status | Times solved | Values compared | Worst error | Where | Result |\n"
              "|---|---|---|---|---|---|---|\n")
    report = f"""# Validation results: transient

Generated by `validation/validate_transient.py --write`. Do not edit by hand.
Every circuit in `validation/transient` is listed, whether it passes or not.

Errors are a share of the waveform's range, highest minus lowest. Differences under
{FLOOR['V']:g} V or {FLOOR['A']:g} A always pass.

## Against exact formulas

Limit: {100 * EXACT_LIMIT:g}% of the range, at every time Komvos solved, for every voltage and current.

{header}{chr(10).join(exact_rows)}

## Against ngspice {', '.join(sorted(versions))}

Limit: {100 * NGSPICE_LIMIT:g}% of the range, at times ngspice chose. Komvos is read off a straight line between its
own points, as on the plot.

{header}{chr(10).join(ngspice_rows)}
"""
    print(report)
    if options.write:
        (HERE / "results-transient.md").write_text(report)
    print("OK: every circuit passes" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
