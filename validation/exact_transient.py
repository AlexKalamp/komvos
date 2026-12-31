"""Exact waveforms for the transient validation circuits.

Each entry takes a time in seconds and returns (node voltages, currents), from
the textbook solution of the circuit's differential equation. Currents flow
from a part's first node to its second, as in SPICE.
"""

from math import asinh, atan2, atanh, cos, exp, expm1, log, log1p, pi, sin, sqrt, tanh

from exact import THERMAL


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


# The op-amps below have a gain of 1e6 and limits of +-15 V. Between the limits the
# input difference is under 0.1 mV; its share in the output is far below the 0.1%
# allowed, so the output follows the textbook formula for infinite gain.
def difference(out):
    return 15e-6 * atanh(out / 15)


def opamp_integrator(t):
    out = -1000 * t
    n = -difference(out)
    i = (1 - n) / 1e4
    return {"in": 1.0, "n": n, "out": out}, {"V1": -i, "R1": i, "C1": i, "X1": i}


def opamp_clipping(t):
    vin = 2 * sin(2 * pi * 1e3 * t)
    clipped = abs(vin) >= 1.5
    out = (-15 if vin > 0 else 15) if clipped else -10 * vin
    n = (10 * vin + out) / 11 if clipped else -difference(out)
    i1, i2 = (vin - n) / 1e3, (n - out) / 1e4
    return {"in": vin, "n": n, "out": out}, {"V1": -i1, "R1": i1, "R2": i2, "X1": i2}


def schmitt_trigger(t):
    # The input rises from -8 V to 8 V in 500 us, waits 10 us, and falls as fast.
    t %= 1.01e-3
    vin = -8 + 16 * t / 500e-6 if t < 500e-6 else 8 if t < 510e-6 else 8 - 16 * (t - 510e-6) / 500e-6
    out = -15.0 if 13 / 16 * 500e-6 <= t < 510e-6 + 13 / 16 * 500e-6 else 15.0
    i = -out / 30e3
    return {"in": vin, "p": out / 3, "out": out}, {"V1": 0.0, "R1": -i, "R2": i, "X1": i}


def relaxation_oscillator(t):
    # From 8 V the capacitor falls towards -15 V and flips the output at -7.5 V. From
    # then on each half period takes it from -+7.5 V half way to +-15 V.
    tau, first, half = 1e-3, 1e-3 * log(23 / 7.5), 1e-3 * log(3)
    if t < first:
        out, n = -15.0, -15 + 23 * exp(-t / tau)
    else:
        flips = int((t - first) / half)
        out = 15.0 if flips % 2 == 0 else -15.0
        n = out * (1 - 1.5 * exp(-(t - first - flips * half) / tau))
    i1, i2 = (n - out) / 1e4, -out / 2e4
    return {"n": n, "p": out / 2, "out": out}, {"C1": -i1, "R1": i1, "R2": i2, "R3": -i2, "X1": i1 + i2}


def sallen_key_step(t):
    # out'' / w0^2 + 2 R C2 out' + out = 1, from rest.
    r, c1, c2 = 1e4, 100e-9, 10e-9
    w0, a = 1 / (r * sqrt(c1 * c2)), 1 / (r * c1)
    w = sqrt(w0 * w0 - a * a)
    out = 1 - exp(-a * t) * (cos(w * t) + a / w * sin(w * t))
    i2 = c2 * w0 * w0 / w * exp(-a * t) * sin(w * t)
    va = out + r * i2
    i1 = (1 - va) / r
    return {"in": 1.0, "a": va, "b": out, "out": out}, {"V1": -i1, "R1": i1, "R2": i2, "C1": i1 - i2, "C2": i2, "X1": i1 - i2}


def mosfet_discharge(t):
    # Over the threshold by 3 V. Constant current down to 3 V, then dv/dt = -(KP / C) (3 v - v^2 / 2).
    over, rate = 3.0, 2e-3 / 1e-6
    corner = (10 - over) / (rate * over * over / 2)
    if t < corner:
        v, i = 10 - rate * over * over / 2 * t, 2e-3 * over * over / 2
    else:
        fall = exp(-rate * over * (t - corner))
        v = 2 * over * fall / (1 + fall)
        i = 2e-3 * (over * v - v * v / 2)
    return {"g": 5.0, "d": v}, {"V1": 0.0, "C1": -i, "M1.d": i, "M1.g": 0.0, "M1.s": -i}


def diode_charge_rise(t):
    # Charge control: dq/dt = I - q / TT, and q = TT IS (exp(v / Vt) - 1). The current that
    # is not stored recombines. (The 1e-12 S leak is left out: 1e-9 of the current.)
    v = float(THERMAL) * log1p(-1e-3 * expm1(-t / 1e-6) / 10e-15)
    return {"a": v}, {"I1": 1e-3, "D1": 1e-3}


