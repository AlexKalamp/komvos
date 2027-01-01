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
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from exact_transient import EXACT
from validate import solve
from ngspice_deck import fingerprint, has_current

HERE = Path(__file__).resolve().parent

# Against ngspice: set before any result was seen. Against exact formulas: ten times stricter.
NGSPICE_LIMIT, EXACT_LIMIT = 1e-2, 1e-3
FLOOR = {"V": 1e-6, "A": 1e-9}

# In these the output jumps in no time at all, over its whole range. At such an instant
# the smallest error in time is a 100% error in voltage, so allow for the time as
# well: a value counts as right if our waveform has it within this share of the run.
# Also set before any result was seen.
JUMPING, JUMP_WINDOW = {"24-schmitt-trigger", "25-relaxation-oscillator", "49-switch-charges-capacitor",
                        "50-switch-opens-coil", "51-switch-flyback-diode",
                        # Logic chips, all of them.
                        "65-nand-gate", "66-edge-detector", "67-gated-ring-oscillator", "68-schmitt-oscillator", "69-divide-by-four",
                        "70-shift-register", "71-jk-flip-flop", "72-decade-counter", "73-debounced-switch", "74-555-astable",
                        "75-555-one-shot", "76-555-pwm", "77-gate-drives-relay", "78-counter-staircase", "79-slow-ramp"}, 1e-4


STARTING = ("ngspice starts the output of every gate at 0 and finds the right one a delay later, while ours starts settled. "
            "After that first delay the two agree.")

# Never hidden: the table says MISS. The worst error may not grow.
KNOWN_MISSES = {
    "60-flyback-converter": {
        "worst": 0.5,
        "reason": "after every switching two coils ring at 15 MHz with next to nothing to damp them, and a tiny error in the "
                  "frequency adds up over thousands of periods until the phase is lost. ngspice loses it too: with 4 and with "
                  "12 times as many steps, its own answers for V(s) differ by up to 24%. What the converter is for is not in doubt: V(out) agrees to "
                  "0.07%. 63-flyback-with-snubbers is the same converter with the damping that a real one has.",
    },
    # points: the most values that may miss.
    "67-gated-ring-oscillator": {"points": 5, "reason": "ngspice notices a crossing at the end of a time step, a little late, and the ring adds that up. Its half "
                                 "period is 251.415 ns with 2 million steps, ours 251.379 ns, and the exact one 251.380 ns (a native test "
                                 "checks that). After 60 of them ngspice is 2.4 ns behind, where 2 ns are allowed."},
    # Only against ngspice: the first two have an exact formula too, and pass there from the start.
    # before: the seconds within which the miss has to stay.
    "68-schmitt-oscillator": {"before": 101e-9, "reason": STARTING},
    "74-555-astable": {"before": 101e-9, "reason": STARTING},
    "79-slow-ramp": {"before": 51e-9, "reason": "the sine starts at 2.5 V, exactly where the plain gate switches, so nothing says whether that is a 0 "
                     "or a 1. ngspice takes it for a 1 and ours for a 0. One delay after the start the sine has decided."},
}


def interpolate(times, values, t):
    """Straight line between our points, as on the plot."""
    i = min(max(bisect.bisect_right(times, t), 1), len(times) - 1)
    share = (t - times[i - 1]) / (times[i] - times[i - 1])
    return values[i - 1] + share * (values[i] - values[i - 1])


def nearest(times, values, t, window, wanted):
    """Of all the values on our plot within the window around t, the one nearest to the wanted one."""
    first, last = max(t - window, times[0]), min(t + window, times[-1])
    inside = values[bisect.bisect_left(times, first):bisect.bisect_right(times, last)]
    inside = [*inside, interpolate(times, values, first), interpolate(times, values, last)]
    return min(max(wanted, min(inside)), max(inside))


class Worst:
    def __init__(self, limit):
        self.limit, self.passed, self.share = limit, True, 0.0
        self.where, self.count = "", 0
        self.misses, self.last_miss = 0, 0.0  # the second in seconds

    def add(self, name, unit, spread, pairs):
        """pairs: (time, ours, reference)"""
        for t, ours, reference in pairs:
            error = abs(ours - reference)
            self.count += 1
            if not error <= max(self.limit * spread, FLOOR[unit]):
                self.passed = False
                self.misses += 1
                self.last_miss = max(self.last_miss, t)
            if spread > FLOOR[unit] and error / spread > self.share:
                self.share, self.where = error / spread, f"{name} at {t:.3g} s"

    def acceptable(self, known):
        """Passes, or is a known miss that still misses and is no worse."""
        if known is None:
            return self.passed
        return not self.passed and (self.last_miss <= known["before"] if "before" in known else
                                    self.misses <= known["points"] if "points" in known else self.share <= known["worst"])

    def cells(self, known=None):
        verdict = "pass" if self.passed else "**MISS** (known)" if self.acceptable(known) else "**FAIL**"
        return f"{self.count} | {100 * self.share:.2g}% | {self.where} | {verdict}"


