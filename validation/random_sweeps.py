#!/usr/bin/env python3
"""Compares DC sweeps of randomly wired circuits with the .dc command of ngspice.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_sweeps.py [HOW_MANY]
Half the circuits are those of random_parts.py (diodes, transistors, coils), half the MOSFET tangles of
random_mosfets.py. The input moves from end to end in 60 steps, up or down.

Some of them can rest in more than one state and switch between them on the way. The two programs may
then leave a state at different points. Such a sweep is not counted as an error if Komvos has a state
that lasts at every point where they differ: ngspice, started from there, has to stay there.

As in random_circuits.py, a difference below a millionth of the largest value that a voltage or current
has in the sweep is not counted: ngspice uses the Boltzmann constant from before 2019, 3.5e-7 below today's.
"""

import random
import re
import sys
from concurrent.futures import ProcessPoolExecutor

import random_mosfets
import random_parts
from make_reference import OPTIONS, ngspice_version
from make_reference import read_raw as read_point
from make_transient_reference import read_raw
from ngspice_deck import current_name, is_added
from random_opamps import komvos, ngspice
from validate import NGSPICE_FLOOR, NGSPICE_RELATIVE

POINTS = 60
SAME = 1e-6


def make_circuit(seed):
    pick = random.Random(seed)
    if seed % 2:
        circuit = random_parts.make_circuit(seed)[0]
        supply = float(re.search(r"V1 supply 0 (\S+)", circuit)[1])
        low, high = -supply / 2, supply
        circuit = re.sub(r"(?m)^V2 in 0 .*$", "V2 in 0 0", circuit)
    else:
        circuit = random_mosfets.tangle(seed, 6, lambda _, supply: 0)[2]
        low, high = 0.0, float(re.search(r"V1 vdd 0 (\S+)", circuit)[1])
    if pick.random() < 0.5:
        low, high = high, low
    return circuit, (low, high, (high - low) / POINTS)


def farthest(ours, theirs, peaks):
    """ours and theirs: volts and amperes by lower-case name. peaks: the largest of each in the sweep."""
    worst = (0.0, "")
    for (kind, name), b in theirs.items():
        a = ours[kind, name]
        if a is None:
            return float("inf"), name
        if abs(a - b) > max(NGSPICE_FLOOR[kind], SAME * peaks[kind, name]):
            worst = max(worst, (abs(a - b) / max(abs(a), abs(b)), name))
    return worst


def by_name(waves):
    out = {}
    for name, wave in waves.items():
        if is_added(name) or name == "all":
            continue
        part = current_name(name)
        out[("A", part) if part else ("V", re.sub(r"^v\((\w+)\)$", r"\1", name))] = wave
    return out


def stays(circuit, value, ours, peaks):
    """Whether ngspice, started from our answer, finds the same."""
    volts = " ".join(f"V({name})={v!r}" for (kind, name), v in ours.items() if kind == "V")
    text = re.sub(r"(?m)^V2 in 0 .*$", f"V2 in 0 {value!r}", circuit)
    theirs = ngspice(text + f".nodeset {volts}\n", OPTIONS, "op", read_point)
    return theirs is not None and farthest(ours, by_name(theirs), peaks)[0] <= NGSPICE_RELATIVE


def check(seed):
    """Returns (worst error or None, what happened, circuit)."""
    circuit, (low, high, step) = make_circuit(seed)
    command = f"dc V2 {low!r} {high!r} {step!r}"
    deck = f"{circuit}.{command}\n"
    ours = komvos(deck)["runs"][0]
    if ours["status"] == "failed" or any(v is None for wave in ours["voltages"].values() for v in wave):
        return float("inf"), ours["diagnostics"][0]["message"], deck
    theirs = ngspice(circuit, OPTIONS, command, read_raw)
    if theirs is None:
        return None, "ngspice found no solution", deck
    axis = theirs.pop(next(iter(theirs)))
    count = min(len(axis), len(ours["values"]))
    if count < POINTS:
        return None, "ngspice gave up on the way", deck
    theirs = by_name(theirs)
    mine = {("V", n.lower()): w for n, w in ours["voltages"].items()} | {("A", n.lower()): w for n, w in ours["currents"].items()}
    peaks = {key: max(map(abs, wave)) for key, wave in theirs.items()}
    worst, moved = (0.0, ""), False
    for k in range(count):
        here = {key: wave[k] for key, wave in mine.items()}
        error, name = farthest(here, {key: wave[k] for key, wave in theirs.items()}, peaks)
        if error > NGSPICE_RELATIVE and stays(circuit, ours["values"][k], here, peaks):
            moved = True
            continue
        worst = max(worst, (error, f"{name} at {ours['values'][k]:.4g}"))
    if moved and worst[0] <= NGSPICE_RELATIVE:
        return None, "the two switch to another state at different points, and ours lasts", deck
    return *worst, deck


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 300
    with ProcessPoolExecutor(6) as pool:
        results = list(pool.map(check, range(count), chunksize=4))
    compared = sorted(r[0] for r in results if r[0] is not None)
    bad = [r for r in results if r[0] is not None and not r[0] <= NGSPICE_RELATIVE]
    for error, where, deck in bad:
        print(f"{100 * error:.2g}%: {where}\n{deck}")
    reasons = [r[1] for r in results if r[0] is None]
    print(f"{count} random DC sweeps of {POINTS + 1} points against ngspice {ngspice_version()}: {len(compared)} compared, {len(bad)} over "
          f"{100 * NGSPICE_RELATIVE:g}%, worst {100 * compared[-1]:.2g}%, median {100 * compared[len(compared) // 2]:.2g}%"
          + "".join(f"; {reasons.count(r)} not compared: {r}" for r in sorted(set(reasons))))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
