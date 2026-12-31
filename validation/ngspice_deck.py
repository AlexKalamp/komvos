"""Writes our netlists the way ngspice wants them.

Everything but op-amps and one MOSFET setting is the same in both. ngspice has no op-amp of its own, so
each OPAMP model becomes a subcircuit holding one voltage source that follows
the formula in solver/src/devices.hpp. One with a gain-bandwidth gets a capacitor too, and one with an output
resistance or current limit what lies behind that source: see op_amp. The output's current is then the current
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
formula.

ngspice has gates and flip-flops too, which work on 0 and 1 and not on volts. So each logic chip gets a converter for
every input, that switches at the same voltage as ours, and one for every output, with a resistor behind it. A
Schmitt input is ngspice's switch with hysteresis. A counter is four of its JK flip-flops. ngspice has no 555, so that
is put together from three resistors, comparators, a latch and three switches, as the real one is. Its converters want
some time for each change: a thousandth of the chip's delay, half before and half after the moment when ours jumps.

A subcircuit is the same in both, but our answer has the current into each of its pins. So ngspice gets a source of 0 V in
front of every pin of an X part. A line ".include FILE" names a manufacturer's model file. ngspice gets that file as it is, not
as Komvos rewrites it, in its PSpice mode if the file has settings or formulas. There a single .model line is used through an X part too, so ngspice gets a subcircuit around it.

The nodes and sources that this adds are left out of the
saved answers, as are ngspice's own nodes inside parts: see is_added.
"""

import hashlib
import math
import re
from pathlib import Path

SUFFIXES = {"t": 1e12, "g": 1e9, "meg": 1e6, "k": 1e3, "m": 1e-3, "u": 1e-6, "n": 1e-9, "p": 1e-12, "f": 1e-15, "": 1.0}


HERE = Path(__file__).resolve().parent


def included(text):
    """The model files that a circuit names, one after the other."""
    return "".join((HERE / "circuits" / name).read_text() + "\n" for name in re.findall(r"(?im)^\.include\s+(\S+)", text))


def fingerprint(text):
    """Changes when a circuit, or a model file that it uses, does."""
    return hashlib.sha256((text + included(text)).encode()).hexdigest()


def mode(text):
    """What to start ngspice with. A model file with settings and formulas is written for PSpice, whose functions and switches
    ngspice only knows if told so."""
    return ["-D", "ngbehavior=psa"] if "{" in included(text) else []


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


PINS = {"NOT": "a q", "SCHMITT": "a q", "DFF": "d clk r q nq", "JKFF": "j k clk r q nq", "COUNTER": "clk r q0 q1 q2 q3",
        "TIMER": "gnd trig out reset ctrl thr dis vcc"} | {kind: "a b q" for kind in ("AND", "OR", "NAND", "NOR", "XOR")}
# ngspice's own delays that ours has no counterpart for. It refuses zero.
NOW = "1e-12"


def with_chips(text):
    """Rewrites every logic chip, and drops the .model lines of ours."""
    models = {}
    def take(match):
        name, kind, options = match.groups()
        numbers = {"vdd": 5.0, "rout": 10.0 if kind.upper() == "TIMER" else 50.0, "td": 100e-9 if kind.upper() == "TIMER" else 10e-9}
        models[name.upper()] = kind.upper(), numbers | {key.lower(): value(v) for key, v in re.findall(r"(\w+)\s*=\s*([^\s,)]+)", options)}
        return ""
    text = re.sub(rf"(?im)^\.model\s+(\w+)\s+({'|'.join(PINS)})\s*\(([^)]*)\)\s*$", take, text)
    return re.sub(r"(?im)^(U\w+)\s+(.*?)\s+(\w+)\s*$", lambda m: chip(m[1], m[2].split(), *models[m[3].upper()]), text)


