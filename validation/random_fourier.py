#!/usr/bin/env python3
"""Compares Komvos with ngspice on the harmonics of the waves in randomly generated circuits.

Needs ngspice. The circuits are those of random_circuits.py that have a sine or a pulse as their source, and follow
from the seeds. Odd seeds have diodes or transistors. Usage: python3 validation/random_fourier.py [HOW_MANY]
Exits with 1 if Komvos refuses a circuit or a harmonic differs by more than the limit of validate_fourier.py, and
prints that circuit. Where Komvos warns that the wave does not repeat yet, a difference is counted but is no failure: such
a wave has no harmonics to speak of, and Komvos stops refining its steps there.
"""

import json
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_fourier_reference import complex_harmonics, run
from make_reference import ngspice_version
from random_circuits import KOMVOS, SAME, make_circuit
from validate_fourier import FLOOR, NGSPICE_LIMIT


def compare(seed):
    """As compare_once. A mismatch only counts if ngspice repeats it with finer steps."""
    result = compare_once(seed, 1)
    return result if result[0] is None or result[0] <= NGSPICE_LIMIT else compare_once(seed, 4)


def compare_once(seed, finer):
    """Returns (worst error as a share of the largest harmonic, where, circuit), or (None, reason, circuit)."""
    circuit, stop = make_circuit(seed, seed % 2 == 1)
    # That of the source as it is written there, with six digits.
    sine, period = re.search(r"SIN\(\S+ \S+ (\S+)\)", circuit), re.search(r"PULSE\(.* (\S+)\)", circuit)
    frequency = float(sine[1]) if sine else 1 / float(period[1])
    # Both start from the DC answer, not from the starting values.
    deck = f"{re.sub(r' IC=\S+', '', circuit)}.tran {stop / 1000:.6g} {4 / frequency:.17g}\n.four {frequency:.17g}\n"
    ours = json.loads(subprocess.run([KOMVOS, "--json", "-"], input=deck, capture_output=True, text=True, timeout=60).stdout)
    codes = {d["code"] for d in ours["diagnostics"]}
    if "unrealistic" in codes:
        return None, "nothing limits a junction's current, as Komvos warned", deck
    if "voltage-source-loop" in codes:
        return None, "coils in parallel have no single DC answer", deck
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck, False
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder, f"seed-{seed}.cir")
        path.write_text(deck)
        try:
            theirs = run(path, "", finer)
        except (subprocess.TimeoutExpired, RuntimeError):
            return None, "ngspice found no solution", deck
    warned = "not-settled" in codes
    worst = (0.0, "", deck, warned)
    for kind, unit in (("voltages", "V"), ("currents", "A")):
        mine = {k.lower(): v for k, v in ours[kind].items()}
        for name, entry in theirs[kind].items():
            reference = complex_harmonics(entry)
            size = max(map(abs, reference[1:]))
            for k, (a, b) in enumerate(zip(mine[name.lower()]["harmonics"], reference, strict=True)):
                error = abs(complex(*a) - b)
                # A wave that hardly moves on a large average is lost in the digits of that average.
                if error > max(1e3 * FLOOR[unit], SAME * abs(reference[0])) and error / size > worst[0]:
                    worst = (error / size, f"harmonic {k} of {unit}({name})", deck, warned)
    return worst


def main():
    count = int(sys.argv[1]) if sys.argv[1:] else 200
    seeds = [s for s in range(5 * count) if re.search("SIN|PULSE", make_circuit(s, s % 2 == 1)[0])][:count]
    with ThreadPoolExecutor(5) as pool:
        results = list(pool.map(compare, seeds))
    compared = sorted((r for r in results if r[0] is not None), key=lambda r: r[0], reverse=True)
    warned = [r for r in compared if r[3]]
    settled = [r for r in compared if not r[3]]
    bad = [r for r in settled if not r[0] <= NGSPICE_LIMIT]
    for share, where, deck, _ in bad:
        print(f"{share:.2g}: {where}\n{deck}")
    print(f"Harmonics of {count} random circuits against ngspice {ngspice_version()}: {len(bad)} over {NGSPICE_LIMIT:g} of the largest harmonic, "
          f"worst {settled[0][0]:.2g}, median {settled[len(settled) // 2][0]:.2g}")
    if warned:
        print(f"  Komvos warned that {len(warned)} do not repeat yet: {sum(r[0] > NGSPICE_LIMIT for r in warned)} of those over, worst {warned[0][0]:.2g}")
    reasons = [r[1] for r in results if r[0] is None]
    for reason in sorted(set(reasons)):
        print(f"  not compared: {reasons.count(reason)}, {reason}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
