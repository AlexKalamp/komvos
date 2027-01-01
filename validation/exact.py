"""Exact answers for the validation circuits, from hand-derived formulas.

Uses fractions, so there is no rounding. Each entry returns (node voltages,
voltage-source and op-amp currents). Currents follow the SPICE sign: positive into the
source's + end, or into an op-amp's output. These formulas do not use the solver's method (MNA).

A diode, MOSFET or op-amp circuit rarely has a formula, but by hand it comes down to one equation in one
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


def opamp(difference, gain="1e6", low="-15", high="15"):
    """The output for a given V(in+) - V(in-). Steep in the middle, flat at the limits."""
    middle, half = (D(high) + D(low)) / 2, (D(high) - D(low)) / 2
    steepness = abs(D(gain) * difference / half)
    fall = (-2 * steepness).exp() if steepness < 100 else D(0)  # beyond 100, nothing shows in 40 digits
    size = half * (1 - fall) / (1 + fall)
    return middle + (size if difference > 0 else -size)


# In each op-amp circuit, d is V(in+) - V(in-). The resistors give the output that
# a certain d needs, and the op-amp gives the output that it causes.
def inverting_amplifier():
    d = root(lambda d: opamp(d) + 11 * d + 10, -1, 1)
    n, out = -d, opamp(d)
    return {"in": D(1), "n": n, "out": out}, {"V1": -(1 - n) / 1000, "X1": (n - out) / 10000 - out / 2000}


def voltage_follower():
    out = opamp(root(lambda d: opamp(d) + d - 5, -1, 1))
    return {"in": D(10), "p": D(5), "out": out}, {"V1": D(-10) / 20000, "X1": -out / 100}


def summing_amplifier():
    inputs = {"a": (D(1), 10000), "b": (D(-2), 5000), "c": (D("0.5"), 2000)}

    def currents(n):
        return [(v - n) / r for v, r in inputs.values()]

    d = root(lambda d: opamp(d) + d + 10000 * sum(currents(-d)), -1, 1)
    n, out = -d, opamp(d)
    volts = {name: v for name, (v, _) in inputs.items()}
    return volts | {"n": n, "out": out}, {f"V{k + 1}": -i for k, i in enumerate(currents(n))} | {"X1": (n - out) / 10000}


def difference_amplifier():
    p = D("5.1") * 10 / 11
    d = root(lambda d: opamp(d) - (p - d) + 10 * (5 - (p - d)), -1, 1)
    n, out = p - d, opamp(d)
    volts = {"a": D(5), "b": D("5.1"), "p": p, "n": n, "out": out}
    return volts, {"V1": -(5 - n) / 1000, "V2": -(D("5.1") - p) / 1000, "X1": (n - out) / 10000}


def opamp_clipping():
    model = {"gain": "2e5", "low": 0, "high": 5}
    d = root(lambda d: opamp(d, **model) - 11 * (1 - d), 0, 1)
    n, out = 1 - d, opamp(d, **model)
    return {"in": D(1), "n": n, "out": out}, {"V1": D(0), "X1": (n - out) / 10000 - out / 1000}


def comparator():
    outputs = [opamp(D("2.3") - level, gain="1e5", low=0, high=5) for level in (1, 2, 3)]
    volts = {"top": D(4), "in": D("2.3"), "a": D(1), "b": D(2), "c": D(3)}
    volts |= {f"o{k + 1}": o for k, o in enumerate(outputs)}
    return volts, {"V1": D(-4) / 4000, "VIN": D(0)} | {f"X{k + 1}": -o / 10000 for k, o in enumerate(outputs)}


def precision_diode():
    def drop(out):
        return root(lambda f: diode(f) - out / 10000, 0, 1)

    difference = root(lambda d: opamp(d) - (D("0.1") - d) - drop(D("0.1") - d), 0, "0.1")
    out = D("0.1") - difference
    return {"in": D("0.1"), "d": opamp(difference), "out": out}, {"V1": D(0), "X1": -out / 10000}


def schmitt_trigger():
    # d = out / 2 - 9 and out cannot pass -15, so d is below -1.5: only the low state fits.
    out = opamp(root(lambda d: 2 * (d + 9) - opamp(d), -20, -2))
    return {"in": D(9), "p": out / 2, "out": out}, {"V1": D(0), "X1": -out / 20000}


def negative_resistance():
    out = opamp(root(lambda d: opamp(d) + 6 * d - 3, -1, 1))
    a, n = (1 + out) / 2, out / D("1.5")
    return {"in": D(1), "a": a, "n": n, "out": out}, {"V1": -(1 - a) / 1000, "X1": (a + n - 2 * out) / 1000}


def tanh(x):
    fall = (-2 * abs(x)).exp()
    size = (1 - fall) / (1 + fall)
    return size if x > 0 else -size


def opamp_offset():
    model = {"gain": "2e5", "low": -14, "high": 14}
    out = opamp(root(lambda d: opamp(d, **model) - 101 * (D("0.012") - d), -1, 1), **model)
    return {"in": D("0.01"), "n": out / 101, "out": out}, {"V1": D(0), "X1": -out / 101000}


def opamp_output_resistance():
    out = opamp(D(1), gain="1e5", low=-12, high=12) * 3 / 4
    return {"in": D(1), "out": out}, {"V1": D(0), "X1": -out / 300}


def opamp_overloaded():
    # The op-amp cannot reach its -10 V, so its inside is at the lower limit and pulls 20 mA at most.
    def missing(out):
        v = opamp((-out - 10) / 11, gain="2e5", low=-14, high=14) - out
        return -(D("0.02") * tanh(v / D("1.5")) + D("1e-12") * v) + out / 100 + (out - 1) / 11000

    out = root(missing, -9, 0)
    n = (10 + out) / 11
    return {"in": D(1), "n": n, "out": out}, {"V1": -(1 - n) / 1000, "X1": -out / 100 + (n - out) / 10000}


def opamp_drives_led():
    def current(out):
        v = D(10) - out
        return D("0.025") * tanh(v / D("2.5")) + D("1e-12") * v

    def led(v):
        return D("1e-18") * ((v / (D("1.9") * THERMAL)).exp() - 1) + D("1e-12") * v

    out = root(lambda v: led(v) - current(v), 0, 5)
    return {"in": D(3), "ref": D(2), "out": out}, {"V1": D(0), "V2": D(0), "X1": -current(out)}


def nmos(vgs, vds, vto, kp, modulation=0):
    """The square law: current into the drain, with the 1e-12 S leak from drain to source."""
    if vds < 0:
        return -nmos(vgs - vds, -vds, vto, kp, modulation)
    over = max(vgs - D(vto), D(0))
    channel = over * over / 2 if vds >= over else (over - vds / 2) * vds
    return D(kp) * channel * (1 + D(modulation) * vds) + D("1e-12") * vds


def pmos(vgs, vds, vto, kp, modulation=0):
    return -nmos(-vgs, -vds, -D(vto), kp, modulation)


def loaded_drain(supply, gate, ohms, *model):
    """Source at ground, resistor from the drain to V1."""
    supply = D(supply)
    d = root(lambda d: nmos(D(gate), d, *model) - (supply - d) / ohms, min(supply, 0), max(supply, 0))
    return d, (supply - d) / ohms


def nmos_switch():
    d, i = loaded_drain(12, 5, 1000, 2, "20e-3")
    return {"vdd": D(12), "g": D(5), "d": d}, {"V1": -i, "V2": D(0)}


def nmos_off():
    d = 12 / (1 + D("1e-6"))
    return {"vdd": D(12), "g": D("1.5"), "d": d}, {"V1": D("-1e-12") * d, "V2": D(0)}


def nmos_amplifier():
    def drain(s):  # the current in R4 also flows in R3
        return 12 - D(4700) * s / 1000

    s = root(lambda s: s / 1000 - nmos(4 - s, drain(s) - s, "1.5", "2e-3", "0.02"), 0, 2)
    return {"vdd": D(12), "g": D(4), "d": drain(s), "s": s}, {"V1": -s / 1000 - D(8) / 1000000}


def pmos_high_side():
    d = root(lambda d: d / 220 + pmos(D(-6), d - 9, -2, "10e-3", "0.01"), 0, 9)
    return {"vdd": D(9), "g": D(3), "d": d}, {"V1": -d / 220, "V2": D(0)}


def diode_connected():
    v = root(lambda v: nmos(v, v, "0.7", "500e-6") - D("1e-3"), 0, 10)
    return {"a": 2 * v, "b": v}, {}


def current_mirror():
    model = (1, "1e-3", "0.03")
    g = root(lambda g: nmos(g, g, *model) - (10 - g) / 8200, 0, 10)
    d = root(lambda d: nmos(g, d, *model) - (10 - d) / 2000, 0, 10)
    return {"vdd": D(10), "g": g, "d": d}, {"V1": -(10 - g) / 8200 - (10 - d) / 2000}


def cmos_inverter():
    def lower(out):
        return nmos(D("2.45"), out, 1, "200e-6", "0.02")

    out = root(lambda out: lower(out) + pmos(D("2.45") - 5, out - 5, -1, "200e-6", "0.02"), 0, 5)
    return {"vdd": D(5), "in": D("2.45"), "out": out}, {"V1": -lower(out), "V2": D(0)}


def nmos_backwards():
    d, i = loaded_drain(-3, 4, 500, 2, "5e-3", "0.05")
    return {"a": D(-3), "g": D(4), "d": d}, {"V1": -i, "V2": D(0)}


def source_follower():
    s = root(lambda s: s / 100 - nmos(24 - s, 48 - s, 3, 2, "0.005"), 0, 24)
    return {"vdd": D(48), "g": D(24), "s": s}, {"V1": -s / 100, "V2": D(0)}


def current_sink():
    # Unknown: the source voltage s, a hair below 1 V. The op-amp's curve gives the gate.
    def drain(s):
        return 12 - D(470) * s / 100

    s = root(lambda s: s / 100 - nmos(opamp(1 - s) - s, drain(s) - s, "2.5", "100e-3", "0.01"), 0, 1)
    volts = {"vdd": D(12), "ref": D(1), "s": s, "g": opamp(1 - s), "d": drain(s)}
    return volts, {"V1": -s / 100, "V2": D(0), "X1": D(0)}


def depletion_limiter():
    def current(s):
        return s / 47

    s = root(lambda s: current(s) - nmos(-s, 20 - 100 * current(s) - s, -2, "3e-3", "0.01"), 0, 2)
    return {"in": D(20), "d": 20 - 100 * current(s), "s": s}, {"V1": -current(s)}


def zener(volts, breakdown, at, **model):
    """Current through a diode with volts across it backwards, from cathode to anode. It reaches at (amperes)
    where volts is the breakdown voltage."""
    scale = D(model.get("emission", "1")) * THERMAL
    return D(at) * ((volts - D(breakdown)) / scale).exp() - diode(-volts, **model)


def zener_regulator():
    z = root(lambda z: zener(z, "5.1", "5e-3") + z / 1000 - (12 - z) / 470, 0, 12)
    return {"in": D(12), "z": z}, {"V1": -(12 - z) / 470}


def zener_clamp():
    # The same current goes forwards through D2 and backwards through D1.
    def forward(current):
        return root(lambda f: diode(f) - current, 0, 2)

    drop = root(lambda z: z + forward(zener(z, "5.1", "5e-3")) + 1000 * zener(z, "5.1", "5e-3") - 20, 0, 6)
    i = zener(drop, "5.1", "5e-3")
    return {"in": D(20), "a": drop + forward(i), "m": forward(i)}, {"V1": -i}


def reverse_diode(source, ohms, node, breakdown, at, **model):
    source, ohms = D(source), D(ohms)
    v = root(lambda v: zener(v, breakdown, at, **model) - (source - v) / ohms, 0, source)
    return {"in": source, node: v}, {"V1": -(source - v) / ohms}


def diode_with_resistance(source, ohms, series, **model):
    source, ohms, series = D(source), D(ohms), D(series)
    v = root(lambda v: diode(v, **model) - (source - v) / (ohms + series), 0, 3)
    i = (source - v) / (ohms + series)
    return {"in": source, "a": v + i * series}, {"V1": -i}


ON, OFF = F(1, 100), F(10) ** 12  # ohms, of a switch


def switches():
    load = parallel(3000, OFF, OFF + 1000)
    i = 10 / (ON + 1000 + load)
    out = i * load
    return {"in": F(10), "a": 10 - i * ON, "out": out, "b": out * 1000 / (OFF + 1000)}, {"V1": -i}


def switch_values():
    i, j = F(10, 1050), F(10, 1001000)
    return {"in": F(10), "a": 1000 * i, "b": 1000 * j}, {"V1": -i - j}


def transformer_dc():
    return {"in": F(5), "p": F(10, 102), "s": F(0)}, {"V1": F(-5, 102), "L1": F(5, 102), "L2": F(0)}


def voltage_gain():
    # 6 V across 1k + 2k + 3k: 1 mA. E1 multiplies the 2 V on the 2k.
    out = F(-9, 2) * 2
    return {"in": F(6), "a": F(5), "b": F(3), "out": out}, {"V1": F(-1, 1000), "E1": -out / 1000}


def transconductance():
    # G1 pushes 2 mS times V(g) into g itself: a conductance of -2 mS.
    g = F(3, 10000) / (F(1, 10000) + F(1, 22000) - F(2, 1000))
    return {"in": F(3), "g": g, "d": -g * 2 * F(1500, 1000)}, {"V1": -(3 - g) / 10000}


def current_gain():
    # 2 mA divides between 1k and 3k; F1 pushes 40 times the smaller part into 100 ohms.
    i = F(2, 1000) / 4
    return {"a": 3000 * i, "b": 3000 * i, "out": 40 * i * 100}, {"V1": i}


def transresistance():
    # out = 250 ohms times the current that V1 delivers, and that depends on out.
    out = 250 * (F(9, 470) + F(9, 1000)) / (1 + F(250, 470))
    through = (9 - out) / 470
    return {"in": F(9), "out": out}, {"V1": -through - F(9, 1000), "H1": through}


def controlled_loop():
    # With a = V(a): b = 3a, 3a mA through V2, d = 3a, 3a mA through V3, g = 0.9a. The sum of currents at a gives a.
    a = 1 / (1 + F(1, 10) / 2)
    ma = 3 * a / 1000
    return ({"in": F(1), "a": a, "b": 3 * a, "c": F(0), "d": 3 * a, "e": 6 * a, "f": F(0), "g": a * 9 / 10},
            {"V1": -(1 - a) / 1000, "E1": -ma, "V2": ma, "V3": ma, "H1": a / 10 / 2000})


def real_npn(vbe, vbc, bf, early=None, knee=None):
    """Gummel and Poon's collector current of a forward transistor, into the collector: the simple one divided by qb."""
    def ideal(volts):
        return D("1e-14") * ((volts / THERMAL).exp() - 1)
    q1 = 1 / (1 - vbc / D(early)) if early else D(1)
    qb = q1 * (1 + (1 + 4 * ideal(vbe) / D(knee)).sqrt()) / 2 if knee else q1
    leak = D("1e-12")
    back = ideal(vbc) + leak * vbc  # BR is 1
    return (ideal(vbe) - ideal(vbc)) / qb - back, ideal(vbe) / bf + leak * vbe + back


