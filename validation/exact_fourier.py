"""Exact harmonics for the circuits in validation/fourier.

Each entry gives (node voltages, currents), each with its harmonics c[0] to c[20] as complex numbers:
  v(t) = Re(c[0] + c[1] exp(j w t) + c[2] exp(2 j w t) + ...)
A pulse is known from its corners alone, and a linear circuit multiplies each harmonic by its own factor. For a
circuit with a curve, the wave itself is known at any time: from a formula, or by bisection. Its harmonics are then sums over
evenly spaced times, which for a smooth wave that repeats is as good as an integral.
"""

from cmath import exp
from math import expm1, pi, sin, tanh

from exact import THERMAL

COUNT = 20
VT = float(THERMAL)


def pulse(low, high, delay, rise, fall, width, period):
    """The second derivative of straight lines is a row of spikes, one at each corner."""
    up, down = (high - low) / rise, (high - low) / fall
    corners = [(delay, up), (delay + rise, -up), (delay + rise + width, -down), (delay + rise + width + fall, down)]
    out = [low + (high - low) * (width + rise / 2 + fall / 2) / period]
    for k in range(1, COUNT + 1):
        jw = 2j * pi * k / period
        out.append(2 / period * sum(bend * exp(-jw * t) for t, bend in corners) / jw**2)
    return out


def sine(offset, amplitude):
    return [offset, -1j * amplitude] + [0] * (COUNT - 1)


def sampled(wave, frequency, samples=8192):
    """wave: a function of time that gives (voltages, currents)."""
    points = [wave((n + 0.5) / samples / frequency) for n in range(samples)]
    out = []
    for kind in (0, 1):
        signals = {}
        for name in points[0][kind]:
            values = [p[kind][name] for p in points]
            signals[name] = [(1 if k == 0 else 2) / samples * sum(v * exp(-2j * pi * k * (n + 0.5) / samples) for n, v in enumerate(values)) for k in range(COUNT + 1)]
        out.append(signals)
    return tuple(out)


def times(factor, wave, frequency):
    return [factor(2j * pi * k * frequency) * c for k, c in enumerate(wave)]


def scaled(wave, factor):
    return [factor * c for c in wave]


def sine_divider():
    i = sine(1 / 4e3, 5 / 4e3)
    return {"in": sine(1, 5), "out": sine(0.75, 3.75)}, {"V1": scaled(i, -1), "R1": i, "R2": i}


def across_1k(*numbers):
    def answer():
        wave = pulse(*numbers)
        return {"in": wave}, {"V1": scaled(wave, -1e-3), "R1": scaled(wave, 1e-3)}

    return answer


def filtered_square():
    wave, rc = pulse(-1, 1, 0, 1e-6, 1e-6, 499e-6, 1e-3), 1e3 * 159e-9
    i = times(lambda s: s * 159e-9 / (1 + s * rc), wave, 1e3)
    return {"in": wave, "out": times(lambda s: 1 / (1 + s * rc), wave, 1e3)}, {"V1": scaled(i, -1), "R1": i, "C1": i}


def soft_clipping():
    def at(t):
        vin = sin(2 * pi * 1e3 * t)
        out = 2 * tanh(vin)
        return {"in": vin, "out": out}, {"V1": 0.0, "R1": out / 1e3, "X1": -out / 1e3}

    return sampled(at, 1e3)


def hard_clipping():
    def at(t):
        vin = 2 * sin(2 * pi * 1e3 * t)
        # No current enters the op-amp's input, so v(n) is 1/11 of the way from vin to the output.
        out = root(lambda v: v + 15 * tanh(1e6 / 15 * (10 * vin + v) / 11), -15.1, 15.1)
        n = (10 * vin + out) / 11
        i = (vin - out) / 11e3
        return {"in": vin, "n": n, "out": out}, {"V1": -i, "R1": i, "R2": i, "X1": i}

    # The corners of the clipped sine need many samples.
    return sampled(at, 1e3, 40000)


def square_law():
    def at(t):
        g = 3 + 0.5 * sin(2 * pi * 1e3 * t)
        i = 1e-3 * (g - 1) ** 2 + 12e-12
        return {"g": g, "d": 12.0}, {"V1": 0.0, "V2": -i, "M1.d": i, "M1.g": 0.0, "M1.s": -i}

    return sampled(at, 1e3)


