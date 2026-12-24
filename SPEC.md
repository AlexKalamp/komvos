# Komvos: Circuit Simulator in the Browser

Design spec, approved by Alex on 2026-12-24.

**Working arrangement:** Claude writes the code, tests and documentation. Alex guides: sets direction, makes the decisions, tries each milestone and approves it before the next begins.

"Komvos" (κόμβος, "node") is a working title. Items marked **[call]** are choices Claude made, not things Alex asked for. Items marked **[verify]** must be checked against current docs before code depends on them.

## 1. Intent

A website where you draw a circuit, run it, and see voltages and waveforms. The solver is written from scratch in C++ and runs on the user's own device through WebAssembly.

It is a CV project for an Electrical & Computer Engineering student. It should prove three things: understanding of circuit theory and numerical methods, solid C++, and the discipline to measure accuracy against a trusted tool.

**What makes it different** from existing browser simulators:
1. **Show the maths:** see the equations a circuit produces and how the solver reached the answer.
2. **Published accuracy:** every example is compared with ngspice, and the errors are shown openly.

## 2. Goals, non-goals, anti-goals

**Goals**
- Draw, run and share small circuits with no install, account or server.
- Three analyses: DC operating point, transient (over time), and AC (frequency response).
- Our own solver, tested natively and in the browser.
- An English technical report with accuracy and speed results.

**Non-goals for v1**
- Digital logic, PCB layout, manufacturer SPICE models, noise or temperature sweeps.
- Circuits with thousands of parts.
- Accounts, cloud saving, or drawing circuits on a phone. Phones can open and run shared circuits.

**Anti-goals (failure even if it "works")**
- Using an existing simulator or linear-algebra library as the solver. They are allowed in tests only.
- Showing a result that did not converge as if it were valid.
- Choosing only flattering circuits for the accuracy table.

## 3. Parts supported

| Part | Model |
|---|---|
| Resistor, capacitor, inductor | Ideal, with optional starting conditions |
| Voltage and current sources | DC, sine, pulse, and AC magnitude/phase |
| Diode | Shockley equation: saturation current, emission coefficient |
| NPN transistor | Ebers-Moll: saturation current, forward and reverse gain |
| Ground | Required reference node |

Charge storage in the diode and transistor is left out of v1. This limits high-frequency accuracy, and the site and report must say so. **[call]** NPN comes first because it shares its exponential behaviour with the diode and allows a classic amplifier example. A MOSFET and an ideal op-amp are the first additions after v1.

## 4. What the user sees

```
KOMVOS     Examples v    DC | Transient | AC     [ Run ]   Share
+--------+--------------------------------+------------------+
| R      |                                | R1               |
| C      |     +---[ R1 ]---+--- out      | Resistance  1 k  |
| L      |     |            |             |                  |
| V  I   |    (V1)         === C1         | Voltage   3.2 V  |
| Diode  |     |            |             | Current   1.8 mA |
| NPN    |     +-----+------+             |                  |
| Ground |          GND                   |                  |
+--------+--------------------------------+------------------+
|  Waveforms                        |  Show the maths        |
|   V |   ____                      |  G x = b, step 3 of 5  |
|     |  /    \____                 |  [ equations table ]   |
|     +--------------- t            |  error: 2e-7           |
+-----------------------------------+------------------------+
```

**Drawing:** place, move, rotate, delete, wire, undo/redo, snap to grid, and keyboard shortcuts. Values accept engineering notation such as `4.7k`, `10u` and `1meg`. As in SPICE, `m` and `M` both mean milli, so the interface shows the interpreted value beside the input.

**Running:** results appear after Run and then stay live, updating with every edit. An edit that breaks the circuit removes them. (Approved 2026-12-24.)

**Results:** node voltages and part currents on the drawing for DC, a waveform plot with cursors for transient, and magnitude and phase plots for AC. Results can be downloaded as CSV.

**Show the maths:** for circuits with up to about 10 unknowns, show the matrix with each row and column labelled in plain terms ("current balance at node 2"), which part added each entry, the solution, and each nonlinear iteration with its remaining error. Larger circuits show a summary.

**Saving and sharing:** keep the current circuit in browser storage, export/import a file, and put small circuits in the link itself.

**Clear errors**, naming and highlighting the parts involved: no ground, floating node, loop of voltage sources, invalid value, or no convergence.

**Examples (at least 10):** voltage divider, RC charging, RLC resonance, low-pass and high-pass filters, half-wave and bridge rectifiers, diode clipper, transistor switch, and common-emitter amplifier.

## 5. How the solver works

