#!/usr/bin/env python3
"""Tries Komvos on randomly wired op-amp circuits.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_opamps.py [HOW_MANY] [--real]
--real: with random gain-bandwidth, slew rate, output resistance, current limit and offset.
Prints every circuit with a problem. Exits with 1 if an answer is wrong or a chain is
refused. A refused tangle is only counted: Komvos said that it found no solution.

DC: one to four op-amps, up to two diodes and a tangle of resistors. With positive
feedback such a circuit can have several solutions, and ngspice may pick another
than Komvos. So the answer is first put into the equations here: it has to be
a solution. Then it is compared with ngspice, and different ones are counted.
Transient: a chain of two to four textbook stages, compared with ngspice.
"""

import json
import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from math import expm1, tanh
from pathlib import Path

from exact import THERMAL
from make_reference import OPTIONS, ngspice_version
from make_reference import read_raw as read_point
from make_transient_reference import OPTIONS as TRANSIENT_OPTIONS
from make_transient_reference import read_raw as read_waves
from ngspice_deck import current_name, for_ngspice, is_added, mode
from validate_transient import JUMP_WINDOW, NGSPICE_LIMIT, nearest

KOMVOS = Path(os.environ.get("KOMVOS", Path(__file__).resolve().parent.parent / "build" / "komvos")).resolve()
MODELS = ".model DX D(IS=10f)\n"


def komvos(deck):
    done = subprocess.run([KOMVOS, "--json", "-"], input=deck, capture_output=True, text=True, timeout=60)
    return json.loads(done.stdout)


def compared_only(deck):
    """A line that keeps ngspice from writing down the nodes inside parts. Formulas have many, and the files would fill the memory."""
    nodes, currents, depth = {}, [], 0
    for line in deck.splitlines():
        words = line.split()
        depth += line.lower().startswith(".subckt")
        if depth == 0 and words and words[0][0] in "vVrRcClLbB":
            nodes |= {f"v({n})": None for n in words[1:3] if n != "0" and "_added" not in n}
            if words[0][0] in "vVlL" or words[0][0] in "bB" and words[3].upper().startswith("V"):
                currents.append(f"i({words[0]})")
        depth -= line.lower().startswith(".ends")
    return "".join(f".save {name}\n" for name in [*nodes, *currents])


