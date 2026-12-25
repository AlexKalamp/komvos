#!/usr/bin/env python3
"""Tries Komvos on randomly wired MOSFET circuits.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_mosfets.py [HOW_MANY]
Prints every circuit with a problem. Exits with 1 if an answer is wrong or a waveform
differs. A refused circuit is only counted: Komvos said that it found no solution.

DC: one to six MOSFETs of both kinds in a tangle of resistors. Such a circuit can be a
latch and have several solutions, and ngspice may pick another than Komvos. So the
answer is first put into the equations here: it has to be a solution. Then it is
compared with ngspice, and different ones are counted.
Transient: the same kind of tangle with capacitors, a pulse or a sine, and one to four MOSFETs.
"""

import random
import sys
from concurrent.futures import ProcessPoolExecutor

from make_reference import OPTIONS, ngspice_version
from make_reference import read_raw as read_point
from make_transient_reference import OPTIONS as TRANSIENT_OPTIONS
from make_transient_reference import read_raw as read_waves
from ngspice_deck import current_name
from random_opamps import komvos, ngspice
from validate_transient import JUMP_WINDOW, NGSPICE_LIMIT, nearest

MODELS = {  # kind, VTO, KP, LAMBDA
    "MN": (1, 1.0, 2e-4, 0.02),
    "MP": (-1, -1.0, 1e-4, 0.03),
    "BIGN": (1, 2.5, 0.05, 0.0),
    "BIGP": (-1, -2.0, 0.02, 0.01),
    "DEPL": (1, -1.5, 2e-3, 0.01),
}
MODEL_LINES = "".join(f".model {name} {'NMOS' if kind > 0 else 'PMOS'}(VTO={vto} KP={kp} LAMBDA={modulation})\n"
                      for name, (kind, vto, kp, modulation) in MODELS.items())


def tangle(seed, most, source):
    pick = random.Random(seed)
    inner = [f"n{k}" for k in range(pick.randint(2, 6))]
    nodes = ["0", "vdd", "in", *inner]
    resistors = []
    for node in inner:
        # A sure path to ground, and one or two other resistors.
        resistors.append((node, "0", 10 ** pick.uniform(4, 6)))
        for other in pick.sample([n for n in nodes if n not in (node, "0")], pick.randint(1, 2)):
            resistors.append((node, other, 10 ** pick.uniform(2.5, 5.5)))
    mosfets = []
    for _ in range(pick.randint(1, most)):
        drain, gate, source_node = pick.sample(nodes, 3)
        mosfets.append((drain, gate, source_node, pick.choice(list(MODELS))))
    supply = pick.choice([3.3, 5, 12])
    resistors = [(a, b, float(f"{ohms:.6g}")) for a, b, ohms in resistors]
    text = f"V1 vdd 0 {supply}\nV2 in 0 {source(pick, supply)}\n"
    text += "".join(f"R{k} {a} {b} {ohms!r}\n" for k, (a, b, ohms) in enumerate(resistors))
    text += "".join(f"M{k} {d} {g} {s} {s} {model}\n" for k, (d, g, s, model) in enumerate(mosfets))
    return pick, inner, text + MODEL_LINES, resistors, mosfets


def drain_current(kind, vto, kp, modulation, vgs, vds):
    """The textbook square law, region by region."""
    if kind < 0:
        return -drain_current(1, -vto, kp, modulation, -vgs, -vds)
    if vds < 0:
        return -drain_current(1, vto, kp, modulation, vgs - vds, -vds)
    over = vgs - vto
    channel = 0.0 if over <= 0 else over * vds - vds * vds / 2 if vds < over else over * over / 2
    return kp * channel * (1 + modulation * vds) + 1e-12 * vds


def error_in_equations(result, resistors, mosfets):
    """The largest current missing at a node, with 1 mA counting as 1."""
    v = {"0": 0.0, **result["voltages"]}
    left = dict.fromkeys(v, 0.0)
    for a, b, ohms in resistors:
        left[a] += (v[a] - v[b]) / ohms
        left[b] -= (v[a] - v[b]) / ohms
    for d, g, s, model in mosfets:
        i = drain_current(*MODELS[model], v[g] - v[s], v[d] - v[s])
        left[d] += i
        left[s] -= i
    left["vdd"] += result["currents"]["V1"]
    left["in"] += result["currents"]["V2"]
    del left["0"]
    return 1e3 * max(map(abs, left.values()))