def varactor_charging(t):
    # C(v) = CJO / sqrt(1 + v). With u = sqrt(1 + v), the equation C(v) dv/dt = (5 - v) / R
    # becomes 2 du / (6 - u^2) = dt / (R CJO), whose solution is a tanh.
    k = sqrt(6)
    u = k * tanh(k * t / (2 * 1e4 * 100e-12) + atanh(1 / k))
    v = u * u - 1
    i = (5 - v) / 1e4
    return {"in": 5.0, "out": v}, {"V1": -i, "R1": i, "D1": -i}


def gate_charging(t):
    # The drain does not move, so both capacitances fill together: a plain RC circuit, with
    # tau = 10k (80p + 20p). Its input is a sum of ramps.
    tau, slope = 1e-6, 5 / 10e-9
    v = rate = vin = 0.0
    for start, sign in ((100e-9, 1), (110e-9, -1), (4.11e-6, -1), (4.12e-6, 1)):
        if t > start:
            x = t - start
            vin += sign * slope * x
            v += sign * slope * (x + tau * expm1(-x / tau))
            rate -= sign * slope * expm1(-x / tau)
    channel = 0.05 * max(0.0, v - 2) ** 2  # always saturated
    gate, drain = 100e-12 * rate, channel - 20e-12 * rate
    return {"vdd": 12.0, "in": vin, "g": v}, {"V1": -drain, "V2": -gate, "R1": gate, "M1.d": drain, "M1.g": gate, "M1.s": -gate - drain}


def switch_charges_capacitor(t):
    # Before it closes, its 1e12 ohm lets through 5 pA, which is nothing here.
    r, tau = 1000.01, 1000.01e-6
    i = 5 / r * exp(-(t - 1e-3) / tau) if t > 1e-3 else 0.0
    out = 5 - r * i if t > 1e-3 else 0.0
    return {"in": 5.0, "a": out + 1000 * i, "out": out}, {"V1": -i, "S1": i, "R1": i, "C1": i}


def switch_opens_coil(t):
    # The coil is a wire until then. Afterwards its current can only turn round through R2.
    i = 10 / 100.01 * (exp(-1e5 * (t - 1e-4)) if t > 1e-4 else 1)
    through = 0.0 if t > 1e-4 else i
    node = -1000 * i if t > 1e-4 else 0.0
    return ({"in": 10.0, "a": node + 100 * through, "l": node},
            {"V1": -through, "S1": through, "R1": through, "L1": i, "R2": node / 1000})


def transformer_step(t):
    # [L1 M; M L2] di/dt = [10 - 10 i1; -100 i2]. Two exponentials, whose rates s make the
    # determinant of [R1 + s L1, s M; s M, R2 + s L2] zero.
    r1, r2, l1, l2, v = 10.0, 100.0, 1e-3, 4e-3, 10.0
    m = 0.9 * sqrt(l1 * l2)
    a, b, c = l1 * l2 - m * m, r1 * l2 + r2 * l1, r1 * r2
    fast = -(b + sqrt(b * b - 4 * a * c)) / (2 * a)
    slow = c / a / fast
    # From rest: i1' = V L2 / a and i2' = -V M / a, and in the end i1 = V / R1, i2 = 0.
    def solution(end, rate):
        k = (rate + slow * end) / (fast - slow)
        return end + k * exp(fast * t) - (end + k) * exp(slow * t)
    i1, i2 = solution(v / r1, v * l2 / a), solution(0.0, -v * m / a)
    return {"in": v, "p": v - r1 * i1, "s": -r2 * i2}, {"V1": -i1, "R1": i1, "L1": i1, "L2": i2, "R2": -i2}


def swings(t, first, delay, upper, lower, rising, falling):
    """A capacitor voltage that a chip sends up until it passes "upper" and then down until it passes "lower",
    each time for one delay more. rising, falling: (the voltage it heads for, time constant).
    Returns the voltage and whether it is on its way up."""
    start, v, up = 0.0, first, True
    while True:
        goal, tau = rising if up else falling
        turn = tau * log((goal - v) / (goal - (upper if up else lower))) + delay
        if t < start + turn:
            return goal + (v - goal) * exp(-(t - start) / tau), up
        start, v, up = start + turn, goal + (v - goal) * exp(-turn / tau), not up


def schmitt_oscillator(t):
    tau = 10050 * 10e-9
    v, up = swings(t, 0.0, 100e-9, 10 / 3, 5 / 3, (5.0, tau), (0.0, tau))
    i = ((5.0 if up else 0.0) - v) / 10050
    return {"in": v, "out": v + 1e4 * i}, {"R1": i, "C1": i, "U1.q": -i}


