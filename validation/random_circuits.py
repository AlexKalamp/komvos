#!/usr/bin/env python3
"""Compares Komvos with ngspice on randomly generated transient circuits.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_circuits.py [HOW_MANY]
Exits with 1 if Komvos refuses a circuit or differs by more than 1% of a
waveform's range, and prints that circuit.
"""

import json
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_reference import ngspice_version
from make_transient_reference import OPTIONS, read_raw
from validate_transient import FLOOR, NGSPICE_LIMIT, interpolate

KOMVOS = Path(__file__).resolve().parent.parent / "build" / "komvos"


def make_circuit(seed):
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
    return "\n".join(lines) + "\n", stop


def compare(seed):
    """Returns (worst difference as a share of the range, where, circuit)."""
    circuit, stop = make_circuit(seed)
    deck = f"{circuit}.tran {stop / 100:g} {stop:.17g} uic\n"
    done = subprocess.run([KOMVOS, "--json", "-"], input=deck, capture_output=True, text=True, timeout=30)
    ours = json.loads(done.stdout)
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck
    commands = f"set filetype=ascii\ntran {stop / 2000:g} {stop:.17g} 0 {stop / 50000:g} uic\nwrite out.raw\nquit"
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"seed {seed}\n{circuit}{OPTIONS}\n.control\n{commands}\n.endc\n.end\n")
        subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, timeout=60)
        waves = read_raw(Path(folder, "out.raw"))
    times = waves.pop("time")
    worst = (0.0, "", deck)
    for name, theirs in waves.items():
        current = re.fullmatch(r"i\((\w+)\)|(\w+)#branch", name)
        if current:
            mine = ours["currents"][(current[1] or current[2]).upper()]
        else:
            mine = ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        spread = max(theirs) - min(theirs)
        if spread <= FLOOR["A" if current else "V"]:
            continue
        for k in range(20, len(times), 97):
            share = abs(interpolate(ours["times"], mine, times[k]) - theirs[k]) / spread
            if share > worst[0]:
                worst = (share, f"{name} at {times[k]:.3g} s", deck)
    return worst


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    with ThreadPoolExecutor(4) as pool:
        results = sorted(pool.map(compare, range(count)), key=lambda r: r[0], reverse=True)
    bad = [r for r in results if not r[0] <= NGSPICE_LIMIT]
    for share, where, deck in bad:
        print(f"{100 * share:.2g}%: {where}\n{deck}")
    print(f"{count} random circuits against ngspice {ngspice_version()}: {len(bad)} over {100 * NGSPICE_LIMIT:g}%, "
          f"worst {100 * results[0][0]:.2g}%, median {100 * results[count // 2][0]:.2g}%")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
