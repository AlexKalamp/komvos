"""Writes our netlists the way ngspice wants them.

Everything but op-amps and one MOSFET setting is the same in both. ngspice has no op-amp of its own, so
each OPAMP model becomes a subcircuit holding one voltage source that follows
the formula in solver/src/devices.hpp. The output's current is then the current
of that source, with the same sign as ours: positive into the output.

A MOSFET in ngspice contains a diode between body and drain. Ours does not, so
its saturation current is set to zero. What is left of it is the 1e-12 S leak,
which ours has too. Our CGS and CGD are in farads. In ngspice they are CGSO and CGDO, per
metre of channel width, so such a MOSFET is made 1 m wide and 1 m long. Its strength
depends on width / length and stays the same.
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

    text = re.sub(r"(?im)^(\.model\s+\w+\s+[NP]MOS\s*\([^)]*)\)", r"\1 IS=0)", text)
    charged = r"(?im)^(\.model\s+\w+\s+[NP]MOS\s*\([^)]*)\bCG([SD])\s*="
    if re.search(charged, text):
        while re.search(charged, text):
            text = re.sub(charged, r"\1CG\2O=", text)
        text = re.sub(r"(?im)^(M\w+(?:\s+\w+){5})\s*$", r"\1 W=1 L=1", text)
    return re.sub(r"(?im)^\.model\s+(\w+)\s+OPAMP\s*\(([^)]*)\)\s*$", subcircuit, text)


def current_name(name):
    """The part whose current an ngspice vector holds, or None if it is a voltage."""
    match = re.fullmatch(r"i\((?:b\.)?(\w+)(?:\.b1)?\)|(?:b\.)?(\w+)(?:\.b1)?#branch", name)
    return match and (match[1] or match[2])
