#!/usr/bin/env python3
"""Fills template.html with numbers, tables and figures, and prints it to PDF.

Usage: python3 report/build.py [--html]
Reads report/data, report/pictures and the validation tables. Writes
report/komvos-report.pdf, for which it needs Node.js and Google Chrome.
--html stops after report/build/report.html.
"""

import base64
import json
import re
import subprocess
import sys
from math import log, log2
from pathlib import Path
from statistics import median

import figures

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent


# DC validation circuits whose only curved parts are MOSFETs.
MOSFETS = {p.stem for p in (ROOT / "validation" / "circuits").glob("*.cir")
           if {line[0].upper() for line in p.read_text().splitlines() if line} & set("DQXM") == {"M"}}


# Misses against ngspice that section 6.2 explains.
NGSPICE_MISSES = {"DC": ["62-high-voltage-breakdown"], "AC": ["61-imported-switch-half-way"],
                  "Transient": ["60-flyback-converter", "67-gated-ring-oscillator", "68-schmitt-oscillator", "74-555-astable", "79-slow-ramp"]}


def data(name):
    return json.loads((HERE / "data" / f"{name}.json").read_text())


def embedded(path, kind):
    return f"data:{kind};base64,{base64.b64encode(path.read_bytes()).decode()}"


def table(header, rows, right=()):
    """right: the columns that hold numbers."""
    def cells(tag, row):
        return "".join(f"<{tag}{' class=n' if i in right else ''}>{cell}</{tag}>" for i, cell in enumerate(row))
    body = "".join(f"<tr>{cells('td', r)}</tr>" for r in rows)
    return f"<table><thead><tr>{cells('th', header)}</tr></thead><tbody>{body}</tbody></table>"


def digits(value, count=2):
    """Rounded to a number of significant digits, without an exponent."""
    text = f"{float(f'{value:.{count}g}'):.12f}".rstrip("0").rstrip(".")
    return text


def small(value):
    """3.4e-07 as 3.4 × 10⁻⁷; 0 as 0."""
    if value == 0:
        return "0"
    mantissa, exponent = f"{value:.1e}".split("e")
    return f"{mantissa} × {figures.power(int(exponent))}"


def duration(seconds):
    for unit, scale in (("s", 1), ("ms", 1e-3), ("µs", 1e-6), ("ns", 1e-9)):
        if seconds >= scale:
            return f"{digits(seconds / scale, 3)} {unit}"
    raise ValueError(seconds)


def results(name):
    """The tables of a results file: {heading: [row, ...]}, each row a dict by column title."""
    out = {}
    for section in re.split(r"^## ", (ROOT / "validation" / name).read_text(), flags=re.MULTILINE)[1:]:
        heading, _, body = section.partition("\n")
        lines = [[c.strip() for c in line[1:-1].split("|")]
                 for line in body.splitlines() if line.startswith("|")]
        out[heading] = [dict(zip(lines[0], line)) for line in lines[2:]]
    return out


def number(text):
    return float(text[:-1]) / 100 if text.endswith("%") else float(text)


def section(tables, start):
    return next(rows for heading, rows in tables.items() if heading.startswith(start))


def accuracy():
    """One entry per kind of analysis, with the worst error of each circuit."""
    out = []
    for title, file, column, limits in (
        ("DC", "results.md", "Worst relative error", (1e-9, 1e-3)),
        ("Transient", "results-transient.md", "Worst error", (1e-3, 1e-2)),
        ("AC", "results-ac.md", "Worst relative error", (1e-9, 1e-3)),
    ):
        tables = results(file)
        exact = {r["Circuit"]: r for r in section(tables, "Against exact") if r["Result"] != "no formula"}
        ngspice = section(tables, "Against ngspice")
        for row in ngspice:
            row["error"] = number(row[column])
            row["missed"] = row["Result"] != "pass"
            row["exact"] = exact.get(row["Circuit"])
            row["exact_error"] = number(row["exact"][column]) if row["exact"] else None
        # Every result must be accounted for: a new failure must not pass unnoticed.
        failed = {r["Circuit"] for r in ngspice if r["missed"]} ^ set(NGSPICE_MISSES[title])
        missed = [name for name, r in exact.items() if r["Result"] != "pass"]
        if failed or missed != (["10-extreme-values"] if title == "DC" else []):
            sys.exit(f"{file}: unexpected results {[*failed, *missed]}; the text of the report must be revised")
        version = next(h for h in tables if h.startswith("Against ngspice")).split()[-1]
        out.append({"title": title, "rows": ngspice, "exact_limit": limits[0], "limit": limits[1], "misses": len(missed),
                    "ngspice_misses": sum(r["missed"] for r in ngspice), "worst": max(r["error"] for r in ngspice if not r["missed"]), "version": version})
    return out


