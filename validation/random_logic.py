#!/usr/bin/env python3
"""Tries Komvos on randomly wired logic: gates, flip-flops, counters, and resistors and capacitors between them.

Needs ngspice. The circuits follow from the seeds, so a run can be repeated.
Usage: python3 validation/random_logic.py [HOW_MANY]
Compares when every node crosses half the supply. Prints every circuit where Komvos has another number of
crossings, or one that is off by more than the limit, and exits with 1.
"""

import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

from make_reference import ngspice_version
from make_transient_reference import OPTIONS, read_raw
from ngspice_deck import for_ngspice
from random_opamps import komvos

STOP, STEPS = 20e-6, 40000
# ngspice notices a crossing at the end of a step, and does so once more in every gate that follows.
LIMIT = 10 * STOP / STEPS
# In ngspice every output starts at 0, and has to find its real value first.
SETTLED = 1e-6


def make_circuit(seed):
    pick = random.Random(seed)
    high = pick.choice([3.3, 5, 12])
    delay = {kind: 10 ** pick.uniform(-8, -7.2) for kind in ("NOT", "SCHMITT", "AND", "OR", "NAND", "NOR", "XOR", "DFF", "JKFF", "COUNTER")}
    lines, signals = [], []
    for k in range(pick.randint(2, 3)):
        width, start = pick.uniform(0.6, 3), pick.uniform(1.2, 2.5)
        lines.append(f"V{k} s{k} 0 PULSE(0 {high} {start:.5f}u 10n 10n {width:.5f}u {width * pick.uniform(1.6, 2.5):.5f}u)")
        signals.append(f"s{k}")
    sources = list(signals)
    # Only these may be a clock: a gate can make a glitch right at the start in ngspice, which would count.
    clocks = list(signals)
    # Outputs of flip-flops may feed gates that were placed earlier, so choose their names first.
    memories = [f"m{k}" for k in range(pick.randint(0, 3))]
    signals += memories
    for k in range(pick.randint(2, 6)):
        kind = pick.choice(["NOT", "SCHMITT", "AND", "OR", "NAND", "NOR", "XOR", "XOR"])
        inputs = [pick.choice(signals) for _ in range(1 if kind in ("NOT", "SCHMITT") else 2)]
        lines.append(f"U{k} {' '.join(inputs)} g{k} X{kind}")
        signals.append(f"g{k}")
        if pick.random() < 0.3:
            # A slow edge on the way to the next gate.
            lines += [f"R{k} g{k} r{k} {10 ** pick.uniform(3, 4):.4g}", f"C{k} r{k} 0 {10 ** pick.uniform(-11, -10):.4g}"]
            signals.append(f"r{k}")
    for k, name in enumerate(memories):
        kind, clock = pick.choice(["DFF", "JKFF", "COUNTER"]), pick.choice(clocks)
        reset = pick.choice(["0", "0", *[s for s in sources if s != clock]])
        data = [pick.choice([s for s in signals if s != clock]) for _ in range(2)]
        if kind == "DFF":
            lines.append(f"U1{k} {data[0]} {clock} {reset} {name} n{name} XDFF")
        elif kind == "JKFF":
            lines.append(f"U1{k} {data[0]} {data[1]} {clock} {reset} {name} n{name} XJKFF")
        else:
            lines.append(f"U1{k} {clock} {reset} {name} {name}b {name}c {name}d XCOUNTER")
    lines += [f".model X{kind} {kind}(VDD={high} ROUT=50 TD={td:.4g})" for kind, td in delay.items() if re.search(rf" X{kind}$", "\n".join(lines), re.M)]
    return "\n".join(lines) + "\n", high


def crossings(times, values, level):
    return [times[i - 1] + (level - values[i - 1]) / (values[i] - values[i - 1]) * (times[i] - times[i - 1])
            for i in range(1, len(times)) if (values[i - 1] > level) != (values[i] > level)]


