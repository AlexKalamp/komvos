"""Exact waveforms for circuits whose parts change during the run.

Between two changes, each is a textbook circuit that starts from the capacitor voltages and coil currents
that the stretch before it left behind. As in exact_transient.py, each entry takes a time in seconds and
returns (node voltages, currents).
"""

from bisect import bisect_left
from math import atan2, cos, exp, pi, sin, sqrt


def in_stretches(changes, start, stretches):
    """changes: the times. stretches: one function per stretch, from (time since its start, state at its start)
    to (state, answer). At the very instant of a change, the old parts still count."""
    begins, states = [0.0, *changes], [start]
    for k, change in enumerate(changes):
        states.append(stretches[k](change - begins[k], states[k])[0])

    def at(t):
        k = bisect_left(changes, t)
        return stretches[k](t - begins[k], states[k])[1]

    return at


def switched_rc(ohms):
    """5 V, a switch and 1k into 1u with 2k across it."""

    def stretch(t, v0):
        g1, g2 = 1 / (ohms + 1e3), 1 / 2e3
        end, tau = 5 * g1 / (g1 + g2), 1e-6 / (g1 + g2)
        out = end + (v0 - end) * exp(-t / tau)
        i, load = (5 - out) * g1, out * g2
        return out, ({"in": 5.0, "a": 5 - ohms * i, "out": out}, {"V1": -i, "S1": i, "R1": i, "R2": load, "C1": i - load})

    return stretch


def rc(ohms):
    def stretch(t, v0):
        out = 5 + (v0 - 5) * exp(-t / (ohms * 1e-6))
        i = (5 - out) / ohms
        return out, ({"in": 5.0, "out": out}, {"V1": -i, "R1": i, "C1": i})

    return stretch


def rl(volts):
    def stretch(t, i0):
        i = volts / 100 + (i0 - volts / 100) * exp(-t / 1e-4)
        return i, ({"in": volts, "a": volts - 100 * i}, {"V1": -i, "R1": i, "L1": i})

    return stretch


def divider(volts, r1, r2, c, node):
    def stretch(t, v0):
        end, tau = volts * r2 / (r1 + r2), c * r1 * r2 / (r1 + r2)
        out = end + (v0 - end) * exp(-t / tau)
        i, load = (volts - out) / r1, out / r2
        return out, ({"in": volts, node: out}, {"V1": -i, "R1": i, "R2": load, "C1": i - load})

    return stretch


def slider(percent):
    return divider(9.0, 1e4 * max(1 - percent / 100, 1e-4), 1e4 * max(percent / 100, 1e-4), 1e-7, "w")


def ringing(volts):
    r, l, c = 20.0, 1e-3, 1e-6
    a, w = r / (2 * l), sqrt(1 / (l * c) - (r / (2 * l)) ** 2)

    def stretch(t, state):
        # With x = v - volts:  x = exp(-a t) (x0 cos wt + k sin wt),  and i = C dx/dt.
        x0, i0 = state[0] - volts, state[1]
        k = (i0 / c + a * x0) / w
        fade, cosine, sine = exp(-a * t), cos(w * t), sin(w * t)
        x = fade * (x0 * cosine + k * sine)
        i = c * fade * ((k * w - a * x0) * cosine - (x0 * w + a * k) * sine)
        v = volts + x
        return (v, i), ({"in": volts, "a": volts - r * i, "b": v}, {"V1": -i, "R1": i, "L1": i, "C1": i})

    return stretch


def sine_rc(amplitude, begin):
    w, tau = 2 * pi * 1e3, 1e-4
    size, lag = amplitude / sqrt(1 + (w * tau) ** 2), atan2(w * tau, 1)

    def stretch(t, v0):
        # The settled sine, and what is left of the difference with it at the start.
        out = size * sin(w * (begin + t) - lag) + (v0 - size * sin(w * begin - lag)) * exp(-t / tau)
        source = amplitude * sin(w * (begin + t))
        i = (source - out) / 1e3
        return out, ({"in": source, "out": out}, {"V1": -i, "R1": i, "C1": i})

    return stretch


CLOSED, OPEN = switched_rc(10e-3), switched_rc(1e12)
EXACT = {
    # The first is open for so long that its 1e12 ohms would matter, had the start been from DC. It starts at 0 V.
    "01-switch-on-off-on": in_stretches([1e-3, 3e-3, 5e-3], 0.0, [OPEN, CLOSED, OPEN, CLOSED]),
    "02-resistor-while-charging": in_stretches([500e-6, 2e-3], 0.0, [rc(1e3), rc(10e3), rc(220.0)]),
    "03-source-into-coil": in_stretches([200e-6, 600e-6], 0.05, [rl(5.0), rl(10.0), rl(-3.0)]),
    "04-potentiometer-steps": in_stretches([500e-6, 1e-3, 1500e-6, 3e-3], 4.5, [slider(p) for p in (50, 40, 20, 0, 90)]),
    "05-step-while-ringing": in_stretches([100e-6, 370e-6], (0.0, 0.0), [ringing(v) for v in (0.0, 5.0, 2.0)]),
    "06-two-changes-at-once": in_stretches([1e-3], 2.5, [divider(5.0, 1e3, 1e3, 1e-6, "out"), divider(12.0, 1e3, 3e3, 1e-6, "out")]),
    "07-sine-turned-up": in_stretches([2200e-6], 0.0, [sine_rc(1.0, 0.0), sine_rc(3.0, 2200e-6)]),
}