def root(f, low, high):
    for _ in range(80):
        middle = (low + high) / 2
        if f(middle) > 0:
            high = middle
        else:
            low = middle
    return (low + high) / 2


def diode(v):
    return 10e-15 * expm1(v / VT) + 1e-12 * v


def diode_clipper():
    def at(t):
        vin = 5 * sin(2 * pi * 1e3 * t)
        out = root(lambda v: diode(v) - diode(-v) + (v - vin) / 1e3, -1, 1)
        i = (vin - out) / 1e3
        return {"in": vin, "out": out}, {"V1": -i, "R1": i, "D1": diode(out), "D2": diode(-out)}

    return sampled(at, 1e3)


def common_emitter():
    def at(t):
        vb = 0.65 + 5e-3 * sin(2 * pi * 1e3 * t)
        forward, back = 10e-15 * expm1(vb / VT), -10e-15
        # The collector's own junction blocks, and leaks 1 pA per volt.
        vc = (12 / 4.7e3 - (forward - 2 * back) + 1e-12 * vb) / (1 / 4.7e3 + 1e-12)
        ic = (12 - vc) / 4.7e3
        ib = forward / 200 + back + 1e-12 * vb + 1e-12 * (vb - vc)
        return {"vcc": 12.0, "in": vb, "c": vc}, {"V1": -ic, "V2": -ib, "R1": ic, "Q1.c": ic, "Q1.b": ib, "Q1.e": -ic - ib}

    return sampled(at, 1e3)


def picked_out():
    wave = pulse(-1, 1, 0, 1e-6, 1e-6, 499e-6, 1e-3)
    r, l, c = 1e3, 2.814e-3, 1e-6

    def tank(s):
        return s * l / (1 + s * s * l * c)

    out = times(lambda s: tank(s) / (r + tank(s)), wave, 1e3)
    i = times(lambda s: 1 / (r + tank(s)), wave, 1e3)
    coil = [wave[0] / r] + [v / (2j * pi * k * 1e3 * l) for k, v in enumerate(out) if k]
    return {"in": wave, "out": out}, {"V1": scaled(i, -1), "R1": i, "L1": coil, "C1": times(lambda s: s * c, out, 1e3)}


def half_wave():
    def at(t):
        vin = 10 * sin(2 * pi * 50 * t)
        out = root(lambda v: v / 1e3 - diode(vin - v), min(vin, 0) - 1e-9, max(vin, 0) + 1e-9)
        i = out / 1e3
        return {"in": vin, "out": out}, {"V1": -i, "D1": i, "RL": i}

    return sampled(at, 50, 32768)


def class_d():
    wave = pulse(0, 12, 0, 10e-9, 10e-9, 4.99e-6, 10e-6)
    out = times(lambda s: 1 / (1 + s * 22e-6 * (1 / 8 + s * 1e-6)), wave, 1e5)
    i = times(lambda s: 1 / 8 + s * 1e-6, out, 1e5)
    return {"in": wave, "out": out}, {"V1": scaled(i, -1), "L1": i, "C1": times(lambda s: s * 1e-6, out, 1e5), "RL": scaled(out, 1 / 8)}


EXACT = {
    "01-sine-divider": sine_divider,
    "02-square-wave": across_1k(-1, 1, 0, 1e-6, 1e-6, 499e-6, 1e-3),
    "03-triangle-wave": across_1k(-1, 1, 0, 0.5e-3, 0.499e-3, 1e-6, 1e-3),
    "04-short-pulses": across_1k(0, 5, 0.1e-3, 1e-6, 1e-6, 249e-6, 1e-3),
    "05-filtered-square": filtered_square,
    "06-soft-clipping": soft_clipping,
    "07-hard-clipping": hard_clipping,
    "08-square-law": square_law,
    "09-diode-clipper": diode_clipper,
    "10-common-emitter": common_emitter,
    "14-third-harmonic-picked-out": picked_out,
    "15-half-wave-rectifier": half_wave,
    "16-lc-class-d": class_d,
    # 11, 12 and 13 have no formula here: compared with ngspice only.
}
