<img src="assets/icon.svg" width="64" height="64" alt="">

# Komvos

A circuit simulator with its own C++ solver, running in the browser.

**[Try it live](https://alexkalamp.github.io/komvos/)**

![Komvos solving a bridge, a rectifier and a filter](assets/demo.png)

Draw a circuit of resistors, potentiometers, capacitors, inductors, transformers, switches,
diodes, Zener diodes, LEDs, NPN and PNP transistors, MOSFETs, op-amps, logic chips and sources, or import a part from a manufacturer's model file.
Komvos shows its DC voltages and currents, plots how they change over time or with
frequency, tries many values of a part or its tolerance, measures distortion, shows the equations behind every answer, and puts the circuit in a link.
In **live mode** the circuit keeps running while you flip switches, turn potentiometers and measure with an oscilloscope and a multimeter.

**[Read the report (PDF)](report/komvos-report.pdf)**: how the solver works, how accurate
it is and how fast.

After the first visit it also works without a connection, and can be installed as an app.

**Current state: version 1 is complete. Since then: op-amps, ideal or with the limits of real ones, N and P MOSFETs,
charge storage, PNP transistors, Zener diodes, LEDs, switches, potentiometers, transformers,
the numbers of 21 common parts, sweeps, harmonics and distortion, live mode with instruments, step-by-step equations, digital parts (gates, flip-flops, a counter and the 555 timer), and the import of manufacturers' SPICE models, with their settings, formulas and switches.**

## How accurate is it?

273 circuits, chosen before their results were seen, against ngspice 47:

| Analysis | Circuits | Worst difference | Limit |
|---|---|---|---|
| DC | 108 | 0.004% | 0.1% |
| Transient | 104 | 0.85% of the signal's range | 1% |
| AC | 61 | 0.05% | 0.1% |

The DC and AC worst cases are circuits 83 and 52, two single-transistor circuits. ngspice uses the 2014 values of the Boltzmann constant and
the electron charge, 0.34 parts per million away from today's, and these two circuits magnify that. Given the same
thermal voltage, ngspice agrees with Komvos on both to all six digits Komvos prints. Most other DC and AC circuits agree within 1 part in a million.

Seven of them miss, and are not counted in the table's worst differences:

- **60-flyback-converter:** two coils ring at 15 MHz with nothing to damp them, and the two programs drift out of step. ngspice's own
  answers differ by 24% between two step sizes. The output voltage agrees to 0.07%, and with the damping of a
  real converter (circuit 63) everything agrees to 0.015%.
- **62-high-voltage-breakdown:** ngspice replaces the breakdown current it was given, and ends 0.4 V away in 1000 V. Komvos
  matches the exact formula.
- **67-gated-ring-oscillator:** ngspice notices each switching a little late, and a ring adds that up: after 60 half periods it is 2.4 ns behind.
  Its half period is 251.415 ns, ours 251.379 ns, and the exact one 251.380 ns.
- **68-schmitt-oscillator** and **74-555-astable:** ngspice starts every logic output at 0 and corrects it one delay later. Komvos starts with the
  right one. After that first moment (at most 100 ns) they agree, and both circuits match their exact formulas.
- **79-slow-ramp:** the input starts exactly where the gate switches, so nothing says whether it is a 0 or a 1. The programs choose differently for
  the first 50 ns.
- **61-imported-switch-half-way** (AC): a switch controlled by a voltage, half way between off and on. ngspice gets the sign of that control wrong over
  frequency, and gives 1.46 V out of a divider that is fed with 1 V. Komvos matches the exact formula, and the slope between ngspice's own DC answers.

**Sweeps** have 16 circuits of their own, with 154 runs in total. All agree with ngspice, and with the exact
formula where there is one (8 circuits), within the same limits. They are [listed too](validation/results-sweeps.md).

**Harmonics and distortion** have 16 circuits. All agree with ngspice's own Fourier analysis, within 4 parts in 100,000 of the largest harmonic (limit 1 in
1,000), and the 13 with an exact formula within 2 parts in 100,000 (limit 1 in 10,000). They are [listed here](validation/results-fourier.md).

**Changes during a run**, as in live mode, have 17 circuits. All 7 with an exact formula agree with it within 0.024% of the signal's range
(limit 0.1%). 16 agree with ngspice within 0.075% (limit 1%). One misses: **13-schmitt-by-hand** starts exactly on its balance point, like a pencil
on its tip. ngspice stays there until the first change; Komvos lets it fall to one side at once. After that change both agree. They are
[listed here](validation/results-live.md).

