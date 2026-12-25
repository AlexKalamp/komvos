#!/usr/bin/env python3
"""Runs the numerical experiments of the report and saves them in report/data.

Usage: python3 report/experiments.py
Needs komvos_experiments, built for release (see report/README.md). The results
do not depend on the computer's speed. For timings see report/measure.py.

The circuits were chosen before any result was seen:
  step size   three validation circuits with an exact formula: a decay, a
              ringing and a sine
  Newton      every DC validation circuit with a diode or transistor, and the DC
              state of the first 500 circuits of validation/random_circuits.py
"""

import json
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
RANDOM = 500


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


def newton():
    validation = []
    for path in sorted((ROOT / "validation" / "circuits").glob("*.cir")):
        netlist = path.read_text()
        if re.search(r"^[DQ]", netlist, re.MULTILINE | re.IGNORECASE):
            validation.append({"circuit": path.stem, **run(netlist, "newton")})
    with ThreadPoolExecutor(6) as pool:
        random = list(pool.map(lambda seed: run(make_circuit(seed, True)[0], "newton"), range(RANDOM)))
    return {"validation": validation, "random": random}


def main():
    if not PROGRAM.exists():
        sys.exit(f"{PROGRAM} is missing: see report/README.md")
    with ThreadPoolExecutor(6) as pool:
        steps = list(pool.map(step_error, [(c, m, n) for c in STEP_CIRCUITS for m in ("euler", "trapezoidal") for n in STEP_COUNTS]))
    divider = (ROOT / "validation" / "circuits" / "01-divider.cir").read_text()
    for name, data in (("steps", steps), ("newton", newton()), ("equations", {"netlist": divider, **run(divider, "equations")})):
        (ROOT / "report" / "data" / f"{name}.json").write_text(json.dumps(data, indent=1) + "\n")
        print(f"saved report/data/{name}.json")


if __name__ == "__main__":
    main()
