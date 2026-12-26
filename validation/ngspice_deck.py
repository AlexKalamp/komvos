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
steps within a millionth of a microsecond.

A .change line does not exist in ngspice either. Each changed part gets a source that steps at those times: it
is the source itself or turns the switch. A resistor becomes several switches, one for each value. A sine that changes becomes a
formula. The nodes and sources that this adds are left out of the
saved answers, as are ngspice's own nodes inside parts: see is_added.
"""

import math
import re

SUFFIXES = {"t": 1e12, "g": 1e9, "meg": 1e6, "k": 1e3, "m": 1e-3, "u": 1e-6, "n": 1e-9, "p": 1e-12, "f": 1e-15, "": 1.0}


def value(text):
    number, suffix = re.fullmatch(r"([-+]?[.\d]+(?:e[-+]?\d+)?)([a-z]*)", text.lower()).groups()
    return float(number) * SUFFIXES[suffix]


def steps(first, changes, edge):
    """A source that has one value after another. changes: (time, value), in order. edge: how long a change takes."""
    points, now = [(0, first)], first
    for time, new in changes:
        points += [(time, now), (time + edge, new)]
        now = new
    return "PWL(" + " ".join(f"{t!r} {v!r}" for t, v in points) + ")"


def with_changes(text, edge):
    """Rewrites every part that a .change line names."""
    changes = {}  # by part, in capitals
    found = re.findall(r"(?im)^\.change\s+(\S+)\s+([^=]+?)\s*=\s*([^;\n]*?)\s*$", text)
    text = re.sub(r"(?im)^\.change.*\n", "", text)
    ohms = {name.upper(): value(v) for name, v in re.findall(r"(?im)^(R\w+)\s+\w+\s+\w+\s+(\S+)", text)}
    for time, target, new in sorted(found, key=lambda c: value(c[0])):
        if pot := re.fullmatch(r"(?i)pot\((\w+),(\w+)\)", target):
            first, second = pot[1].upper(), pot[2].upper()
            total, share = ohms[first] + ohms[second], value(new) / 100
            changes.setdefault(first, []).append((value(time), total * max(1 - share, 1e-4)))
            changes.setdefault(second, []).append((value(time), total * max(share, 1e-4)))
        elif target[0] in "rR":
            ohms[target.upper()] = value(new)
            changes.setdefault(target.upper(), []).append((value(time), value(new)))
        else:
            changes.setdefault(target.upper(), []).append((value(time), new))
    lines = []
    for line in text.splitlines():
        words = line.split()
        lines.append(changed(line, words, changes[words[0].upper()], edge) if words and words[0].upper() in changes else line)
    return "\n".join(lines) + "\n"


def changed(line, words, changes, edge):
    name, a, b = words[:3]
    own = f"{name}_added"
    if name[0] in "rR":
        # A resistor given as a formula of the time made some runs of ngspice fail. So use one switch for
        # each value: closed while it applies, and then with that many ohms.
        lines, times = [], [None, *(t for t, _ in changes), None]
        for k, ohms in enumerate([value(words[3]), *(v for _, v in changes)]):
            turns = [(t, on) for t, on in ((times[k], 1), (times[k + 1], 0)) if t is not None]
            lines += [f"S{own}{k} {a} {b} {own}{k} 0 {own}{k}_model {'OFF' if k else 'ON'}",
                      f"V{own}{k} {own}{k} 0 {steps(0 if k else 1, turns, edge)}",
                      f".model {own}{k}_model SW(VT=0.5 VH=0 RON={ohms!r} ROFF=1e15)"]
        return "\n".join(lines)
    if name[0] in "sS":
        numbers = {"ron": "10m", "roff": "1t"} | {key.lower(): v for key, v in re.findall(r"(\w+)=(\S+)", line)}
        closed = words[3].upper() == "CLOSED"
        turns = steps(int(closed), [(t, int(v.upper() == "CLOSED")) for t, v in changes], edge)
        return (f"{name} {a} {b} {own} 0 {name}_model {'ON' if closed else 'OFF'}\nV{own} {own} 0 {turns}\n"
                f".model {name}_model SW(VT=0.5 VH=0 RON={value(numbers['ron'])!r} ROFF={value(numbers['roff'])!r})")
    # Amplitudes for an AC sweep mean nothing over time.
    waves = [re.sub(r"(?i)\s+ac\s.*", "", w) for w in (line.split(None, 3)[3], *(v for _, v in changes))]
    if all(re.fullmatch(r"\S+", w) for w in waves):
        return f"{name} {a} {b} {steps(value(waves[0]), [(t, value(v)) for t, v in changes], edge)}"
    # One formula for each stretch of time. The step says which of them applies.
    formula = [sine(w) for w in waves]
    stage = steps(0, [(t, k + 1) for k, (t, _) in enumerate(changes)], edge)
    chosen = formula[-1]
    for k in reversed(range(len(changes))):
        chosen = f"(V({own}_stage) < {k + 0.5} ? {formula[k]} : {chosen})"
    control = f"V{own}_stage {own}_stage 0 {stage}"
    if name[0] in "iI":
        return f"B{own} {a} {b} I = {chosen}\n{control}"
    # The original stays in place without a voltage, so that its current keeps its name.
    return f"{name} {a} {own} 0\nB{own} {own} {b} V = {chosen}\n{control}"


def sine(wave):
    if inside := re.fullmatch(r"(?i)sin\s*\(([^)]*)\)", wave.strip()):
        offset, amplitude, frequency = map(value, inside[1].replace(",", " ").split())
        return f"({offset!r} + {amplitude!r} * sin({2 * math.pi * frequency!r} * time))"
    return repr(value(wave))


def for_ngspice(text, edge=1e-9):
    """edge: how long a .change line takes, in seconds."""
    if re.search(r"(?im)^\.change\b", text):
        text = with_changes(text, edge)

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