def against_formula(result, formula, window):
    worst = Worst(EXACT_LIMIT)
    exact = [formula(t) for t in result["times"]]
    for unit, kind, ours in (("V", 0, result["voltages"]), ("A", 1, result["currents"])):
        if ours.keys() != exact[0][kind].keys():
            sys.exit(f"names differ: {sorted(ours.keys() ^ exact[0][kind].keys())}")
        for name, values in ours.items():
            reference = [point[kind][name] for point in exact]
            if window:
                values = [nearest(result["times"], values, t, window, r) for t, r in zip(result["times"], reference)]
            worst.add(f"{unit[0].replace('A', 'I')}({name})", unit, max(reference) - min(reference),
                      zip(result["times"], values, reference))
    return worst


def against_ngspice(result, reference, window_at, text):
    """window_at: a function from a time to the window around it, or 0 for none."""
    worst = Worst(NGSPICE_LIMIT)
    ours_v = {k.lower(): v for k, v in result["voltages"].items()}
    # ngspice saves the currents of sources of voltage, inductors and op-amps only.
    ours_i = {k.lower(): v for k, v in result["currents"].items() if has_current(k, text)}
    for unit, ours, theirs in (("V", ours_v, reference["voltages"]), ("A", ours_i, reference["currents"])):
        if ours.keys() != theirs.keys():
            sys.exit(f"names differ: {sorted(ours.keys() ^ theirs.keys())}")
        for name, wave in theirs.items():
            mine = [nearest(result["times"], ours[name], t, window, v) if (window := window_at(t)) else interpolate(result["times"], ours[name], t)
                    for t, v in zip(reference["times"], wave["values"])]
            worst.add(f"{unit[0].replace('A', 'I')}({name})", unit, wave["high"] - wave["low"],
                      zip(reference["times"], mine, wave["values"]))
    return worst


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options.add_argument("--write", action="store_true", help="save the table to validation/results-transient.md")
    options = options.parse_args()

    ok, exact_rows, ngspice_rows, versions = True, [], [], set()
    paths = sorted((HERE / "transient").glob("*.cir"))
    with ThreadPoolExecutor(4) as pool:
        results = [pool.submit(solve, options.komvos, path) for path in paths]
    for path, answer in zip(paths, results):
        result = answer.result()
        status = result["status"]
        if status == "failed":
            ok = False
            for rows in (exact_rows, ngspice_rows):
                rows.append(f"| {path.stem} | failed | | | | | **FAIL** |")
            continue
        window = JUMP_WINDOW * result["times"][-1] if path.stem in JUMPING else 0.0
        row = f"| {path.stem} | {status} | {len(result['times'])} |"
        if path.stem in EXACT:
            worst = against_formula(result, EXACT[path.stem], window)
            exact_rows.append(f"{row} {worst.cells()} |")
            ok &= worst.passed
        else:
            exact_rows.append(f"{row} | | | no formula |")
        reference = json.loads((HERE / "transient" / "reference" / f"{path.stem}.json").read_text())
        if reference["circuit_sha256"] != fingerprint(path.read_text()):
            sys.exit(f"{path.name} changed since ngspice ran: run validation/make_transient_reference.py")
        versions.add(reference["ngspice_version"])
        worst = against_ngspice(result, reference, lambda t, window=window: window, path.read_text())
        known = KNOWN_MISSES.get(path.stem)
        ngspice_rows.append(f"{row} {worst.cells(known)} |")
        ok &= worst.acceptable(known)
        if known and worst.passed:
            print(f"{path.stem} now passes: remove it from KNOWN_MISSES")

    header = ("| Circuit | Status | Times solved | Values compared | Worst error | Where | Result |\n"
              "|---|---|---|---|---|---|---|\n")
    report = f"""# Validation results: transient

Generated by `validation/validate_transient.py --write`. Do not edit by hand.
Every circuit in `validation/transient` is listed, whether it passes or not.

Errors are a share of the waveform's range, highest minus lowest. Differences under
{FLOOR['V']:g} V or {FLOOR['A']:g} A always pass.

In {', '.join(sorted(JUMPING))} the output jumps in no time, so for those a value
also counts as right if our waveform has it within {100 * JUMP_WINDOW:g}% of the run of that instant.

## Against exact formulas

Limit: {100 * EXACT_LIMIT:g}% of the range, at every time Komvos solved, for every voltage and current.

{header}{chr(10).join(exact_rows)}

## Against ngspice {', '.join(sorted(versions))}

Limit: {100 * NGSPICE_LIMIT:g}% of the range, at times ngspice chose. Komvos is read off a straight line between its
own points, as on the plot.

{header}{chr(10).join(ngspice_rows)}

{chr(10).join(f"Known miss, {name}: {miss['reason']}" for name, miss in KNOWN_MISSES.items())}
"""
    print(report)
    if options.write:
        (HERE / "results-transient.md").write_text(report)
    print("OK: no unexpected results" if ok else "FAILURES FOUND")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