def timer_astable(t):
    # While the output is low, the discharge pin is 10 ohm to ground. With R1 that is a voltage divider.
    vcc, r1, r2, on, c = 9.0, 1e3, 1e4, 10.0, 10e-9
    low, inside = vcc * on / (r1 + on), r1 * on / (r1 + on)
    v, up = swings(t, 0.0, 100e-9, 6.0, 3.0, (vcc, (r1 + r2) * c), (low, (r2 + inside) * c))
    i = (vcc - v) / (r1 + r2) if up else (low - v) / (r2 + inside)
    dis = v + r2 * i
    out = vcc * 1e3 / 1010 if up else 0.0
    i1 = (vcc - dis) / r1
    return ({"vcc": vcc, "dis": dis, "c": v, "out": out, "ctrl": 6.0},
            {"V1": -(i1 + vcc / 15e3 + out / 1e3), "R1": i1, "R2": i, "C1": i, "R3": out / 1e3})


def ramp_then_flat(t, high):
    """A PULSE that rises in 1 ns after 1 us."""
    return high * min(max((t - 1e-6) / 1e-9, 0.0), 1.0)


def opamp_small_step(t):
    # A first-order lag behind the pulse: w (vin - out) = dout/dt, with a rise in 1 ns.
    w = 2 * pi * 1e6
    vin = 0.01 if t <= 9.001e-6 else 0.0
    if t <= 1e-6:
        vin = out = 0.0
    elif t <= 1.001e-6:
        vin = ramp_then_flat(t, 0.01)
        out = vin + 1e7 / w * expm1(-w * (t - 1e-6))
    else:
        out = 0.01 + 1e7 / w * expm1(-w * 1e-9) * exp(-w * (t - 1.001e-6))
    if t > 9.001e-6:
        # Down again, from 9.001 us to 9.002 us.
        s = min(t - 9.001e-6, 1e-9)
        vin = 0.01 - 1e7 * s
        out = vin - 1e7 / w * expm1(-w * s)
        if t > 9.002e-6:
            out *= exp(-w * (t - 9.002e-6))
    return {"in": vin, "out": out}, {"V1": 0.0, "RL": out / 1e4, "X1": -out / 1e4}


def opamp_slew_step(t):
    # With e the distance to go, de/dt = -SR tanh(w e / SR), so sinh(w e / SR) shrinks as exp(-w t).
    # During the 1 ns of the edge the output is a whole step behind and already climbs at SR, half of it on average.
    w, slew = 2 * pi * 1e6, 5e5
    vin = ramp_then_flat(t, 10.0)
    if t <= 1.001e-6:
        return {"in": vin, "out": 0.0}, {"V1": 0.0, "RL": 0.0, "X1": 0.0}
    log_sinh = w * 10 / slew - log(2) - w * (t - 1.001e-6)
    left = slew / w * (log_sinh + log(2) if log_sinh > 30 else asinh(exp(log_sinh)))
    return {"in": vin, "out": 10 - left}, {"V1": 0.0, "RL": (10 - left) / 1e4, "X1": -(10 - left) / 1e4}


def square_law_discharge(t):
    # C dv/dt = -k v^2, so 1/v grows steadily.
    v = 10 / (1 + 1e4 * t)
    i = 1e-3 * v * v
    return {"a": v}, {"C1": -i, "B1": i}


def amplitude_modulation(t):
    a, b = sin(2 * pi * 1e4 * t), 1 + 0.5 * sin(2 * pi * 1e3 * t)
    return {"a": a, "b": b, "out": a * b}, {"V1": 0.0, "V2": 0.0, "B1": -a * b / 1e3, "R1": a * b / 1e3}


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
    "22-opamp-integrator": opamp_integrator,
    "23-opamp-clipping": opamp_clipping,
    "24-schmitt-trigger": schmitt_trigger,
    "25-relaxation-oscillator": relaxation_oscillator,
    "27-sallen-key-step": sallen_key_step,
    "28-mosfet-discharge": mosfet_discharge,
    "35-diode-charge-rise": diode_charge_rise,
    "37-varactor-charging": varactor_charging,
    "38-gate-charging": gate_charging,
    "49-switch-charges-capacitor": switch_charges_capacitor,
    "50-switch-opens-coil": switch_opens_coil,
    "52-transformer-step": transformer_step,
    "68-schmitt-oscillator": schmitt_oscillator,
    "74-555-astable": timer_astable,
    "80-opamp-small-step": opamp_small_step,
    "81-opamp-slew-step": opamp_slew_step,
    "99-square-law-discharge": square_law_discharge,
    "100-amplitude-modulation": amplitude_modulation,
    # 09, 10 and the other diodes and transistors have no formula here: compared with ngspice only.
}
