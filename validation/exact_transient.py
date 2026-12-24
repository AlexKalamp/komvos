"""Exact waveforms for the transient validation circuits.

Each entry takes a time in seconds and returns (node voltages, currents), from
the textbook solution of the circuit's differential equation. Currents flow
from a part's first node to its second, as in SPICE.
"""

from math import atan2, cos, exp, pi, sin, sqrt


def rc_charging(t):
    out, i = 5 * (1 - exp(-t / 1e-3)), 5e-3 * exp(-t / 1e-3)
    return {"in": 5.0, "out": out}, {"V1": -i, "R1": i, "C1": i}


def rl_rise(t):
    i = 0.1 * (1 - exp(-t / 1e-4))
    return {"in": 10.0, "out": 10 * exp(-t / 1e-4)}, {"V1": -i, "R1": i, "L1": i}


def rlc_step(r, l, c):
    """5 V step into R, L and C in series, starting from rest."""
    v, a, w0 = 5.0, r / (2 * l), 1 / sqrt(l * c)

    def at(t):
        if abs(a / w0 - 1) < 1e-9:  # critically damped
            i = v / l * t * exp(-a * t)
            out = v * (1 - (1 + a * t) * exp(-a * t))
        elif a < w0:  # underdamped
            w = sqrt(w0 * w0 - a * a)
            i = v / (l * w) * exp(-a * t) * sin(w * t)
            out = v * (1 - exp(-a * t) * (cos(w * t) + a / w * sin(w * t)))
        else:  # overdamped
            # The slow root from the product of the roots, which avoids
            # subtracting two nearly equal numbers.
            fast = -a - sqrt(a * a - w0 * w0)
            slow = w0 * w0 / fast
            i = v / (l * (slow - fast)) * (exp(slow * t) - exp(fast * t))
            out = v * (1 - (slow * exp(fast * t) - fast * exp(slow * t)) / (slow - fast))
        return {"in": v, "a": v - r * i, "out": out}, {"V1": -i, "R1": i, "L1": i, "C1": i}

    return at


def rc_sine(t):
    # Steady response plus the exponential that makes out(0) = 0.
    tau, w = 1e-4, 2 * pi * 1e3
    gain, phase = 2 / sqrt(1 + (w * tau) ** 2), -atan2(w * tau, 1)
    start = 1 + gain * sin(phase)
    vin = 1 + 2 * sin(w * t)
    out = 1 + gain * sin(w * t + phase) - start * exp(-t / tau)
    i = (vin - out) / 1e3
    return {"in": vin, "out": out}, {"V1": -i, "R1": i, "C1": i}


def capacitor_start(t):
    out = 5 * exp(-t / 1e-3)
    return {"out": out}, {"C1": -out / 1e3, "R1": out / 1e3}


def inductor_start(t):
    i = 0.02 * exp(-t / 2e-4)
    return {"out": -50 * i}, {"L1": i, "R1": -i}


def two_speeds(t):
    # Two RC stages: a'' + p a' + q (a - 5) = 0, with a(0) = 0 and a'(0) = 5 / (R1 C1).
    r1, c1, r2, c2 = 1e3, 1e-9, 1e4, 1e-6
    p, q = 1 / (r1 * c1) + 1 / (r2 * c1) + 1 / (r2 * c2), 1 / (r1 * c1 * r2 * c2)
    fast = -(p + sqrt(p * p - 4 * q)) / 2
    slow = q / fast
    k_fast = (5 / (r1 * c1) + 5 * slow) / (fast - slow)
    k_slow = -5 - k_fast
    a = 5 + k_fast * exp(fast * t) + k_slow * exp(slow * t)
    rate = k_fast * fast * exp(fast * t) + k_slow * slow * exp(slow * t)
    i1, ic1 = (5 - a) / r1, c1 * rate
    i2 = i1 - ic1
    return {"in": 5.0, "a": a, "b": a - r2 * i2}, {"V1": -i1, "R1": i1, "C1": ic1, "R2": i2, "C2": i2}


EXACT = {
    "01-rc-charging": rc_charging,
    "02-rl-rise": rl_rise,
    "03-rlc-underdamped": rlc_step(10, 1e-3, 1e-6),
    "04-rlc-critical": rlc_step(200, 10e-3, 1e-6),
    "05-rlc-overdamped": rlc_step(1e3, 10e-3, 1e-6),
    "06-rc-sine": rc_sine,
    "07-capacitor-start": capacitor_start,
    "08-inductor-start": inductor_start,
    "11-two-speeds": two_speeds,
    # 09 and 10 have no formula here: compared with ngspice only.
}