def sweeps():
    """One entry per circuit of validation/sweeps."""
    tables = results("results-sweeps.md")
    exact = {r["Circuit"]: r for r in section(tables, "Against exact") if r["Result"] != "no formula"}
    rows = section(tables, "Against ngspice")
    if any(r["Result"] != "pass" for r in [*rows, *exact.values()]):
        sys.exit("results-sweeps.md: a sweep misses; the text of the report must be revised")
    for row in rows:
        row["exact"] = exact.get(row["Circuit"])
    return rows


def live():
    """One entry per circuit of validation/live."""
    tables = results("results-live.md")
    exact = {r["Circuit"]: r for r in section(tables, "Against exact") if r["Result"] != "no formula"}
    rows = section(tables, "Against ngspice")
    if [r["Circuit"] for r in rows if r["Result"] != "pass"] != ["13-schmitt-by-hand"] or any(r["Result"] != "pass" for r in exact.values()):
        sys.exit("results-live.md: unexpected results; the text of the report must be revised")
    for row in rows:
        row["exact"] = exact.get(row["Circuit"])
    return rows


def fourier():
    """One entry per circuit of validation/fourier."""
    tables = results("results-fourier.md")
    exact = {r["Circuit"]: r for r in section(tables, "Against exact") if r["Result"] != "no formula"}
    rows = section(tables, "Against ngspice")
    if any(r["Result"] != "pass" for r in [*rows, *exact.values()]) or any(r["Error admitted"] != "yes" for r in exact.values()):
        sys.exit("results-fourier.md: unexpected results; the text of the report must be revised")
    for row in rows:
        row["exact"] = exact.get(row["Circuit"])
    return rows


def equations_table(eq):
    names = [("V" if u["voltage"] else "I") + f"({u['name']})" for u in eq["unknowns"]]

    def cell(i, j, unit):
        parts = [e for e in eq["entries"] if (e["row"], e["column"]) == (i, j)]
        return f"{digits(sum(e['value'] for e in parts), 4)}{unit}<small>{', '.join(e['part'] for e in parts)}</small>" if parts else ""

    rows = [[f"Current balance at {u['name']}" if u["voltage"] else f"Voltage across {u['name']}"]
            + [cell(i, j, " S" if u["voltage"] and eq["unknowns"][j]["voltage"] else "") for j in range(len(names))]
            + [cell(i, len(names), " V") or "0"] for i, u in enumerate(eq["unknowns"])]
    rows.append(["<b>Answer</b>"] + [f"<b>{digits(u['value'] * (1 if u['voltage'] else 1e3), 4)} {'V' if u['voltage'] else 'mA'}</b>" for u in eq["unknowns"]] + [""])
    return table(["Equation", *names, "= known"], rows, range(1, len(names) + 2)).replace("-", "−")


def newton_table(newton):
    def row(title, runs):
        solved = [sum(r[k] is not None for r in runs) for k in range(3)]
        both = [r for r in runs if r[0] is not None and r[1] is not None]
        return [title, len(runs), *solved, *(f"{median(r[k] for r in both):g} ({max(r[k] for r in both)})" for k in (0, 1))]

    validation = [[None if r[k]["status"] == "failed" else r[k]["iterations"] for k in ("limited", "plain", "normal")] for r in newton["validation"]]
    sets = {"Validation circuits": validation, "Random": [r for r in newton["random"] if r != "refused"], "Random, harsh": [r for r in newton["harsh"] if r != "refused"]}
    changed = [r["circuit"] for r, v in zip(newton["validation"], validation) if None not in v[:2] and v[0] != v[1] and r["circuit"] not in MOSFETS]
    named = ["35-voltage-regulator", "75-opamp-boosted", "83-high-current", "84-low-current", "86-inside-resistances"]
    if changed != named:
        sys.exit(f"limiting changed the number of iterations of {changed}; section 4.2 names only {named}")
    if any(v[1] is None or v[0] > v[1] + 1 for r, v in zip(newton["validation"], validation) if r["circuit"] in MOSFETS):
        sys.exit("limiting cost a MOSFET circuit more than one iteration, or one needs it; section 4.2 says otherwise")
    header = ["", "Circuits", "Solved with limiting", "Solved without", "Solved with every aid", "Iterations with: median (most)", "Iterations without: median (most)"]
    return table(header, [row(t, r) for t, r in sets.items()], range(1, 7)), validation, sets["Random, harsh"]


