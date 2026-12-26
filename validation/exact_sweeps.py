"""Exact answers for the sweeps, from hand-derived formulas. See exact.py.

DC: formula(x, values) gives (node voltages, source currents) with the swept value at x, and values holding what
.step or .mc set. Transient and AC: formula(time or frequency, values) gives them for every part.
"""

import cmath
import math
from decimal import Decimal as D

from exact import THERMAL, diode, nmos, root


def divider_resistor(r2, _):
    i = D(10) / (1000 + r2)
    return {"in": D(10), "out": i * r2}, {"V1": -i}


def load_power(load, _):
    i = D(12) / (50 + load)
    return {"a": D(12), "out": i * load}, {"V1": -i}


def diode_curve(v, _):
    return {"d": v}, {"V1": -diode(v)}


def npn_curves(vce, values):
    """The base current fixes the base voltage: one equation, which only rises."""
    ib, gain, reverse, leak = D(values["I1"]), D(100), D(1), D("1e-12")

    def junction(v):
        return D("1e-14") * ((v / THERMAL).exp() - 1)

    vbe = root(lambda v: junction(v) / gain + junction(v - vce) / reverse + leak * v + leak * (v - vce) - ib, -1, 2)
    vbc = vbe - vce
    ic = junction(vbe) - junction(vbc) - junction(vbc) / reverse - leak * vbc
    return {"c": vce, "b": vbe}, {"V1": -ic}


def nmos_curves(vds, values):
    vgs = D(values["V2"])
    return {"d": vds, "g": vgs}, {"V1": -nmos(vgs, vds, "1.5", "1e-3", "0.02"), "V2": D(0)}


def divider_tolerance(_, values):
    r1, r2 = D(values["R1"]), D(values["R2"])
    i = D(10) / (r1 + r2)
    return {"in": D(10), "out": i * r2}, {"V1": -i}


def rc_charging(t, values):
    left = 5 * math.exp(-t / (1e3 * values["C1"]))
    i = left / 1e3
    return {"in": 5.0, "out": 5 - left}, {"V1": -i, "R1": i, "C1": i}


def rlc_resonance(f, values):
    s = 2j * cmath.pi * f
    i = 1 / (values["R1"] + s * 1e-3 + 1 / (s * 1e-6))
    return {"in": 1, "a": 1 - i * values["R1"], "out": i / (s * 1e-6)}, {"V1": -i, "R1": i, "L1": i, "C1": i}


EXACT = {
    "01-divider-resistor": divider_resistor,
    "02-load-power": load_power,
    "03-diode-curve": diode_curve,
    "04-npn-curves": npn_curves,
    "05-nmos-curves": nmos_curves,
    "06-rc-charging-capacitors": rc_charging,
    "07-rlc-resonance-resistors": rlc_resonance,
    "08-divider-tolerance": divider_tolerance,
}
