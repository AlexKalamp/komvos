#!/usr/bin/env python3
"""Runs ngspice on every transient validation circuit and saves its waveforms.

Never edit the saved files by hand. Usage: python3 validation/make_transient_reference.py [NAME...]
With names, such as 49-switch-charges-capacitor, only those circuits run.

ngspice runs with far tighter settings than its defaults, so that its own error
is small next to the 1% allowed. It returns hundreds of thousands of times. We keep
about 500 of them, untouched: 400 spread evenly, 100 crowded towards the start,
and some around every pulse corner. The range of each waveform is taken before
thinning it out.
"""

import bisect
import json
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from make_reference import ngspice_version
from ngspice_deck import current_name, fingerprint, for_ngspice, is_added, mode, value

HERE = Path(__file__).resolve().parent
OPTIONS = ".options method=trap reltol=1e-6 vntol=1e-9 abstol=1e-14 chgtol=1e-18"
# At least this many steps. With 20000, ngspice's own first step was a quarter of
# the fast time constant of 11-two-speeds, and put V(a) 2.2% from the exact answer.
STEPS = 200000
# With 10 uF beside milliamperes, ngspice cannot get closer than a picoampere and never ends. It gives up on the power
# MOSFET, whose file has diodes of 3 microohms, unless all of its limits are ten or a hundred times wider. It gives up on the
# surge too, 0.7 us after the switch opens and the clamp takes the coil's current. Six wider settings that did finish agree
# on the peak voltage within 1 in 10 million.
LESS_TIGHT = {"12-volume-control": OPTIONS.replace("abstol=1e-14", "abstol=1e-12"),
              "95-imported-mosfet-gate": ".options method=gear reltol=1e-5 vntol=1e-8 abstol=1e-10 chgtol=1e-17",
              "104-imported-surge": ".options method=gear reltol=1e-5 vntol=1e-8 abstol=1e-11 chgtol=1e-17"}
# ngspice notices that a gate's input crosses at the end of a step, half a step late on average. A ring adds that up, over
# 150 crossings here, until a tenth of a nanosecond has become seven.
# The multivibrator starts with both capacitors forcing current into the transistors. They settle within a nanosecond, which
# is one ordinary step: ngspice then shows ten times too much current at 0.2 ns, and less with every finer step.
SMALL_STEPS = {"67-gated-ring-oscillator": 2000000, "98-imported-multivibrator": 1000000}
# Large circuits get fewer, or the files ngspice writes would reach a gigabyte.
# The first two have a single, slow enough time scale: these steps are 1/40 of it or less.
LARGE_STEPS = {"20-long-rc-line": 40000, "21-diode-line": 40000, "95-imported-mosfet-gate": 40000, "104-imported-surge": 40000}


def read_raw(path):
    header, values = path.read_text().split("Values:\n")
    count = int(re.search(r"No\. Variables:\s*(\d+)", header).group(1))
    names = [line.split()[1].lower() for line in header.split("Variables:\n")[1].splitlines()[:count]]
    numbers = values.split()
    # Each point is its index followed by one value per variable.
    columns = [list(map(float, numbers[k + 1 :: count + 1])) for k in range(count)]
    if len({len(c) for c in columns}) != 1 or len(numbers) % (count + 1):
        raise ValueError(f"{path}: incomplete file")
    return dict(zip(names, columns))


def wanted_times(text, stop):
    times = [stop * k / 400 for k in range(1, 401)]
    times += [stop * 10 ** (-6 + 6 * k / 100) for k in range(100)]
    for pulse in re.findall(r"(?i)pulse\(([^)]*)\)", text):
        _, _, delay, rise, fall, width, period = map(value, pulse.split())
        start = delay
        while start < stop:
            for corner, edge in ((0, rise), (rise, rise), (rise + width, fall), (rise + width + fall, fall)):
                times += [start + corner + k * edge for k in (0, 0.5, 2, 10)]
            start += period
    for flip in re.findall(r"(?im)^S.*\bAT=(\S+)", text) + re.findall(r"(?im)^\.change\s+(\S+)", text):
        times += [value(flip) + stop * share for share in (-1e-3, 1e-3, 3e-3, 1e-2)]
    return [t for t in times if t <= stop]


def run(circuit, version):
    text = circuit.read_text()
    stop_text, uic = re.search(r"(?im)^\.tran\s+\S+\s+(\S+)(\s+uic)?\s*$", text).groups()
    stop = value(stop_text)
    # With changes within 1 ps, ngspice gave up on 12-volume-control.
    body = for_ngspice(re.sub(r"(?im)^\.(end|tran.*)\s*$", "", text), edge=2e-6 * stop)
    options = LESS_TIGHT.get(circuit.stem, OPTIONS)
    commands = f"set filetype=ascii\ntran {stop / 2000:g} {stop:g} 0 {stop / (SMALL_STEPS | LARGE_STEPS).get(circuit.stem, STEPS):g}{uic or ''}\nwrite out.raw\nquit"
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "deck.cir").write_text(f"{circuit.stem}\n{body}\n{options}\n.control\n{commands}\n.endc\n.end\n")
        done = subprocess.run(["ngspice", "-n", *mode(text), "-b", "deck.cir"], cwd=folder, capture_output=True, text=True, timeout=200)
        raw = Path(folder, "out.raw")
        if not raw.exists():
            raise RuntimeError(f"ngspice failed on {circuit.name}:\n{done.stdout}{done.stderr}")
        waves = read_raw(raw)
    times = waves.pop("time")
    if abs(times[-1] / stop - 1) > 1e-9:
        raise RuntimeError(f"{circuit.name}: ngspice stopped at {times[-1]} s")
    keep = {len(times) - 1}
    for t in wanted_times(text, stop):
        i = bisect.bisect_left(times, t)
        near = [k for k in (i - 1, i) if 0 <= k < len(times)]
        keep.add(min(near, key=lambda k: abs(times[k] - t)))
    keep = sorted(keep)
    voltages, currents = {}, {}
    for name, wave in waves.items():
        if is_added(name):
            continue
        entry = {"low": min(wave), "high": max(wave), "values": [wave[k] for k in keep]}
        if part := current_name(name):
            currents[part] = entry
        else:
            voltages[re.sub(r"^v\((\w+)\)$", r"\1", name)] = entry
    if "all" in voltages:
        del voltages["all"]  # a copy that ngspice adds when there is a single vector
    return {
        "ngspice_version": version,
        "options": options,
        "circuit_sha256": fingerprint(text),
        "points_computed": len(times),
        "times": [times[k] for k in keep],
        "voltages": voltages,
        "currents": currents,
    }


def main(folder="transient"):
    version = ngspice_version()
    circuits = [c for c in sorted((HERE / folder).glob("*.cir")) if not sys.argv[1:] or c.stem in sys.argv[1:]]
    (HERE / folder / "reference").mkdir(exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        for circuit, result in zip(circuits, pool.map(lambda c: run(c, version), circuits)):
            path = HERE / folder / "reference" / f"{circuit.stem}.json"
            path.write_text(json.dumps(result) + "\n")
            print(f"{path.name}: {len(result['times'])} of {result['points_computed']} times, "
                  f"{', '.join([*result['voltages'], *result['currents']])}")
    print(f"ngspice version {version}")


if __name__ == "__main__":
    main()
