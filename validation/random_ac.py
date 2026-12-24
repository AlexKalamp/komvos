#!/usr/bin/env python3
"""Compares Komvos with ngspice on the frequency response of randomly generated circuits.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated. Odd
seeds have diodes or transistors. Usage: python3 validation/random_ac.py [HOW_MANY]
Exits with 1 if Komvos refuses a circuit without a good reason or differs by more
than the limit of validate_ac.py, and prints that circuit.
"""

import json
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_ac_reference import read_raw
from make_reference import OPTIONS, ngspice_version
from random_circuits import KOMVOS, make_circuit
from validate import NGSPICE_FLOOR, NGSPICE_RELATIVE

SWEEP = "ac dec 7 10 10meg"


def compare(seed):
    """Returns (worst relative error, where, circuit), or (None, reason, circuit)."""
    junctions = seed % 2 == 1
    circuit, _ = make_circuit(seed, junctions)
    lines = circuit.splitlines()
    lines[0] = " ".join(lines[0].split()[:3]) + f" DC {seed % 11 - 3} AC 1 {seed % 360}"
    circuit = "\n".join(lines) + "\n"
    deck = f"{circuit}.{SWEEP}\n"
    ours = json.loads(subprocess.run([KOMVOS, "--json", "-"], input=deck, capture_output=True, text=True, timeout=30).stdout)
    codes = {d["code"] for d in ours["diagnostics"]}
    if "unrealistic" in codes:
        return None, "Komvos warned that a junction has nothing to limit its current", deck
    if "voltage-source-loop" in codes:
        return None, "two coils in parallel, which have no single DC solution", deck
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck
    options = OPTIONS + ("" if junctions else " noopac")
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(
            f"seed {seed}\n{circuit}{options}\n.control\nset filetype=ascii\n{SWEEP}\nwrite out.raw\nquit\n.endc\n.end\n")
        try:
            subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, timeout=10)
            answer = read_raw(Path(folder, "out.raw"))
        except (subprocess.TimeoutExpired, FileNotFoundError):
            return None, "ngspice found no solution", deck
    if len(answer.pop("frequency")) != len(ours["frequencies"]):
        return None, "ngspice found no solution", deck
    worst = (0.0, "", deck)
    for name, theirs in answer.items():
        current = re.fullmatch(r"i\((\w+)\)|(\w+)#branch", name)
        mine = ours["currents"][(current[1] or current[2]).upper()] if current else ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        for f, a, b in zip(ours["frequencies"], mine, theirs):
            error, size = abs(complex(*a) - complex(*b)), abs(complex(*b))
            if error > NGSPICE_FLOOR["A" if current else "V"] and error / size > worst[0]:
                worst = (error / size, f"{name} at {f:.3g} Hz", deck)
    return worst


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 400
    with ThreadPoolExecutor(6) as pool:
        results = list(pool.map(compare, range(count)))
    compared = sorted((r for r in results if r[0] is not None), key=lambda r: r[0], reverse=True)
    bad = [r for r in compared if not r[0] <= NGSPICE_RELATIVE]
    for error, where, deck in bad:
        print(f"{100 * error:.2g}%: {where}\n{deck}")
    print(f"{count} random AC circuits against ngspice {ngspice_version()}: {len(compared)} compared, {len(bad)} over "
          f"{100 * NGSPICE_RELATIVE:g}%, worst {compared[0][0]:.1e}, median {compared[len(compared) // 2][0]:.1e}")
    for reason in sorted({r[1] for r in results if r[0] is None}):
        print(f"  {sum(r[1] == reason for r in results)} not compared: {reason}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
