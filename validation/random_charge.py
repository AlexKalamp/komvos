#!/usr/bin/env python3
"""Tries Komvos on randomly wired circuits whose diodes, transistors and MOSFETs store charge.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_charge.py [HOW_MANY]
Prints every circuit that Komvos refuses or where it differs by more than the limits of
validate_transient.py and validate_ac.py, and exits with 1.

Transient: a chain of resistors with a pulse or a sine, capacitors, a coil at times, and one to four
diodes, transistors and MOSFETs, on a scale of nanoseconds to microseconds, where charge matters. One in
five of them stores none.
AC: the same circuits, from 1 kHz to 1 GHz.
"""

import random
import re
import sys
from concurrent.futures import ProcessPoolExecutor

from make_ac_reference import read_raw as read_response
from make_reference import OPTIONS, ngspice_version
from make_transient_reference import OPTIONS as TRANSIENT_OPTIONS
from make_transient_reference import read_raw as read_waves
from ngspice_deck import current_name, for_ngspice, is_added
from random_circuits import SAME
from random_opamps import komvos, ngspice
from validate import NGSPICE_FLOOR, NGSPICE_RELATIVE
from validate_transient import FLOOR, JUMP_WINDOW, NGSPICE_LIMIT, interpolate

STEPS = 50000
SWEEP = "ac dec 7 1k 1g"


def make_circuit(seed):
    pick = random.Random(seed)

    def value(low, high):
        return f"{10 ** pick.uniform(low, high):.3g}"

    stop = 10 ** pick.uniform(-6.5, -4.5)
    period = stop / 3
    supply = pick.choice([3.3, 5, 12])
    edge = period * 10 ** pick.uniform(-2.5, -1)
    source = pick.choice([
        f"SIN({supply / 2:g} {supply:g} {1 / period:.6g})",
        f"PULSE({-supply:g} {supply:g} {period / 10:.6g} {edge:.6g} {edge:.6g} {period / 3:.6g} {period:.6g})",
        f"PULSE(0 {supply:g} {period / 10:.6g} {edge:.6g} {edge:.6g} {period / 3:.6g} {period:.6g})",
    ])
    inner = [f"n{k}" for k in range(1, pick.randint(3, 5))]
    # Without resistance in the supply, a junction across it would carry an absurd current.
    lines = [f"V1 supply 0 {supply}", f"RS supply vdd {value(0, 2)}", f"V2 in 0 {source} AC 1"]
    count = 0
    for node in inner:
        for other in ["0", *pick.sample(["vdd", "in", *[n for n in inner if n != node]], pick.randint(1, 2))]:
            lines.append(f"R{(count := count + 1)} {node} {other} {value(1.5, 4.5)}")
    for k in range(pick.randint(0, 2)):
        a, b = pick.sample(["0", *inner], 2)
        lines.append(f"C{k + 1} {a} {b} {value(-11.5, -8.5)}")
    if pick.random() < 0.3:
        a, b = pick.sample(["0", *inner], 2)
        lines += [f"L1 {a} x1 {value(-6.5, -4)}", f"R0 x1 {b} {value(0, 2)}"]
    for k in range(1, pick.randint(1, 4) + 1):
        kind = pick.choice("DDQM")
        nodes = pick.sample(["0", "vdd", *inner], 2 if kind == "D" else 3)
        if kind == "D":
            lines += [f"D{k} {' '.join(nodes)} X{k}", f".model X{k} D(IS={value(-15, -9)} N={pick.uniform(1, 2):.3g} TT={value(-9.5, -6.5)} "
                      f"CJO={value(-12, -10)} VJ={pick.uniform(0.4, 1):.3g} M={pick.uniform(0.2, 0.6):.3g})"]
        elif kind == "Q":
            lines += [f"Q{k} {' '.join(nodes)} X{k}", f".model X{k} NPN(IS={value(-16, -13)} BF={value(1, 2.5)} BR={value(-0.5, 1)} TF={value(-10, -8.5)} "
                      f"TR={value(-9, -7)} CJE={value(-12, -10.5)} CJC={value(-12, -10.5)} VJE=0.7 MJE=0.4 VJC=0.6 MJC=0.3)"]
        else:
            sign, name = pick.choice([("", "NMOS"), ("-", "PMOS")])
            lines += [f"M{k} {' '.join(nodes)} {nodes[2]} X{k}", f".model X{k} {name}(VTO={sign}{pick.uniform(0.5, 3):.3g} KP={value(-4, -1)} "
                      f"LAMBDA={pick.uniform(0, 0.03):.2g} CGS={value(-12, -9.5)} CGD={value(-12.5, -10.5)})"]
        if pick.random() < 0.2:  # as in drawings from before charge was added, mixed with new parts
            lines[-1] = re.sub(r" (TT|CJO|VJ|M|TF|TR|CJE|CJC|VJE|MJE|VJC|MJC|CGS|CGD)=[^ )]+", "", lines[-1])
    return "\n".join(lines) + "\n", stop