def early_effect():
    ic, ib = real_npn(D("0.65"), D("0.65") - 10, 150, early=50)
    return {"b": D("0.65"), "c": D(10)}, {"V1": -ib, "V2": -ic}


def high_current():
    vb = D("0.9")
    c = root(lambda c: real_npn(vb, vb - c, 200, knee="0.02")[0] - (5 - c) / 10, 0, 5)
    return {"vcc": D(5), "b": vb, "c": c}, {"V1": -(5 - c) / 10, "V2": -real_npn(vb, vb - c, 200, knee="0.02")[1]}



def multiplier():
    out = F(3) * F(-5, 2) / 5
    return {"a": F(3), "b": F(-5, 2), "out": out}, {"V1": F(0), "V2": F(0), "B1": -out / 1000}


def square_law_load():
    # 2m v^2 = (10 - v) / 1k is 2 v^2 + v - 10 = 0, with the answer v = 2.
    return {"in": F(10), "out": F(2)}, {"V1": F(-8, 1000)}


def formula_diode():
    def current(v):
        return D("1e-12") * ((v / D("0.025")).exp() - 1)
    v = root(lambda v: current(v) - (5 - v) / 1000, D(0), D(5))
    return {"in": D(5), "a": v}, {"V1": -current(v)}


def formula_limits():
    # Between its limits:  out = 1e4 (1.2 - out / 3).
    out = F(12000) / (1 + F(10000, 3))
    return {"in": F(6, 5), "out": out, "fb": out / 3, "top": F(5)}, {"V1": F(0), "B1": -out / 3000, "B2": F(-5, 1000)}


