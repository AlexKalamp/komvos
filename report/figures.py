"""Draws the report's figures as SVG. No plotting library is needed."""

from math import ceil, floor, log10

BLUE, ORANGE, AQUA = "#257de0", "#f47230", "#00b894"
INK, QUIET, LINE, FILM = "#17303a", "#526a72", "#cbd8d3", "#eef4f1"


def escape(text):
    return str(text).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def svg(width, height, body, label):
    return f'<svg viewBox="0 0 {width} {height}" role="img" aria-label="{escape(label)}">{"".join(body)}</svg>'


def text(x, y, content, anchor="start", colour=QUIET, extra=""):
    return f'<text x="{x:.1f}" y="{y:.1f}" text-anchor="{anchor}" fill="{colour}" {extra}>{escape(content)}</text>'


def line(x1, y1, x2, y2, colour=LINE, width=1, extra=""):
    return f'<line x1="{x1:.1f}" y1="{y1:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" stroke="{colour}" stroke-width="{width}" {extra}/>'


def power(exponent):
    """10 to the exponent, with a real superscript that needs no markup."""
    return "10" + str(exponent).translate(str.maketrans("-0123456789", "⁻⁰¹²³⁴⁵⁶⁷⁸⁹"))


class Axis:
    """Maps low..high to pixels start..end, evenly or by powers of ten."""

    def __init__(self, low, high, start, end, log=False):
        self.low, self.high, self.start, self.end, self.log = low, high, start, end, log

    def __call__(self, value):
        if self.log:
            share = (log10(value) - log10(self.low)) / (log10(self.high) - log10(self.low))
        else:
            share = (value - self.low) / (self.high - self.low)
        return self.start + share * (self.end - self.start)

    def decades(self, every=1):
        return [10.0**k for k in range(ceil(log10(self.low) - 1e-9), floor(log10(self.high) + 1e-9) + 1) if k % every == 0]


def panel(x, y, title, x_ticks, y_ticks, x_title="", y_title=""):
    """Grid lines, numbers and titles. Ticks are (value, label)."""
    out = [text(x.start, y.end - 10, title, colour=INK, extra='font-weight="600"')]
    for value, label in y_ticks:
        out += [line(x.start, y(value), x.end, y(value)), text(x.start - 6, y(value) + 3.5, label, "end")]
    for value, label in x_ticks:
        out += [line(x(value), y.start, x(value), y.start + 4, QUIET), text(x(value), y.start + 16, label, "middle")]
    out.append(line(x.start, y.start, x.end, y.start, QUIET))
    if x_title:
        out.append(text((x.start + x.end) / 2, y.start + 32, x_title, "middle"))
    if y_title:
        out.append(text(x.start - 42, y.end - 10, y_title, "start"))
    return out


def curve(points, colour, dots=True, width=2):
    path = "M" + "L".join(f"{a:.1f} {b:.1f}" for a, b in points)
    out = [f'<path d="{path}" fill="none" stroke="{colour}" stroke-width="{width}" stroke-linejoin="round"/>']
    if dots:
        out += [f'<circle cx="{a:.1f}" cy="{b:.1f}" r="4" fill="{colour}" stroke="#fff" stroke-width="1.5"/>' for a, b in points]
    return out


def legend(x, y, entries):
    out = []
    for label, colour in entries:
        out += [line(x, y - 4, x + 18, y - 4, colour, 3), text(x + 24, y, label, colour=INK)]
        x += 40 + 6.1 * len(label)
    return out


def architecture():
    out = []

    def box(x, y, width, height, title, details, fill="#fff"):
        out.append(f'<rect x="{x}" y="{y}" width="{width}" height="{height}" rx="5" fill="{fill}" stroke="{QUIET}"/>')
        out.append(text(x + width / 2, y + 20, title, "middle", INK, 'font-weight="600"'))
        out.extend(text(x + width / 2, y + 37 + 14 * i, d, "middle") for i, d in enumerate(details))

    def arrow(x1, y1, x2, y2):
        out.append(line(x1, y1, x2, y2, INK, 1.4, 'marker-end="url(#tip)"'))

    out.append(f'<defs><marker id="tip" viewBox="0 0 8 8" refX="7" refY="4" markerWidth="7" markerHeight="7" orient="auto"><path d="M0 0L8 4L0 8z" fill="{INK}"/></marker></defs>')
    out.append(f'<rect x="1" y="1" width="638" height="116" rx="8" fill="{FILM}" stroke="{LINE}"/>')
    out.append(text(12, 18, "In the browser"))
    box(20, 32, 160, 68, "Screen", ["TypeScript and SVG", "drawing, plots, maths"])
    box(250, 32, 140, 68, "Web Worker", ["keeps the page", "responsive"])
    box(460, 32, 160, 68, "WebAssembly", ["thin bindings", "around the solver"])
    arrow(180, 56, 249, 56)
    out.append(text(215, 50, "netlist", "middle"))
    arrow(250, 80, 181, 80)
    out.append(text(215, 94, "numbers", "middle"))
    arrow(390, 56, 459, 56)
    arrow(460, 80, 391, 80)
    box(230, 150, 180, 68, "Solver library", ["C++20, knows nothing", "about the screen"], FILM)
    arrow(520, 101, 411, 172)
    box(20, 150, 160, 68, "Command line", ["the same code,", "compiled natively"])
    arrow(181, 184, 229, 184)
    box(460, 150, 160, 68, "Validation", ["exact formulas", "and ngspice"])
    out.append(f'<path d="M100 219V240H540V219" fill="none" stroke="{INK}" stroke-width="1.4" marker-end="url(#tip)"/>')
    return svg(640, 246, out, "The screen sends a netlist to a Web Worker, which runs the solver as WebAssembly. The same solver library is also a native program, whose results are validated.")


