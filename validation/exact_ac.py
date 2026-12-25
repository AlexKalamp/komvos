"""Exact frequency responses for the AC validation circuits, from hand-derived formulas.

Each entry takes a frequency in hertz and returns (node voltages, part currents)
as complex numbers: the length is the amplitude and the angle is the phase.
Currents follow the SPICE sign, positive from a part's first node to its second.
These formulas combine impedances by hand and do not use the solver's method (MNA).
"""

from cmath import exp, pi
from decimal import Decimal as D

from exact import THERMAL


def parallel(*z):
    return 1 / sum(1 / x for x in z)


def rc_low_pass(f):
    s, r, c = 2j * pi * f, 1e3, 100e-9
    out = 1 / (1 + s * r * c)
    i = (1 - out) / r
    return {"in": 1, "out": out}, {"V1": -i, "R1": i, "C1": i}


def rc_high_pass(f):
    s, r, c = 2j * pi * f, 1e3, 100e-9
    out = s * r * c / (1 + s * r * c)
    i = out / r
    return {"in": 1, "out": out}, {"V1": -i, "C1": i, "R1": i}


def series_rlc(r, l, c):
    def response(f):
        s = 2j * pi * f
        i = s * c / (1 + s * r * c + s * s * l * c)
        return {"in": 1, "a": 1 - r * i, "out": 1 / (1 + s * r * c + s * s * l * c)}, {"V1": -i, "R1": i, "L1": i, "C1": i}
    return response


def parallel_tank(f):
    s, r, l, c = 2j * pi * f, 10e3, 100e-6, 1e-9
    out = 1e-3 * parallel(r, s * l, 1 / (s * c))
    return {"out": out}, {"I1": 1e-3, "R1": out / r, "L1": out / (s * l), "C1": out * s * c}


def twin_t(f):
    # H = (1 + x^2) / (1 + 4x + x^2) with x = s R C, for an unloaded balanced twin-T.
    # Near the notch 1 + x^2 loses digits, so write it as (1 + x)(1 - x), with x imaginary.
    r, c = 10e3, 10e-9
    x = 2j * pi * f * r * c
    out = (1 - abs(x)) * (1 + abs(x)) / (1 + 4 * x + x * x)
    s = 2j * pi * f
    # Each T: the middle node is a weighted mean of its neighbours.
    a = (1 + out) / (2 + 2 * x)
    b = x * (1 + out) / (2 + 2 * x)
    currents = {"R1": (1 - a) / r, "R2": (a - out) / r, "C3": a * s * 2 * c, "C1": (1 - b) * s * c, "C2": (b - out) * s * c, "R3": b / (r / 2)}
    return {"in": 1, "a": a, "b": b, "out": out}, {"V1": -currents["R1"] - currents["C1"], **currents}


def two_sources(f):
    y = 2j * pi * f * 47e-9
    out = (1 / 1e3 + 2j / 2e3) / (1 / 1e3 + 1 / 2e3 + y)  # Millman's theorem
    i1, i2 = (1 - out) / 1e3, (2j - out) / 2e3
    return {"a": 1, "b": 2j, "out": out}, {"V1": -i1, "V2": -i2, "R1": i1, "R2": i2, "C1": out * y}


def butterworth(f):
    # From the load back to the source, taking the output as 1 and scaling at the end.
    s, r, c1, c2, l = 2j * pi * f, 50, 1.967e-9, 6.366e-9, 12.88e-6
    out = 1
    i_c3, i_r2 = s * c1, 1 / r
    i_l2 = i_c3 + i_r2
    b = out + s * l * i_l2
    i_c2 = b * s * c2
    i_l1 = i_l2 + i_c2
    a = b + s * l * i_l1
    i_c1 = a * s * c1
    i = i_l1 + i_c1
    k = 2 / (a + r * i)
    volts = {"in": 2 / k, "a": a, "b": b, "out": out}
    amps = {"V1": -i, "R1": i, "C1": i_c1, "L1": i_l1, "C2": i_c2, "L2": i_l2, "C3": i_c3, "R2": i_r2}
    return {n: v * k for n, v in volts.items()}, {n: v * k for n, v in amps.items()}


def delay_line(f):
    # From the load back to the source, as for the Butterworth filter.
    s, r, l, c = 2j * pi * f, 50, 250e-9, 100e-12
    volts, amps = {"n40": 1}, {"R2": 1 / r}
    v, i = 1, 1 / r
    for k in range(40, 0, -1):
        amps[f"C{k}"] = v * s * c
        i += v * s * c
        amps[f"L{k}"] = i
        v += s * l * i
        volts[f"n{k - 1}"] = v
    k = 1 / (v + r * i)
    volts["in"] = 1 / k
    amps.update(R1=i, V1=-i)
    return {n: x * k for n, x in volts.items()}, {n: x * k for n, x in amps.items()}


def capacitor_divider(f):
    i = 2j * pi * f * 0.75e-9
    return {"in": 1, "out": 0.25}, {"V1": -i, "C1": i, "C2": i}


def extreme_range(f):
    s, r1, c1, r2, c2 = 2j * pi * f, 1e-3, 1.0, 1e6, 1e-12
    z2 = r2 + 1 / (s * c2)
    z = parallel(1 / (s * c1), z2)
    i = 1 / (r1 + z)
    a = z * i
    i2 = a / z2
    return {"in": 1, "a": a, "out": i2 / (s * c2)}, {"V1": -i, "R1": i, "C1": a * s * c1, "R2": i2, "C2": i2}


def sine_source(f):
    s, r, l, v = 2j * pi * f, 1e3, 10e-3, exp(-1j * pi / 6)
    i = v / (r + s * l)
    return {"in": v, "out": i * s * l}, {"V1": -i, "R1": i, "L1": i}


def diode(f):
    # The bias point by bisection to 40 digits, then the slope of the curve there.
    s, r, c, sat, gmin = 2j * pi * f, 4.3e3, 1e-6, D("1e-14"), D("1e-12")
    low, high = D(0), D(1)
    for _ in range(130):
        v = (low + high) / 2
        surplus = (5 - v) / 4300 - sat * ((v / THERMAL).exp() - 1) - gmin * v
        low, high = (v, high) if surplus > 0 else (low, v)
    g = float(sat / THERMAL * (low / THERMAL).exp() + gmin)
    out = (1 / r) / (1 / r + g + s * c)
    i = (1 - out) / r
    return {"in": 1, "out": out}, {"V1": -i, "R1": i, "D1": out * g, "C1": out * s * c}


EXACT = {
    "01-rc-low-pass": rc_low_pass,
    "02-rc-high-pass": rc_high_pass,
    "03-rlc-resonance": series_rlc(10, 1e-3, 1e-6),
    "04-parallel-tank": parallel_tank,
    "05-sharp-resonance": series_rlc(1, 10e-3, 10e-9),
    "06-twin-t-notch": twin_t,
    "07-two-sources": two_sources,
    "08-butterworth-ladder": butterworth,
    "09-capacitor-divider": capacitor_divider,
    "10-extreme-range": extreme_range,
    "11-sine-source": sine_source,
    "12-diode-small-signal": diode,
    "17-delay-line": delay_line,
}
