"""Exact answers for the validation circuits, from hand-derived formulas.

Uses fractions, so there is no rounding. Each entry returns (node voltages,
voltage-source currents). Currents follow the SPICE sign: positive into the
source's + end. These formulas do not use the solver's method (MNA).

A diode circuit has no formula, but by hand it comes down to one equation in one
unknown. That is solved here by bisection with 40 digits: no Newton iteration
and no linearisation, unlike the solver.
"""

from decimal import Decimal as D
from decimal import getcontext
from fractions import Fraction as F

getcontext().prec = 40
THERMAL = D("1.380649e-23") * D("300.15") / D("1.602176634e-19")  # k T / q at 27 degrees C


def parallel(*r):
    return 1 / sum(1 / F(x) for x in r)


def divider():
    i = F(10) / (1000 + 3000)
    return {"in": F(10), "out": i * 3000}, {"V1": -i}


def parallel_resistors():
    return {"out": F(3, 1000) * parallel(1000, 2000, 3000)}, {}


def bridge(r1, r2, r3, r4, r5, ammeter):
    # Thevenin equivalent of each half, seen from the bridge arm.
    v = F(10)
    va, vb = v * r2 / F(r1 + r2), v * r4 / F(r3 + r4)
    ra, rb = parallel(r1, r2), parallel(r3, r4)
    i5 = (va - vb) / (ra + rb + r5)
    a, b = va - i5 * ra, vb + i5 * rb
    volts, amps = {"in": v, "a": a, "b": b}, {"V1": -((v - a) / r1 + (v - b) / r3)}
    if ammeter:
        volts["x"], amps["VM"] = b, i5
    return volts, amps


def shared_load():
    # Millman's theorem.
    out = (F(12, 100) + F(9, 47)) / (F(1, 100) + F(1, 47) + F(1, 1000))
    return {"a": F(12), "b": F(9), "out": out}, {"V1": -(12 - out) / 100, "V2": -(9 - out) / 47}


def floating_source():
    # Supernode a+b: a/1k + (a-5)/2k = 5 mA.
    a = (F(5, 1000) + F(5, 2000)) / (F(1, 1000) + F(1, 2000))
    return {"a": a, "b": a - 5}, {"V1": F(5, 1000) - a / 1000}


def ammeter():
    i = F(10, 5000)
    return {"in": F(10), "a": 4000 * i, "b": 4000 * i}, {"V1": -i, "VM": i}


def absorbing_source():
    i = F(12 - 5, 100)
    return {"a": F(12), "b": F(5)}, {"V1": -i, "V2": i}


def r2r_ladder():
    # Each stage reduces to a Thevenin source of resistance R; then work back.
    r, bits = F(10000), [F(5), F(5), F(0), F(5)]  # least significant first
    thevenin = [bits[0] / 2]
    for bit in bits[1:]:
        thevenin.append((thevenin[-1] + bit) / 2)
    n = [None, None, None, thevenin[3]]  # thevenin[3] is 5 V * 11/16
    for k in (2, 1, 0):
        n[k] = thevenin[k] + (n[k + 1] - thevenin[k]) / (2 * r) * r
    volts = {"n0": n[0], "n1": n[1], "n2": n[2], "out": n[3]}
    volts |= {f"d{k}": bits[k] for k in range(4)}
    return volts, {f"VB{k}": (n[k] - bits[k]) / (2 * r) for k in range(4)}


def extreme_values():
    g = F(10) ** 9
    lower = parallel(g, g + 1)
    a = 10 * lower / (1 + lower)
    return {"in": F(10), "a": a, "b": a / (g + 1)}, {"V1": -(10 - a)}


def diode(volts, saturation="1e-14", emission="1"):
    """Shockley's equation, with the 1e-12 S that SPICE puts across a junction."""
    return D(saturation) * ((volts / (D(emission) * THERMAL)).exp() - 1) + D("1e-12") * volts


def root(rising, low, high):
    low, high = D(low), D(high)
    while high - low > D("1e-32"):
        middle = (low + high) / 2
        low, high = (low, middle) if rising(middle) > 0 else (middle, high)
    return low


def diode_and_resistor(source, ohms, **model):
    source, ohms = D(source), D(ohms)
    v = root(lambda v: diode(v, **model) - (source - v) / ohms, 0, 2)
    return {"in": source, "d": v}, {"V1": -diode(v, **model)}


def diode_reverse():
    d = root(lambda d: d - 5 - 1000 * diode(-d), 0, 6)
    return {"in": D(5), "d": d}, {"V1": diode(-d)}


def bridge_rectifier():
    # The two conducting diodes both drop f and the two blocking ones both have
    # -(p + f), where p = 10 - 2f is the output.
    f = root(lambda f: diode(f) + diode(f - 10) - (10 - 2 * f) / 1000, 0, 2)
    return {"p": 10 - 2 * f, "a": 10 - f, "b": -f}, {"V1": diode(f - 10) - diode(f)}


def diode_chain():
    f = root(lambda f: diode(f) - (20 - 20 * f) / 100, 0, 1)
    volts = {f"n{k}": (21 - k) * f for k in range(1, 21)}
    return volts | {"n0": D(20)}, {"V1": -diode(f)}


def diodes_opposed():
    # D2 blocks, so m sets the current, and the current sets the drop across D1.
    def around(m):
        current = -diode(-m)
        return current, root(lambda f: diode(f) - current, 0, 1)

    m = root(lambda m: m + around(m)[1] + 1000 * around(m)[0] - 5, 0, 5)
    current, drop = around(m)
    return {"in": D(5), "a": m + drop, "m": m}, {"V1": -current}


EXACT = {
    "01-divider": divider,
    "02-parallel-resistors": parallel_resistors,
    "03-bridge-unbalanced": lambda: bridge(1000, 2000, 3000, 4000, 5000, ammeter=False),
    "04-bridge-balanced": lambda: bridge(1000, 2000, 3000, 6000, 5000, ammeter=True),
    "05-shared-load": shared_load,
    "06-floating-source": floating_source,
    "07-ammeter": ammeter,
    "08-absorbing-source": absorbing_source,
    "09-r2r-ladder": r2r_ladder,
    "10-extreme-values": extreme_values,
    "12-diode-forward": lambda: diode_and_resistor(5, 1000),
    "13-diode-reverse": diode_reverse,
    "14-diode-faint": lambda: diode_and_resistor("0.6", 100000, saturation="2e-9", emission="1.8"),
    "15-diode-heavy": lambda: diode_and_resistor(100, "0.1"),
    "16-bridge-rectifier": bridge_rectifier,
    "17-diode-chain": diode_chain,
    "18-diodes-opposed": diodes_opposed,
    # 11-resistor-grid and the transistors have no formula here: compared with
    # ngspice only. Tests in solver/tests check the transistor equations.
}
