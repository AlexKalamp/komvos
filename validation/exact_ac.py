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


GAIN = 1e6  # of every op-amp below: V(out) = GAIN (V(in+) - V(in-))


def scaled(k, volts, amps):
    """For answers worked out from the output back to the input."""
    return {n: v * k for n, v in volts.items()}, {n: v * k for n, v in amps.items()}


def lossy_integrator(f):
    r1, y2 = 1e4, 1 / 1e5 + 2j * pi * f * 10e-9
    out = -(1 / r1) / (y2 * (1 + 1 / GAIN) + 1 / (GAIN * r1))
    n = -out / GAIN
    i = (1 - n) / r1
    return {"in": 1, "n": n, "out": out}, {"V1": -i, "R1": i, "R2": (n - out) / 1e5, "C1": (n - out) * 2j * pi * f * 10e-9, "X1": i}


def sallen_key(f):
    s, r, c1, c2 = 2j * pi * f, 1e4, 22e-9, 11e-9
    out = 1
    b = out * (1 + 1 / GAIN)
    i2 = b * s * c2
    a = b + r * i2
    ic1 = (a - out) * s * c1
    i1 = i2 + ic1
    vin = a + r * i1
    return scaled(1 / vin, {"in": vin, "a": a, "b": b, "out": out}, {"V1": -i1, "R1": i1, "R2": i2, "C1": ic1, "C2": i2, "X1": ic1})


def state_variable(f):
    s, r, c = 2j * pi * f, 1e4, 10e-9
    lp = 1
    y = -lp / GAIN
    ic2 = (y - lp) * s * c
    bp = y + r * ic2
    x = -bp / GAIN
    ic1 = (x - bp) * s * c
    hp = x + r * ic1
    p = bp / 10
    n = p - hp / GAIN
    vin = 3 * n - lp - hp
    i1, i2, i3, i4 = (vin - n) / r, (lp - n) / r, (n - hp) / r, bp / 1e5
    volts = {"in": vin, "n": n, "p": p, "hp": hp, "x": x, "bp": bp, "y": y, "lp": lp}
    amps = {"V1": -i1, "R1": i1, "R2": i2, "R3": i3, "R4": i4, "R5": i4, "R6": ic1, "C1": ic1, "R7": ic2, "C2": ic2,
            "X1": i3 - ic1, "X2": ic1 - i4 - ic2, "X3": ic2 - i2}
    return scaled(1 / vin, volts, amps)


def gyrator(f):
    s, r1, r2, r3, c1, c2 = 2j * pi * f, 1e4, 100, 1e5, 100e-9, 1e-6
    out = 1
    p = out * (1 + 1 / GAIN)
    i3 = p / r3
    a = p + i3 / (s * c1)
    i2, ic2 = (a - out) / r2, a * s * c2
    i1 = i2 + i3 + ic2
    vin = a + r1 * i1
    return scaled(1 / vin, {"in": vin, "a": a, "p": p, "out": out}, {"V1": -i1, "R1": i1, "C2": ic2, "R2": i2, "C1": i3, "R3": i3, "X1": i2})


def saturated_opamp(f):
    s = 2j * pi * f
    n = (1 / 1e3) / (1 / 1e3 + 1 / 1e4 + s * 1e-9)
    i = (1 - n) / 1e3
    return {"in": 1, "n": n, "out": 0}, {"V1": -i, "R1": i, "R2": n / 1e4, "C1": n * s * 1e-9, "X1": n / 1e4}


def square_law(balance, vto, kp, modulation):
    """Finds the bias of a saturated MOSFET, then its two slopes there: per volt at the
    gate and per volt at the drain. balance gives (vgs, vds) for a drain current."""
    low, high = D(0), D(1)
    for _ in range(130):
        i = (low + high) / 2
        vgs, vds = balance(i)
        over = max(vgs - D(vto), D(0))
        low, high = (i, high) if D(kp) / 2 * over**2 * (1 + D(modulation) * vds) + D("1e-12") * vds > i else (low, i)
    vgs, vds = balance(low)
    over = vgs - D(vto)
    assert vds > over > 0  # saturated, as assumed
    return float(D(kp) * over * (1 + D(modulation) * vds)), float(D(kp) / 2 * over**2 * D(modulation) + D("1e-12"))


