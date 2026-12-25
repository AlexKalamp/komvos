#!/usr/bin/env python3
"""Writes the large validation circuits. They have more than 40 unknowns, which is
where Komvos changes to its sparse solver.

They were chosen before Komvos had solved any of them. Usage:
python3 validation/make_large_circuits.py
"""

from pathlib import Path

HERE = Path(__file__).resolve().parent


def grid(size, title, value, extra):
    lines = [f"* {title}", "V1 in 0 10", "R0 in n0_0 100"]
    count = 0
    for y in range(size):
        for x in range(size):
            for nx, ny in ((x + 1, y), (x, y + 1)):
                if nx < size and ny < size:
                    count += 1
                    lines.append(f"R{count} n{x}_{y} n{nx}_{ny} {value(count)}")
    return lines + extra


def main():
    values = ["1k", "2.2k", "4.7k", "680", "10k", "330", "100k"]
    last = "n14_14"
    circuits = {
        "circuits/25-large-grid": grid(
            15, "225 joints in a square, with resistors from 330 ohm to 100 kohm", lambda k: values[k * k % 7],
            [f"RL {last} 0 1k", "I1 0 n7_7 2m", "RM n0_14 0 47k"]),
        "circuits/26-diode-grid": grid(
            8, "64 joints in a square, with a diode to ground at every other one", lambda k: values[k % 4],
            [f"D{x}{y} n{x}_{y} 0 DX" for y in range(8) for x in range(8) if (x + y) % 2] + [".model DX D(IS=10f N=1)"]),
        "transient/20-long-rc-line": [
            "* A pulse spreads out along 45 sections of resistance and capacitance", "V1 n0 0 PULSE(0 5 1u 100n 100n 30u 60u)",
            *(line for k in range(1, 46) for line in (f"R{k} n{k - 1} n{k} 1k", f"C{k} n{k} 0 100p")),
            ".tran 1u 100u uic"],
        "transient/21-diode-line": [
            "* 20 sections, each with a diode that cuts off the positive half", "V1 n0 0 SIN(0 5 1k)",
            *(line for k in range(1, 21) for line in (f"R{k} n{k - 1} n{k} 220", f"C{k} n{k} 0 10n", f"D{k} n{k} 0 DX")),
            ".model DX D(IS=10f N=1)", ".tran 20u 2m uic"],
        "ac/17-delay-line": [
            "* 40 sections of coil and capacitor imitate a 50 ohm cable, up to 64 MHz", "V1 in 0 AC 1", "R1 in n0 50",
            *(line for k in range(1, 41) for line in (f"L{k} n{k - 1} n{k} 250n", f"C{k} n{k} 0 100p")),
            "R2 n40 0 50", ".ac dec 20 100k 100meg"],
    }
    for name, lines in circuits.items():
        (HERE / f"{name}.cir").write_text("\n".join([*lines, ".end", ""]))
        print(name)


if __name__ == "__main__":
    main()
