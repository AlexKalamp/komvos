#!/usr/bin/env python3
"""Tries Komvos on random formulas, settings, tables and controlled switches.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_formulas.py [HOW_MANY] (FIRST_SEED=1000 in front starts at other seeds)
Prints every circuit that Komvos refuses or where it differs by more than the limits of
validate.py, validate_transient.py and validate_ac.py, and exits with 1.

Each circuit is a tangle of resistors with two to four of these: a source of our own that follows a random formula, and a part
from a model file whose settings, functions, formulas, tables and polynomials are random. Often that part sits inside another, which
gives it other settings. ngspice reads the file itself. No formula jumps: one that does can have no answer at all.

Five things are left out, because ngspice 47 differs there from what PSpice's manual says and Komvos does. It rounds the corners of
"E1 a b TABLE", but not those of the function TABLE. That one goes on past its ends, where PSpice holds the last value, so here
both ends are flat. It halves and doubles an ISWITCH evenly between off and on, and not
along the curve of VSWITCH. It takes PWR and PWRS of a negative number to a broken power for 0. And over frequency it gives a
half-open VSWITCH the wrong sign. The circuits 61 (AC) and 105, 106 and 108 (DC) and the native tests cover them with exact formulas.
"""

import random
import re
import sys
import tempfile
from functools import partial
from pathlib import Path

import random_models
from make_reference import OPTIONS
from make_reference import read_raw as read_point
from ngspice_deck import is_added
from make_ac_reference import read_raw as read_response
from random_charge import STEPS, check_response, of_ours, report, waves
from random_models import check_transient
from random_opamps import komvos, ngspice
from validate import NGSPICE_RELATIVE
from validate_transient import NGSPICE_LIMIT

CURVE = 5e-4
STEP = 1e-4  # volts


def formula(pick, inputs, depth=2):
    """A formula without jumps, between -10 and 10 or so for inputs of some volts."""
    if depth == 0:
        return pick.choice([*inputs, *inputs, f"({pick.uniform(-2, 2):.3g})"])
    part = lambda: formula(pick, inputs, depth - 1)
    small = f"{pick.uniform(0.2, 1.5):.3g}"
    high = pick.uniform(0.5, 3)
    return pick.choice([
        lambda: f"({part()}+{part()})", lambda: f"({part()}-{small}*{part()})", lambda: f"(-({part()}))", lambda: f"(0.2*{part()}*{part()})",
        lambda: f"({part()}/(1+{part()}**2))", lambda: f"tanh({small}*{part()})", lambda: f"exp(-abs({part()}))", lambda: f"sqrt(1+{part()}**2)",
        lambda: f"log(2+{part()}**2)", lambda: f"sin({small}*{part()})", lambda: f"atan({part()})", lambda: f"min({part()},{part()})",
        lambda: f"max({part()},{small})", lambda: f"limit({part()},{-high:.3g},{high:.3g})", lambda: f"(0.3*pwrs({part()},2))", lambda: f"(0.3*pwr(abs({part()}),1.5))",
        lambda: (lambda x: f"if({x}>{high:.3g},{high:.3g}+0.1*({x}-{high:.3g}),{x})")(part()),
    ])()


def slopes_disagree(circuit):
    """Whether ngspice's own DC answers, with the input a little lower and higher, contradict its AC answer and confirm ours."""
    rest = float(re.search(r"^V2 in 0 \w+\((\S+)", circuit, re.M)[1])
    low, high = (ngspice(re.sub(r"(?m)^V2 in 0 .*", f"V2 in 0 {rest + d!r}", circuit), OPTIONS, "op", read_point) for d in (-STEP, STEP))
    slowly = "ac dec 1 1m 1m"
    theirs, ours = ngspice(circuit, OPTIONS, slowly, read_response), komvos(f"{circuit}.{slowly}\n")
    if not (low and high and theirs):
        return False
    worst_ours = worst_theirs = 0.0
    for name in low:
        if name.startswith("v(") and not is_added(name):
            slope = (high[name] - low[name]) / (2 * STEP)
            worst_ours = max(worst_ours, abs(complex(*of_ours(ours, name)[0]) - slope))
            worst_theirs = max(worst_theirs, abs(complex(*theirs[name][0]) - slope))
    return worst_ours < 1e-4 and worst_theirs > 10 * worst_ours