def common_source(f):
    s = 2j * pi * f
    gm, gd = square_law(lambda i: (4 - 1000 * i, 12 - 5700 * i), "1.5", "2e-3", "0.02")
    rg, rd, ys = 1e6 / 3, 4.7e3, 1 / 1e3 + s * 100e-6
    ig = 1 / (rg + 1 / (s * 100e-9))
    g = ig * rg
    # id = gm (g - vs) + gd (d - vs), vs = id / ys, d = -id rd
    i = gm * g / (1 + (gm + gd) / ys + gd * rd)
    vs, d = i / ys, -i * rd
    volts = {"vdd": 0, "in": 1, "g": g, "d": d, "s": vs}
    amps = {"V1": g / 1e6 + d / rd, "V2": -ig, "C1": ig, "R1": -g / 1e6, "R2": g / 5e5, "R3": i, "R4": vs / 1e3, "C2": vs * s * 100e-6,
            "M1.d": i, "M1.g": 0, "M1.s": -i}
    return volts, amps


def source_follower(f):
    s = 2j * pi * f
    gm, gd = square_law(lambda i: (6 - 1000 * i, 12 - 1000 * i), 2, "10e-3", "0.01")
    y = 1 / 1e3 + s * 10e-9
    out = gm / (gm + gd + y)
    return {"vdd": 0, "g": 1, "s": out}, {"V1": -out * y, "V2": 0, "R1": out / 1e3, "C1": out * s * 10e-9,
                                       "M1.d": out * y, "M1.g": 0, "M1.s": -out * y}


def controlled_resistor(f):
    s = 2j * pi * f
    on, y = 1e-3 * 2 + 1e-12, 1 / 1e5 + s * 100e-9
    out = on / (on + y)
    return {"in": 1, "g": 0, "out": out}, {"V1": -out * y, "V2": 0, "C1": out * s * 100e-9, "R1": out / 1e5,
                                         "M1.d": out * y, "M1.g": 0, "M1.s": -out * y}


def depletion(cjo, vj, m, v):
    """Capacitance of a junction with v volts across it, forwards. From half of VJ on, SPICE
    continues along the tangent, since the formula would run off to infinity."""
    if v < vj / 2:
        return cjo * (1 - v / vj) ** -m
    return cjo * 0.5 ** (-1 - m) * (1 - 0.5 * (1 + m) + m * v / vj)


def bisect(surplus, low, high):
    """Where surplus, falling, passes zero."""
    low, high = D(low), D(high)
    for _ in range(130):
        middle = (low + high) / 2
        low, high = (middle, high) if surplus(middle) > 0 else (low, middle)
    return low


def varactor_tuning(f):
    # Blocking at 3 V, less 0.3 nV that its leak drops over the resistor. Near resonance that matters.
    s, r, l, c = 2j * pi * f, 100, 10e-6, depletion(100e-12, 1, 0.5, -3 + 100 * (1e-14 + 3e-12))
    y = s * c + 1e-12
    out = 1 / (1 + y * (r + s * l))
    i = out * y
    return {"in": 1, "a": 1 - i * r, "out": out}, {"V1": -i, "R1": i, "L1": i, "D1": -i}


def diode_diffusion(f):
    sat, gmin = D("1e-14"), D("1e-12")
    v = bisect(lambda v: D("1e-3") - v / 10000 - sat * ((v / THERMAL).exp() - 1) - gmin * v, 0, 1)
    slope = float(sat / THERMAL * (v / THERMAL).exp())
    y = slope + 1e-12 + 2j * pi * f * (100e-9 * slope + depletion(10e-12, 1, 0.5, float(v)))
    a = 1e-3 / (y + 1e-4)
    return {"a": a}, {"I1": 1e-3, "R1": a * 1e-4, "D1": a * y}


