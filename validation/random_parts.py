#!/usr/bin/env python3
"""Tries Komvos on randomly wired circuits with the parts pack: PNP transistors, Zener diodes and
series resistance, switches that flip, and coupled coils.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_parts.py [HOW_MANY]
Prints every circuit that Komvos refuses or where it differs by more than the limits of
validate.py, validate_transient.py and validate_ac.py, and exits with 1.
"""

import random
import re
import sys
from concurrent.futures import ProcessPoolExecutor

import random_charge
from make_reference import OPTIONS, ngspice_version
from make_reference import read_raw as read_point
from ngspice_deck import current_name, for_ngspice, is_added
from random_opamps import komvos, ngspice
from validate import NGSPICE_FLOOR, NGSPICE_RELATIVE
from validate_transient import NGSPICE_LIMIT


def make_circuit(seed):
    pick = random.Random(seed)

    def value(low, high):
        return f"{10 ** pick.uniform(low, high):.3g}"

    stop = 10 ** pick.uniform(-4, -2)
    supply = pick.choice([5, 12, 24])
    source = pick.choice([f"SIN({supply / 3:g} {supply:g} {3 / stop:.6g})",
                          f"PULSE({-supply / 2:g} {supply:g} {stop / 20:.6g} {stop / 200:.6g} {stop / 200:.6g} {stop / 8:.6g} {stop / 3:.6g})"])
    inner = [f"n{k}" for k in range(1, pick.randint(3, 5))]
    # Without resistance in the supply, a junction across it would carry an absurd current.
    lines = [f"V1 supply 0 {supply}", f"RS supply vdd {value(0.5, 2)}", f"V2 in 0 {source} AC 1"]
    count = 0
    for node in inner:
        for other in ["0", *pick.sample(["vdd", "in", *[n for n in inner if n != node]], pick.randint(1, 2))]:
            lines.append(f"R{(count := count + 1)} {node} {other} {value(2, 4.5)}")
    for k in range(pick.randint(0, 2)):
        a, b = pick.sample(["0", *inner], 2)
        lines.append(f"C{k + 1} {a} {b} {value(-8.5, -6)}")
    for k in range(1, pick.randint(1, 3) + 1):
        kind = pick.choice("PNZZ")
        if kind == "Z":
            a, b = pick.sample(["0", "vdd", *inner], 2)
            lines += [f"D{k} {a} {b} X{k}", f".model X{k} D(IS={value(-14, -10)} N={pick.uniform(1, 2):.3g} RS={value(-1, 1.5)} "
                      f"BV={pick.uniform(2.4, 12):.3g} IBV={value(-3.5, -2)})"]
        else:
            nodes = pick.sample(["0", "vdd", *inner], 3)
            lines += [f"Q{k} {' '.join(nodes)} X{k}", f".model X{k} {'PNP' if kind == 'P' else 'NPN'}(IS={value(-16, -13)} BF={value(1, 2.5)} BR={value(-0.5, 1)})"]
    for k in range(1, pick.randint(0, 2) + 1):
        a, b = pick.sample(["0", "vdd", *inner], 2)
        flips = f" AT={stop * pick.uniform(0.1, 0.8):.4g}" if pick.random() < 0.7 else ""
        lines.append(f"S{k} {a} {b} {pick.choice(['OPEN', 'CLOSED'])}{flips} RON={value(0, 2)} ROFF={value(5, 8)}")
    if pick.random() < 0.6:
        # Every winding has a resistor beside it, so that a switch or diode never leaves its current without a path.
        a, b = pick.sample(["0", *inner], 2)
        count = pick.choice([2, 2, 3])
        lines += [f"L1 {a} {b} {value(-3.5, -1)} RS={value(0, 1.5)}", f"R91 {a} {b} {value(3, 4)}"]
        for k in range(2, count + 1):
            ends = pick.choice([f"0 w{k}", f"w{k} 0", f"w{k} {pick.choice(inner)}"])
            lines += [f"L{k} {ends} {value(-3.5, -1)} RS={value(0, 1.5)}", f"R9{k} {ends} {value(2, 4)}"]
        # With the same k for every pair, any value from 0 to 1 is possible.
        k = f"{1 - 10 ** pick.uniform(-3, -0.3):.4g}"
        lines += [f"K{i}{j} L{i} L{j} {k}" for i in range(1, count + 1) for j in range(i + 1, count + 1)]
    return "\n".join(lines) + "\n", stop


def check_point(seed):
    circuit, _ = make_circuit(seed)
    ours = komvos(circuit)
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], circuit
    if any(d["code"] == "several-states" for d in ours["diagnostics"]):
        return None, "the circuit can rest in more than one state", circuit
    # At one point there is nothing to sweep, so the reader is another.
    theirs = ngspice(for_ngspice(circuit), OPTIONS, "op", read_point)
    if theirs is None:
        return None, "ngspice found no solution", circuit
    worst = (0.0, "")
    for name, b in theirs.items():
        if is_added(name):
            continue
        part = current_name(name)
        a = ours["currents"][part.upper()] if part else ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        if abs(a - b) > NGSPICE_FLOOR["A" if part else "V"]:
            worst = max(worst, (abs(a - b) / abs(b), name))
    return *worst, circuit


# The comparisons are the same as for charge.
def check_waves(seed):
    random_charge.make_circuit = make_circuit
    return random_charge.check_waves(seed)


def check_response(seed):
    # AC takes the starting position, so leave out when a switch flips. ngspice then gets a plain resistor:
    # its controlled switch, though set to ON, does not conduct in AC as it does in DC.
    circuit, stop = make_circuit(seed)
    random_charge.make_circuit = lambda _: (re.sub(r" AT=\S+", "", circuit), stop)
    return random_charge.check_response(seed)


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    ok, summary = True, []
    for title, check, limit in (("DC", check_point, NGSPICE_RELATIVE), ("transient", check_waves, NGSPICE_LIMIT), ("AC", check_response, NGSPICE_RELATIVE)):
        with ProcessPoolExecutor(6) as pool:
            results = list(pool.map(check, range(count)))
        compared = sorted(r[0] for r in results if r[0] is not None)
        bad = [r for r in results if r[0] is not None and not r[0] <= limit]
        for error, where, deck in bad:
            print(f"{title}, {100 * error:.2g}%: {where}\n{deck}")
        ok &= not bad
        reasons = [r[1] for r in results if r[0] is None]
        summary.append(f"{count} {title} circuits: {len(compared)} compared, {len(bad)} over {100 * limit:g}%, worst {100 * compared[-1]:.2g}%, "
                       f"median {100 * compared[len(compared) // 2]:.2g}%" + "".join(f", {reasons.count(r)} not compared because {r}" for r in sorted(set(reasons))))
    print(f"Random circuits with PNP transistors, breakdown, switches and transformers, against ngspice {ngspice_version()}")
    print("\n".join(summary))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