def formula_of_currents():
    # The root of 4 mA times 9 mA is 6 mA, into 500 ohm.
    a, b = F(4, 1000), F(9, 1000)
    return {"a": F(4), "s1": F(0), "b": F(9), "s2": F(0), "out": F(3)}, {"V1": -a, "VS1": a, "V2": -b, "VS2": b}


def formula_choice():
    x, y = F(3 + 2), F(-5 * 2)
    i = (x - y) / 1000
    return {"a": F(-3), "b": F(2), "x": x, "y": y}, {"V1": F(0), "V2": F(0), "B1": -i, "B2": i}


def imported_settings():
    # X1 has 1k and 1k 0.25 / 0.75. X2 has 2k and 2k, and behind them 2k and 2k (1/3) / (2/3).
    first = F(12) / (1000 + F(1000, 3))
    low = parallel(2000, 3000)
    mid = 12 * low / (2000 + low)
    second = (12 - mid) / 2000
    return ({"in": F(12), "a": first * F(1000, 3), "b": mid / 3},
            {"V1": -first - second, "X1.a": first, "X1.b": F(0), "X1.c": -first, "X2.in": second, "X2.out": F(0), "X2.ref": -second})


def imported_varistor():
    def current(v):
        return D("1e-3") * (v / 20) ** 9 + v / D("1e8")
    v = root(lambda v: current(v) - (60 - v) / 1000, D(0), D(60))
    i = current(v)
    return {"in": D(60), "out": v}, {"V1": -i, "X1.1": i, "X1.2": -i}