def main():
    acc, steps, newton, wave, timings, eq, random = accuracy(), *map(data, ("steps", "newton", "wave", "timings", "equations", "random"))
    dc, transient, ac = acc
    swept, lived, waves = sweeps(), live(), fourier()
    thd = {r["Circuit"]: r["Distortion"] for r in waves}
    equations, runs, machine = timings["equations"], timings["runs"], timings["machine"]
    newton_html, newton_validation, harsh = newton_table(newton)
    mosfets = [v for r, v in zip(newton["validation"], newton_validation) if r["circuit"] in MOSFETS]

    def timing(kind, method):
        return [r for r in equations if r["kind"] == kind and r["method"] == method]

    def order(circuit, method):
        """Slope over the four finest halvings of the step."""
        errors = [r["error"] for r in steps if (r["circuit"], r["method"]) == (circuit, method)]
        return log2(errors[-5] / errors[-1]) / 4

    def growth(kind):
        a, b = timing(kind, "sparse")[-2:]
        return log(b["median"] / a["median"]) / log(b["unknowns"] / a["unknowns"])

    step_names = {"01-rc-charging": "Capacitor charging", "03-rlc-underdamped": "Ringing RLC", "06-rc-sine": "RC driven by a sine"}
    orders = {m: [order(c, m) for c in step_names] for m in ("euler", "trapezoidal")}
    grid_dense = timing("grid", "dense")[-1]
    grid_sparse = next(r for r in timing("grid", "sparse") if r["unknowns"] == grid_dense["unknowns"])
    first = {r["unknowns"]: r["median"] for r in timing("grid", "sparse-first")}
    dense_wins = [r["unknowns"] for r in timing("grid", "dense") if r["median"] < first[r["unknowns"]]]
    sparse_wins = [r["unknowns"] for r in timing("grid", "dense") if r["median"] > first[r["unknowns"]]]
    if any(d["median"] < s["median"] for k in ("ladder", "grid") for d, s in zip(timing(k, "dense"), timing(k, "sparse"))):
        sys.exit("dense beat a reused sparse order somewhere; section 7.1 says that it does not")
    ratios = [r["browser"]["median"] / r["native"]["median"] for r in runs]
    drift = max(abs(r["native_again"]["median"] / r["native"]["median"] - 1) for r in runs)
    everything = equations + timings["whole"] + [r[k] for r in runs for k in ("native", "browser", "native_again")]
    spreads = [r["slowest"] / r["fastest"] - 1 for r in everything]

    def share(value):
        return f"{digits(100 * value)}%"

    def plain(line):
        return re.sub(r"\d\.\de[-+]\d+", lambda m: small(float(m[0])), figures.escape(line))

    def listed(values):
        texts = [f"{v:.2f}" for v in values]
        return f"{', '.join(texts[:-1])} and {texts[-1]}"

    def cell(r):
        return f"{duration(r['median'])}<small>{duration(r['fastest'])} to {duration(r['slowest'])}</small>"

    names = {"circuits/09-r2r-ladder": "R-2R ladder, DC", "circuits/25-large-grid": "15 × 15 resistor grid, DC", "transient/14-bridge-rectifier": "Bridge rectifier, transient",
             "transient/17-common-emitter": "Transistor amplifier, transient", "transient/20-long-rc-line": "Long RC line, transient",
             "transient/21-diode-line": "Diode line, transient", "ac/08-butterworth-ladder": "Fifth-order filter, AC"}
    whole = {}
    for r in timings["whole"]:
        whole.setdefault(r["circuit"], {})[r["method"]] = r

    values = {
        "n_circuits": sum(len(a["rows"]) for a in acc), "n_dc": len(dc["rows"]), "n_transient": len(transient["rows"]), "n_ac": len(ac["rows"]),
        "n_sweeps": len(swept), "n_sweep_runs": sum(int(r["Runs"]) for r in swept), "n_sweeps_exact": sum(r["exact"] is not None for r in swept),
        "n_live": len(lived), "n_live_exact": sum(r["exact"] is not None for r in lived),
        "live_exact_worst": share(max(number(r["exact"]["Worst error"]) for r in lived if r["exact"])),
        "live_worst": share(max(number(r["Worst error"]) for r in lived if r["Result"] == "pass")),
        "n_fourier": len(waves), "n_fourier_exact": sum(r["exact"] is not None for r in waves),
        "fourier_exact_worst": small(max(number(r["exact"]["Worst error"]) for r in waves if r["exact"])), "fourier_worst": small(max(number(r["Worst error"]) for r in waves)),
        "thd_open": thd["11-push-pull-crossover"], "thd_closed": thd["12-push-pull-in-the-loop"],
        "ngspice": dc["version"],
        "worst_dc": small(dc["worst"]), "worst_transient": share(transient["worst"]),
        "worst_ac": small(ac["worst"]),
        "flyback_worst": share(next(r["error"] for r in transient["rows"] if r["Circuit"] == "60-flyback-converter")),
        "largest_unknowns": max(r["native"]["unknowns"] for r in runs),
        "grid_unknowns": grid_dense["unknowns"], "grid_speedup": digits(grid_dense["median"] / grid_sparse["median"]),
        "grid_zero": share(1 - grid_sparse["stored"] / grid_dense["stored"]),
        "grid_dense": duration(grid_dense["median"]), "grid_sparse": duration(grid_sparse["median"]),
        "first_dense_wins": max(dense_wins), "first_sparse_wins": min(sparse_wins),
        "growth_ladder": f"{growth('ladder'):.1f}", "growth_grid": f"{growth('grid'):.1f}",
        "ratio_low": f"{min(ratios):.2f}", "ratio_high": f"{max(ratios):.2f}", "native_drift": share(drift),
        "spread_typical": share(median(spreads)), "spread_worst": share(max(spreads)),
        "orders_euler": listed(orders["euler"]), "orders_trapezoidal": listed(orders["trapezoidal"]),
        "newton_circuits": len(newton_validation), "newton_plain_failed": sum(r[1] is None for r in newton_validation),
        **{f"{name}_{k}": next(r for r in newton["validation"] if r["circuit"] == circuit)[k]["iterations"]
           for name, circuit in (("regulator", "35-voltage-regulator"), ("boosted", "75-opamp-boosted"), ("high", "83-high-current"), ("low", "84-low-current"), ("inside", "86-inside-resistances")) for k in ("limited", "plain")},
        "mosfet_circuits": len(mosfets), "mosfet_fewer": sum(v[0] < v[1] for v in mosfets), "mosfet_more": {1: "one", 2: "two", 3: "three"}[sum(v[0] > v[1] for v in mosfets)],
        "harsh_total": f"{len(harsh):,}", "harsh_failed": sum(r[2] is None for r in harsh),
        "wave_steps": len(wave["times"]) - 1,
        **{k: machine[k] for k in ("processor", "system", "wasm_compiler", "browser")}, "native_compiler": machine["native_compiler"].split(" (")[0],
        "list_random": "<ul>" + "".join(f"<li>{plain(line)}.</li>" for line in random.values()) + "</ul>",
        "table_equations": equations_table(eq), "table_newton": newton_html,
        "table_accuracy": table(
            ["Analysis", "Circuits", "With a formula", "Worst against formula", "Limit", "Misses", "Worst against ngspice", "Limit", "Misses"],
            [[a["title"], len(a["rows"]), sum(r["exact"] is not None for r in a["rows"]), small(max(r["exact_error"] or 0 for r in a["rows"])), small(a["exact_limit"]).replace("1.0 × ", ""),
              a["misses"], small(a["worst"]), small(a["limit"]).replace("1.0 × ", ""), a["ngspice_misses"]] for a in acc], range(1, 9)),
        "table_whole": table(["Circuit", "Unknowns", "Dense", "Sparse", "Times faster"],
                             [[names[c], r["dense"]["unknowns"], cell(r["dense"]), cell(r["sparse"]), f"{r['dense']['median'] / r['sparse']['median']:.1f}"] for c, r in whole.items()], range(1, 5)),
        "table_native": table(["Circuit", "Unknowns", "Native", "Browser", "Browser / native"],
                              [[names[r["circuit"]], r["native"]["unknowns"], cell(r["native"]), cell(r["browser"]), f"{q:.2f}"] for r, q in zip(runs, ratios)], range(1, 5)),
        "table_circuits": "".join(f"<h3>{a['title']}</h3>" + table(
            ["Circuit", "Status", "Exact", "ngspice", "Result"],
            [[r["Circuit"], r["Status"], "no formula" if r["exact"] is None else small(r["exact_error"]), small(r["error"]),
              "<b>misses, see 6.2</b>" if r["missed"] else "pass" if r["exact"] is None or r["exact"]["Result"] == "pass" else "<b>misses the exact limit</b>"] for r in a["rows"]], (2, 3)) for a in acc)
            + "<h3>Sweeps</h3>" + table(["Circuit", "Analysis", "Runs", "Exact", "ngspice", "Result"],
                                        [[r["Circuit"], r["Analysis"], r["Runs"], small(number(r["exact"]["Worst error"])) if r["exact"] else "no formula", small(number(r["Worst error"])), "pass"]
                                         for r in swept], (2, 3, 4))
            + "<h3>Harmonics</h3>" + table(["Circuit", "Distortion", "Exact", "ngspice", "Result"],
                                           [[r["Circuit"], r["Distortion"], small(number(r["exact"]["Worst error"])) if r["exact"] else "no formula", small(number(r["Worst error"])), "pass"]
                                            for r in waves], (1, 2, 3))
            + "<h3>Changes during a run</h3>" + table(["Circuit", "Status", "Exact", "ngspice", "Result"],
                                                      [[r["Circuit"], r["Status"], small(number(r["exact"]["Worst error"])) if r["exact"] else "no formula", small(number(r["Worst error"])),
                                                        "pass" if r["Result"] == "pass" else "<b>misses, see 6.2</b>"] for r in lived], (2, 3)),
        "figure_architecture": figures.architecture(), "figure_wave": figures.wave(wave), "figure_steps": figures.step_error(steps, step_names),
        "figure_accuracy": figures.accuracy([(a["title"], a["limit"], [r["error"] for r in a["rows"]]) for a in acc]), "figure_speed": figures.speed(equations),
        "picture_screen": f'<img alt="The Komvos screen" src="{embedded(HERE / "pictures" / "screen.png", "image/png")}">',
        "picture_sweep": f'<img alt="Five curves of a transistor" src="{embedded(HERE / "pictures" / "sweep.png", "image/png")}">',
        "picture_import": f'<img alt="The import window, with the pins of an op-amp to check" src="{embedded(HERE / "pictures" / "import.png", "image/png")}">',
        "picture_spectrum": f'<img alt="Bars, a table and the distortion of a push-pull stage" src="{embedded(HERE / "pictures" / "spectrum.png", "image/png")}">',
        "picture_timing": f'<img alt="A counter and its timing diagram" src="{embedded(HERE / "pictures" / "timing.png", "image/png")}">',
        "picture_live": f'<img alt="An amplifier while its volume is turned up" src="{embedded(HERE / "pictures" / "live.png", "image/png")}">',
        "picture_steps": f'<img alt="Answers, a check and two transfer functions" src="{embedded(HERE / "pictures" / "steps.png", "image/png")}">',
        "picture_maths": f'<img alt="A table of equations" src="{embedded(HERE / "pictures" / "maths.png", "image/png")}">',
    }
    fonts = ROOT / "web" / "node_modules" / "@fontsource" / "barlow" / "files"
    style = (HERE / "style.css").read_text()
    for weight in ("400", "600"):
        style = style.replace(f"{{{{font_{weight}}}}}", embedded(fonts / f"barlow-latin-{weight}-normal.woff2", "font/woff2"))
    values["style"] = style

    page = (HERE / "template.html").read_text()
    # Figures and tables are numbered in the order of their captions.
    for kind in ("fig", "tab"):
        values.update({name: i for i, name in enumerate(re.findall(rf"<b>(?:Figure|Table) {{{{({kind}_\w+)}}}}", page), 1)})
    wanted = set(re.findall(r"{{(\w+)}}", page))
    if wanted != values.keys():
        sys.exit(f"missing: {sorted(wanted - values.keys())}, unused: {sorted(values.keys() - wanted)}")
    page = re.sub(r"{{(\w+)}}", lambda m: str(values[m[1]]), page)
    out = HERE / "build" / "report.html"
    out.parent.mkdir(exist_ok=True)
    out.write_text(page)
    if "--html" not in sys.argv:
        subprocess.run(["node", HERE / "print.mjs", out, HERE / "komvos-report.pdf"], check=True)
        print("saved report/komvos-report.pdf")


if __name__ == "__main__":
    main()