def check_point(seed):
    _, _, circuit, *details = tangle(seed, 6, lambda pick, supply: f"{pick.uniform(-0.2 * supply, 1.2 * supply):.5g}")
    result = komvos(circuit)
    if result["status"] == "failed":
        return "refused", f"seed {seed}: {result['diagnostics'][0]['message']}\n{circuit}"
    if not error_in_equations(result, *details) <= 1e-6:
        return "wrong", f"seed {seed}: misses the equations by {error_in_equations(result, *details):.2g}\n{circuit}"
    answer = ngspice(circuit, OPTIONS, "op", read_point)
    if answer is None:
        return "right where ngspice found no solution", None
    voltages = {n.removeprefix("v(").removesuffix(")"): x for n, x in answer.items()}
    same = all(abs(ours - voltages[name]) <= 1e-3 * max(1.0, abs(voltages[name])) for name, ours in result["voltages"].items())
    return ("right and the same as ngspice" if same else "right where ngspice found another solution"), None


def check_waves(seed):
    stop = 1e-3

    def source(pick, supply):
        return pick.choice([f"SIN({supply / 2} {supply / 2} 2k)", f"PULSE(0 {supply} 0.1m 0.02m 0.05m 0.2m 0.5m)", f"PULSE({supply} 0 0.05m 0.1m 0.1m 0.1m 0.4m)"])

    pick, inner, circuit, _, _ = tangle(seed, 4, source)
    # A capacitor at every inner node, so that the starting state is known and nothing jumps by chance.
    circuit += "".join(f"C{k} {node} 0 {10 ** pick.uniform(-10, -8):.4g}\n" for k, node in enumerate(inner))
    result = komvos(f"{circuit}.tran 5u {stop:g} uic\n")
    if result["status"] == "failed":
        return "refused", f"seed {seed}: {result['diagnostics'][0]['message']}\n{circuit}"
    waves = ngspice(circuit, TRANSIENT_OPTIONS, f"tran {stop / 2000:g} {stop:g} 0 {stop / 30000:g} uic", read_waves)
    if waves is None or waves["time"][-1] < 0.999 * stop:
        return "not compared because ngspice did not finish", None
    times, worst = waves.pop("time"), (0.0, "")
    currents = {name.lower(): value for name, value in result["currents"].items()}
    for name, theirs in waves.items():
        part = current_name(name)
        mine = currents[part] if part else result["voltages"][name.removeprefix("v(").removesuffix(")")]
        spread = max(theirs) - min(theirs)
        if spread <= (1e-9 if part else 1e-4):
            continue
        for k in range(20, len(times), 97):
            share = abs(nearest(result["times"], mine, times[k], JUMP_WINDOW * stop, theirs[k]) - theirs[k]) / spread
            worst = max(worst, (share, f"{name} at {times[k]:.4g} s"))
    if worst[0] > NGSPICE_LIMIT:
        return "differs", f"seed {seed}: {100 * worst[0]:.2g}%: {worst[1]}\n{circuit}"
    return "within 1% of ngspice", None


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 400
    ok, summary = True, []
    for title, check, how_many in (("DC", check_point, count), ("transient", check_waves, count // 2)):
        with ProcessPoolExecutor(6) as pool:
            results = list(pool.map(check, range(how_many)))
        for verdict, problem in results:
            if problem:
                ok &= verdict == "refused"
                print(f"{verdict}: {problem}")
        verdicts = [r[0] for r in results]
        summary.append(f"{how_many} {title} circuits: " + ", ".join(f"{verdicts.count(v)} {v}" for v in sorted(set(verdicts))))
    print(f"Random MOSFET circuits against ngspice {ngspice_version()}")
    print("\n".join(summary))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