def imported_switches():
    # The logarithm of the resistance goes from ln(1M) at 1 V to ln(10) at 3 V, along 1.5 x - 2 x^3 for x from -0.5 to 0.5.
    middle, ratio, x = (D(10) * D("1e6")).ln() / 2, (D(10) / D("1e6")).ln(), D("-0.1")
    ohms = (middle + ratio * (D("1.5") * x - 2 * x**3)).exp()
    first, coil, second = 5 / (1000 + ohms), D("1.5") / 100, 5 / D("50.1")
    return ({"vcc": D(5), "c": D("1.8"), "p": first * ohms, "coil": D("1.5"), "q": second / 10},
            {"V1": -first - second, "V2": D("-1.8e-6"), "V3": -coil, "X1.p": first, "X1.n": -first, "X1.c": D("1.8e-6"),
             "X2.a": coil, "X2.b": -coil, "X2.p": second, "X2.n": -second})


def imported_formula_opamp():
    # The first is linear: y = -1e5 n, behind 75 ohm. The second is at its limit, 1.5 V from the supply.
    vin, rout = F(3, 2), 75
    # n = (4 in + out) / 5  and  (y - out) / 75 = (out - n) / 40k
    # so  -1e5 (4 in + out) / 5 - out = 75 / 40k (out - (4 in + out) / 5)
    share = F(rout, 40000)
    out = -(F(100000 * 4, 5) - share * F(4, 5)) * vin / (F(100000, 5) + 1 + share * F(4, 5))
    n = (4 * vin + out) / 5
    first = (n - out) / 40000
    y = F(-21, 2)
    # Into 2k and, by way of 110k, to the input.
    top = (y / rout + vin / 110000) / (F(1, rout) + F(1, 2000) + F(1, 110000))
    m = vin + (top - vin) * 10000 / 110000
    second = (top - y) / rout
    supply = F(1, 1000) + 24 * F(20, 10**6) + 24**2 * F(1, 10**6)
    volts = {"vp": F(12), "vm": F(-12), "in": vin, "n": n, "out": out, "m": m, "top": top}
    amps = {"V1": -2 * supply, "V2": 2 * supply, "V3": -(vin - n) / 10000 - (vin - m) / 10000}
    for x, current in (("X1", first), ("X2", second)):
        amps |= {f"{x}.inp": F(0), f"{x}.inn": F(0), f"{x}.vcc": supply, f"{x}.vee": -supply, f"{x}.out": current}
    return volts, amps


