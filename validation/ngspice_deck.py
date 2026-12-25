"""Writes our netlists the way ngspice wants them.

Everything but op-amps is the same in both. ngspice has no op-amp of its own, so
each OPAMP model becomes a subcircuit holding one voltage source that follows
the formula in solver/src/devices.hpp. The output's current is then the current
of that source, with the same sign as ours: positive into the output.
"""

import re

SUFFIXES = {"meg": 1e6, "k": 1e3, "m": 1e-3, "u": 1e-6, "n": 1e-9, "p": 1e-12, "": 1.0}


def value(text):
    number, suffix = re.fullmatch(r"([-+]?[.\d]+(?:e[-+]?\d+)?)([a-z]*)", text.lower()).groups()
    return float(number) * SUFFIXES[suffix]


def for_ngspice(text):
    def subcircuit(match):
        numbers = {"gain": 1e6, "low": -15.0, "high": 15.0}
        numbers |= {key.lower(): value(v) for key, v in re.findall(r"(\w+)\s*=\s*(\S+)", match[2])}
        middle, half = (numbers["high"] + numbers["low"]) / 2, (numbers["high"] - numbers["low"]) / 2
        return (f".subckt {match[1]} p n out\n"
                f"B1 out 0 V = {middle!r} + {half!r} * tanh({numbers['gain'] / half!r} * (V(p) - V(n)))\n.ends")

    return re.sub(r"(?im)^\.model\s+(\w+)\s+OPAMP\s*\(([^)]*)\)\s*$", subcircuit, text)


def current_name(name):
    """The part whose current an ngspice vector holds, or None if it is a voltage."""
    match = re.fullmatch(r"i\((?:b\.)?(\w+)(?:\.b1)?\)|(?:b\.)?(\w+)(?:\.b1)?#branch", name)
    return match and (match[1] or match[2])