def ngspice(circuit, options, command, read, edge=1e-9, log=None):
    """edge: see for_ngspice, which this applies to the circuit. log: a list that gets what ngspice says."""
    deck = for_ngspice(circuit, edge)
    if mode(circuit):
        deck += compared_only(deck)
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"random\n{deck}{options}\n.control\nset filetype=ascii\n{command}\nwrite out.raw\nquit\n.endc\n.end\n")
        try:
            done = subprocess.run(["ngspice", "-n", *mode(circuit), "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=20)
            if log is not None:
                log.append(done.stdout + done.stderr)
            return read(Path(folder, "out.raw"))
        except (subprocess.TimeoutExpired, FileNotFoundError):
            return None


def real_numbers(pick):
    """What a real op-amp falls short of. Some are left out."""
    out = {}
    if pick.random() < 0.8:
        out["GBW"] = 10 ** pick.uniform(5.5, 7)
        if pick.random() < 0.8:
            out["SR"] = 10 ** pick.uniform(5.3, 7.3)
    if pick.random() < 0.8:
        out["ROUT"] = 10 ** pick.uniform(1, 2.5)
        if pick.random() < 0.8:
            out["IMAX"] = 10 ** pick.uniform(-2.3, -1)
    if pick.random() < 0.8:
        out["VOS"] = pick.uniform(-5e-3, 5e-3)
    return {name: float(f"{number:.4g}") for name, number in out.items()}


def written(numbers):
    return "".join(f" {name}={number:g}" for name, number in numbers.items())


def tangle(seed, real=False):
    pick = random.Random(seed)
    count = pick.randint(1, 4)
    outputs, inner = [f"o{k}" for k in range(count)], [f"n{k}" for k in range(pick.randint(2, 6))]
    gain, high = 10 ** pick.uniform(3, 6), pick.choice([5, 12, 15])
    low = pick.choice([0, -high])
    parts = [("V1", "in", "0", pick.uniform(-10, 10)), ("V2", "ref", "0", pick.uniform(-3, 3))]
    nodes = ["0", "in", "ref", *outputs, *inner]
    ohms = 0
    for node in inner:  # two or three resistors at every inner node, so that none floats
        for other in pick.sample([n for n in nodes if n != node], pick.randint(2, 3)):
            ohms += 1
            parts.append((f"R{ohms}", node, other, 10 ** pick.uniform(2.5, 5)))
    # Give every inner node a sure path to ground.
    parts += [(f"RG{k}", node, "0", 10 ** pick.uniform(4, 6)) for k, node in enumerate(inner)]
    for k in range(pick.randint(0, 2)):
        parts.append((f"D{k}", *pick.sample([*outputs, *inner], 2), None))
    amplifiers = [(f"X{k}", *pick.sample([n for n in nodes if n != "0"], 2), out) for k, out in enumerate(outputs)]
    text = "".join(f"{name} {a} {b} {'DX' if value is None else f'{value:.6g}'}\n" for name, a, b, value in parts)
    text += "".join(f"{' '.join(x)} amp\n" for x in amplifiers)
    text += f"{MODELS}.model amp OPAMP(GAIN={gain:.6g} LOW={low} HIGH={high}{written(numbers := real_numbers(pick) if real else {})})\n"
    return text, parts, amplifiers, (float(f"{gain:.6g}"), low, high, numbers)


def error_in_equations(result, parts, amplifiers, model):
    """The largest current or voltage by which the answer misses the circuit's equations."""
    v = {"0": 0.0, **result["voltages"]}
    gain, low, high, numbers = model
    ohms, most = numbers.get("ROUT", 0.0), numbers.get("IMAX", 0.0)
    middle, half = (high + low) / 2, (high - low) / 2
    left = dict.fromkeys(v, 0.0)
    worst = 0.0
    for name, a, b, value in parts:
        if name[0] == "V":
            worst = max(worst, abs(v[a] - v[b] - float(f"{value:.6g}")))
            i = result["currents"][name]
        elif name[0] == "R":
            i = (v[a] - v[b]) / float(f"{value:.6g}")
        else:
            i = 1e-14 * expm1((v[a] - v[b]) / float(THERMAL)) + 1e-12 * (v[a] - v[b])
        left[a] += i
        left[b] -= i
    for name, plus, minus, out in amplifiers:
        wanted = middle + half * tanh(gain * (v[plus] - v[minus] + numbers.get("VOS", 0.0)) / half)
        if most:
            drop = wanted - v[out]
            worst = max(worst, 1e3 * abs(result["currents"][name] + most * tanh(drop / ohms / most) + 1e-12 * drop))
        else:
            worst = max(worst, abs(v[out] - ohms * result["currents"][name] - wanted))
        left[out] += result["currents"][name]
    del left["0"]
    return max(worst, *(1e3 * abs(i) for i in left.values()))  # 1 mA counts as 1 V


def check_point(seed, real=False):
    circuit, *details = tangle(seed, real)
    result = komvos(circuit)
    codes = {d["code"] for d in result["diagnostics"]}
    if "unrealistic" in codes:
        return "solved with a warning about an absurd current", None
    if result["status"] == "failed":
        return "refused", f"{result['diagnostics'][0]['message']}\n{circuit}"
    if not error_in_equations(result, *details) <= 1e-6:
        return "wrong", f"misses the equations by {error_in_equations(result, *details):.2g}\n{circuit}"
    answer = ngspice(circuit, OPTIONS, "op", read_point)
    if answer is None:
        return "right where ngspice found no solution", None
    same = all(abs(result["voltages"][name] - value) <= 1e-3 * max(1.0, abs(value))
               for name, value in ((n.removeprefix("v(").removesuffix(")"), x) for n, x in answer.items()) if name in result["voltages"])
    return ("right and the same as ngspice" if same else "right where ngspice found another solution"), None


# The Schmitt trigger switches at 0.21 V +- 0.12 V. The sources start outside that, or it
# could start in either state and both programs would be right.
STAGES = {
    "inverting": "R{k}a {a} m{k} 1k\nR{k}b m{k} {b} {r}\nX{k} 0 m{k} {b} amp\n",
    "non-inverting": "R{k}a m{k} 0 1k\nR{k}b m{k} {b} {r}\nX{k} {a} m{k} {b} amp\n",
    "low-pass": "R{k}a {a} m{k} 1k\nR{k}b m{k} {b} {r}\nC{k} m{k} {b} {c}\nX{k} 0 m{k} {b} amp\n",
    "high-pass": "C{k} {a} p{k} {c}\nR{k}a p{k} 0 10k\nX{k} p{k} {b} {b} amp\n",
    "rectifier": "X{k} {a} {b} d{k} amp\nD{k} d{k} {b} DX\nR{k}a {b} 0 10k\n",
    "comparator": "R{k}a {a} c{k} 1k\nR{k}b c{k} 0 10k\nX{k} c{k} ref {b} amp\n",
    "schmitt": "R{k}a p{k} ref 10k\nR{k}b p{k} {b} 1meg\nX{k} p{k} {a} {b} amp\n",
}


def chain(seed, real=False):
    pick = random.Random(seed)
    stop = 3e-3
    source = pick.choice(["SIN(0.5 1 1k)", "SIN(-0.2 0.5 2k)", "PULSE(-1 1 0.1m 0.2m 0.3m 0.2m 1m)"])
    text, stages = f"V1 s0 0 {source}\nV2 ref 0 0.21\n", []
    for k in range(pick.randint(2, 4)):
        stages.append(pick.choice(list(STAGES)))
        text += STAGES[stages[-1]].format(k=k, a=f"s{k}", b=f"s{k + 1}", r=f"{10 ** pick.uniform(3, 4.3):.4g}", c=f"{10 ** pick.uniform(-8.5, -7):.4g}")
    return f"* {', '.join(stages)}\n{text}{MODELS}.model amp OPAMP(GAIN=100k LOW=-12 HIGH=12{written(real_numbers(pick)) if real else ''})\n", stop


def check_real_point(seed):
    return check_point(seed, True)


def check_real_waves(seed):
    return check_waves(seed, True)


def check_waves(seed, real=False):
    circuit, stop = chain(seed, real)
    # ngspice often begins real op-amps on the move, before they have come to rest. So start those at 0 V.
    uic = " uic" if real else ""
    result = komvos(f"{circuit}.tran 3u {stop:g}{uic}\n")
    if result["status"] == "failed":
        return "refused", f"{result['diagnostics'][0]['message']}\n{circuit}"
    waves = ngspice(circuit, TRANSIENT_OPTIONS, f"tran {stop / 2000:g} {stop:g} 0 {stop / (60000 if real else 30000):g}{uic}", read_waves)
    if waves is None or waves["time"][-1] < 0.999 * stop:
        return "not compared because ngspice did not finish", None
    times, worst = waves.pop("time"), (0.0, "")
    currents = {name.lower(): value for name, value in result["currents"].items()}
    for name, theirs in waves.items():
        if is_added(name):
            continue
        part = current_name(name)
        mine = currents[part] if part else result["voltages"][name.removeprefix("v(").removesuffix(")")]
        spread = max(theirs) - min(theirs)
        if spread <= (1e-9 if part else 1e-4):
            continue
        for k in range(20, len(times), 97):
            share = abs(nearest(result["times"], mine, times[k], JUMP_WINDOW * stop, theirs[k]) - theirs[k]) / spread
            worst = max(worst, (share, f"{name} at {times[k]:.4g} s"))
    if worst[0] > NGSPICE_LIMIT:
        return "differs", f"{100 * worst[0]:.2g}%: {worst[1]}\n{circuit}"
    return "within 1% of ngspice", None


def main():
    real = "--real" in sys.argv
    numbers = [a for a in sys.argv[1:] if a != "--real"]
    count = int(numbers[0]) if numbers else 400
    ok, summary = True, []
    checks = (("DC", check_point, count), ("transient", check_waves, count // 2))
    if real:
        checks = (("DC", check_real_point, count), ("transient", check_real_waves, count // 2))
    for title, check, how_many in checks:
        with ProcessPoolExecutor(6) as pool:
            results = list(pool.map(check, range(how_many)))
        for verdict, problem in results:
            if problem:
                ok &= verdict == "refused" and title == "DC"
                print(f"{verdict}: {problem}")
        verdicts = [r[0] for r in results]
        summary.append(f"{how_many} {title} circuits: " + ", ".join(f"{verdicts.count(v)} {v}" for v in sorted(set(verdicts))))
    print(f"Random {'real ' if real else ''}op-amp circuits against ngspice {ngspice_version()}")
    print("\n".join(summary))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