def waves(circuit, stop, steps):
    """The worst difference as a share of the range, or a reason why there is none."""
    ours = komvos(f"{circuit}.tran {stop / 100:g} {stop:.17g}\n")
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"]
    if any(d["code"] == "unrealistic" for d in ours["diagnostics"]):
        return None, "Komvos warned that nothing limits a current"
    theirs = ngspice(for_ngspice(circuit, edge=1e-6 * stop), TRANSIENT_OPTIONS, f"tran {stop / 2000:g} {stop:.17g} 0 {stop / steps:g}", read_waves)
    if theirs is None or theirs["time"][-1] < 0.999 * stop:
        return None, "ngspice did not finish"
    times, worst = theirs.pop("time"), (0.0, "")
    # At the instant when a switch flips, the voltages jump. See validate_transient.py.
    flips = [float(t) for pair in re.findall(r" AT=(\S+)|^\.change (\S+)", circuit, re.M) for t in pair if t]
    for name, wave in theirs.items():
        if is_added(name):
            continue
        part = current_name(name)
        mine = ours["currents"][part.upper()] if part else ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        spread, largest = max(wave) - min(wave), max(abs(max(wave)), abs(min(wave)))
        if spread <= FLOOR["A" if part else "V"]:
            continue
        for k in range(20, len(times), 53):
            if any(abs(times[k] - flip) < JUMP_WINDOW * stop for flip in flips):
                continue
            error = abs(interpolate(ours["times"], mine, times[k]) - wave[k])
            if error > SAME * largest:
                worst = max(worst, (error / spread, f"{name} at {times[k]:.4g} s"))
    return worst


def check_waves(seed):
    circuit, stop = make_circuit(seed)
    worst = waves(circuit, stop, STEPS)
    # A mismatch only counts if ngspice repeats it with finer steps.
    if worst[0] is not None and NGSPICE_LIMIT < worst[0] < float("inf"):
        worst = waves(circuit, stop, 8 * STEPS)
    return *worst, f"* seed {seed}\n{circuit}.tran {stop / 100:g} {stop:.17g}\n"


def check_response(seed):
    circuit, _ = make_circuit(seed)
    deck = f"* seed {seed}\n{circuit}.{SWEEP}\n"
    ours = komvos(deck)
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck
    theirs = ngspice(for_ngspice(circuit), OPTIONS, SWEEP, read_response)
    if theirs is None:
        return None, "ngspice found no solution", deck
    if any(d["code"] == "several-states" for d in ours["diagnostics"]):
        return None, "the circuit can rest in more than one state", deck
    theirs.pop("frequency")
    worst = (0.0, "")
    for name, wave in theirs.items():
        if is_added(name):
            continue
        part = current_name(name)
        mine = ours["currents"][part.upper()] if part else ours["voltages"][re.sub(r"^v\((\w+)\)$", r"\1", name)]
        for f, a, b in zip(ours["frequencies"], mine, wave):
            error, size = abs(complex(*a) - complex(*b)), abs(complex(*b))
            if error > NGSPICE_FLOOR["A" if part else "V"]:
                worst = max(worst, (error / size, f"{name} at {f:.3g} Hz"))
    return *worst, deck


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    ok, summary = True, []
    for title, check, limit in (("transient", check_waves, NGSPICE_LIMIT), ("AC", check_response, NGSPICE_RELATIVE)):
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
    print(f"Random circuits that store charge, against ngspice {ngspice_version()}")
    print("\n".join(summary))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