1. **Build the equations** using Modified Nodal Analysis (MNA). The unknowns are node voltages, plus currents through voltage sources and inductors. Each part adds its own "stamp" to the matrix.
2. **Solve the linear system** with our own LU factorisation and partial pivoting. Start with a dense matrix. A sparse solver is a later milestone, and the dense version stays as its reference.
3. **Handle diodes and transistors** with Newton-Raphson. Limit voltage jumps across junctions to prevent overflow. If it fails, try gmin stepping, then source stepping.
4. **Transient:** replace capacitors and inductors with equivalents at each time step. Use backward Euler for the first step and after sudden source changes, and the trapezoidal method elsewhere. Adjust the step size from estimated error, and land exactly on pulse edges.
5. **AC:** find the DC operating point, linearise around it, then solve a complex system at each frequency.

Convergence requires both small changes between iterations and small equation error. Tolerances are named settings with documented defaults. Every result carries a status: solved, warning or failed, with diagnostic information.

## 6. Architecture

```
  TypeScript screen  --netlist-->  Web Worker  -->  C++ solver (WebAssembly)
        ^                                                  |
        +---------------- results + diagnostics -----------+

  The same C++ code also builds as a native command-line program
  for testing, debugging and benchmarking.
```

- **The solver knows nothing about the screen.** It takes a netlist and returns numbers.
- **A small, SPICE-like netlist** connects the two. The same text can be sent to ngspice with minor changes, which keeps comparisons fair.
- **The solver runs in a Web Worker**, so the page stays responsive. Cancel stops the worker and starts a new one.
- Pass results as numeric arrays, not long JSON text. Set limits on time steps and memory.

```
komvos/
  solver/        C++20 library: parser, parts, linear, analysis
    cli/         native command-line program
    wasm/        thin browser bindings
    tests/
  web/           Vite + TypeScript: editor (SVG), plots, worker
  validation/    circuits, ngspice runs, comparison scripts, results
  report/
  .github/workflows/
```

**Tools [call]:** C++20, CMake, Emscripten **[verify current setup]**, Catch2, Vite, TypeScript and Python for validation scripts. Host as a static site on GitHub Pages. Avoid features needing special hosting headers, such as WebAssembly threads.

## 7. Validation and report

**Accuracy**
- Compare simple circuits with exact formulas: divider, RC, RL and RLC.
- Compare every example, plus a fixed list of awkward cases, with ngspice. Decide the list before looking at results, and publish failures too.
- Match parameters, temperature, tolerances and starting conditions. Record the ngspice version.
- For transient results, compare both on a common time grid, using a tight-tolerance ngspice run as reference.
- Initial targets: DC and AC within 0.1%, transient within 1% of the signal's peak-to-peak range, with an absolute floor for values near zero. Explain any miss. Do not loosen a target quietly.

**Numerical experiments**
- Error against step size for backward Euler and trapezoidal. The slopes should show first-order and second-order behaviour.
- Newton iterations with and without junction limiting.
- Dense against sparse solve time as circuits grow, using RC ladders and grids.
- Native C++ against WebAssembly on the same machine. Report the machine, browser, repetitions and spread.

**Report sections:** abstract, introduction, related tools, circuit equations, solver, software design, validation, performance, limitations, conclusion, references. All figures and tables are generated by scripts.

## 8. Quality bar

- Test each part's stamp, LU, the parser, each analysis and every error type.
- Run native tests with address and undefined-behaviour sanitizers.
- Run the same circuits natively and in WebAssembly. Results must agree within a stated tolerance.
- Check Kirchhoff's current law on every solved test circuit.
- Continuous integration runs all tests. ngspice comparisons use saved reference results, with a script to regenerate them.
- README has a live link, short demo, accuracy table, build steps and an honest list of limits.

## 9. Milestones

1. **Linear DC, command line only:** netlist, MNA and LU for resistors and sources.
2. **First browser version:** compile the solver to WebAssembly and run a typed netlist on a plain page. This tests the riskiest tooling early.
3. **Drawing screen:** editor, DC results, error messages, saving and sharing. *First version worth sharing.*
4. **Transient:** capacitors, inductors, waveforms.
5. **Nonlinear:** diode, then NPN, with convergence help.
6. **AC analysis and Show the maths.**
7. **Sparse solver, benchmarks, full validation and report.**
8. **Installable and offline:** web app manifest and offline caching, with a clear way to load updates.

ngspice comparisons start at Milestone 1 and grow with each one. If time runs short, cut the sparse solver first.

**v1 is done when** all three analyses work on the live site and offline after the first visit, the accuracy table is published, and the report can be regenerated from the repository.

## 10. Approaches considered

The browser was chosen over a desktop app because anyone can try it from a link. A desktop version could later reuse the same solver and screen.

| Approach | Trade-off | Decision |
|---|---|---|
| A. All TypeScript | Simplest to finish, slower, shows less systems skill | Not chosen |
| **B. Compiled solver + TypeScript screen** | Harder tooling, but fast and shows low-level skill | **Chosen by Alex** |
| C. Reuse ngspice | Powerful quickly, but the hard part is not our own work | Not chosen |

**[call]** C++ rather than Rust, because Alex has some C/C++ experience.