136 of the 273 circuits also have an exact formula, with much stricter limits. One misses: a source whose
20 nA is the difference between terms of 10 A is off by 8 parts in 10^8, and Komvos warns
about it. Circuits whose output jumps in no time, such as those with logic, are also allowed a tiny shift in time, as their
table explains. Every result is listed for [DC](validation/results.md),
[transients](validation/results-transient.md) and [AC](validation/results-ac.md).

## Limits

- **Charge storage is the standard SPICE model**, so diodes and transistors take time to switch and
  lose gain at high frequency. New parts get typical values. Drawings and links made before this was added
  store none, until you fill in the numbers under "Charge and speed".
- **The named parts are approximate.** Their numbers are based on data sheets, but our models are simpler than real parts.
- Everything is at 27 °C. Transistors never break down. Those of the parts list have no resistance inside, while imported ones can. An Early voltage and a gain that falls at
  high current are optional.
- **A transformer is two coupled coils.** Its core never saturates. It passes no steady current, and each side needs a ground.
- In a transient a switch can flip once, at a time you choose. In live mode you flip it by hand, as often as you like.
- **The MOSFET is a simple one** (the square law, ngspice's level 1). It has no diode between
  source and drain, which a real one always has. You can draw one beside it. Its body is joined to its source,
  and its two gate capacitances are constant.
- **The op-amp is ideal until you give it limits:** gain-bandwidth, slew rate, output resistance, largest output current and input offset. It has no
  supply pins, so you choose its output limits to suit your supply. Its gain falls evenly with frequency, where a real one has a second, faster lag, so
  overshoot comes out too mild. It has no noise, bias currents or supply current.
- **LM741, LM358, TL072 and NE5532** use typical data-sheet numbers. Three are our estimates: the output resistance of the LM358 and the NE5532, and the
  largest current of the TL072.
- **Harmonics** need a wave that repeats, and a run long enough for it to settle; otherwise a warning says so. There are 20, over time only, not in live mode or a sweep.
- ngspice was given the same ideal models. The table shows that the equations are solved
  correctly, not that a circuit you build will behave the same.
- Some circuits with nothing to limit a junction's current are refused, with an error.
- About 1 in 100 randomly wired op-amp circuits is refused, because no solution was found.
- A circuit that can rest in more than one state, such as a latch, is shown in one of them, with a warning.
- **A sweep** changes resistors, capacitors, coils, potentiometers and steady sources. It has 200 even steps and up to 8
  curves. Temperature, transistors and transformers cannot be swept.
- **Tolerances** are 100 random circuits, in which every value within the tolerance is equally likely. The lowest and highest are those
  of the 100, not the worst that is possible.
- **Live mode** runs over time only, not for AC or sweeps. It keeps the recent past, not all of it. The instruments are ideal: they do
  not disturb the circuit. The oscilloscope shows voltages, and the multimeter has no ohmmeter.
- **Step by step** solves by hand up to 4 equations, after known voltages are filled in. Up to 12 it shows the equations, the matrix and the answers.
  General formulas are for DC and AC, and not for transformers. Those with more than 12 terms are left out.
- **Logic chips are simple ones.** An input switches at half the supply, and an output is a voltage behind a small resistance that answers after a
  delay. You can set all three. Gates have no supply pins, their delay does not vary, and inputs take no current. Flip-flops and counters start at 0,
  where real ones may start at either. The 555 has supply pins, but does not take the current that a real one needs to run.
- In AC a logic output is a fixed voltage. In DC, logic that never comes to rest is refused, with the advice to use a transient.
- **Imported models** can be diodes, transistors, level 1 MOSFETs, controlled sources, switches, and circuits of them, with settings (`PARAMS`) and formulas of voltages and
  currents. Files with JFETs, newer MOSFET models, or formulas of time or frequency are refused, with the reason. Of 64,758 models in a public collection, 67.5% can be used. Of 491 placements of those with formulas, 95% agree with ngspice within 0.01%. If Komvos leaves out something that a file asks
  for, it says what, and the results stay marked as approximate. The equations are not shown for circuits with an imported part. No manufacturer's file comes with Komvos.
- **A formula** can have no answer: one that jumps, or that needs the logarithm of a negative number. Then Komvos says so and shows no result. The same goes for a few
  varistor files whose voltage jumps at zero current. At the exact corner of a formula, such as `abs(0)`, AC uses the slope of one side.
- There are no converters, displays or memory chips.
- **A copy** takes parts, wires and labels with it, but not probes or the settings of an analysis. Its labels keep their names, so they join it to the original.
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
| Place a part | `R` resistor, `K` potentiometer, `C` capacitor, `L` inductor, `T` transformer, `V` voltage source, `I` current source, `S` switch, `D` diode, `Z` Zener, `E` LED, `Q` NPN, `B` PNP, `M` NMOS, `P` PMOS, `X` op-amp, `G` ground, then click |
| Place a logic chip | `1` inverter, `2` AND, `3` OR, `4` NAND, `5` NOR, `6` XOR, `7` Schmitt inverter, `8` D flip-flop, `9` JK flip-flop, `0` counter, `N` 555 timer |
| Import a part | `J`, then open a model file (`.lib`, `.mod`, `.sub`...) or paste its text, check the pins and place it. Its settings, if it has any, are in the side panel |
| Measure in live mode | `O` oscilloscope, `U` voltmeter, `A` ammeter, then click a wire, or a part for the ammeter |
| Wire | `W`, click a pin, click empty grid for corners, click the end |
| Name a wire | `F`, click a wire or a pin, type the name. Labels with the same name are joined, with no wire between them. `GND` is ground |
| Select several | Drag across the grid, or Shift + click to add and take away. Ctrl/Cmd + A selects everything |
| Rotate, delete | Space, Delete. Works on a group too, as do dragging and the arrow keys |
| Copy, cut, paste | Ctrl/Cmd + C, X, V, also from one tab to another. Ctrl/Cmd + D puts a copy beside the original |
| Undo, redo | Ctrl/Cmd + Z, Ctrl/Cmd + Shift + Z |
| Run | Ctrl/Cmd + Enter. Results then follow every edit |
| Look around | Scroll, or drag with the middle button. On a touch screen, drag. Pinch a trackpad, or hold Ctrl/Cmd and scroll, to zoom |

In **Transient**, the plot appears below the drawing. Move along it to read every
curve, and the drawing shows the same moment. Click to leave the cursor there, or
drag to measure an interval. By keyboard: arrows, and Shift + arrows to measure.

With logic chips, each pin on the drawing shows its 0 or 1, and the plot can be a **Timing diagram** with one row for each signal, as on a logic
analyser. **Curves** shows the voltages instead. Live mode has the same choice.

**Spectrum**, beside Curves, shows what the wave is made of: one bar for each harmonic, a table, and the total harmonic distortion (THD) of every signal
on show. The basic frequency is that of the slowest repeating source, or one that you type. Click a bar or a row to see that harmonic on the drawing. A
distortion too small to tell from the solver's own error is shown as "under" a limit.

In **AC**, the plot shows the size of each signal in decibels and its phase, from the
lowest to the highest frequency. Give the source that is your input an AC amplitude
first; with 1, every result is a gain. The drawing shows sizes at the cursor's frequency.

**Sweep** solves the circuit for many values and draws all the answers together:

- In DC, a value along the axis: the voltage of a source, a resistance, or the slider of a potentiometer.
- One curve for each value of a part. Click a value to see that circuit on the drawing.
- Parts within a tolerance: a hundred random circuits, with the lowest, average and highest value at the cursor. A shared link
  shows the same hundred. **Pick new parts** gives others.

**Live** keeps the circuit running until you press **Stop**:

- Click a switch to flip it, and drag along a potentiometer to turn it. Values of resistors and sources can change too, in the panel. Any other
  edit starts again from zero.
- Most circuits are too fast to watch, so time runs slower. The page says how much, as in "1 s here is 2 ms in the circuit", and a slider changes it.
- **Pause** stops time. Then look back over what happened: the drawing shows the voltages, currents and switches of that moment.
- The oscilloscope has four channels, volts and time per square, and a trigger that holds a repeating wave still. It reads frequency, peak to
  peak, average and RMS. The multimeter reads DC and AC volts and current.
- Instruments clip on by default: put them on a wire and drag them elsewhere. **Settings** can place them as wired parts instead.
  A circuit can have both, and they are saved with it.

**Show the maths** lists the equations behind the answer on show. Click a number to see
which parts it comes from, or a part to see where it appears. With diodes, transistors
and op-amps it also lists every round of Newton's method.

**Step by step**, beside the table, works the same equations out as on paper: name the unknowns, write Kirchhoff's law at each node, put in the
numbers, eliminate one unknown after the other, and check. Small circuits without diodes, transistors or op-amps also get a general
formula, such as R2 / (R1 + R2). **Copy LaTeX** copies one step or all of them, for a document that uses the package `amsmath`.

**Pictures** are under **Share**: the drawing, the curves or both, as PNG or SVG, or on a page to print or save as PDF. They are always light, and
show the values at the cursor. LaTeX cannot read SVG by itself: use the PDF, or the package `svg` with Inkscape.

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
L1 out x   10m     ; henries; IC= is the starting current, RS= the resistance of its wire
L2 s   0   40m
K1 L1 L2 0.99      ; couples two coils: above 0, below 1. The first node of each has the dot
S1 a   b   OPEN AT=1m   ; or CLOSED; AT= is when it flips, in a transient. RON= (10m) and ROFF= (1t) in ohms
V2 x   0   SIN(0 1 1k)                  ; middle, amplitude, hertz
V3 y   0   PULSE(0 5 0 1u 1u 500u 1m)   ; low, high, delay, rise, fall, time at high, period
V4 z   0   DC 2 AC 1 90                 ; 2 V steady; in AC, amplitude 1 at 90 degrees
D1 out y   DX                           ; anode, cathode, model
Q1 c b e   QX                           ; collector, base, emitter, model
M1 d g s s MX                           ; drain, gate, source, body (must be the source), model
X1 p n out AMP                          ; + input, - input, output, model
U1 a b q   GATE                         ; inputs, output, model
U2 d clk r q nq FF                      ; D flip-flop: data, clock, reset, output, inverse
.model GATE NAND(VDD=5 ROUT=50 TD=10n)  ; or NOT, SCHMITT, AND, OR, NOR, XOR: supply, output resistance, delay
.model FF DFF(VDD=5 ROUT=50 TD=30n)     ; also JKFF, COUNTER and TIMER: see below
.model DX D(IS=10f N=1 TT=10n CJO=4p)   ; saturation current, emission coefficient; charge: see below
.model DZ D(IS=10f N=1 BV=5.1 IBV=5m RS=5)   ; breakdown voltage, its current (1m), series resistance
.model QX NPN(IS=10f BF=100 BR=1)       ; or PNP: saturation current, forward and reverse gain
.model MX NMOS(VTO=2 KP=0.1 LAMBDA=0.01)   ; or PMOS: threshold in volts, strength in A/V^2, 1/V
.model AMP OPAMP(GAIN=1meg LOW=-15 HIGH=15)   ; gain, lowest and highest output in volts
.model REAL OPAMP(GAIN=200k LOW=-14 HIGH=14 GBW=1meg SR=500k ROUT=75 IMAX=25m VOS=1m)
                   ; hertz, volts per second, ohms, amperes, volts. All optional; SR needs GBW, and IMAX needs ROUT
.tran 10u 5m uic   ; largest step, stop time; uic uses the IC values
; or, instead of .tran:  .ac dec 20 1 1meg   (points per decade, from 1 Hz to 1 MHz; also oct, lin)
.end
```

Controlled sources, real transistors and circuits inside circuits, as in SPICE:

```
E1 out 0 a b 10                  ; voltage: 10 times that between a and b
G1 out 0 a b 1m                  ; current: 1 mA for each volt between a and b, from out to 0 through the source
F1 out 0 V1 50                   ; current: 50 times that through V1
H1 out 0 V1 1k                   ; voltage: 1 V for each mA through V1
X1 in out AMP                    ; a copy of the circuit below. Its currents are X1.a and X1.b, positive into the pin
.subckt AMP a b
R1 a b 1k
.ends
.model Q2 NPN(IS=6f BF=300 VAF=75 IKF=60m ISE=6f NE=1.3 RB=10 RC=1 RE=0.1)
                                 ; also VAR, IKR, ISC, NC, NF, NR, XTF, VTF, ITF and FC, with the usual meanings
.include parts.lib               ; brings in a manufacturer's file (the native program only; the site has its own window)
```

Sources that follow a formula:

```
B1 out 0 V=if(V(in)>2, 5, V(a,b)*2)   ; a voltage
B2 a 0 I=1e-12*(exp(V(a)/0.025)-1)    ; a current, from a to 0 through the source
B3 p 0 V=V(x)*I(V1)                   ; I(...) is the current through a voltage source
```

A formula can use `+ - * / ^`, comparisons, `& | !`, `abs sqrt exp ln log log10 pow pwr pwrs min max limit sgn int`, the usual functions of angles, and
`table(x, x1,y1, x2,y2, ...)`. As in SPICE, `log` is the natural logarithm. `pwr(x,y)` is |x|^y, and `pwrs` the same with the sign of x.

`./build/komvos --models FILE` lists what a file holds, its settings, what cannot be used and why. The program itself reads `.param`, `.func`, `PARAMS:`, `{...}`, `VALUE`, `TABLE`,
`POLY` and controlled switches only in such a file, and turns them into the lines above.

To change a part while a transient runs, as live mode does:

```
.change 2m R1=4.7k               ; at 2 ms. Resistors, sources and switches can change
.change 3m S1=CLOSED             ; or OPEN
.change 4m V1=SIN(0 2 1k)        ; any waveform, or a number
.change 5m POT(R1,R2)=80         ; R1 becomes 80 % of R1 + R2
```

To get the harmonics and the distortion of every wave instead of the wave itself:

```
.tran 1u 5m
.four 1k                      ; the average and 20 harmonics of 1 kHz, in the last period of the run
```

To solve a circuit many times:

```
.dc V1 0 5 0.1                ; V1 from 0 to 5 V in steps of 0.1. From 5 to 0 with a step of -0.1
.step R1 list 1k 2k 5k        ; once for each value, with .dc, .tran, .ac or plain DC
.mc 100 1 R1=5 R2=5 C1=10     ; or: 100 random circuits within these percentages. 1 picks which hundred
```

`.dc` and `.step` can also move a slider: `.step POT(R1,R2) list 10 50 90` gives R1 that percentage of R1 + R2.
Each point of a `.dc` sweep starts from the answer before it, so a circuit with a memory shows
different curves upwards and downwards. `.mc`, `.change` and `POT` are our own.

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
  | `NPN`, `PNP` | `TF`, `TR` forward and reverse | `CJE` base-emitter, `CJC` base-collector | `VJE`, `VJC` (0.75 V), `MJE`, `MJC` (0.33) |
  | `NMOS`, `PMOS` | | `CGS` gate-source, `CGD` gate-drain | constant |

- In ngspice `CGS` and `CGD` are not model names. `validation/ngspice_deck.py` writes them as
  `CGSO` and `CGDO` of a MOSFET with a width of 1 m.
- A PMOS normally has a negative `VTO`, as in SPICE. ngspice adds a small diode inside every MOSFET,
  and Komvos does not. To compare them exactly, add `IS=0` to the model in ngspice.
- `OPAMP` is our own model. In SPICE, `X` always calls a subcircuit, so another simulator needs a
  matching `.subckt`. `validation/ngspice_deck.py` writes one for ngspice.
- `U` is a logic chip, with models of our own. Its nodes, in order: `JKFF` j k clk r q nq, `COUNTER` clk r q0 q1 q2 q3, and `TIMER` (a 555, as on
  the real chip's pins 1 to 8) gnd trig out reset ctrl thr dis vcc, with `ROUT` and `TD` only. `r` clears while it is high.
  `validation/ngspice_deck.py` writes them with ngspice's own switches and digital parts.
- `S` with `OPEN` or `CLOSED`, and `RS=` on a coil, are our own too. `validation/ngspice_deck.py` writes both in ngspice's way.
- The site writes a potentiometer `RP1` as two resistors, `RP1_1` and `RP1_2`, and a transformer `T1` as the coils
  `LT1_1` and `LT1_2` with the coupling `KT1`.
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
python3 validation/random_parts.py          # needs ngspice: 600 random circuits with the newest parts: DC, over time and AC
python3 validation/random_models.py         # needs ngspice: 200 random circuits with controlled sources, real transistors, subcircuits and model files
python3 validation/random_formulas.py       # needs ngspice: 100 random circuits with formulas, settings, tables and controlled switches
python3 validation/random_logic.py          # needs ngspice: 200 random logic circuits, compared by when each signal switches
python3 validation/random_sweeps.py         # needs ngspice: 300 random DC sweeps
python3 validation/make_sweep_reference.py  # needs ngspice
python3 validation/validate_sweeps.py --write
python3 validation/random_live.py           # needs ngspice: 200 random circuits that change while they run
python3 validation/make_live_reference.py   # needs ngspice
python3 validation/validate_live.py --write
python3 validation/random_opamps.py --real  # the same with op-amps that have limits
python3 validation/random_fourier.py 1000   # needs ngspice: the harmonics of 1000 random circuits
python3 validation/make_fourier_reference.py   # needs ngspice
python3 validation/validate_fourier.py --write
python3 validation/make_ac_reference.py     # needs ngspice
python3 validation/validate_ac.py --write
python3 validation/random_ac.py             # needs ngspice: 400 random AC circuits
```

Small circuits use a dense matrix. To test the sparse one on all of them, add
`--komvos validation/komvos-sparse` to the six `validate` scripts, or set
`KOMVOS=validation/komvos-sparse` for the random ones.

The report and its measurements: see [report/README.md](report/README.md).

See [docs/how-it-works.md](docs/how-it-works.md) for an explanation of the solver.

## Licence

[MIT](LICENSE). The Barlow typeface used on the site has its own
[open licence](web/public/barlow-font-license.txt).