def check_ac(seed, make):
    error, where, deck = check_response(seed, make)
    if error is not None and NGSPICE_RELATIVE < error < float("inf") and slopes_disagree(make(seed)[0]):
        return None, "ngspice's answer contradicts the slope between its own DC answers, which confirms ours", deck
    return error, where, deck


def make_circuit(seed, folder, switches=True):
    pick = random.Random(seed)

    def value(low, high):
        return f"{10 ** pick.uniform(low, high):.3g}"

    stop = 10 ** pick.uniform(-5.5, -3.5)
    period, supply = stop / 3, pick.choice([3.3, 5, 9])
    edge = period * 10 ** pick.uniform(-2, -1)
    source = pick.choice([f"SIN({supply / 2:g} {supply / 2:g} {1 / period:.6g})",
                          f"PULSE(0.1 {supply:g} {period / 10:.6g} {edge:.6g} {edge:.6g} {period / 3:.6g} {period:.6g})"])
    inner = [f"n{k}" for k in range(1, pick.randint(4, 6))]
    lines, models = [f"V1 supply 0 {supply}", f"RS supply vdd {value(0, 2)}", f"V2 in 0 {source} AC 1"], []
    count = 0
    for node in inner:
        for other in ["0", *pick.sample(["vdd", "in", *[n for n in inner if n != node]], pick.randint(1, 2))]:
            lines.append(f"R{(count := count + 1)} {node} {other} {value(2, 4)}")
    if pick.random() < 0.6:
        lines.append(f"C1 {' '.join(pick.sample(['0', *inner], 2))} {value(-10.5, -8.5)}")
    everywhere = ["0", "vdd", *inner]
    for k in range(1, pick.randint(2, 4) + 1):
        kind = pick.choice(["own", "own", "formula", "formula", "table", "polynomial", "resistor", "switch" if switches else "formula"])
        if kind == "own":
            a, b, c, d = (pick.choice(everywhere) for _ in range(4))
            inputs = [f"V({a})" if a != "0" else "V(in)", f"V({c},{d})" if len({c, d, "0"}) == 3 else "V(vdd)"]
            if pick.random() < 0.4:
                lines.append(f"VM{k} {pick.choice(inner)} m{k} 0\nRM{k} m{k} 0 {value(2.5, 4)}")
                inputs[1] = f"(1k*I(VM{k}))"
            a, b = pick.sample(everywhere, 2)
            if pick.random() < 0.5:
                lines.append(f"B{k} {a} {b} I={value(-5, -3)}*({formula(pick, inputs)})")
            else:
                lines.append(f"B{k} e{k} {a} V={formula(pick, inputs)}\nRE{k} e{k} {b} {value(2, 3.5)}")
            continue
        # Four pins: a and b are the output, c and d the input. The settings are SIZE and SHAPE, and TWICE follows from them.
        size, shape = pick.uniform(0.3, 2), pick.uniform(0.3, 2)
        inputs = ["V(c,d)", "V(d)", "V(a,b)", "SHAPE", "SIZE"]
        body = [f".param TWICE={{2*SIZE}} RATED={{fk{k}(SIZE,SHAPE)}}", "RC c 0 {1meg*SIZE}", "RD d 0 1meg"]
        if kind == "formula":
            text = formula(pick, [*inputs, "RATED", "TWICE"])
            if pick.random() < 0.5:
                body.append(f"G1 a b VALUE={{{value(-4.5, -3)}*({text})}}")
            else:
                body += [f"E1 y b VALUE = {{ {text} }}", f"R1 y a {{{value(2, 3.5)}*SIZE}}"]
        elif kind == "table":
            xs = sorted(pick.sample(range(-60, 61), pick.randint(3, 6)))
            ys = [f"{pick.uniform(-2, 2):.3g}" for _ in xs]
            points = ",".join(f"{x / 10:g},{y}" for x, y in zip([-1000, *xs, 1000], [ys[0], *ys, ys[-1]]))
            body += [f"E1 y b VALUE={{TABLE({pick.choice(inputs[:3])},{points})}}", f"R1 y a {{RATED*{value(2, 3.5)}}}"]
        elif kind == "polynomial":
            numbers = " ".join(f"{pick.uniform(-1, 1) / 10 ** (n > 2):.3g}" for n in range(pick.randint(3, 6)))
            body += [f"E1 y b POLY(2) (c,d) (a,b) {numbers}", f"R1 y a {{RATED*{value(2, 3.5)}}}"]
        elif kind == "resistor":
            body.append(f"R1 a b {{{value(2, 4)}*RATED*if(TWICE>SHAPE,1,SHAPE/TWICE)}}\nC1 a b {{{value(-11, -9)}*SIZE}}")
        else:
            on = pick.uniform(1, 3)
            body += ["S1 a b c d SM", f".model SM VSWITCH(RON={value(1.5, 2.5)} ROFF={value(4, 6)} VON={{{on:.3g}*SIZE}} VOFF={{{pick.uniform(-1, 0.8):.3g}*SIZE}})"]
        file = [f".func fk{k}(x,y) {{{pick.choice(['x*y/(x+y)', 'sqrt(x*y)', 'max(x,y)', '(x+2*y)/3'])}}}",
                f".subckt KP{k} a b c d PARAMS: SIZE={size:.3g} SHAPE={shape:.3g}", *body, ".ends"]
        name = f"KP{k}"
        if pick.random() < 0.5:
            name = f"KO{k}"
            file += [f".subckt KO{k} p q r s PARAMS: HOW={pick.uniform(0.5, 1.5):.3g}", f"R1 p x {value(1, 2)}", f"X1 x q r s KP{k} PARAMS: SIZE={{HOW*1.2}}",
                     *([f"X2 q x s r KP{k} PARAMS: SHAPE={{1/HOW}} SIZE={size:.3g}"] if pick.random() < 0.3 else []), ".ends"]
        models.append("\n".join(file) + "\n")
        lines.append(f"X{k} {' '.join(pick.sample(everywhere, 4))} {name}")
    # ngspice only starts in its PSpice mode, which has LIMIT and PWRS, if a file has a formula.
    models.append(".param unused={1+1}\n")
    file = Path(folder, f"{seed}{'' if switches else 'n'}.lib")
    file.write_text("* made up\n" + "".join(models))
    lines.append(f".include {file}")
    return "\n".join(lines) + "\n", stop