def imported_polynomial():
    z1 = F(4 * 3, 10) + F(4**2, 100)
    z = z1 * 1000 / 1050
    # The curve goes from 1 mA at 1 V to 2 mA at 10 V:  1m + (t - 1) 1m / 9 = (8 - t) / 2k
    t = (F(4) - F(8, 9)) / (F(1, 9) + F(1, 2))
    i = (8 - t) / 2000
    return ({"x": F(4), "y": F(3), "z": z, "in": F(8), "t": t},
            {"V1": F(-4, 100000), "V2": F(-3, 100000), "V3": -i, "X1.x": F(4, 100000), "X1.y": F(3, 100000), "X1.z": -z / 1000, "X2.a": i, "X2.b": -i})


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
    "27-inverting-amplifier": inverting_amplifier,
    "28-voltage-follower": voltage_follower,
    "29-summing-amplifier": summing_amplifier,
    "30-difference-amplifier": difference_amplifier,
    "32-opamp-clipping": opamp_clipping,
    "33-comparator": comparator,
    "34-precision-diode": precision_diode,
    "36-schmitt-trigger": schmitt_trigger,
    "37-negative-resistance": negative_resistance,
    "38-nmos-switch": nmos_switch,
    "39-nmos-off": nmos_off,
    "40-nmos-amplifier": nmos_amplifier,
    "41-pmos-high-side": pmos_high_side,
    "42-diode-connected": diode_connected,
    "43-current-mirror": current_mirror,
    "44-cmos-inverter": cmos_inverter,
    "46-nmos-backwards": nmos_backwards,
    "47-source-follower": source_follower,
    "50-current-sink": current_sink,
    "51-depletion-limiter": depletion_limiter,
    "58-zener-regulator": zener_regulator,
    "59-zener-clamp": zener_clamp,
    "60-zener-starved": lambda: reverse_diode(4, 1000, "z", "5.1", "5e-3"),
    "62-high-voltage-breakdown": lambda: reverse_diode(1200, 100000, "a", 1000, "5e-6", saturation="1e-9", emission="1.8"),
    "63-led": lambda: diode_with_resistance(5, 150, 4, saturation="1e-18", emission="1.8"),
    "64-diode-series-resistance": lambda: diode_with_resistance(12, 1, "0.03", saturation="1e-9", emission="1.8"),
    "65-switches": switches,
    "66-switch-values": switch_values,
    "67-transformer-dc": transformer_dc,
    # 11-resistor-grid, 31-instrumentation-amplifier, 45, 48, 49 and the NPN and PNP transistors have no formula here: compared with
    # ngspice only. Tests in solver/tests check the transistor equations.
    "71-opamp-offset": opamp_offset,
    "72-opamp-output-resistance": opamp_output_resistance,
    "73-opamp-overloaded": opamp_overloaded,
    "74-opamp-drives-led": opamp_drives_led,
    "76-voltage-gain": voltage_gain,
    "77-transconductance": transconductance,
    "78-current-gain": current_gain,
    "79-transresistance": transresistance,
    "80-controlled-loop": controlled_loop,
    "81-early-effect": early_effect,
    "83-high-current": high_current,
    "98-multiplier": multiplier,
    "99-square-law-load": square_law_load,
    "100-formula-diode": formula_diode,
    "101-formula-limits": formula_limits,
    "102-formula-of-currents": formula_of_currents,
    "103-formula-choice": formula_choice,
    "104-imported-settings": imported_settings,
    "105-imported-varistor": imported_varistor,
    "106-imported-switches": imported_switches,
    "107-imported-formula-opamp": imported_formula_opamp,
    "108-imported-polynomial": imported_polynomial,
}