def wave(data):
    times, volts = data["times"], data["voltages"]["out"]
    end = times[-1]
    ticks = [(k * 1e-3, f"{k} ms") for k in range(6)]
    x = Axis(0, end, 60, 630)
    top, low = Axis(0, 5, 130, 24), Axis(1e-9, 1e-4, 290, 184, log=True)
    out = panel(x, top, "Output voltage", [], [(0, "0 V"), (5, "5 V")])
    out += curve([(x(t), top(v)) for t, v in zip(times, volts)], BLUE, dots=False)
    out += panel(x, low, "Length of each step", ticks, [(1e-8, "10 ns"), (1e-7, "100 ns"), (1e-6, "1 µs"), (1e-5, "10 µs"), (1e-4, "100 µs")])
    for before, after in zip(times, times[1:]):
        if after - before >= low.low:
            out.append(f'<circle cx="{x(after):.1f}" cy="{low(after - before):.1f}" r="1.6" fill="{ORANGE}"/>')
    return svg(640, 312, out, "A capacitor charged by pulses. The steps shrink at every corner of the pulse and grow in between.")


def step_error(steps, names):
    out = legend(60, 14, [("Backward Euler", BLUE), ("Trapezoidal", ORANGE)])
    for i, (circuit, title) in enumerate(names.items()):
        left = 66 + i * 197
        x, y = Axis(40, 16000, left, left + 168, log=True), Axis(1e-8, 1, 250, 56, log=True)
        out += panel(x, y, title, [(v, f"{v:,.0f}") for v in (100, 1000, 10000)],
                     [(v, f"{100 * v:.6f}".rstrip("0").rstrip(".") + "%") for v in y.decades(2)] if i == 0 else [(v, "") for v in y.decades(2)], "steps in the run")
        for method, colour in (("euler", BLUE), ("trapezoidal", ORANGE)):
            out += curve([(x(r["steps"]), y(r["error"])) for r in steps if r["circuit"] == circuit and r["method"] == method], colour)
    return svg(640, 288, out, "Error against number of steps on logarithmic axes. The trapezoidal lines fall twice as steeply as the backward Euler lines.")


def accuracy(groups):
    """groups: (title, limit, [errors as fractions]). Zero is drawn at the left edge."""
    out = []
    for i, (title, limit, errors) in enumerate(groups):
        left = 22 + i * 208
        x, y = Axis(1e-17, 1, left, left + 180, log=True), Axis(len(errors) + 0.5, 0.5, 250, 34)
        out += panel(x, y, title, [(10.0**k, power(k)) for k in (-16, -12, -8, -4, 0)], [], "worst relative error" if i != 1 else "worst error, share of range")
        out += [line(x(v), y.start, x(v), y.end) for v in (1e-16, 1e-12, 1e-8, 1e-4, 1)]
        out += [line(x(limit), y.start, x(limit), y.end, INK, 1.4, 'stroke-dasharray="4 3"'),
                text(x.end, y.end - 10, f"limit {100 * limit:g}%", "end", INK)]
        for row, error in enumerate(errors, 1):
            out.append(f'<circle cx="{x(max(error, 1e-17)):.1f}" cy="{y(row):.1f}" r="3.2" fill="{BLUE}" stroke="#fff"/>')
    return svg(640, 288, out, "Worst error against ngspice for every validation circuit. All but two are left of their limit.")


def speed(equations):
    methods = (("dense", "Dense", BLUE), ("sparse-first", "Sparse, first time", ORANGE), ("sparse", "Sparse, same pattern again", AQUA))
    out = legend(60, 14, [(label, colour) for _, label, colour in methods])
    for i, (kind, title) in enumerate((("ladder", "Ladder: a row of joints"), ("grid", "Square grid of joints"))):
        left = 56 + i * 306
        x, y = Axis(8, 14000, left, left + 262, log=True), Axis(3e-7, 0.3, 290, 56, log=True)
        out += panel(x, y, title, [(v, f"{v:,.0f}") for v in (10, 100, 1000, 10000)],
                     [(1e-6, "1 µs"), (1e-5, "10 µs"), (1e-4, "100 µs"), (1e-3, "1 ms"), (1e-2, "10 ms"), (1e-1, "100 ms")], "unknowns")
        for method, _, colour in methods:
            out += curve([(x(r["unknowns"]), y(r["median"])) for r in equations if r["kind"] == kind and r["method"] == method], colour)
    return svg(640, 328, out, "Time to factor and solve once, against the number of unknowns, for dense and sparse matrices.")