def transit_frequency(f):
    # 10 uA into the base: IS / BF (exp(vbe / Vt) - 1), and the small currents of the blocking collector junction.
    s, sat, gmin = 2j * pi * f, D("1e-14"), D("1e-12")
    v = bisect(lambda v: D("1e-5") - sat / 100 * ((v / THERMAL).exp() - 1) + sat - gmin * (2 * v - 5), 0, 1)
    gm = float(sat / THERMAL * (v / THERMAL).exp())
    into_emitter = gm / 100 + 1e-12 + s * (400e-12 * gm + depletion(5e-12, 0.75, 0.33, float(v)))
    into_collector = 1e-12 + s * depletion(4e-12, 0.75, 0.33, float(v) - 5)
    b = 1e-6 / (into_emitter + into_collector)
    c = b * (gm - into_collector)
    return {"c": 0, "b": b}, {"V1": -c, "I1": 1e-6, "Q1.c": c, "Q1.b": 1e-6, "Q1.e": -c - 1e-6}


def miller_effect(f):
    s, rg, rd = 2j * pi * f, 10e3, 5e3
    gm, gd = square_law(lambda i: (3 + 0 * i, 12 - 5000 * i), 2, "2e-3", 0)
    cgs, cgd = s * 50e-12, s * 5e-12
    # At the drain: gm g + gd d + d / rd = cgd (g - d).
    gain = (cgd - gm) / (gd + 1 / rd + cgd)
    into_gate = cgs + cgd * (1 - gain)
    g = 1 / (1 + rg * into_gate)
    d, ig = gain * g, g * into_gate
    drain = -d / rd
    return {"vdd": 0, "in": 1, "g": g, "d": d}, {"V1": d / rd, "V2": -ig, "R1": ig, "R2": -d / rd,
                                               "M1.d": drain, "M1.g": ig, "M1.s": -drain - ig}


def coupled(source, z1, z2, m):
    """Currents in two loops of impedance z1 and z2, coupled by m = j w M, with the source in the first."""
    both = z1 * z2 - m * m
    return source * z2 / both, -source * m / both


def transformer(f):
    s = 2j * pi * f
    m = s * 0.99 * 20e-3
    i1, i2 = coupled(1, 50 + s * 10e-3, 1000 + s * 40e-3, m)
    return {"in": 1, "p": 1 - 50 * i1, "s": -1000 * i2}, {"V1": -i1, "R1": i1, "L1": i1, "L2": i2, "R2": -i2}


def coupled_resonators(f):
    # Each side is R and C in parallel. On the left turn the source and R1 into a Thevenin equivalent.
    s = 2j * pi * f
    y = 1 / 100e3 + s * 250e-12
    z = 1 / y
    i1, i2 = coupled(1 / 100e3 * z, z + 1 + s * 100e-6, z + 1 + s * 100e-6, s * 0.02 * 100e-6)
    out = -z * i2
    p = (1 / 100e3 - i1) * z
    into = (1 - p) / 100e3
    return {"in": 1, "p": p, "s": out}, {"V1": -into, "R1": into, "L1": i1, "C1": p * s * 250e-12, "L2": i2, "C2": out * s * 250e-12, "R2": out / 100e3}


def zener_ripple(f):
    scale = THERMAL
    def current(z):
        return D("5e-3") * ((z - D("5.1")) / scale).exp() - D("1e-14") * ((-z / scale).exp() - 1) + D("1e-12") * z
    z = bisect(lambda z: (12 - z) / 470 - current(z), 0, 12)
    slope = float((D("5e-3") * ((z - D("5.1")) / scale).exp() + D("1e-14") * (-z / scale).exp()) / scale) + 1e-12
    c = 2j * pi * f * 100e-9
    out = 1 / (1 + 470 * (slope + c))
    return {"in": 1, "z": out}, {"V1": -(1 - out) / 470, "R1": (1 - out) / 470, "D1": -out * slope, "C1": out * c}


def diode_as_capacitor(f):
    # Its leak of 5 pA moves the 5 V across it by less than a nanovolt.
    y = 2j * pi * f * depletion(100e-12, 1, 0.5, -5 + 120 * (5e-12 + 1e-14)) + 1e-12
    i = y / (1 + 120 * y)
    return {"in": 1, "a": 1 - 100 * i}, {"V1": -i, "R1": i, "D1": -i}