def answered(check, seed, make):
    """Runs a check, but does not count a circuit against us if ngspice finds no resting state for it either."""
    error, where, deck = check(seed, make)
    if error == float("inf") and ngspice(make(seed)[0], OPTIONS, "op", read_point) is None:
        return None, "neither found a solution", deck
    return error, where, deck


def check_waves(seed, make):
    circuit, stop = make(seed)
    if (first := waves(circuit, stop, STEPS))[0] is not None and NGSPICE_LIMIT < first[0] < float("inf"):
        # Between two of our points a straight line may be off by CURVE of the value: see TransientSettings::curve_tolerance. Where a
        # signal hardly moves, that is more than 1% of its movement.
        if waves(circuit, stop, STEPS, same=CURVE)[0] <= NGSPICE_LIMIT:
            return None, f"a ripple on a far larger value is off by less than {100 * CURVE:g}% of that value", ""
    return check_transient(seed, make)


def check_point(seed, make):
    """As in random_models.py. But formulas can feed back on themselves, and then a circuit has no answer or several."""
    error, where, deck = answered(random_models.check_point, seed, make)
    if error is None or error <= NGSPICE_RELATIVE or error == float("inf"):
        return error, where, deck
    circuit, _ = make(seed)
    # Tell ngspice to begin at our answer. It only stays there if that satisfies its equations too.
    ours = komvos(deck)["voltages"]
    start = "".join(f".nodeset v({name})={value!r}\n" for name, value in ours.items() if name != "0")
    theirs = ngspice(circuit + start, OPTIONS, "op", read_point)
    if theirs and all(abs(of_ours({"voltages": ours, "currents": {}}, name) - value) <= 1e-6 * max(1.0, abs(value))
                      for name, value in theirs.items() if name.startswith("v(") and not is_added(name)):
        return None, "ngspice stays at our answer too if it starts there: there are several", deck
    return error, where, deck


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 100
    with tempfile.TemporaryDirectory() as folder:
        make = partial(make_circuit, folder=folder)
        # Without switches over frequency: ngspice takes a half-open one with the wrong sign there. See validate_ac.py.
        return report("Random formulas, settings, tables and controlled switches", count,
                      (("DC", partial(check_point, make=make), NGSPICE_RELATIVE), ("transient", partial(answered, check_waves, make=make), NGSPICE_LIMIT),
                       ("AC", partial(answered, check_ac, make=partial(make, switches=False)), NGSPICE_RELATIVE)))


if __name__ == "__main__":
    sys.exit(main())
