#!/usr/bin/env python3
"""Runs ngspice on every sweep in validation/sweeps and saves its answers.

Never edit the saved files by hand. Usage: python3 validation/make_sweep_reference.py [--komvos PATH]

ngspice has its own .dc command, which also starts each point from the one before. For .step and .mc it
gets one netlist per run, with the part values written in. Komvos is asked for those of .mc, since it picks
them, but for nothing else. The comparison checks that it still picks the same.
"""

import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import make_ac_reference
import make_reference
import make_transient_reference
from make_reference import OPTIONS, ngspice_version
from make_transient_reference import read_raw
from ngspice_deck import current_name, for_ngspice, is_added, value
from validate import solve

HERE = Path(__file__).resolve().parent


def with_values(text, values):
    """The netlist of one run, without the commands that repeat it."""
    text = re.sub(r"(?im)^\.(step|mc)\b.*\n", "", text)
    for name, number in values.items():
        text, count = re.subn(rf"(?im)^({name}\s+\w+\s+\w+\s+)\S+", rf"\g<1>{number!r}", text)
        if count != 1:
            raise ValueError(f"no single line for {name}")
    return text


def values_of_runs(komvos, circuit):
    text = circuit.read_text()
    if step := re.search(r"(?im)^\.step\s+(\w+)\s+list\s+(.*)$", text):
        return [{step[1]: value(v)} for v in step[2].split()]
    if re.search(r"(?im)^\.mc\b", text):
        return [run["values_set"] for run in solve(komvos, circuit)["runs"]]
    return [{}]


def dc_sweep(name, text):
    command = re.search(r"(?im)^\.(dc\s.*)$", text).group(1)
    body = for_ngspice(re.sub(r"(?im)^\.(end|dc.*)\s*$", "", text))
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(
            f"{name}\n{body}\n{OPTIONS}\n.control\nset filetype=ascii\n{command}\nwrite out.raw\nquit\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=60)
        raw = Path(folder, "out.raw")
        if not raw.exists():
            raise RuntimeError(f"ngspice failed on {name}:\n{done.stdout}{done.stderr}")
        waves = read_raw(raw)
    # The first vector is what was swept.
    axis = waves.pop(next(iter(waves)))
    voltages, currents = {}, {}
    for vector, wave in waves.items():
        if is_added(vector) or vector == "all":
            continue
        if part := current_name(vector):
            currents[part] = wave
        else:
            voltages[re.sub(r"^v\((\w+)\)$", r"\1", vector)] = wave
    return {"values": axis, "voltages": voltages, "currents": currents, "options": OPTIONS}


def run(job, version):
    circuit, values = job
    text = with_values(circuit.read_text(), values)
    if re.search(r"(?im)^\.dc\b", text):
        answer = dc_sweep(circuit.stem, text)
    else:
        tool = (make_transient_reference if re.search(r"(?im)^\.tran\b", text) else
                make_ac_reference if re.search(r"(?im)^\.ac\b", text) else make_reference)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, circuit.name)
            path.write_text(text)
            answer = tool.run(path, version)
    for key in ("ngspice_version", "circuit_sha256"):
        answer.pop(key, None)
    return {"values_set": values, **answer}


def main():
    options = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    options.add_argument("--komvos", default=HERE.parent / "build" / "komvos")
    options = options.parse_args()
    version = ngspice_version()
    (HERE / "sweeps" / "reference").mkdir(exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        for circuit in sorted((HERE / "sweeps").glob("*.cir")):
            jobs = [(circuit, values) for values in values_of_runs(options.komvos, circuit)]
            answers = list(pool.map(lambda job: run(job, version), jobs))
            (HERE / "sweeps" / "reference" / f"{circuit.stem}.json").write_text(json.dumps({
                "ngspice_version": version, "circuit_sha256": hashlib.sha256(circuit.read_bytes()).hexdigest(), "runs": answers}) + "\n")
            print(f"{circuit.stem}: {len(answers)} runs")
    print(f"ngspice version {version}")


if __name__ == "__main__":
    main()