def switched_filter(f):
    s = 2j * pi * f
    y1, y2, y3 = s * 10e-9, s * 90e-9 / (1 + s * 90e-9 * 0.01), s * 1e-6 / (1 + s * 1e-6 * 1e12)
    out = 1 / (1 + 1000 * (y1 + y2 + y3))
    i = (y1 + y2 + y3) * out
    return ({"in": 1, "out": out, "a": out / (1 + s * 90e-9 * 0.01), "b": out / (1 + s * 1e6)},
            {"V1": -i, "R1": i, "C1": y1 * out, "S1": y2 * out, "C2": y2 * out, "S2": y3 * out, "C3": y3 * out})


def open_loop(f, gain, gbw):
    """An op-amp whose gain falls from GAIN, along gbw / f."""
    return gain / (1 + 1j * f * gain / gbw)


def opamp_bandwidth(f):
    a = open_loop(f, 2e5, 1e6)
    out = a / (1 + a / 100)
    return {"in": 1, "n": out / 100, "out": out}, {"V1": 0, "R1": out / 1e5, "R2": -out / 1e5, "X1": -out / 1e5}


def real_integrator(f):
    a, y = open_loop(f, 1e5, 1e6), 2j * pi * f * 1e-9
    n = 1e-4 / (1e-4 + y * (1 + a))
    i = (1 - n) / 1e4
    return {"in": 1, "n": n, "out": -a * n}, {"V1": -i, "R1": i, "C1": i, "X1": i}


def sallen_key_slow(f):
    s, a0 = 2j * pi * f, open_loop(f, 2e5, 1e6)
    # From p = 1 backwards. inside = a0 (p - out), and (inside - out) / 75 + (a - out) s C1 = 0.
    p, i2 = 1, s * 225e-12
    a = p + 1e4 * i2
    c = s * 450e-12
    out = (a0 * p / 75 + a * c) / ((1 + a0) / 75 + c)
    ic = (a - out) * c
    i1 = i2 + ic
    vin = a + 1e4 * i1
    return scaled(1 / vin, {"in": vin, "a": a, "p": p, "out": out}, {"V1": -i1, "R1": i1, "R2": i2, "C1": ic, "C2": i2, "X1": ic})


def capacitive_load(f):
    s, a = 2j * pi * f, open_loop(f, 2e5, 3e6)
    out = a / (1 + a + 125 * s * 10e-9)
    return {"in": 1, "out": out}, {"V1": 0, "C1": out * s * 10e-9, "X1": -out * s * 10e-9}


def output_impedance(f):
    a = open_loop(f, 2e5, 1e6)
    # 1 A into the output: (out + a out / 2) / 75 + out / 20 kohm = 1.
    out = 1 / ((1 + a / 2) / 75 + 1 / 2e4)
    return {"n": out / 2, "out": out}, {"I1": 1, "R1": -out / 2e4, "R2": out / 2e4, "X1": 1 - out / 2e4}


def controlled_gyrator(f):
    # Two controlled currents of 1 mS turn C1 into a coil of C1 / (1 mS)^2 = 0.1 H, beside C2.
    s, r, g, c1, c2 = 2j * pi * f, 1e3, 1e-3, 100e-9, 10e-9
    a = parallel(r, 1 / (s * c2), s * c1 / g**2) / r
    b = g * a / (s * c1)
    i = (1 - a) / r
    return {"in": 1, "a": a, "b": b}, {"V1": -i, "R1": i, "G1": g * b, "G2": g * a, "C1": g * a, "C2": s * c2 * a}


def current_feedback(f):
    s = 2j * pi * f
    a = 1 / (1 + s * 1e-6 * 100)
    i = s * 1e-6 * a
    c = 500 * i
    # The coil brings (c - d) / sL to d, and F1 takes 0.2 i away.
    d = (c / (s * 10e-3) - 0.2 * i) / (1 / (s * 10e-3) + 1e-3)
    coil, out = (c - d) / (s * 10e-3), 2 * (d - a)
    return ({"in": 1, "a": a, "b": a, "c": c, "d": d, "out": out},
            {"V1": -i, "R1": i, "VS": i, "C1": i, "H1": -coil, "L1": coil, "R2": d / 1e3, "F1": 0.2 * i, "E1": -out / 1e3, "R3": out / 1e3})


