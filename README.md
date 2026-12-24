<img src="assets/icon.svg" width="64" height="64" alt="">

# Komvos

A circuit simulator with its own C++ solver, running in the browser.

**[Try it live](https://alexkalamp.github.io/komvos/)**

**Current state: Milestone 6 of 8.** You can draw a circuit of resistors, capacitors,
inductors, diodes, NPN transistors and sources. Komvos shows its DC voltages and currents,
plots how they change over time or with frequency, shows the equations behind every
answer, and puts the circuit in a link. Large circuits and the full report come next.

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
npm run build && npm run test:browser   # needs Google Chrome
```

## Drawing

| Action | How |
|---|---|
| Place a part | `R` resistor, `C` capacitor, `L` inductor, `V` voltage source, `I` current source, `D` diode, `Q` NPN transistor, `G` ground, then click |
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
which parts it comes from, or a part to see where it appears. With diodes and transistors
it also lists every round of Newton's method.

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
.model DX D(IS=10f N=1)                 ; saturation current, emission coefficient
.model QX NPN(IS=10f BF=100 BR=1)       ; saturation current, forward and reverse gain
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
- Diodes and transistors are ideal models at 27 °C. They store no charge and never break
  down, so do not rely on them for fast switching or high frequencies.

## Accuracy

[validation/results.md](validation/results.md) compares every validation circuit
with exact formulas and ngspice, including misses.
[validation/results-transient.md](validation/results-transient.md) does the same for
waveforms, and [validation/results-ac.md](validation/results-ac.md) for AC sweeps. To
rebuild them:

```sh
python3 validation/make_reference.py        # needs ngspice
python3 validation/validate.py --write
python3 validation/make_transient_reference.py   # needs ngspice
python3 validation/validate_transient.py --write
python3 validation/random_circuits.py       # needs ngspice: 200 random circuits
python3 validation/random_circuits.py --junctions   # the same with diodes and transistors
python3 validation/make_ac_reference.py     # needs ngspice
python3 validation/validate_ac.py --write
python3 validation/random_ac.py             # needs ngspice: 400 random AC circuits
```

See [docs/how-it-works.md](docs/how-it-works.md) for an explanation of the solver.

## Licence

[MIT](LICENSE). The Barlow typeface used on the site has its own
[open licence](web/public/barlow-font-license.txt).
