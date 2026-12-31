#!/usr/bin/env python3
"""Runs the numerical experiments of the report and saves them in report/data.

Usage: python3 report/experiments.py [--random]
Needs komvos and komvos_experiments, built for release (see report/README.md).
The results do not depend on the computer's speed. For timings see
report/measure.py. --random compares random circuits with ngspice instead, which
takes a few minutes and needs ngspice.

The circuits were chosen before any result was seen:
  step size   three validation circuits with an exact formula: a decay, a
              ringing and a sine
  Newton      every DC validation circuit with a diode or transistor (an NPN or
              a MOSFET), and the DC
              state of the first 500 circuits of validation/random_circuits.py,
              and 3000 harsher ones: up to six junctions between any nodes, often
              with nothing to limit their current
"""

import json
import os
import random
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "validation"))
from exact_transient import EXACT  # noqa: E402
from random_circuits import make_circuit  # noqa: E402

PROGRAM = ROOT / "build-release" / "komvos_experiments"
STEP_CIRCUITS = ["01-rc-charging", "03-rlc-underdamped", "06-rc-sine"]
STEP_COUNTS = [50 * 2**k for k in range(9)]  # 50 to 12,800 equal steps
RANDOM, HARSH = 500, 3000


def run(netlist, *arguments):
    done = subprocess.run([PROGRAM, *map(str, arguments)], input=netlist, capture_output=True, text=True, timeout=60)
    if done.returncode:
        sys.exit(f"{PROGRAM.name} {arguments} failed: {done.stderr}")
    return json.loads(done.stdout)


def step_error(job):
    """Worst error of any voltage or current at any step, as a share of its range."""
    name, method, count = job
    result = run((ROOT / "validation" / "transient" / f"{name}.cir").read_text(), "steps", count, method)
    times = result["times"]["t"]
    exact = [EXACT[name](t) for t in times]
    worst = 0.0
    for kind, waves in ((0, result["voltages"]), (1, result["currents"])):
        for signal, values in waves.items():
            reference = [point[kind][signal] for point in exact]
            spread = max(reference) - min(reference)
            if spread > 0:
                worst = max(worst, max(abs(a - b) for a, b in zip(values, reference)) / spread)
    return {"circuit": name, "method": method, "steps": count, "step": times[-1] / count, "status": result["status"], "error": worst}


def make_harsh(seed):
    """A chain of resistors from 1 ohm to 1 megohm, with junctions anywhere."""
    pick = random.Random(seed)
    size = pick.randint(3, 7)
    nodes = ["0"] + [f"n{i}" for i in range(1, size + 1)]

    def ohms():
        return f"{10 ** pick.uniform(0, 6):.3g}"

    lines = [f"V1 n1 0 {pick.choice([5, 12, -5, 40])}"] + [f"R{i} n{i} n{i + 1} {ohms()}" for i in range(1, size)]
    if pick.random() < 0.5:
        lines.append(f"R{size} n{size} 0 {ohms()}")
    for k in range(pick.randint(1, 6)):
        if pick.random() < 0.5:
            lines.append(f"Q{k} {' '.join(pick.sample(nodes, 3))} QX")
        else:
            lines.append(f"D{k} {' '.join(pick.sample(nodes, 2))} DX")
    return "\n".join(lines + [".model DX D(IS=10f N=1)", ".model QX NPN(IS=10f BF=100 BR=1)"]) + "\n"


def newton():
    validation = []
    for path in sorted((ROOT / "validation" / "circuits").glob("*.cir")):
        netlist = path.read_text()
        if re.search(r"^[DQM]", netlist, re.MULTILINE | re.IGNORECASE):
            validation.append({"circuit": path.stem, **run(netlist, "newton")})
    with ThreadPoolExecutor(6) as pool:
        moderate = list(pool.map(lambda seed: run(make_circuit(seed, True)[0], "newton"), range(RANDOM)))
        harsh = list(pool.map(lambda seed: run(make_harsh(seed), "newton"), range(HARSH)))

    def brief(r):
        """Iterations with limiting, without it, and with every aid; None if that failed."""
        return "refused" if r["refused"] else [None if r[k]["status"] == "failed" else r[k]["iterations"] for k in ("limited", "plain", "normal")]

    return {"validation": validation, "random": [brief(r) for r in moderate], "harsh": [brief(r) for r in harsh]}


def wave():
    """A pulse train through a resistor and capacitor, with the steps the solver chose."""
    path = ROOT / "validation" / "transient" / "09-rc-pulse-train.cir"
    done = subprocess.run([PROGRAM.parent / "komvos", "--json", path], capture_output=True, text=True, check=True)
    result = json.loads(done.stdout)
    return {"netlist": path.read_text(), "times": result["times"], "voltages": result["voltages"]}


def compare_random():
    """Each script ends with a summary that starts with the number of circuits."""
    scripts = {"linear": ["random_circuits.py"], "junctions": ["random_circuits.py", "--junctions"],
               "ac": ["random_ac.py"], "opamps": ["random_opamps.py"], "mosfets": ["random_mosfets.py"], "charge": ["random_charge.py"], "parts": ["random_parts.py"], "sweeps": ["random_sweeps.py", "1000"], "live": ["random_live.py"], "logic": ["random_logic.py"],
               "realopamps": ["random_opamps.py", "--real"], "fourier": ["random_fourier.py", "1000"], "models": ["random_models.py"], "formulas": ["random_formulas.py"]}

    environment = {**os.environ, "KOMVOS": str(PROGRAM.with_name("komvos"))}

    def summary(command):
        done = subprocess.run([sys.executable, *command], cwd=ROOT / "validation", capture_output=True, text=True, env=environment)
        if "against ngspice" not in done.stdout:
            sys.exit(f"{command[0]} stopped early: {done.stderr}")
        lines = done.stdout.strip().splitlines()
        start = max(i for i, line in enumerate(lines) if "against ngspice" in line)
        return "; ".join(line.strip() for line in lines[start:])

    # Two at a time: each script already runs several solvers at once.
    with ThreadPoolExecutor(2) as pool:
        out = dict(zip(scripts, pool.map(summary, scripts.values())))
    print("\n".join(out.values()))
    # Different circuits do not give the same worst and median. If they do, a script tested another one's circuits.
    seen = {}
    for name, line in out.items():
        for numbers in re.findall(r"worst \S+, median [^;,]*[1-9][^;,]*", line):
            if seen.setdefault(numbers, name) != name:
                sys.exit(f"{name} and {seen[numbers]} give the same numbers ({numbers}): do both test their own circuits?")
    return out


def save(name, data):
    (ROOT / "report" / "data" / f"{name}.json").write_text(re.sub(r"\n {3,}", " ", json.dumps(data, indent=1)) + "\n")
    print(f"saved report/data/{name}.json")


def main():
    if "--random" in sys.argv:
        return save("random", compare_random())
    if not PROGRAM.exists():
        sys.exit(f"{PROGRAM} is missing: see report/README.md")
    with ThreadPoolExecutor(6) as pool:
        save("steps", list(pool.map(step_error, [(c, m, n) for c in STEP_CIRCUITS for m in ("euler", "trapezoidal") for n in STEP_COUNTS])))
    save("newton", newton())
    save("wave", wave())
    divider = (ROOT / "validation" / "circuits" / "01-divider.cir").read_text()
    save("equations", {"netlist": divider, **run(divider, "equations")})


if __name__ == "__main__":
    main()
