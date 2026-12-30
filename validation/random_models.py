#!/usr/bin/env python3
"""Tries Komvos on random controlled sources, real transistors, subcircuits and model files.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_models.py [HOW_MANY] (FIRST_SEED=1000 in front starts at other seeds)
Prints every circuit that Komvos refuses or where it differs by more than the limits of
validate.py, validate_transient.py and validate_ac.py, and exits with 1.

Each circuit is a tangle of resistors with two to four of these parts: a controlled source, a transistor with
the Early effect, falling gain and inside resistances, a subcircuit used once or twice, one that holds another, and a
part from a model file, written with random numbers in the style of a manufacturer. ngspice reads that file itself. So this
also compares what Komvos makes of a file with what the file says.
"""

import random
import sys
import tempfile
from functools import partial
from pathlib import Path

from make_reference import OPTIONS
from make_reference import read_raw as read_point
from ngspice_deck import current_name, is_added
from random_charge import STEPS, check_response, check_waves, of_ours, report, waves
from random_opamps import komvos, ngspice
from validate import NGSPICE_FLOOR, NGSPICE_RELATIVE
from validate_transient import NGSPICE_LIMIT


def make_circuit(seed, folder):
    pick = random.Random(seed)

    def value(low, high):
        return f"{10 ** pick.uniform(low, high):.3g}"

    def some(settings, chance=0.7):
        """The settings of a model, with some left out."""
        return " ".join(f"{name}={number}" for name, number in settings if pick.random() < chance)

    def bipolar(is_pnp):
        return some([("IS", value(-16, -13)), ("BF", value(1.3, 2.7)), ("BR", value(-0.5, 1)), ("VAF", value(1.2, 2.2)), ("VAR", value(0.8, 1.6)),
                     ("IKF", value(-3, -0.5)), ("IKR", value(-3, -0.5)), ("ISE", value(-16, -12.5)), ("NE", f"{pick.uniform(1.2, 2):.3g}"),
                     ("ISC", value(-16, -12.5)), ("NC", f"{pick.uniform(1.2, 2):.3g}"), ("NF", f"{pick.uniform(0.98, 1.05):.3g}"),
                     ("RB", value(0, 2)), ("RE", value(-2, 0)), ("RC", value(-1, 1)), ("CJE", value(-12, -10.5)), ("VJE", f"{pick.uniform(0.6, 0.9):.3g}"),
                     ("MJE", f"{pick.uniform(0.25, 0.5):.3g}"), ("CJC", value(-12, -10.5)), ("VJC", f"{pick.uniform(0.5, 0.8):.3g}"),
                     ("MJC", f"{pick.uniform(0.25, 0.5):.3g}"), ("FC", "0.5"), ("TF", value(-10, -8.5)), ("TR", value(-9, -7)),
                     ("XTF", value(-0.5, 1)), ("VTF", value(0.3, 1)), ("ITF", value(-2, 0))])

    stop = 10 ** pick.uniform(-6.5, -4.5)
    period = stop / 3
    supply = pick.choice([3.3, 5, 12])
    edge = period * 10 ** pick.uniform(-2.5, -1)
    source = pick.choice([f"SIN({supply / 2:g} {supply / 2:g} {1 / period:.6g})",
                          f"PULSE(0 {supply:g} {period / 10:.6g} {edge:.6g} {edge:.6g} {period / 3:.6g} {period:.6g})"])
    inner = [f"n{k}" for k in range(1, pick.randint(4, 6))]
    lines, models = [f"V1 supply 0 {supply}", f"RS supply vdd {value(0, 2)}", f"V2 in 0 {source} AC 1"], []
    count = 0
    for node in inner:
        for other in ["0", *pick.sample(["vdd", "in", *[n for n in inner if n != node]], pick.randint(1, 2))]:
            lines.append(f"R{(count := count + 1)} {node} {other} {value(2, 4.3)}")
    if pick.random() < 0.5:
        lines.append(f"C1 {' '.join(pick.sample(['0', *inner], 2))} {value(-11.5, -9)}")
    everywhere = ["0", "vdd", *inner]
    for k in range(1, pick.randint(2, 4) + 1):
        kind = pick.choice("EFGHQQQXNIII")
        if kind in "EFGH":
            # A voltage source needs a resistor behind it, or two of them could be joined. Small gains, or most tangles would oscillate.
            sign = pick.choice(["", "-"])
            a, b = pick.sample(everywhere, 2)
            lines.append(f"VM{k} {pick.choice(inner)} m{k} 0\nRM{k} m{k} 0 {value(2.5, 4)}")
            control = f"VM{k}" if kind in "FH" else " ".join(pick.sample(everywhere, 2))
            gain = value(-1, 0.3) if kind in "EF" else value(-5, -3.3) if kind == "G" else value(1, 2.7)
            if kind in "EH":
                lines += [f"{kind}{k} e{k} {a} {control} {sign}{gain}", f"RE{k} e{k} {b} {value(2, 3.5)}"]
            else:
                lines.append(f"{kind}{k} {a} {b} {control} {sign}{gain}")
        elif kind == "Q":
            pnp = pick.random() < 0.4
            lines += [f"Q{k} {' '.join(pick.sample(everywhere, 3))} X{k}", f".model X{k} {'PNP' if pnp else 'NPN'}({bipolar(pnp)})"]
        elif kind in "XN":
            inside = [f".subckt S{k} a b c", f"R1 a x {value(2, 4)}", f"D1 x b DS{k}", f"E1 y 0 x b {value(-1, 0.2)}", f"R2 y c {value(2, 4)}",
                      f"C1 x c {value(-11.5, -9.5)}", f"R3 c 0 {value(3, 5)}", f".model DS{k} D(IS={value(-15, -9)} RS={value(-1, 1)} CJO={value(-12, -10.5)})", ".ends"]
            name = f"S{k}"
            if kind == "N":
                name = f"T{k}"
                inside += [f".subckt T{k} a b c", f"X1 a m b S{k}", f"X2 m c a S{k}", f"R1 m 0 {value(3, 5)}", ".ends"]
            lines += [f"X{k} {' '.join(pick.sample(everywhere, 3))} {name}", *inside]
            if pick.random() < 0.4:
                lines.append(f"X{k}B {' '.join(pick.sample(everywhere, 3))} {name}")
        else:
            what = pick.choice(["D", "Q", "Q", "M", "S"])
            nodes = pick.sample(everywhere, 2 if what == "D" else 3)
            if what == "D":
                body = f"D({some([('IS', value(-15, -9)), ('N', f'{pick.uniform(1, 2):.3g}'), ('RS', value(-2, 0.5)), ('BV', value(1, 2)), ('IBV', value(-6, -3)), ('CJO', value(-12, -10)), ('VJ', '0.7'), ('M', '0.4'), ('TT', value(-9.5, -7.5)), ('EG', '1.11'), ('XTI', '3')])})"
            elif what == "Q":
                pnp = pick.random() < 0.4
                body = f"{'PNP' if pnp else 'NPN'}({bipolar(pnp)} XTB=1.5)"
            else:
                pmos = pick.random() < 0.4
                body = (f"{'PMOS' if pmos else 'NMOS'}(LEVEL=1 VTO={'-' if pmos else ''}{pick.uniform(0.7, 3):.3g} KP={value(-5, -2)} "
                        + some([("LAMBDA", f"{pick.uniform(0, 0.03):.2g}"), ("RD", value(-1, 1)), ("RS", value(-2, 0)), ("IS", value(-15, -12)),
                                ("CBD", value(-12, -10.5)), ("PB", "0.8"), ("MJ", "0.5"), ("CGSO", value(-9, -6.5)), ("CGDO", value(-9.5, -7))]) + ")")
            if what == "S":  # as a power MOSFET is described: a circuit with sizes on the M line
                width = value(-4, -2)
                models.append(f"* made up\n.SUBCKT KM{k} 10 20 30\nM1 1 2 3 3 KMM{k} L=100u W={width}\nRG 20 2 {value(0, 1.5)}\nRD 10 1 {value(-2, 0)}\n"
                              f"RS 30 3 {value(-3, -1)}\nD1 3 1 KMD{k}\nCGD 2 1 {value(-11.5, -10)}\n.MODEL KMM{k} {body}\n"
                              f".MODEL KMD{k} D(IS={value(-14, -11)} RS={value(-2, -0.5)})\n.ENDS KM{k}\n")
            else:
                # A manufacturer breaks long lines.
                words = f".MODEL KM{k} {body}".split()
                broken = [" ".join(words[j:j + 6]) for j in range(0, len(words), 6)]
                models.append("* made up\n" + "\n+ ".join(broken) + "\n")
            lines.append(f"X{k} {' '.join(nodes)} KM{k}")
    if models:
        file = Path(folder, f"{seed}.lib")
        file.write_text("".join(models))
        lines.append(f".include {file}")
    return "\n".join(lines) + "\n", stop