def voltage_controlled_gain(f):
    # Around in = 0 the square adds nothing, so what is left is the 4 V.
    s = 2j * pi * f
    out = 4 / (1 + s * 1e-4)
    i = (4 - out) / 1e3
    return {"in": 1, "gain": 0, "x": 4, "out": out}, {"V1": 0, "V2": 0, "B1": -i, "R1": i, "C1": i}


def formula_diode_slope(f):
    low, high = D(0), D(5)
    for _ in range(100):
        v = (low + high) / 2
        low, high = (low, v) if D("1e-12") * ((v / D("0.025")).exp() - 1) > (5 - v) / 1000 else (v, high)
    slope = float(D("1e-12") / D("0.025") * (v / D("0.025")).exp())
    a = 1e-3 / (1e-3 + slope + 2j * pi * f * 1e-6)
    i = (1 - a) / 1e3
    return {"in": 1, "a": a}, {"V1": -i, "R1": i, "B1": slope * a, "C1": 2j * pi * f * 1e-6 * a}


def imported_formula_opamp(f):
    # GIN 6.2831853 GBW C1 into RX and CX, then 75 ohm. The feedback and the load are the 11k of R1 and R2.
    c = 10e-9
    g = 6.2831853 * 1e6 * c
    gain = g / (g / 1e5 + 2j * pi * f * c)
    share = 11e3 / (11e3 + 75)
    out = gain * share / (1 + gain * share / 11)
    i = out / 11e3
    return ({"vp": 0, "vm": 0, "in": 1, "n": out / 11, "out": out},
            {"V1": 0, "V2": 0, "V3": 0, "X1.inp": 0, "X1.inn": 0, "X1.vcc": 0, "X1.vee": 0, "X1.out": -i, "R1": i, "R2": i})


def imported_switch_half_way(f):
    # Half way between 1 V and 3 V the resistance is the root of 10 ohm times 1 Mohm.
    s, r = 2j * pi * f, (10 * 1e6) ** 0.5
    out = (1 / r) / (1 / r + 1e-4 + s * 1e-8)
    i = (1 - out) / r
    return {"in": 1, "c": 0, "out": out}, {"V1": -i, "V2": 0, "X1.p": i, "X1.n": -i, "X1.c": 0, "C1": s * 1e-8 * out, "R1": out / 1e4}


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
    "18-lossy-integrator": lossy_integrator,
    "19-sallen-key": sallen_key,
    "20-state-variable-filter": state_variable,
    "21-gyrator": gyrator,
    "22-saturated-opamp": saturated_opamp,
    "23-common-source": common_source,
    "24-source-follower": source_follower,
    "27-voltage-controlled-resistor": controlled_resistor,
    "28-varactor-tuning": varactor_tuning,
    "29-diode-diffusion": diode_diffusion,
    "30-transit-frequency": transit_frequency,
    "33-miller-effect": miller_effect,
    "36-transformer": transformer,
    "37-coupled-resonators": coupled_resonators,
    "39-zener-ripple": zener_ripple,
    "41-diode-as-capacitor": diode_as_capacitor,
    "42-switched-filter": switched_filter,
    "44-opamp-bandwidth": opamp_bandwidth,
    "45-real-integrator": real_integrator,
    "46-sallen-key-slow-opamp": sallen_key_slow,
    "47-opamp-capacitive-load": capacitive_load,
    "48-opamp-output-impedance": output_impedance,
    "50-gyrator": controlled_gyrator,
    "51-current-feedback": current_feedback,
    "58-voltage-controlled-gain": voltage_controlled_gain,
    "59-formula-diode-slope": formula_diode_slope,
    "60-imported-formula-opamp": imported_formula_opamp,
    "61-imported-switch-half-way": imported_switch_half_way,
}