def chip(name, nodes, kind, numbers):
    """Our chip as lines for ngspice. Its 0s and 1s live on nodes named name_added_pin."""
    pin, delay, vdd, ohms = dict(zip(PINS[kind].split(), nodes)), numbers["td"], numbers["vdd"], numbers["rout"]
    own = f"{name}_added"
    ramp = delay / 1000
    delay -= ramp / 2
    lines = []

    def part(letter, connections, model, options):
        k = len(lines)
        lines.append(f"{letter}{own}{k} {connections} {own}{k}_m\n.model {own}{k}_m {model}({options})")

    def read(volts, bit, level):
        part("A", f"[{volts}] [{bit}]", "adc_bridge", f"in_low={level!r} in_high={level!r} rise_delay={NOW} fall_delay={NOW}")

    def bit(p):
        return f"{own}_{p}"

    if kind == "TIMER":
        third = f"{own}_third"
        lines += [f"R{own}t {pin['vcc']} {pin['ctrl']} 5k", f"R{own}m {pin['ctrl']} {third} 5k", f"R{own}b {third} {pin['gnd']} 5k",
                  f"B{own}t {own}_vt 0 V = V({pin['trig']}) - V({third})", f"B{own}h {own}_vh 0 V = V({pin['thr']}) - V({pin['ctrl']})",
                  f"B{own}r {own}_vr 0 V = V({pin['reset']}) - V({pin['gnd']})"]
        read(f"{own}_vt", bit("idle"), 0.0)
        read(f"{own}_vh", bit("over"), 0.0)
        read(f"{own}_vr", bit("run"), 0.7)
        quick = f"rise_delay={NOW} fall_delay={NOW}"
        part("A", f"{bit('idle')} {bit('low')}", "d_inverter", quick)
        part("A", f"[{bit('low')} {bit('run')}] {bit('set')}", "d_and", quick)
        part("A", f"[{bit('over')} {bit('idle')}] {bit('done')}", "d_and", quick)
        part("A", f"{bit('run')} {bit('hold')}", "d_inverter", quick)
        part("A", f"[{bit('done')} {bit('hold')}] {bit('clear')}", "d_or", quick)
        part("A", bit("one"), "d_pullup", "load=1e-15")
        part("A", bit("zero"), "d_pulldown", "load=1e-15")
        part("A", f"{bit('set')} {bit('clear')} {bit('one')} {bit('zero')} {bit('zero')} {bit('q')} {bit('nq')}", "d_srlatch",
             f"sr_delay={delay - 2e-12!r} enable_delay={NOW} set_delay={NOW} reset_delay={NOW} ic=0 {quick}")
        part("A", f"[{bit('q')}] [{own}_on]", "dac_bridge", f"out_low=0 out_high=1 t_rise={ramp!r} t_fall={ramp!r}")
        for a, b, turn in ((pin["vcc"], pin["out"], f"{own}_on 0"), (pin["out"], pin["gnd"], f"0 {own}_on"), (pin["dis"], pin["gnd"], f"0 {own}_on")):
            part("S", f"{a} {b} {turn}", "SW", f"VT={0.5 if turn[0] != '0' else -0.5} VH=0 RON={ohms!r} ROFF=1e12")
        return "\n".join(lines)

    outputs = [p for p in PINS[kind].split() if p[0] == "q" or p == "nq"]
    for p in pin:
        if p in outputs:
            continue
        if kind == "SCHMITT":
            # Closed, and so low, while the input counts as high.
            lines += [f"V{own}_one {own}_one 0 1", f"R{own}_up {own}_one {own}_not 1k"]
            part("S", f"{own}_not 0 {pin[p]} 0", "SW", f"VT={vdd / 2!r} VH={vdd / 6!r} RON=1m ROFF=1e12")
            read(f"{own}_not", bit(p), 0.5)
        else:
            read(pin[p], bit(p), vdd / 2)
    late, quick = f"rise_delay={delay - 1e-12!r} fall_delay={delay - 1e-12!r}", f"rise_delay={NOW} fall_delay={NOW}"
    flip = f"clk_delay={delay - 2e-12!r} set_delay={delay - 2e-12!r} reset_delay={delay - 2e-12!r} ic=0 {quick}"
    if kind == "SCHMITT":
        part("A", f"{bit('a')} {bit('q')}", "d_buffer", late)
    elif kind == "NOT":
        part("A", f"{bit('a')} {bit('q')}", "d_inverter", late)
    elif len(pin) == 3:
        part("A", f"[{bit('a')} {bit('b')}] {bit('q')}", f"d_{kind.lower()}", late)
    else:
        part("A", bit("zero"), "d_pulldown", "load=1e-15")
        if kind == "DFF":
            part("A", " ".join(map(bit, ("d", "clk", "zero", "r", "q", "nq"))), "d_dff", flip)
        elif kind == "JKFF":
            part("A", " ".join(map(bit, ("j", "k", "clk", "zero", "r", "q", "nq"))), "d_jkff", flip)
        else:
            part("A", bit("t0"), "d_pullup", "load=1e-15")
            for k in range(4):
                if k:
                    part("A", f"[{bit(f't{k - 1}')} {bit(f'q{k - 1}')}] {bit(f't{k}')}", "d_and", quick)
                part("A", " ".join(map(bit, (f"t{k}", f"t{k}", "clk", "zero", "r", f"q{k}", f"n{k}"))), "d_jkff", flip)
    for p in outputs:
        part("A", f"[{bit(p)}] [{own}_v{p}]", "dac_bridge", f"out_low=0 out_high={vdd!r} t_rise={ramp!r} t_fall={ramp!r}")
        lines.append(f"R{own}{p} {own}_v{p} {pin[p]} {ohms!r}")
    return "\n".join(lines)


