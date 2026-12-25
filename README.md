<img src="assets/icon.svg" width="64" height="64" alt="">

# Komvos

A circuit simulator with its own C++ solver, running in the browser.

**[Try it live](https://alexkalamp.github.io/komvos/)**

![Komvos solving a bridge, a rectifier and a filter](assets/demo.png)

Draw a circuit of resistors, capacitors, inductors, diodes, NPN transistors,
MOSFETs, op-amps and sources.
Komvos shows its DC voltages and currents, plots how they change over time or with
frequency, shows the equations behind every answer, and puts the circuit in a link.

**[Read the report (PDF)](report/komvos-report.pdf)**: how the solver works, how accurate
it is and how fast.

After the first visit it also works without a connection, and can be installed as an app.

**Current state: version 1 is complete. An ideal op-amp, N and P MOSFETs, and
charge storage in diodes and transistors have been added since.**

## How accurate is it?

134 circuits, chosen before their results were seen, against ngspice 47:

| Analysis | Circuits | Worst difference | Limit |
|---|---|---|---|
| DC | 51 | 1 part in a million | 0.1% |
| Transient | 48 | 0.31% of the signal's range | 1% |
| AC | 35 | 5 parts in 10 million | 0.1% |

80 of them also have an exact formula, with much stricter limits. One misses: a source whose
20 nA is the difference between terms of 10 A is off by 8 parts in 10^8, and Komvos warns
about it. Two circuits whose output jumps in no time are also allowed a tiny shift in time, as their
table explains. Every result is listed for [DC](validation/results.md),
[transients](validation/results-transient.md) and [AC](validation/results-ac.md).

## Limits

- **Charge storage is the standard SPICE model**, so diodes and transistors take time to switch and
  lose gain at high frequency. New parts get typical values. Drawings and links made before this was added
  store none, until you fill in the numbers under "Charge and speed".
- Diodes and transistors never break down, have no series resistance, and are always at 27 °C.
- **The MOSFET is a simple one** (the square law, ngspice's level 1). It has no diode between
  source and drain, which a real one always has. You can draw one beside it. Its body is joined to its source,
  and its two gate capacitances are constant.
- **The op-amp is ideal:** its output stays between two voltages you choose, but it has no supply
  pins, no limit on its output current and no delay. Real ones are slower and weaker.
- ngspice was given the same ideal models. The table shows that the equations are solved
  correctly, not that a circuit you build will behave the same.
- Some circuits with nothing to limit a junction's current are refused, with an error.
- About 1 in 100 randomly wired op-amp circuits is refused, because no solution was found.
- A circuit that can rest in more than one state, such as a latch, is shown in one of them, with a warning.
- There are no PNP transistors, transformers or digital parts yet.
- Tested in Chrome on a computer. Not yet tested in Safari, Firefox or on a real phone.

## Build and run

Needs a C++20 compiler and CMake 3.24 or newer. The first build downloads Catch2.

```sh
cmake -S solver -B build && cmake --build build -j
./build/komvos validation/circuits/01-divider.cir                 # DC
./build/komvos validation/transient/03-rlc-underdamped.cir         # over time; --csv for every value
./build/komvos validation/ac/01-rc-low-pass.cir                    # against frequency; --csv works here too
ctest --test-dir build --output-on-failure
```

## Run the site

Also needs Emscripten (7.0.5 tested) and Node.js 22.12 or newer.

```sh
cd web
npm install
npm run dev            # compiles the solver to WebAssembly, then prints a link
npm test               # native against WebAssembly; needs the native build above
npm run build && npm run test:browser   # needs Google Chrome; also tests offline use
```

## Drawing

| Action | How |
|---|---|
| Place a part | `R` resistor, `C` capacitor, `L` inductor, `V` voltage source, `I` current source, `D` diode, `Q` NPN transistor, `M` NMOS, `P` PMOS, `X` op-amp, `G` ground, then click |
| Wire | `W`, click a pin, click empty grid for corners, click the end |
| Rotate, delete | Space, Delete |
| Undo, redo | Ctrl/Cmd + Z, Ctrl/Cmd + Shift + Z |
| Run | Ctrl/Cmd + Enter. Results then follow every edit |
| Look around | Drag the background. Pinch a trackpad, or hold Ctrl/Cmd and scroll, to zoom |

In **Transient**, the plot appears below the drawing. Move along it to read every
curve, and the drawing shows the same moment. Click to leave the cursor there, or
drag to measure an interval. By keyboard: arrows, and Shift + arrows to measure.

In **AC**, the plot shows the size of each signal in decibels and its phase, from the
lowest to the highest frequency. Give the source that is your input an AC amplitude
first; with 1, every result is a gain. The drawing shows sizes at the cursor's frequency.

**Show the maths** lists the equations behind the answer on show. Click a number to see
which parts it comes from, or a part to see where it appears. With diodes, transistors
and op-amps it also lists every round of Newton's method.

**Offline:** open the site once and it is saved on your device. To install it, use **Share, Install as an app** in
Chrome or Edge, or Share, Add to Home Screen on an iPhone. When a new version is ready the
page says so, and changes only when you click **Load it**. Your circuit stays.

Arrow keys move the pointer while placing or wiring, and Enter clicks. Phones can
open and run circuits but not draw them.

## Netlist format

```
* comment
V1 in  0   10      ; name, + node, - node, volts
R1 in  out 1k      ; name, node, node, ohms
R2 out 0   3k
I1 0   out 1m      ; pushes 1 mA into "out"
C1 out 0   1u IC=2 ; farads, starting at 2 V (0 if left out)
L1 out x   10m     ; henries; IC= is the starting current
V2 x   0   SIN(0 1 1k)                  ; middle, amplitude, hertz
V3 y   0   PULSE(0 5 0 1u 1u 500u 1m)   ; low, high, delay, rise, fall, time at high, period
V4 z   0   DC 2 AC 1 90                 ; 2 V steady; in AC, amplitude 1 at 90 degrees
D1 out y   DX                           ; anode, cathode, model
Q1 c b e   QX                           ; collector, base, emitter, model
M1 d g s s MX                           ; drain, gate, source, body (must be the source), model
X1 p n out AMP                          ; + input, - input, output, model
.model DX D(IS=10f N=1 TT=10n CJO=4p)   ; saturation current, emission coefficient; charge: see below
.model QX NPN(IS=10f BF=100 BR=1)       ; saturation current, forward and reverse gain
.model MX NMOS(VTO=2 KP=0.1 LAMBDA=0.01)   ; or PMOS: threshold in volts, strength in A/V^2, 1/V
.model AMP OPAMP(GAIN=1meg LOW=-15 HIGH=15)   ; gain, lowest and highest output in volts
.tran 10u 5m uic   ; largest step, stop time; uic uses the IC values
; or, instead of .tran:  .ac dec 20 1 1meg   (points per decade, from 1 Hz to 1 MHz; also oct, lin)
.end
```

- Ground is `0` or `gnd`. Upper and lower case mean the same.
- Suffixes: `t g meg k m u n p f`. Both `m` and `M` mean milli.
- Current is positive when it enters a part at its first node, as in SPICE. A
  battery that powers a circuit therefore shows a negative current.
- Without a `.tran` or `.ac` line you get DC, where capacitors are open and inductors are
  wires. Without `uic`, a transient starts from that DC answer.
- Unlike SPICE, the first line is not a title.
- Charge, in any order and all optional. Without them a part stores none:

  | Model | Seconds | Farads | Shape of the capacitance |
  |---|---|---|---|
  | `D` | `TT` storage time | `CJO` | `VJ` (1 V), `M` (0.5) |
  | `NPN` | `TF`, `TR` forward and reverse | `CJE` base-emitter, `CJC` base-collector | `VJE`, `VJC` (0.75 V), `MJE`, `MJC` (0.33) |
  | `NMOS`, `PMOS` | | `CGS` gate-source, `CGD` gate-drain | constant |

- In ngspice `CGS` and `CGD` are not model names. `validation/ngspice_deck.py` writes them as
  `CGSO` and `CGDO` of a MOSFET with a width of 1 m.
- A PMOS normally has a negative `VTO`, as in SPICE. ngspice adds a small diode inside every MOSFET,
  and Komvos does not. To compare them exactly, add `IS=0` to the model in ngspice.
- `OPAMP` is our own model. In SPICE, `X` calls a subcircuit, so another simulator needs a
  matching `.subckt`. `validation/ngspice_deck.py` writes one for ngspice.
- An op-amp's current is positive when it enters the output. It returns through ground.

## Remaking the results

The accuracy tables:

```sh
python3 validation/make_reference.py        # needs ngspice
python3 validation/validate.py --write
python3 validation/make_transient_reference.py   # needs ngspice
python3 validation/validate_transient.py --write
python3 validation/random_circuits.py       # needs ngspice: 200 random circuits
python3 validation/random_circuits.py --junctions   # the same with diodes and transistors
python3 validation/random_opamps.py         # needs ngspice: 400 random op-amp circuits at DC, 200 over time
python3 validation/random_mosfets.py        # needs ngspice: 400 random MOSFET circuits at DC, 200 over time
python3 validation/random_charge.py         # needs ngspice: 200 random circuits that store charge over time, 200 for AC
python3 validation/make_ac_reference.py     # needs ngspice
python3 validation/validate_ac.py --write
python3 validation/random_ac.py             # needs ngspice: 400 random AC circuits
```

Small circuits use a dense matrix. To test the sparse one on all of them, add
`--komvos validation/komvos-sparse` to the three `validate` scripts, or set
`KOMVOS=validation/komvos-sparse` for the random ones.

The report and its measurements: see [report/README.md](report/README.md).

See [docs/how-it-works.md](docs/how-it-works.md) for an explanation of the solver.

## Licence

[MIT](LICENSE). The Barlow typeface used on the site has its own
[open licence](web/public/barlow-font-license.txt).
