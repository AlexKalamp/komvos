<img src="assets/icon.svg" width="64" height="64" alt="">

# Komvos

A circuit simulator with its own C++ solver, running in the browser.

**[Try it live](https://alexkalamp.github.io/komvos/)**

**Current state: Milestone 3 of 8.** You can draw a circuit of resistors, voltage
sources and current sources, see its DC voltages and currents, and share it as a
link. Capacitors, inductors and waveforms come next.

## Build and run

Needs a C++20 compiler and CMake 3.24 or newer. The first build downloads Catch2.

```sh
cmake -S solver -B build && cmake --build build -j
./build/komvos validation/circuits/01-divider.cir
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
| Place a part | `R` resistor, `V` voltage source, `I` current source, `G` ground, then click |
| Wire | `W`, click a pin, click empty grid for corners, click the end |
| Rotate, delete | Space, Delete |
| Undo, redo | Ctrl/Cmd + Z, Ctrl/Cmd + Shift + Z |
| Run | Ctrl/Cmd + Enter. Results then follow every edit |
| Look around | Drag the background. Pinch a trackpad, or hold Ctrl/Cmd and scroll, to zoom |

Arrow keys move the pointer while placing or wiring, and Enter clicks. Phones can
open and run circuits but not draw them.

## Netlist format

```
* comment
V1 in  0   10      ; name, + node, - node, volts
R1 in  out 1k      ; name, node, node, ohms
R2 out 0   3k
I1 0   out 1m      ; pushes 1 mA into "out"
.end
```

- Ground is `0` or `gnd`. Upper and lower case mean the same.
- Suffixes: `t g meg k m u n p f`. Both `m` and `M` mean milli.
- Current is positive when it enters a part at its first node, as in SPICE. A
  battery that powers a circuit therefore shows a negative current.
- Unlike SPICE, the first line is not a title.

## Accuracy

[validation/results.md](validation/results.md) compares every validation circuit
with exact formulas and ngspice, including misses. To rebuild it:

```sh
python3 validation/make_reference.py        # needs ngspice
python3 validation/validate.py --write
```

See [docs/how-it-works.md](docs/how-it-works.md) for an explanation of the solver.

## Licence

[MIT](LICENSE). The Barlow typeface used on the site has its own
[open licence](web/public/barlow-font-license.txt).