def for_ngspice(text, edge=1e-9):
    """edge: how long a .change line takes, in seconds."""
    models = included(text)
    text = re.sub(r"(?im)^\.include\b.*\n", "", text)
    text = with_pins(text, models)
    if re.search(r"(?im)^\.change\b", text):
        text = with_changes(text, edge)
    if re.search(r"(?im)^U\w", text):
        text = with_chips(text)

    def subcircuit(match):
        numbers = {"gain": 1e6, "low": -15.0, "high": 15.0}
        numbers |= {key.lower(): value(v) for key, v in re.findall(r"(\w+)\s*=\s*(\S+)", match[2])}
        return op_amp(match[1], **numbers)

    # Ours may leave the body out, and it is then the source.
    text = re.sub(r"(?im)^(M\w+\s+\w+\s+\w+)\s+(\w+)\s+(\w+)\s*$", r"\1 \2 \2 \3", text)
    text = re.sub(r"(?im)^(\.model\s+\w+\s+[NP]MOS\s*\([^)]*)\)", r"\1 IS=0)", text)
    charged = r"(?im)^(\.model\s+\w+\s+[NP]MOS\s*\([^)]*)\bCG([SD])\s*="
    if re.search(charged, text):
        while re.search(charged, text):
            text = re.sub(charged, r"\1CG\2O=", text)
        text = re.sub(r"(?im)^(M\w+(?:\s+\w+){5})\s*$", r"\1 W=1 L=1", text)
    text = re.sub(r"(?im)^(L\w+)\s+(\w+)\s+(\w+)\s+(\S+)(\s+IC=\S+)?\s+RS=(\S+)", r"\1 \2 \1_added \4\5\nR\1_added \1_added \3 \6", text)
    text = re.sub(r"(?im)^(S\w+)\s+(\w+)\s+(\w+)\s+(OPEN|CLOSED)\b(.*)$", switch, text)
    return re.sub(r"(?im)^\.model\s+(\w+)\s+OPAMP\s*\(([^)]*)\)\s*$", subcircuit, text) + "\n" + models


