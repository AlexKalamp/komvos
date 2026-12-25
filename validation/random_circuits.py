#!/usr/bin/env python3
"""Compares Komvos with ngspice on randomly generated transient circuits.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_circuits.py [HOW_MANY] [--junctions]
--junctions adds one to three diodes or transistors to every circuit.
Exits with 1 if Komvos refuses a circuit or differs by more than 1% of a
waveform's range, and prints that circuit.
"""

import json
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from functools import partial
from pathlib import Path

from make_reference import ngspice_version
from make_transient_reference import OPTIONS, read_raw
from validate_transient import FLOOR, NGSPICE_LIMIT, interpolate

ABSURD = 1e4  # volts or amperes
STEPS = 50000
NO_REFERENCE = "ngspice did not finish"
# ngspice 47 uses the Boltzmann constant from before 2019, 3.5e-7 below today's
# exact value, and junction voltages follow it. That matters here only for
# waveforms that hardly move, where it can exceed 1% of their tiny range.
SAME = 1e-6  # of the largest value
KOMVOS = Path(os.environ.get("KOMVOS", Path(__file__).resolve().parent.parent / "build" / "komvos")).resolve()


def make_circuit(seed, junctions):
    """A chain of resistors with one source and up to three capacitors or inductors."""
    pick = random.Random(seed)
    size = pick.randint(2, 4)

    def value(low, high):
        return f"{10 ** pick.uniform(low, high):.3g}"

    stop = 10 ** pick.uniform(-4, -2)
    period = stop / 3
    source = pick.choice([
        "5",
        f"SIN(0 2 {1 / period:.6g})",
        f"PULSE(0 5 {period / 10:.6g} {period / 100:.6g} {period / 100:.6g} {period / 3:.6g} {period:.6g})",
    ])
    lines = [f"V1 n1 0 {source}"]
    lines += [f"R{i} n{i} n{i + 1} {value(1, 4)}" for i in range(1, size)] + [f"R{size} n{size} 0 {value(1, 4)}"]
    nodes = ["0"] + [f"n{i}" for i in range(2, size + 1)]
    for k in range(1, pick.randint(1, 3) + 1):
        a, b = pick.sample(nodes, 2)
        if pick.random() < 0.6:
            start = f" IC={pick.randint(-5, 5)}" if k == 1 and pick.random() < 0.3 else ""
            lines.append(f"C{k} {a} {b} {value(-8.5, -5.5)}{start}")
        else:
            lines.append(f"L{k} {a} {b} {value(-4, -1.5)}")
    if junctions:
        # A source without resistance, straight across a junction, gives absurd
        # currents and nothing to compare.
        lines[0] = lines[0].replace("n1", "supply")
        lines.append(f"R0 supply n1 {value(0, 2)}")
        nodes.append("n1")
        for k in range(1, pick.randint(1, 3) + 1):
            if len(nodes) > 2 and pick.random() < 0.4:
                lines.append(f"Q{k} {' '.join(pick.sample(nodes, 3))} QX")
            else:
                lines.append(f"D{k} {' '.join(pick.sample(nodes, 2))} DX")
        lines += [".model DX D(IS=10f N=1)", ".model QX NPN(IS=10f BF=100 BR=1)"]
    return "\n".join(lines) + "\n", stop


def compare(seed, junctions):
    """As compare_once. A mismatch only counts if ngspice repeats it with finer steps."""
    result = compare_once(seed, junctions, STEPS)
    return result if result[0] <= NGSPICE_LIMIT else compare_once(seed, junctions, 4 * STEPS)


def compare_once(seed, junctions, steps):
    """Returns (worst difference as a share of the range, where, circuit)."""
    circuit, stop = make_circuit(seed, junctions)
    deck = f"{circuit}.tran {stop / 100:g} {stop:.17g} uic\n"
    done = subprocess.run([KOMVOS, "--json", "-"], input=deck, capture_output=True, text=True, timeout=30)
    ours = json.loads(done.stdout)
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck
    commands = f"set filetype=ascii\ntran {stop / 2000:g} {stop:.17g} 0 {stop / steps:g} uic\nwrite out.raw\nquit"
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"seed {seed}\n{circuit}{OPTIONS}\n.control\n{commands}\n.endc\n.end\n")
        try:
            subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, timeout=10)
            waves = read_raw(Path(folder, "out.raw"))
        except (subprocess.TimeoutExpired, FileNotFoundError):
            return 0.0, NO_REFERENCE, deck
    times = waves.pop("time")
    if times[-1] < 0.999 * stop:
        return 0.0, NO_REFERENCE, deck
    # A junction with nothing to limit its current: both programs give absurd
    # numbers, which cannot be compared. Komvos must say so.
    warned = any(d["code"] == "unrealistic" for d in ours["diagnostics"])
    absurd = any(max(map(abs, wave)) > ABSURD for wave in waves.values())
    if warned or absurd:
        return (0.0 if warned else float("inf")), "absurd" if warned else "no warning about an absurd current", deck
    worst = (0.0, "", deck)
    for name, theirs in waves.items():
        current = re.fullmatch(r"i\((\w+)\)|(\w+)#branch", name)
        if current:
            mine = ours["currents"][(current[1] or current[2]).upper()]
        else:
            mine = ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        spread, largest = max(theirs) - min(theirs), max(abs(max(theirs)), abs(min(theirs)))
        if spread <= FLOOR["A" if current else "V"]:
            continue
        for k in range(20, len(times), 97):
            if times[k] < 5 * stop / steps:
                continue  # ngspice has hardly started: its own error is large here
            error = abs(interpolate(ours["times"], mine, times[k]) - theirs[k])
            if junctions and error <= SAME * largest:
                continue
            share = error / spread
            if share > worst[0]:
                worst = (share, f"{name} at {times[k]:.3g} s", deck)
    return worst


def main():
    junctions = "--junctions" in sys.argv
    numbers = [a for a in sys.argv[1:] if a != "--junctions"]
    count = int(numbers[0]) if numbers else 200
    with ProcessPoolExecutor(6) as pool:
        results = sorted(pool.map(partial(compare, junctions=junctions), range(count)), key=lambda r: r[0], reverse=True)
    bad = [r for r in results if not r[0] <= NGSPICE_LIMIT]
    for share, where, deck in bad:
        print(f"{100 * share:.2g}%: {where}\n{deck}")
    absurd = sum(r[1] == "absurd" for r in results)
    unfinished = sum(r[1] == NO_REFERENCE for r in results)
    compared = [r[0] for r in results if r[1] not in ("absurd", NO_REFERENCE)]
    print(f"{count} random circuits{' with diodes and transistors' if junctions else ''} against ngspice {ngspice_version()}: {len(bad)} over {100 * NGSPICE_LIMIT:g}%, "
          f"worst {100 * compared[0]:.2g}%, median {100 * compared[len(compared) // 2]:.2g}%"
          + (f"; {absurd} not compared, because Komvos warned that a junction has nothing to limit its current" if absurd else "")
          + (f"; {unfinished} not compared, because ngspice did not finish within 10 s" if unfinished else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