def check_point(seed, folder):
    circuit, _ = make_circuit(seed, folder)
    deck = f"* seed {seed}\n{circuit}.end\n"
    ours = komvos(deck)
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], deck
    if any(d["code"] == "unrealistic" for d in ours["diagnostics"]):
        return None, "Komvos warned that nothing limits a current", deck
    theirs = ngspice(circuit, OPTIONS, "op", read_point)
    if theirs is None:
        return None, "ngspice found no solution", deck
    if any(d["code"] == "several-states" for d in ours["diagnostics"]):
        return None, "the circuit can rest in more than one state", deck
    worst = (0.0, "")
    for name, number in theirs.items():
        if is_added(name):
            continue
        error = abs(of_ours(ours, name) - number)
        if error > NGSPICE_FLOOR["A" if current_name(name) else "V"]:
            worst = max(worst, (error / abs(number), name))
    return *worst, deck


def check_transient(seed, folder):
    make = partial(make_circuit, folder=folder)
    error, where, deck = check_waves(seed, make)
    if error is not None and NGSPICE_LIMIT < error < float("inf"):
        # Some tangles snap from one state to another in picoseconds. A point on that edge says nothing about accuracy, if both snap at the
        # same time. So those are counted apart, and only if everything agrees within a hundred-thousandth of the run.
        circuit, stop = make(seed)
        if waves(circuit, stop, 8 * STEPS, window=1e-5 * stop)[0] <= NGSPICE_LIMIT:
            return None, "a point fell on a sudden jump, which both make at the same time", deck
    return error, where, deck


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    with tempfile.TemporaryDirectory() as folder:
        make = partial(make_circuit, folder=folder)
        return report("Random controlled sources, real transistors, subcircuits and model files", count,
                      (("DC", partial(check_point, folder=folder), NGSPICE_RELATIVE), ("transient", partial(check_transient, folder=folder), NGSPICE_LIMIT),
                       ("AC", partial(check_response, make=make), NGSPICE_RELATIVE)))


if __name__ == "__main__":
    sys.exit(main())