def with_pins(text, models):
    """Puts a source in front of every pin of a subcircuit, and wraps the .model lines of a file."""
    def plain(name):
        return re.sub(r"[^A-Za-z0-9]", "_", name)

    pins, original, wrappers, depth, out = {}, {}, {}, 0, []
    for where in (text, models):
        for line in re.sub(r"\n[+]", " ", where).splitlines():
            words = line.split()
            if words and words[0].lower() == ".subckt":
                names = re.split(r"(?i)\bPARAMS:|\S+\s*=", line)[0].split()[2:]
                pins.setdefault(plain(words[1]).upper(), [plain(p) for p in names])
                original[plain(words[1]).upper()] = words[1]
                depth += 1
            elif words and words[0].lower() == ".ends":
                depth -= 1
            elif where is models and depth == 0 and (model := re.match(r"(?i)\.model\s+(\S+)\s+(D|NPN|PNP|NMOS|PMOS)\b", line)):
                name = plain(model[1])
                letter, nodes, inside = {"D": ("D", "a k", "a k"), "N": ("Q", "c b e", "c b e"), "P": ("Q", "c b e", "c b e")}[model[2][0].upper()]
                if model[2].upper().endswith("MOS"):
                    letter, nodes, inside = "M", "d g s", "d g s s"
                pins[name.upper()], original[name.upper()] = nodes.split(), name
                wrappers[name.upper()] = f".subckt {name} {nodes}\n{letter}1 {inside} {model[1]}\n.ends"
    used = []
    for line in text.splitlines():
        words = line.split()
        depth += bool(words) and words[0].lower() == ".subckt"
        depth -= bool(words) and words[0].lower() == ".ends"
        if words and words[0][0] in "xX" and words[-1].upper() in pins and depth == 0:
            name, kind = words[0], words[-1].upper()
            inner = [f"{name}_added_{p}" for p in pins[kind]]
            out += [f"VPIN_{name}_{p} {outer} {i} 0" for p, outer, i in zip(pins[kind], words[1:-1], inner)]
            line = f"{name} {' '.join(inner)} {original[kind]}"
            if kind in wrappers and wrappers[kind] not in used:
                used.append(wrappers[kind])
        out.append(line)
    return "\n".join(out + used) + "\n"


def op_amp(name, gain, low, high, vos=0.0, gbw=0.0, sr=0.0, rout=0.0, imax=0.0):
    """Our op-amp as a subcircuit. Its current is that of Bopamp, so Bopamp always drives it."""
    middle, half = (high + low) / 2, (high - low) / 2
    u = f"(V(p) - V(n) + {vos!r})" if vos else "(V(p) - V(n))"
    inside = "inside_added" if rout else "out"
    lines = [f".subckt {name} p n out"]
    if gbw:
        # The voltage on C1 is the output. It moves until the input is the one that would hold it. Close to a limit
        # that input grows without end, which ngspice cannot follow, so a steep straight line takes over. With
        # it, 1 V too much at the input moves C1 1 mV past the limit, and Bopamp cuts that off.
        held = (f"({half / gain!r} * atanh(min(max((V(y_added) - {middle!r}) / {half!r}, -0.999999999), 0.999999999))"
                f" + 1e3 * (max(V(y_added) - {high!r}, 0) + min(V(y_added) - {low!r}, 0)))")
        speed = f"{2 * math.pi * gbw!r} * ({u} - {held})"
        if sr:
            speed = f"{sr!r} * tanh({2 * math.pi * gbw / sr!r} * ({u} - {held}))"
        lines += [f"B2 0 y_added I = 1e-9 * {speed}", f"C1 y_added 0 1n IC={min(max(0.0, low), high)!r}", f"Bopamp {inside} 0 V = min(max(V(y_added), {low!r}), {high!r})"]
    else:
        lines.append(f"Bopamp {inside} 0 V = {middle!r} + {half!r} * tanh({gain / half!r} * {u})")
    if imax:
        lines.append(f"B3 {inside} out I = {imax!r} * tanh(V({inside}, out) / {rout * imax!r})")
    elif rout:
        lines.append(f"R1 {inside} out {rout!r}")
    return "\n".join([*lines, ".ends"])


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
    return "_added" in name or "." in re.sub(r"^i\(b\.x\w+\.bopamp\)$|^b\.x\w+\.bopamp#branch$", "", name) or "#internal" in name or name.count("#") > ("#branch" in name)


def current_name(name):
    """The part whose current an ngspice vector holds, or None if it is a voltage. X1.in is the pin of a subcircuit."""
    if pin := re.fullmatch(r"(?:i\()?vpin_(x[^_]*)_(\w+?)(?:\)|#branch)", name):
        return f"{pin[1]}.{pin[2]}"
    match = re.fullmatch(r"i\((?:b\.)?(\w+)(?:\.bopamp)?\)|(?:b\.)?(\w+)(?:\.bopamp)?#branch", name)
    return match and (match[1] or match[2])


def has_current(name, text):
    """Whether ngspice gives this part's current: that of a source of voltage, a coil, a subcircuit's pin or an op-amp. A B source
    is one of them only if its formula is a voltage."""
    if name[0] in "bB":
        return bool(re.search(rf"(?im)^{re.escape(name)}\s+\S+\s+\S+\s+V\s*=", text))
    return name[0] in "vVxXlLeEhH"
