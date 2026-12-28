#!/usr/bin/env python3
"""Runs ngspice on every validation circuit and saves its answers.

The saved files let the comparison run where ngspice is not installed. Never
edit them by hand. Usage: python3 validation/make_reference.py
"""

import hashlib
import json
import re
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from ngspice_deck import current_name, for_ngspice, is_added

HERE = Path(__file__).resolve().parent
# Diodes and transistors are solved by iteration, and ngspice stops within 0.1% by
# default. Make it stop far later, so that its own error is small next to the
# 0.1% allowed. Linear circuits are not affected.
OPTIONS = ".options reltol=1e-9 abstol=1e-15 vntol=1e-12"
# Where ngspice begins to look. Without it, it swings between the op-amp's limits and gives up. The answer has to
# satisfy its equations just the same.
HINTS = {"71-opamp-offset": "\n.nodeset v(out)=1.212 v(n)=12m"}


def ngspice_version():
    text = subprocess.run(["ngspice", "--version"], capture_output=True, text=True, check=True).stdout
    return re.search(r"ngspice-(\S+)", text).group(1)


def read_raw(path):
    """Reads an ASCII ngspice raw file holding a single operating point."""
    header, values = path.read_text().split("Values:\n")
    count = int(re.search(r"No\. Variables:\s*(\d+)", header).group(1))
    names = [line.split()[1] for line in header.split("Variables:\n")[1].splitlines()[:count]]
    numbers = values.split()[1:]  # the first entry is the point index
    if len(numbers) != count:
        raise ValueError(f"expected {count} values, found {len(numbers)}")
    return dict(zip(names, map(float, numbers)))


def run(circuit, version):
    text = circuit.read_text()
    with tempfile.TemporaryDirectory() as folder:
        # ngspice takes the first line as a title, so add one, and replace
        # ".end" with commands that save the answer at full precision.
        body = for_ngspice(re.sub(r"(?im)^\.end\s*$", "", text)) + HINTS.get(circuit.stem, "")
        deck = Path(folder, "deck.cir")
        deck.write_text(f"{circuit.stem}\n{body}\n{OPTIONS}\n.control\nset filetype=ascii\nop\nwrite out.raw\nquit\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", "-b", deck.name], cwd=folder, capture_output=True, text=True, timeout=30)
        raw = Path(folder, "out.raw")
        if not raw.exists():
            raise RuntimeError(f"ngspice failed on {circuit.name}:\n{done.stdout}{done.stderr}")
        answer = read_raw(raw)
    volts, amps = {}, {}
    for name, value in answer.items():
        if is_added(name):
            continue
        if part := current_name(name):
            amps[part] = value
        else:
            volts[re.sub(r"^v\((\w+)\)$", r"\1", name)] = value
    # With a single result vector, ngspice also writes a copy of it called "all".
    if "all" in volts and "all" not in text.lower().split():
        del volts["all"]
    return {
        "ngspice_version": version,
        "options": OPTIONS,
        "circuit_sha256": hashlib.sha256(text.encode()).hexdigest(),
        "voltages": volts,
        "currents": amps,
    }


def main():
    version = ngspice_version()
    circuits = sorted((HERE / "circuits").glob("*.cir"))
    (HERE / "reference").mkdir(exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        for circuit, result in zip(circuits, pool.map(lambda c: run(c, version), circuits)):
            path = HERE / "reference" / f"{circuit.stem}.json"
            path.write_text(json.dumps(result, indent=1) + "\n")
            print(f"{path.name}: {len(result['voltages'])} voltages, {len(result['currents'])} currents")
    print(f"ngspice version {version}")


if __name__ == "__main__":
    main()
