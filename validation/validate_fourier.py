#!/usr/bin/env python3
"""Compares the harmonics and distortion of Komvos with exact formulas and with saved ngspice results.

Usage: python3 validation/validate_fourier.py [--komvos PATH] [--write]
--write saves the table to validation/results-fourier.md. Exits with 1 on any miss.
"""

import argparse
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from math import sqrt
from pathlib import Path

from exact_fourier import EXACT
from make_fourier_reference import complex_harmonics
from validate import solve
from ngspice_deck import fingerprint

HERE = Path(__file__).resolve().parent

# Set before any result was seen. A harmonic: as a share of the largest harmonic of the same wave. The distortion: in
# absolute terms, so 1e-4 is 0.01 percentage points, or as a share of itself where it is above 100%.
EXACT_LIMIT, NGSPICE_LIMIT = 1e-4, 1e-3
FLOOR = {"V": 1e-9, "A": 1e-12}


def distortion(harmonics):
    first = abs(harmonics[1])
    return sqrt(sum(abs(c) ** 2 for c in harmonics[2:])) / first if first else float("nan")


class Worst:
    def __init__(self, limit):
        self.limit, self.passed, self.count = limit, True, 0
        self.share, self.where = 0.0, ""
        self.off, self.honest = 0.0, True

    def add(self, name, unit, ours, reference):
        mine = [complex(*c) for c in ours["harmonics"]]
        size = max(abs(c) for c in reference[1:])
        for k, (a, b) in enumerate(zip(mine, reference, strict=True)):
            error = abs(a - b)
            self.count += 1
            if not error <= max(self.limit * max(size, abs(b)), FLOOR[unit]):
                self.passed = False
            if size > 1e3 * FLOOR[unit] and error / max(size, abs(b)) > self.share:
                self.share, self.where = error / max(size, abs(b)), f"harmonic {k} of {name}"
        if ours["distortion"] is None or abs(reference[1]) < 1e3 * FLOOR[unit]:
            return
        exact = distortion(reference)
        off = abs(ours["distortion"] - exact)
        self.off = max(self.off, off / max(1.0, exact))
        if not off <= self.limit * max(1.0, exact):
            self.passed = False
        # Whether we admit an error at least as large as the one we make.
        self.honest &= off <= ours["distortion_error"] + 1e-9 * exact

    def cells(self):
        return f"{self.count} | {self.share:.1e} | {self.where} | {self.off:.1e} | {'pass' if self.passed else '**FAIL**'}"


def compare(result, volts, amps, limit):
    worst = Worst(limit)
    ours_v = {k.lower(): v for k, v in result["voltages"].items()}
    ours_i = {k.lower(): v for k, v in result["currents"].items()}
    if ours_v.keys() != {k.lower() for k in volts} or not ours_i.keys() >= {k.lower() for k in amps}:
        sys.exit(f"names differ: {sorted(ours_v.keys() ^ {k.lower() for k in volts})}, {sorted({k.lower() for k in amps} - ours_i.keys())}")
    for unit, letter, ours, theirs in (("V", "V", ours_v, volts), ("A", "I", ours_i, amps)):
        for name, reference in theirs.items():
            worst.add(f"{letter}({name})", unit, ours[name.lower()], reference)
    return worst


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results-fourier.md")
    options = options.parse_args()

    ok, exact_rows, ngspice_rows, versions = True, [], [], set()
    paths = sorted((HERE / "fourier").glob("*.cir"))
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda path: solve(options.komvos, path), paths))
    for path, result in zip(paths, results):
        if result["status"] == "failed":
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | | **FAIL** |")
            continue
        shown = "out" if "out" in result["voltages"] else "c" if "c" in result["voltages"] else None
        signal = result["voltages"][shown] if shown else result["currents"].get("M1.d") or result["voltages"]["in"]
        percent = "none seen" if signal["distortion"] <= signal["distortion_error"] else f"{100 * signal['distortion']:.4g}%"
        row = f"| {path.stem} | {result['status']} | {percent} |"
        if path.stem in EXACT:
            worst = compare(result, *EXACT[path.stem](), EXACT_LIMIT)
            exact_rows.append(f"{row} {worst.cells()} | {'yes' if worst.honest else '**NO**'} |")
            ok &= worst.passed and worst.honest
        else:
            exact_rows.append(f"{row} | | | | no formula | |")
        reference = json.loads((HERE / "fourier" / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != fingerprint(path.read_text()):
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_fourier_reference.py")
        versions.add(reference["ngspice_version"])
        worst = compare(result, *({k: complex_harmonics(v) for k, v in reference[kind].items()} for kind in ("voltages", "currents")), NGSPICE_LIMIT)
        ngspice_rows.append(f"{row} {worst.cells()} |")
        ok &= worst.passed

    header = "| Circuit | Status | Distortion | Harmonics compared | Worst error | Where | Distortion off by | Result |"
    line = "\n|---|---|---|---|---|---|---|---|"
    report = f"""# Validation results: harmonics and distortion

Generated by `validation/validate_fourier.py --write`. Do not edit by hand.
Every circuit in `validation/fourier` is listed, whether it passes or not.

The average and 20 harmonics of every wave, as complex numbers, so amplitude and phase together. Their error is a share of the
largest harmonic of that wave. The distortion shown is that of V(out), or of V(c), I(M1.d) or V(in) where there is no such
node. "None seen" means less than the solver can tell from its own error.

## Against exact formulas

Limit: {EXACT_LIMIT:g} of the largest harmonic, and the same for the distortion. Komvos also says how far off its distortion may be. The last
column tells whether that covers the real error in every wave.

{header} Error admitted |{line}---|
{chr(10).join(exact_rows)}

## Against ngspice {', '.join(sorted(versions))}

Limit: {NGSPICE_LIMIT:g}. ngspice prints six digits.

{header}{line}
{chr(10).join(ngspice_rows)}
"""
    print(report)
    if options.write:
        (HERE / "results-fourier.md").write_text(report)
    print("OK: every circuit passes" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
