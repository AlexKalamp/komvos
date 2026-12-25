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

A coil's RS becomes a resistor behind it. Our switch has two nodes and flips at a given time. One that
never flips becomes a resistor. The others become ngspice's voltage-controlled switch, turned by a source that
steps within a millionth of a microsecond. The nodes and sources that this adds are left out of the
saved answers, as are ngspice's own nodes inside parts: see is_added.
"""

import re

SUFFIXES = {"t": 1e12, "g": 1e9, "meg": 1e6, "k": 1e3, "m": 1e-3, "u": 1e-6, "n": 1e-9, "p": 1e-12, "f": 1e-15, "": 1.0}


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
    text = re.sub(r"(?im)^(L\w+)\s+(\w+)\s+(\w+)\s+(\S+)(\s+IC=\S+)?\s+RS=(\S+)", r"\1 \2 \1_added \4\5\nR\1_added \1_added \3 \6", text)
    text = re.sub(r"(?im)^(S\w+)\s+(\w+)\s+(\w+)\s+(OPEN|CLOSED)\b(.*)$", switch, text)
    return re.sub(r"(?im)^\.model\s+(\w+)\s+OPAMP\s*\(([^)]*)\)\s*$", subcircuit, text)


def switch(match):
    name, a, b, state, options = match.groups()
    numbers = {"ron": "10m", "roff": "1t"} | {key.lower(): v for key, v in re.findall(r"(\w+)=(\S+)", options)}
    closed = state.upper() == "CLOSED"
    if "at" not in numbers:
        return f"R{name}_added {a} {b} {value(numbers['ron' if closed else 'roff'])!r}"
    at, before, after = value(numbers["at"]), *((1, 0) if closed else (0, 1))
    return (f"{name} {a} {b} {name}_added 0 {name}_model {'ON' if closed else 'OFF'}\n"
            f"V{name}_added {name}_added 0 PWL(0 {before} {at!r} {before} {at + 1e-12!r} {after})\n"
            f".model {name}_model SW(VT=0.5 VH=0 RON={value(numbers['ron'])!r} ROFF={value(numbers['roff'])!r})")


def is_added(name):
    """Whether an ngspice vector belongs to something that is not in our netlist."""
    return "_added" in name or "#internal" in name or name.count("#") > ("#branch" in name)


def current_name(name):
    """The part whose current an ngspice vector holds, or None if it is a voltage."""
    match = re.fullmatch(r"i\((?:b\.)?(\w+)(?:\.b1)?\)|(?:b\.)?(\w+)(?:\.b1)?#branch", name)
    return match and (match[1] or match[2])
