#!/usr/bin/env python3
"""Compares Komvos sweeps with exact formulas and with saved ngspice results.

Usage: python3 validation/validate_sweeps.py [--komvos PATH] [--write]
--write saves the table to validation/results-sweeps.md. Exits with 1 on any miss.

The limits are those of the single analyses: validate.py, validate_transient.py and validate_ac.py.
"""

import argparse
import json
import sys
from decimal import Decimal
from pathlib import Path

import validate_ac
import validate_transient
from exact_sweeps import EXACT
from validate import EXACT_FLOOR, EXACT_RELATIVE, NGSPICE_FLOOR, NGSPICE_RELATIVE, solve
from ngspice_deck import fingerprint, has_current

HERE = Path(__file__).resolve().parent
# A computed step such as 0.05 ends at 4.99999999999999 in ngspice.
SAME_VALUE = 1e-9


class Worst:
    def __init__(self, relative, floor):
        self.relative, self.floor = relative, floor
        self.passed, self.share, self.where, self.count = True, 0.0, "", 0

    def add(self, name, unit, at, ours, reference):
        error = float("inf") if ours is None else float(abs(type(reference)(ours) - reference))
        size = float(abs(reference))
        self.count += 1
        if not error <= max(self.relative * size, self.floor[unit]):
            self.passed = False
        # Values under the floor have no meaningful relative error.
        if size > self.floor[unit] and error / size > self.share:
            self.share, self.where = error / size, f"{name} at {at}"


def lower(d):
    return {k.lower(): v for k, v in d.items()}


def compare_dc(run, points, worst, text):
    """points: (swept value, voltages, currents), one for each of ours."""
    ours_v = lower(run["voltages"])
    ours_i = {k.lower(): v for k, v in run["currents"].items() if has_current(k, text)}
    for k, (at, volts, amps) in enumerate(points):
        for unit, letter, ours, theirs in (("V", "V", ours_v, lower(volts)), ("A", "I", ours_i, lower(amps))):
            if ours.keys() != theirs.keys():
                sys.exit(f"names differ: {sorted(ours.keys() ^ theirs.keys())}")
            for name, reference in theirs.items():
                mine = ours[name][k] if isinstance(ours[name], list) else ours[name]
                worst.add(f"{letter}({name})", unit, f"{float(at):.4g}" if at is not None else "the only point", mine, reference)


def against_formula(run, formula, text):
    values = run["values_set"]
    if "times" in run:
        return validate_transient.against_formula(run, lambda t: formula(t, values), 0.0)
    if "frequencies" in run:
        return validate_ac.against_formula(run, lambda f: formula(f, values))
    worst = Worst(EXACT_RELATIVE, EXACT_FLOOR)
    axis = [Decimal(v) for v in run["values"]] if "values" in run else [None]
    compare_dc(run, [(at, *formula(at, values)) for at in axis], worst, text)
    return worst


def against_ngspice(run, reference, text):
    if "times" in run:
        return validate_transient.against_ngspice(run, reference, lambda t: 0.0, text)
    if "frequencies" in run:
        return validate_ac.against_ngspice(run, reference, text)
    worst = Worst(NGSPICE_RELATIVE, NGSPICE_FLOOR)
    if "values" not in run:
        compare_dc(run, [(None, reference["voltages"], reference["currents"])], worst, text)
        return worst
    axis, theirs = run["values"], reference["values"]
    span = max(axis) - min(axis)
    if len(axis) != len(theirs) or any(abs(a - b) > SAME_VALUE * span for a, b in zip(axis, theirs)):
        sys.exit("ngspice solved other values")
    compare_dc(run, [(at, {n: w[k] for n, w in reference["voltages"].items()}, {n: w[k] for n, w in reference["currents"].items()})
                     for k, at in enumerate(axis)], worst, text)
    return worst


def summary(worsts):
    """One row for all runs of a circuit."""
    top = max(worsts, key=lambda w: w.share)
    passed = all(w.passed for w in worsts)
    return f"{sum(w.count for w in worsts)} | {top.share:.1e} | {top.where} | {'pass' if passed else '**FAIL**'}", passed


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results-sweeps.md")
    options = options.parse_args()

    ok, exact_rows, ngspice_rows, versions = True, [], [], set()
    for path in sorted((HERE / "sweeps").glob("*.cir")):
        reference = json.loads((HERE / "sweeps" / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != fingerprint(path.read_text()):
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_sweep_reference.py")
        versions.add(reference["ngspice_version"])
        result = solve(options.komvos, path).get("runs", [])
        if not result or any(run["status"] == "failed" for run in result):
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | **FAIL** |")
            continue
        status = "warning" if any(run["status"] == "warning" for run in result) else "solved"
        kind = "transient" if "times" in result[0] else "AC" if "frequencies" in result[0] else "DC"
        row = f"| {path.stem} | {kind} | {status} | {len(result)} |"
        if path.stem in EXACT:
            cells, passed = summary([against_formula(run, EXACT[path.stem], path.read_text()) for run in result])
            exact_rows.append(f"{row} {cells} |")
            ok &= passed
        else:
            exact_rows.append(f"{row} | | | no formula |")
        # Komvos picks the parts of a tolerance run, so they must still be those that ngspice was given.
        same = len(result) == len(reference["runs"]) and all(
            ours["values_set"].keys() == theirs["values_set"].keys() and
            all(abs(v - theirs["values_set"][k]) <= 1e-12 * abs(v) for k, v in ours["values_set"].items())
            for ours, theirs in zip(result, reference["runs"]))
        if not same:
            sys.exit(f"{path.name}: the runs have other part values than ngspice was given: run validation/make_sweep_reference.py")
        cells, passed = summary([against_ngspice(*pair, path.read_text()) for pair in zip(result, reference["runs"])])
        ngspice_rows.append(f"{row} {cells} |")
        ok &= passed

    header = ("| Circuit | Analysis | Status | Runs | Values compared | Worst error | Where | Result |\n"
              "|---|---|---|---|---|---|---|---|\n")
    report = f"""# Validation results: sweeps

Generated by `validation/validate_sweeps.py --write`. Do not edit by hand.
Every circuit in `validation/sweeps` is listed, whether it passes or not.

The errors are relative for DC and AC, and a share of the waveform's range for transients. The limits are
those of the single analyses.

## Against exact formulas

Limit: {EXACT_RELATIVE:g} for DC and AC, {validate_transient.EXACT_LIMIT:g} for transients.

{header}{chr(10).join(exact_rows)}

## Against ngspice {', '.join(sorted(versions))}

Limit: {NGSPICE_RELATIVE:g} for DC and AC, {validate_transient.NGSPICE_LIMIT:g} for transients, or {NGSPICE_FLOOR["V"]:g} V / {NGSPICE_FLOOR["A"]:g} A for values near zero. In a tolerance run, ngspice was
given the part values that Komvos had picked.

{header}{chr(10).join(ngspice_rows)}
"""
    print(report)
    if options.write:
        (HERE / "results-sweeps.md").write_text(report)
    print("OK: every circuit passes" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
