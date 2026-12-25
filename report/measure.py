#!/usr/bin/env python3
"""Measures the solver's speed and saves it in report/data/timings.json.

Usage: python3 report/measure.py
Takes about a minute. Needs komvos_bench built natively for release and for
WebAssembly (see report/README.md), Google Chrome, and an otherwise idle
computer. Nothing runs in parallel, so that the timings do not disturb each other.

Every time is the median of nine measurements, saved with the fastest and the
slowest. Each measurement repeats the work until it lasts at least 20 ms. One
run is made first and thrown away: a processor that was idle starts slowly.
"""

import json
import platform
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NATIVE = ROOT / "build-release" / "komvos_bench"
DENSE = {"ladder": [10, 30, 100, 300, 1000], "grid": [3, 5, 10, 17, 30]}
SPARSE = {"ladder": [10, 30, 100, 300, 1000, 3000, 10000], "grid": [3, 5, 10, 17, 30, 55, 100]}
# Chosen before measuring: two DC, three transient and one AC circuit, small and large.
RUNS = ["circuits/09-r2r-ladder", "circuits/25-large-grid", "transient/14-bridge-rectifier",
        "transient/17-common-emitter", "transient/21-diode-line", "ac/08-butterworth-ladder"]
STEADY = 1.05  # largest change allowed between two native runs of the same work
WHOLE = ["transient/20-long-rc-line", "transient/21-diode-line"]


def text(*command):
    return subprocess.run(command, capture_output=True, text=True).stdout.strip()


def native(kind, size, method, netlist=None):
    done = subprocess.run([NATIVE, kind, str(size), method], input=netlist or "", capture_output=True, text=True, check=True)
    return json.loads(done.stdout)


def circuit(name):
    return (ROOT / "validation" / f"{name}.cir").read_text()


def main():
    native("grid", 30, "dense")
    print("dense and sparse")
    equations = [{"kind": kind, "size": size, "method": method, **native(kind, size, method)}
                 for method, sizes in (("dense", DENSE), ("sparse-first", SPARSE), ("sparse", SPARSE))
                 for kind in sizes for size in sizes[kind]]
    print("whole runs, dense and sparse")
    whole = [{"circuit": name, "method": method, **native("run", 0, method, circuit(name))}
             for name in WHOLE for method in ("dense", "sparse")]
    print("native and browser")
    before = [native("run", 0, "auto", circuit(name)) for name in RUNS]
    browser = json.loads(subprocess.run(["node", ROOT / "report" / "browser_bench.mjs"], check=True, capture_output=True, text=True,
                                        input=json.dumps([{"netlist": circuit(name), "method": "auto"} for name in RUNS])).stdout)
    # Natively once more: a different answer would mean that the computer was busy.
    after = [native("run", 0, "auto", circuit(name)) for name in RUNS]
    runs = [{"circuit": name, "native": a, "browser": b, "native_again": c}
            for name, a, b, c in zip(RUNS, before, browser["results"], after)]
    for run in runs:
        change = run["native_again"]["median"] / run["native"]["median"]
        if not 1 / STEADY < change < STEADY:
            sys.exit(f"Nothing saved: {run['circuit']} changed by a factor of {change:.2f} between two native runs. "
                     "Something else is using the computer; try again when it is idle.")

    mac = platform.system() == "Darwin"
    machine = {
        "processor": text("sysctl", "-n", "machdep.cpu.brand_string") if mac else platform.processor(),
        "system": f"macOS {platform.mac_ver()[0]}" if mac else platform.platform(),
        "native_compiler": text("c++", "--version").splitlines()[0],
        "wasm_compiler": f"Emscripten {text('emcc', '--version').splitlines()[0].split(') ')[-1].split(' ')[0]}",
        "browser": browser["browser"],
    }
    data = {"machine": machine, "equations": equations, "whole": whole, "runs": runs}
    (ROOT / "report" / "data" / "timings.json").write_text(json.dumps(data, indent=1) + "\n")
    print(json.dumps(machine, indent=1))


if __name__ == "__main__":
    sys.exit(main())
