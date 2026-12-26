#!/usr/bin/env python3
"""Changes parts of randomly wired circuits while they run: resistors, sources, switches and sliders.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_live.py [HOW_MANY]
Prints every circuit that Komvos refuses or where it differs by more than the limit of
validate_transient.py, and exits with 1.

The circuits are those of random_charge.py and random_parts.py in turn, with one to six changes each.
"""

import random
import re
import sys
from concurrent.futures import ProcessPoolExecutor

import random_charge
import random_parts
from make_reference import ngspice_version
from validate_transient import NGSPICE_LIMIT

ORIGINAL = {0: random_charge.make_circuit, 1: random_parts.make_circuit}


def make_circuit(seed):
    circuit, stop = ORIGINAL[seed % 2](seed)
    circuit = re.sub(r" AT=\S+", "", circuit)  # by hand instead
    pick = random.Random(f"changes {seed}")
    resistors = re.findall(r"(?m)^(R\d+) \S+ \S+ (\S+)$", circuit)
    switches = re.findall(r"(?m)^(S\d+) ", circuit)
    sine = re.search(r"(?m)^V2 in 0 SIN\((\S+) (\S+) (\S+)\)", circuit)
    supply = float(re.search(r"(?m)^V1 supply 0 (\S+)", circuit)[1])
    changes = []
    for _ in range(pick.randint(1, 6)):
        kind = pick.choice(["R", "R", "V", *(["S"] * 3 if switches else []), *(["SIN"] if sine else []), "POT"])
        time = f"{stop * pick.uniform(0.02, 0.95):.4g}"
        if kind == "R":
            name, ohms = pick.choice(resistors)
            changes.append(f"{name}={float(ohms) * 10 ** pick.uniform(-1, 1):.3g}")
        elif kind == "V":
            changes.append(f"V1={supply * pick.uniform(0, 1.5):.3g}")
        elif kind == "S":
            changes.append(f"{pick.choice(switches)}={pick.choice(['OPEN', 'CLOSED'])}")
        elif kind == "SIN":
            changes.append(f"V2=SIN({float(sine[1]) * pick.uniform(0, 1.5):.3g} {float(sine[2]) * pick.uniform(0, 1.5):.3g} {sine[3]})")
        else:
            one, other = pick.sample([name for name, _ in resistors], 2)
            changes.append(f"POT({one},{other})={pick.uniform(5, 95):.3g}")
        changes[-1] = f".change {time} {changes[-1]}"
    return circuit + "\n".join(changes) + "\n", stop


def check_waves(seed):
    random_charge.make_circuit = make_circuit
    return random_charge.check_waves(seed)


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    with ProcessPoolExecutor(6) as pool:
        results = list(pool.map(check_waves, range(count)))
    compared = sorted(r[0] for r in results if r[0] is not None)
    bad = [r for r in results if r[0] is not None and not r[0] <= NGSPICE_LIMIT]
    for error, where, deck in bad:
        print(f"{100 * error:.2g}%: {where}\n{deck}")
    reasons = [r[1] for r in results if r[0] is None]
    print(f"Random circuits that change while they run, against ngspice {ngspice_version()}")
    print(f"{count} circuits: {len(compared)} compared, {len(bad)} over {100 * NGSPICE_LIMIT:g}%, worst {100 * compared[-1]:.2g}%, "
          f"median {100 * compared[len(compared) // 2]:.2g}%" + "".join(f", {reasons.count(r)} not compared because {r}" for r in sorted(set(reasons))))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