def reset_during_an_answer(logic, circuit):
    """Whether a reset rises while a flip-flop has yet to answer its clock. Ours then stays silent. ngspice's makes a pulse
    shorter than its own delay, because it swallows those in gates only."""
    for name, kind in re.findall(r"(?m)^(U\d+) .* X(DFF|JKFF|COUNTER)$", circuit):
        delay = float(re.search(rf"X{kind} .*TD=(\S+)\)", circuit)[1])
        rises = {pin: trace["changes"][trace["first"]::2] for pin in ("clk", "r") for trace in [logic[f"{name}.{pin}"]]}
        if any(0 <= reset - clock <= delay + LIMIT for reset in rises["r"] for clock in rises["clk"]):
            return True
    return False


def check(seed):
    circuit, high = make_circuit(seed)
    ours = komvos(f"{circuit}.tran {STOP / 200:g} {STOP:g}\n")
    if ours["status"] == "failed":
        return float("inf"), ours["diagnostics"][0]["message"], circuit, 0
    if any(d["code"] == "several-states" for d in ours["diagnostics"]):
        return None, "it can start in more than one state", circuit, 0
    if reset_during_an_answer(ours["logic"], circuit):
        return None, "a reset comes while a flip-flop still has to answer its clock", circuit, 0
    # Like ours, a real gate swallows a pulse shorter than its delay. ngspice does so if asked.
    deck = re.sub(r"(d_(?:inverter|buffer|and|or|nand|nor|xor)\()", r"\1inertial_delay=TRUE ", for_ngspice(circuit))
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"random\n{deck}\n{OPTIONS}\n.control\nset filetype=ascii\ntran {STOP / 200:g} {STOP:g} 0 {STOP / STEPS:g}\nwrite out.raw\nquit\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=60)
        if not Path(folder, "out.raw").exists():
            return float("inf"), "ngspice failed: " + done.stderr[-300:], circuit, 0
        waves = read_raw(Path(folder, "out.raw"))
    worst, count = (0.0, ""), 0
    for node, values in ours["voltages"].items():
        a = [t for t in crossings(ours["times"], values, high / 2) if t > SETTLED]
        b = [t for t in crossings(waves["time"], waves[f"v({node.lower()})"], high / 2) if t > SETTLED]
        # Leave out what comes right at the end. A crossing just there may be on either side of the line for one of the two
        # simulators, so the last one is left out if only one of them has it and it is that close.
        end = STOP - 2 * LIMIT
        a, b = ([t for t in x if t < end] for x in (a, b))
        longer = max(a, b, key=len)
        if abs(len(a) - len(b)) == 1 and longer[-1] > end - LIMIT:
            longer.pop()
        if len(a) != len(b):
            first = next((x for x, y in zip(a, b) if abs(x - y) > LIMIT), "the end")
            return float("inf"), f"{len(a)} crossings at {node}, {len(b)} in ngspice, from {first}", circuit, 0
        count += len(a)
        worst = max(worst, *((abs(x - y), f"{node} at {y:.6g} s") for x, y in zip(a, b)), worst)
    return *worst, circuit, count


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    with ProcessPoolExecutor(6) as pool:
        results = list(pool.map(check, range(count)))
    compared = sorted(r[0] for r in results if r[0] is not None)
    bad = [r for r in results if r[0] is not None and not r[0] <= LIMIT]
    for error, where, deck, _ in bad:
        print(f"{error * 1e9:.3g} ns: {where}\n{deck}")
    reasons = [r[1] for r in results if r[0] is None]
    print(f"Random logic against ngspice {ngspice_version()}: {count} circuits, {len(compared)} compared, {sum(r[3] for r in results)} crossings, "
          f"{len(bad)} over {LIMIT * 1e9:g} ns, worst {compared[-1] * 1e9:.2g} ns, "
          f"median {compared[len(compared) // 2] * 1e9:.2g} ns" + "".join(f", {reasons.count(r)} left out because {r}" for r in sorted(set(reasons))))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
