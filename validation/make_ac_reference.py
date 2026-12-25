#!/usr/bin/env python3
"""Runs ngspice on every AC validation circuit and saves its answers.

Never edit the saved files by hand. Usage: python3 validation/make_ac_reference.py
"""

import hashlib
import json
import re
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_reference import OPTIONS, ngspice_version
from ngspice_deck import current_name, for_ngspice, is_added

HERE = Path(__file__).resolve().parent


def read_raw(path):
    header, values = path.read_text().split("Values:\n")
    count = int(re.search(r"No\. Variables:\s*(\d+)", header).group(1))
    names = [line.split()[1].lower() for line in header.split("Variables:\n")[1].splitlines()[:count]]
    numbers = values.split()
    # Each point is its index followed by one "real,imaginary" per variable.
    columns = [[list(map(float, pair.split(","))) for pair in numbers[k + 1 :: count + 1]] for k in range(count)]
    if len({len(c) for c in columns}) != 1 or len(numbers) % (count + 1):
        raise ValueError(f"{path}: incomplete file")
    return dict(zip(names, columns))


def run(circuit, version):
    text = circuit.read_text()
    command = re.search(r"(?im)^\.(ac\s.*)$", text).group(1)
    body = for_ngspice(re.sub(r"(?im)^\.(end|ac.*)\s*$", "", text))
    # Without diodes, transistors or op-amps no operating point is needed.
    linear = not re.search(r"(?im)^[dmqx]", text)
    options = OPTIONS + (" noopac" if linear else "")
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(
            f"{circuit.stem}\n{body}\n{options}\n.control\nset filetype=ascii\n{command}\nwrite out.raw\nquit\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=30)
        raw = Path(folder, "out.raw")
        if not raw.exists():
            raise RuntimeError(f"ngspice failed on {circuit.name}:\n{done.stdout}{done.stderr}")
        answer = read_raw(raw)
    frequencies = [f for f, _ in answer.pop("frequency")]
    voltages, currents = {}, {}
    for name, values in answer.items():
        if is_added(name):
            continue
        if part := current_name(name):
            currents[part] = values
        else:
            voltages[re.sub(r"^v\((\w+)\)$", r"\1", name)] = values
    if "all" in voltages:
        del voltages["all"]  # a copy that ngspice adds when there is a single vector
    return {
        "ngspice_version": version,
        "options": options,
        "circuit_sha256": hashlib.sha256(text.encode()).hexdigest(),
        "frequencies": frequencies,
        "voltages": voltages,  # by node, one [real, imaginary] per frequency
        "currents": currents,
    }


def main():
    version = ngspice_version()
    circuits = sorted((HERE / "ac").glob("*.cir"))
    (HERE / "ac" / "reference").mkdir(exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        for circuit, result in zip(circuits, pool.map(lambda c: run(c, version), circuits)):
            (HERE / "ac" / "reference" / f"{circuit.stem}.json").write_text(json.dumps(result) + "\n")
            print(f"{circuit.stem}: {len(result['frequencies'])} frequencies, {', '.join([*result['voltages'], *result['currents']])}")
    print(f"ngspice version {version}")


if __name__ == "__main__":
    main()
