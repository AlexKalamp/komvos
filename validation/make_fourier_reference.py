#!/usr/bin/env python3
"""Runs ngspice's own Fourier analysis on every circuit in validation/fourier and saves its answers.

Never edit the saved files by hand. Usage: python3 validation/make_fourier_reference.py [NAME...]

ngspice takes the last period, reads the wave at evenly spaced times, and prints the amplitude and phase of each
harmonic with six digits. By default it uses 200 times. We ask for 10000, or the edge of a pulse would be up to half a percent off.
"""

import hashlib
import json
import math
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_reference import ngspice_version
from make_transient_reference import OPTIONS
from ngspice_deck import current_name, for_ngspice, is_added, value

HERE = Path(__file__).resolve().parent
COUNT, GRID, STEPS_PER_PERIOD = 20, 10000, 10000


def run(circuit, version, finer=1):
    """finer: how many times more steps and reading times than usual."""
    text = circuit.read_text()
    frequency = value(re.search(r"(?im)^\.four\s+(\S+)", text).group(1))
    stop = value(re.search(r"(?im)^\.tran\s+\S+\s+(\S+)", text).group(1))
    body = for_ngspice(re.sub(r"(?im)^\.(end|tran.*|four.*)\s*$", "", text))
    step = 1 / frequency / STEPS_PER_PERIOD / finer
    # The first number is the print step, which also sets ngspice's first step. With a longer one it gave up on
    # 14-third-harmonic-picked-out right after the start.
    commands = (f"set nfreqs={COUNT + 1}\nset polydegree=1\nset fourgridsize={GRID * finer}\n"
                f"tran {step:.17g} {stop:.17g} 0 {step:.17g}\nfourier {frequency:.17g} all\nquit")
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"{circuit.stem}\n{body}\n{OPTIONS}\n.control\n{commands}\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=200)
    voltages, currents = {}, {}
    for part in done.stdout.split("Fourier analysis for ")[1:]:
        name = part.splitlines()[0].rstrip(":").lower()
        if is_added(name) or name in ("time", "all"):
            continue
        rows = re.findall(r"(?m)^\s*(\d+)\s+\S+\s+(\S+)\s+(\S+)\s+\S+\s+\S+\s*$", part)
        if len(rows) != COUNT + 1:
            raise RuntimeError(f"{circuit.name}: {len(rows)} harmonics of {name}")
        # The average, then amplitude and phase in degrees, where a sine that starts at time zero has phase 0.
        entry = {"average": float(rows[0][1]), "harmonics": [[float(size), float(phase)] for _, size, phase in rows[1:]]}
        if who := current_name(name):
            currents[who] = entry
        else:
            voltages[re.sub(r"^v\((\w+)\)$", r"\1", name)] = entry
    if not voltages:
        raise RuntimeError(f"ngspice failed on {circuit.name}:\n{done.stdout}{done.stderr}")
    return {"ngspice_version": version, "options": OPTIONS, "circuit_sha256": hashlib.sha256(text.encode()).hexdigest(),
            "grid": GRID * finer, "voltages": voltages, "currents": currents}


def complex_harmonics(entry):
    """As in fourier.hpp, where a cosine has phase 0."""
    return [entry["average"]] + [size * complex(math.cos(a := math.radians(phase - 90)), math.sin(a)) for size, phase in entry["harmonics"]]


def main():
    version = ngspice_version()
    circuits = [c for c in sorted((HERE / "fourier").glob("*.cir")) if not sys.argv[1:] or c.stem in sys.argv[1:]]
    (HERE / "fourier" / "reference").mkdir(exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        for circuit, result in zip(circuits, pool.map(lambda c: run(c, version), circuits)):
            (HERE / "fourier" / "reference" / f"{circuit.stem}.json").write_text(json.dumps(result) + "\n")
            print(f"{circuit.stem}: {', '.join([*result['voltages'], *result['currents']])}")
    print(f"ngspice version {version}")


if __name__ == "__main__":
    main()
