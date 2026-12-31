# How Komvos works

One section per milestone, in plain language.

## Milestone 1: linear DC

The program reads a circuit as text and prints the voltage at every node and the
current through every source. It works in four steps.

### 1. Read the netlist (`parser.cpp`, `value.cpp`)

Each line names a part, its two nodes and its value. The reader reports every
mistake with its line number instead of stopping at the first.

It is stricter than SPICE on purpose. SPICE ignores text it does not understand:
`10A` is read by ngspice as 10 *atto*, and a part on the first line vanishes
because that line is a title. Komvos rejects the first and reads the second.

### 2. Check the circuit (`topology.cpp`)

Some drawings have no single answer. We find them before doing any maths, because
"nodes x, y have no path to ground" helps more than "singular matrix".

- **No ground.** Voltage is a difference, so one node must be called zero.
- **Floating nodes.** Group the nodes joined by resistors and voltage sources.
  Any group without ground could sit at any voltage. Current sources do not join
  nodes, since they fix a current and say nothing about voltage.
- **Voltage-source loops.** Add the sources one at a time. If a source joins two
  nodes already linked by other sources, it closes a loop. Even two equal
  batteries in parallel are refused: they could share the current in any way.

With positive resistors, these are the only ways to have no unique answer.

### 3. Build the equations (`mna.cpp`)

This is **Modified Nodal Analysis (MNA)**. The unknowns are the node voltages.
For each node we write Kirchhoff's current law: the currents leaving it sum to
zero. Ohm's law turns each resistor current into voltages.

A voltage source does not fit, because no formula gives its current from its
voltage. So its current becomes an extra unknown, and we gain the equation we
need: V(+) - V(-) = source voltage. That is the "modified" part.

Each part adds a few numbers, its **stamp**, without knowing about the others.
For 10 V feeding 1k then 3k (nodes `in`, `out`):

```
                   V(in)    V(out)   I(V1)
balance at in    [  0.001   -0.001     1  ]   [V(in) ]   [ 0 ]
balance at out   [ -0.001    0.001333  0  ] x [V(out)] = [ 0 ]
source V1        [  1        0         0  ]   [I(V1) ]   [ 10]
```

The answer is 10 V, 7.5 V and -2.5 mA. The current is negative because we follow
SPICE: positive means entering the source's + end, and this source is delivering.

### 4. Solve them (`lu.cpp`)

**LU factorisation** is Gaussian elimination that keeps its working. It splits the
matrix into a lower and an upper triangle, and triangles are easy to solve one
unknown at a time. Keeping the factors pays off later, when the same matrix is
used with many right-hand sides.

**Partial pivoting** swaps rows so that we always divide by the largest number
available in the column. MNA needs it: a voltage source puts a zero on the
diagonal (see the last row above). It also stops rounding errors from growing.

### Can the answer be trusted?

Before calling a result "solved", we make three checks:

1. **Kirchhoff's current law**, added up part by part without using the matrix, so
   it would also catch a wrong stamp.
2. **Equation mismatch**: put the answer back into the equations.
3. **Sensitivity.** The equations can balance almost perfectly while the answer is
   wrong. Example: 1 milliohm next to 1 teraohm. Adding their conductances,
   1000 + 0.000000000001, loses most of the small one. We estimate how far
   rounding could have moved the answer, using the method LAPACK uses.

An estimated error above 1e-6 gives a **warning**. Above 0.1% the result is
**failed** and no numbers are shown.

Validation circuit 10 shows this at work. V1 delivers 20 nA, but the solver finds
that as the difference between terms of 10 A. Double precision keeps about 16
digits, the subtraction uses up 9, and an error of 8 parts in 10^8 is left. The
program warns about it, and ngspice loses digits in the same place.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Dense matrix | Simple, easy to check | Work can grow as n^3, memory as n^2, so there is a limit of 2000 unknowns. A sparse solver comes in Milestone 7 |
| MNA rather than plain nodal analysis | Handles any voltage source, and gives its current | More unknowns, and zeros on the diagonal |
| Checks before solving | Errors name the parts involved | More code, and new part types must be added to the checks |
| Stricter than SPICE | Mistakes are not hidden | Some valid SPICE files need small edits |
| Error estimate on every solve | Bad answers are caught | A few extra solves; it is an estimate, not a guarantee |

## Milestone 2: the solver in the browser

The same C++ now also runs on a web page. You type a netlist, press Run, and the
answer is worked out on your own device. No server is involved.

### From C++ to the browser

**Emscripten** compiles C++ to **WebAssembly**, a compact code format that every
modern browser can run at close to native speed. The result is one 98 KB file (41 KB
compressed) and a small JavaScript file that loads it.

The solver did not change for this. A thin layer, `solver/wasm/bindings.cpp`, turns
its result into a JavaScript object. Voltages and currents travel as arrays of
numbers rather than text, which will matter once waveforms have thousands of points.
TypeScript definitions are generated from the C++, so the page cannot quietly fall
out of step with the solver.

### Why a Web Worker?

A web page does its drawing and its JavaScript on a single thread. A long
calculation there would freeze the page. A **Web Worker** is a second thread: the
page sends it the netlist and carries on until the answer comes back.

C++ code in the middle of a calculation cannot hear a "stop" message. So Cancel
ends the whole worker and starts a fresh one. We do the same if the solver crashes.

### Is it the same solver?

A test runs every circuit through both builds and compares them. The allowed
difference is 1 part in 10^12. When this was written, all 149 values in the
validation circuits matched to the last bit.

One setting makes that possible. Some processors can compute a x b + c in one step
with a single rounding, and compilers use it when they can. Standard WebAssembly
rounds twice. We turn the shortcut off (`-ffp-contract=off`) so both builds do the
same arithmetic.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| WebAssembly rather than TypeScript | One tested solver everywhere, and fast | An extra compiler, and harder debugging |
| Web Worker | The page never freezes, and runs can be cancelled | Messages are asynchronous, so late answers must be ignored |
| Cancel by restarting | Simple, and always works | The solver has to load again |
| No fused multiply-add | Same digits natively and in the browser | Slightly slower native code |
| WebAssembly memory capped at 512 MB | A huge circuit cannot use up the device | Very large circuits are refused |

## Milestone 3: the drawing screen

You draw a circuit, press Run, and see voltages and currents on the drawing.
Results then follow every edit.

### From a drawing to equations (`web/src/circuit/netlist.ts`)

The solver knows nothing about pictures. It needs to know which pins share a node.

A drawing is a list of parts and straight wires on a grid. Two things connect when a
wire end or a pin sits on the same point. We join connected points into groups, and
each group is one **node**. The group holding a ground symbol becomes node 0. Then
each part becomes one netlist line, exactly the text the solver already reads.

Wires that merely cross do not connect. To keep that rule simple, every wire is cut
wherever something touches it, so "connected" always means "shares an end point".

### Moving a part without breaking the circuit (`route.ts`)

Drag a resistor and its wires must follow. The danger is a wire that brushes past
another pin on its new path and quietly changes the circuit. So the path is found
with **Dijkstra's algorithm**, which finds the cheapest route across the grid.
Corners cost extra, and points belonging to another node are forbidden.

A test makes every small move of every part in every example, and checks that the
netlist stays the same. It found several real bugs while this was being written.

### Colour means voltage

Each wire takes the colour of its node, and a resistor fades between the colours of
its two ends, so you can see where voltage is dropped. Every value is also written
out, so nothing depends on telling colours apart. Arrows show which way current
really flows. The solver still uses the SPICE sign underneath.

### Never showing an old answer

Each answer is stored with the exact netlist it belongs to, and shown only while the
drawing still produces that netlist. An edit that changes the circuit removes the
numbers until the new answer arrives, normally a few milliseconds later. Moving a
part does not change the netlist, so its numbers stay.

### Saving and sharing without a server

The circuit is stored in the browser as you edit. A share link holds the whole
circuit, compressed, after the `#`. Browsers do not send that part to the server.

Links and files can come from anyone, so they are checked before use: known parts
only, sensible positions, valid names and values, and a size limit while unpacking.

### Are the examples right?

Every example drawing is a copy of a circuit in `validation/`. A test solves both and
compares the current in every part, so the drawings rest on the same ngspice
comparison.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| SVG | Sharp at any zoom, and each part is an element that can be clicked and read aloud | Slow with thousands of parts. The limit is 1000 |
| No screen framework | Small download, nothing hidden | We write the redrawing ourselves |
| Redraw everything on each change | Simple, and never out of step | Wasted work, not noticeable at this size |
| Circuit inside the link | No server, no accounts | Very large circuits need a file instead |
| Automatic node names (`n1`, `n2`) | Nothing to fill in | Less meaningful than names you choose |

## Milestone 4: circuits that change over time

You can now draw capacitors and inductors, use sine and pulse sources, and plot every
voltage and current against time.

### Turning time into many small DC problems (`transient.cpp`)

A capacitor's current depends on how fast its voltage changes: `i = C dv/dt`. An
inductor is the mirror image: `v = L di/dt`. A computer cannot follow time
continuously, so it moves in small steps of length `h` and approximates the slope.

**Backward Euler** says: slope = (new value − old value) / h. For a capacitor:

```
i = (C / h) · (v − v_old)
```

That is just a resistor of value `h / C`, plus a known number. So at each step every
capacitor and inductor becomes a resistor-like part, and the step is an ordinary DC
problem for the same equations and the same LU solver as before.

**The trapezoidal method** uses the average of the old and new slopes. It is far more
accurate: halving the step makes the error 4 times smaller instead of 2. A test
checks both of these numbers.

Why keep backward Euler at all? After a sudden change the trapezoidal method can
swing above and below the true answer, one step after another. Backward Euler damps
that out. So it takes the first step, and the first step after every corner of a
pulse, and the trapezoidal method does the rest.

### Choosing the step

A short step is accurate but slow. After each step the solver estimates the error it
just made from how much the curve bends. If the error is too big, it throws the step
away and tries a shorter one. If it is small, the next step is longer. Steps
therefore crowd together where something happens.

Pulses need care, because a long step could jump over a short one. The solver knows
when every corner comes and lands exactly on it.

### Solving for the change, not the value

This was the hardest problem of the milestone. Very short steps make `C / h` enormous,
such as 100 million, while `v` and `v_old` agree in almost every digit. Subtracting
them leaves mostly rounding, which is then multiplied by 100 million.

The solver avoids the subtraction. It asks "how much does each voltage *change*
during this step?" and solves for that directly. The estimated rounding error became
up to a million times smaller.

### Where the plot starts, and how long it runs

By default capacitors start empty and inductors without current, or at the starting
value you give them, so you see the circuit being switched on. You can also start from
the DC answer, where it has already settled.

If you leave the time empty, the solver suggests one. It finds the circuit's slowest
natural behaviour (its largest time constant, or its ringing) by multiplying by the
same matrix again and again until only the slowest part is left. It then shows about
5 time constants, and at least 3 periods of any source.

### Can the answer be trusted?

- **Exact formulas:** 9 circuits, at every time and for every voltage and current.
  Limit 0.1% of the waveform's range; worst 0.05%.
- **ngspice:** all 11 circuits. Limit 1%; worst 0.12%.
- **Random circuits:** 200 generated by a script and compared with ngspice. None over 1%;
  worst 0.37%, typically 0.02%.
- **At every step** the solver still checks the equations and Kirchhoff's current law.
  If a run cannot be finished, you get a reason and no curves.

ngspice was wrong once. In the circuit with two very different speeds, the two programs
differed by 2.8%. The exact solution showed that Komvos was within 0.01%, and that
ngspice's first step had been too long. We kept the limit and made ngspice take ten
times more steps, for every circuit.

Trying random circuits also paid off. It showed that an early version refused about 1
in 5 perfectly good circuits, because it compared rounding with voltages that happened
to be zero. The hand-picked circuits had not shown it. In the last test of 500 more
extreme circuits, 1 was still refused without a good reason.

### The plot (`web/src/ui/plot.ts`)

Voltages and currents have separate charts, because they share no scale. With more
points than pixels, each pixel column keeps its highest and lowest value, so a narrow
spike is never lost. The drawing shows the moment under the cursor, and its colour
scale covers the whole run, so a colour always means the same voltage.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Trapezoidal, with backward Euler after corners | Accurate, without false ringing | Two methods to test |
| Steps chosen by estimated error | Fast where nothing happens | The estimate can be wrong. That is why we compare with formulas |
| Solving for the change | Clean currents even at tiny steps | The equations are less direct to read |
| Keeping every step in memory | Any moment can be read or exported | At most 200,000 steps. High-frequency ringing over a long time is refused |
| Dense matrix, as before | Simple | 50 unknowns take 0.1 s in the browser, 200 take 1.4 s |

## Milestone 5: diodes and transistors

Everything so far was *linear*: double the voltage and the current doubles. A diode is
different. Its current grows ten times for every extra 60 mV, so there is no fixed
resistance to put in the matrix.

### Newton-Raphson: replace the curve by its tangent (`newton.cpp`, `devices.cpp`)

1. Guess the voltage across every junction.
2. Replace each curve by the straight line that touches it there. A straight line is
   just a resistor and a current source, so the circuit is linear again.
3. Solve it with the same matrix code as before. This gives better voltages.
4. Repeat until the voltages stop moving **and** the lines agree with the real curves.

The transistor (Ebers-Moll model) works the same way. It is two junctions sharing a base,
and most of the current through one comes out at the other. That is where gain comes from.

### Limiting: why the plain method is not enough

A tangent can miss badly. Starting from 0 V, the line is almost flat, and following it
can suggest 5 V across a diode. The real current there would be about 10^70 A.
So the solver *limits* each step across a junction: when it wants a large jump, it takes
a logarithmic one instead.

On the 13 validation circuits with diodes or transistors at DC, all solve in 4 to 28
iterations with limiting. Without it, 5 of the 13 fail.

If that still does not work, the solver tries easier versions of the circuit, each
starting from the answer of the one before:

- **gmin stepping:** add a small leak from every node to ground, then remove it in stages.
- **source stepping:** raise all sources from zero.
- **settling:** let the circuit move there in imaginary time steps. This is an extra to
  the two in the specification. It is what finds the new state when a circuit such as a
  multivibrator suddenly flips.

If all fail, you get no numbers, only the name of the part that is in the way.

### Over time

Newton runs at every time step, starting from the previous answer, so it usually needs
only a few iterations. Two things were new:

- **The steps follow curves too.** A diode turning on makes a corner that no source
  announces. The solver shortens its steps when a signal bends sharply.
- **Some things happen in no time at all.** A capacitor connected straight across a diode
  charges instantly in an ideal circuit, and cutting the current of a coil makes a huge
  voltage. The solver steps over the instant, continues, and warns you, because in a real
  circuit something would limit it, or break.

### What the model leaves out

- The temperature is always 27 °C, the SPICE default.
- **At this point junctions stored no charge,** so they switched instantly. This was added later: see
  [the last section](#after-version-1-charge).
- No breakdown: a real diode conducts backwards at some voltage and this one never does.
  Above 1 kV or 10 kA the site says that a real part would not survive.
- Every junction has a tiny leak of 10^-12 S, as in SPICE. It keeps a blocked diode from
  cutting the circuit in two.

### Can the answer be trusted?

- **Exact answers:** 7 diode circuits at DC, worked out separately to 40 digits in Python.
  Voltages agree to 0.05 nV or better.
- **ngspice at DC:** all 13 circuits agree within 1 part in a million, and usually 3 in 10
  million. Komvos agrees with the exact answers far more closely than that, so the
  difference is probably ngspice's slightly older value of the Boltzmann constant.
- **ngspice over time:** 8 circuits, worst 0.13%. The limit is 1%.
- **Random circuits:** 200 with diodes and transistors. None over 1%; worst 0.38%. 25 were
  not compared: nothing limited a junction's current, and Komvos had warned about it.
- **Not every circuit can be solved.** In 3000 deliberately harsh random DC circuits, 224 were
  refused, mostly with 40 V straight across a junction. None of these gave a wrong
  answer; they gave an error.

One bug is worth remembering. A bridge rectifier with its load left ungrounded was refused
because of a large estimated error, although the answer was fine. What remained after
Newton was a current missing at both ends of the same diode. The estimate treated the ends
as two separate errors that could add up. In truth they cancel, because what enters a diode
leaves it. The estimate now keeps the signs.

That circuit also needed one softer rule. Its voltages never settle to 1 part in a million,
because rounding keeps moving them. If the movement stops shrinking, Newton now accepts up
to 1 part in 10,000. The remaining movement is part of the reported error, so this circuit
is solved with a "numerically sensitive" warning. In our tests no other circuit needed it.

### Native and browser are no longer identical digit by digit

The two use different `exp` functions, which may differ in the last digit, and a diode
enlarges that until the step times shift slightly. For these circuits the test compares
the waves at the same moments instead. The largest difference is 3 millionths of the peak.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Ebers-Moll, no charge storage | Few parameters, and each can be explained | Wrong at high frequency |
| Both tests before accepting: voltages settled, and tangents on the curves | No false "solved" | A few more iterations |
| Three fallbacks | Solves circuits the plain method cannot | Slower when needed, and more code |
| Following every bend | Clean corners | More steps: 1,650 for the bridge rectifier |
| Warning about impossible currents, not refusing | You see what the ideal circuit does | The numbers are not realistic, so read the warning |

## Milestone 6: AC analysis and "Show the maths"

AC analysis answers "what does this circuit do to a sine of each frequency?". Show the
maths opens the box: it lists the equations behind whatever answer is on the screen.

### One complex system per frequency (`ac.cpp`)

Feed a sine into a circuit made of straight-line parts, wait, and every voltage becomes a
sine of the same frequency. Only its size and its timing (phase) differ. A complex number
holds both, so each signal is one complex number per frequency. The parts become simple:

| Part | Current for a voltage V | In words |
|---|---|---|
| Resistor | V / R | in step |
| Capacitor | jωC · V | grows with frequency, a quarter turn ahead |
| Inductor | V / (jωL) | shrinks with frequency, a quarter turn behind |

ω is 2π times the frequency, and multiplying by j is a quarter turn. The equations are
the ones from Milestone 1 with complex numbers in them. The matrix and the LU code are now
templates, so the same lines of code solve real and complex systems.

**Diodes and transistors** are curves, not straight lines. The solver first finds the DC
answer, then replaces each curve by its tangent there. This is the last tangent Newton
drew. A diode carrying 1 mA becomes a 26 Ω resistor. So AC is right for *small* signals
only. Nothing clips: the example amplifier turns 1 V into 230 V on a 12 V supply. Read that
as "gain 230", as the page also says.

### Which frequencies to solve

20 per decade, evenly spaced on a logarithmic axis, would step over a sharp resonance. So
the solver looks at each solved frequency and its neighbours. Where a straight line between
the neighbours misses it by more than 0.2%, it adds frequencies on both sides, until the
drawn curve is right. A low-pass filter needs no extra ones (241). The twin-T notch, which
cancels exactly at one frequency, gets 757.

### Keeping accuracy at the extremes

- **Large capacitors at high frequency.** Their two ends differ by almost nothing, and
  subtracting nearly equal numbers loses digits. If the error estimate is too large, the
  solver tries again with the capacitor's current as an unknown of its own.
- **Huge currents next to small ones.** Elimination mixes the equations, and small ones
  pick up rounding from large ones. The solver works out what each equation still misses,
  solves for that, and adds it. This is called iterative refinement, and it costs little
  because the LU factors are reused.

### Show the maths (`explain.cpp`, `web/src/ui/maths.ts`)

- **Each row is an equation, each column an unknown.** The rows have names: "Current
  balance at n2", "Voltage across V1".
- **Each number knows where it came from.** The code that fills the matrix for solving also
  lists what every part adds, so the table cannot drift away from what was solved. Click
  1.333 mS and it says 1 mS from R1 and 333 µS from R2.
- **It follows the cursor.** In a transient it shows the time step that ends there. A
  capacitor appears as the resistor-like 2C/h and a known current: what it remembers. In AC
  it shows the complex system at that frequency.
- **Newton's rounds** are listed with every voltage, the largest change, and the remaining
  current error, so you can watch the solver settle.
- Up to 12 unknowns get a table. Larger circuits get a summary.

For a transient, the solver does not store every matrix. It runs again and stops at the
chosen step. This uses a second worker, so looking at the maths never interrupts the main run.

### Can the answer be trusted?

- **Exact formulas:** 12 of the 16 circuits have one, and all agree. The usual difference
  is below 1 part in 10^10. The circuit with extreme values passes on tiny currents (below
  a femtoampere of error) that differ by up to 4 parts in 10^8.
- **ngspice:** all 16 agree within 5 parts in 10 million. The limit is 0.1%.
- **Random circuits:** 400 against ngspice. None over 0.1%; worst 1.2 parts in a million.
  26 were not compared, because their coils in parallel have no single DC answer.
- **900 deliberately harsh circuits:** none inaccurate. 49 were refused, all for real wiring
  loops.
- **The equations on the page:** a test multiplies every example's table by its answers and
  checks that it gives the known side.
- **Not covered then:** junctions stored no charge, so a transistor never lost gain at high
  frequency. It does [now](#after-version-1-charge).

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| One LU solve per frequency | Simple, and each frequency is checked on its own | More work than reusing a pattern; Milestone 7 looks at that |
| Adding frequencies where curves bend | Sharp peaks are never missed between two solved neighbours that show them | A peak much narrower than the first spacing that leaves no trace in its neighbours can still be missed |
| Running again to explain a transient | No matrices to store | A long run takes as long again |
| Decibels, not plain sizes | 1 µV and 1 V fit on one plot | You must know that 20 dB is ten times |

## Milestone 7: large circuits, measurements and the report

### Why a sparse matrix? (`sparse.cpp`)

In a large circuit each node touches only a few parts, so nearly every number in the matrix
is zero. The dense solver stores the zeros anyway. The new **sparse** solver keeps only the
other numbers.

The difficulty is **fill-in**: eliminating one unknown can turn zeros into numbers. How many
depends on the order. Think of a star, one centre joined to 100 points. Remove the centre
first and every point becomes linked to every other. Remove the points first and nothing
new appears.

- **Markowitz's rule** chooses the next unknown: prefer the row and column with the fewest
  numbers, because they can cause the least fill-in.
- **But the number we divide by must not be tiny**, or rounding errors grow. It must be at
  least a tenth of the largest in its row.
- **The order is kept.** Finding it is slow, but through a transient only the values change,
  not the pattern. Later steps reuse the order and only redo the arithmetic. If a value has
  become too small to divide by, a new order is found.

This rule is looser than the dense solver's, and it showed: some very short time steps failed
our equation check. We did not loosen the check. The solver now works out what the equations
still miss, solves for that and adds it, which is **iterative refinement** as in AC.

Up to 40 unknowns the dense solver is still used. There the difference is microseconds.

### What we measured

- **Dense against sparse.** For one time step of a grid with 902 unknowns: about 6 ms dense,
  0.17 ms sparse. The very first solve must also find the order, so for a single solve of a
  grid with 291 unknowns, dense still wins. Whole transients with 40 to 50 unknowns became
  twice as fast.
- **Step size.** Halve the step and backward Euler's error halves, while the trapezoidal
  error drops to a quarter. The measured orders are 0.97 to 1.00 and 1.96 to 2.02.
- **Junction limiting.** Of 3000 harsh random circuits, Newton solves 2760 with limiting and
  1269 without. With every aid on it solves 2776. The other 224 get an error, no numbers.
- **Native against browser.** WebAssembly in Chrome takes 0.93 to 1.12 times as long.
  Differences of a few percent are noise: two native runs differ by up to 3%.

The timings come from one computer. Each is the middle one of nine, and the report gives the
spread. The measuring script throws a set away if its native runs disagree by more than 5%.

### Can the sparse solver be trusted?

- Five large circuits were added, and their ngspice results saved, before it solved them.
- Every validation circuit also runs with the sparse solver forced on. All results pass.
- On 3000 harsh circuits the two solvers gave the same status on all but 31, which are cases
  on the edge of solvable. Neither is always the better one.

### The report (`report/`)

`report/build.py` fills a text template with numbers, draws the figures and prints a PDF.
Measured results are not typed by hand, apart from one from an earlier stage. The script stops if a validation circuit starts to
fail, or if certain claims in the text stop being true.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Our own sparse solver | Large circuits in reasonable time, and it can be explained | More code than the dense one, and probably slower than a specialised library |
| Keeping the dense solver | A simple reference that checks the sparse one | Two solvers to maintain |
| Reusing the order | 13 to 30 times faster than finding it again on circuits over 100 unknowns | Must notice when the order no longer suits the values |
| Limit raised to 20,000 unknowns | A DC grid of 10,000 takes half a second | Long transients of such circuits still need more memory than we allow, and are refused with a reason |
| Report from scripts | Numbers cannot go stale | A changed result can mean rewriting a sentence |

## Milestone 8: offline, and installable

The solver never needed a server, so the only thing missing without a connection was the
site's own files. Now they are kept on the device.

### The service worker (`web/offline/service-worker.js`)

A **service worker** is a small script that the browser keeps for a site and places between
the page and the network. On the first visit ours saves every file of the site, about 540 kB.
From then on it answers each request from that copy, with or without a connection.

We wrote it ourselves, in about 50 lines, instead of adding a library. The build makes the list
of files (`build.mjs`).

### Changing to a new version

This is the hard part. A site that answers from its own copy could stay old for ever, or
end up with half of each version.

- **All or nothing.** The list holds a checksum (SHA-256) of every file, and the browser checks
  each one while saving. While a new version is being published, a server can hand out a
  mixture. Then nothing is saved, the old version stays, and the browser tries again later.
- **You decide when.** A new version is saved in the background and waits. The page says "A new
  version is ready", and changes only when you click **Load it**, or when you have closed
  every tab.
- **Your circuit stays.** Tabs share one saved circuit, so each tab first puts its own aside, and
  takes it back after loading. Undo history is lost.
- **Other tabs keep working.** The version before is kept as well, because a tab that still runs
  it may need its files, for example to restart the solver after Cancel.

### Installing

A **manifest** gives the name, icons and colours. With it, browsers can put Komvos on the home
screen or in the dock, in a window of its own. It is the same site and the same saved files.

### Can it be trusted?

The tests run a real server and then switch it off. They check that:

- after one visit, DC, transient, AC, the maths and shared links all work with the server gone
- two tabs move to a new version one after the other, each with its own circuit
- a half-published version is never used
- Chrome finds nothing that prevents installing

Not tested: Safari, Firefox and real phones. Safari may delete a site's saved files if you do
not use it for some time. Then it needs a connection once more.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Answer from the saved copy first | Opens at once, connection or not | A new version needs a click, not just a reload |
| Asking before changing | The page never changes under your hands | Some people will run an old version for a while |
| Checking every file | Versions cannot mix | One wrong file stops the whole update |
| Saving everything at the first visit | Every feature works offline | About 540 kB, used or not |
| Our own service worker | Short, and it can be explained | We must test the difficult cases ourselves |

## After version 1: the ideal op-amp

An op-amp compares two inputs and multiplies the difference by an enormous gain. Alone it is
almost useless. With a few resistors around it, it becomes an amplifier, a filter, a
rectifier without the usual 0.6 V loss, or an oscillator.

### The model

`output = middle + half * tanh(gain * difference / half)`

- For tiny differences this is a straight line with a slope of a million.
- For larger ones it flattens at the highest or lowest output, ±15 V unless you change it.
- The inputs carry no current. The output gives whatever current is asked for, which comes from ground.

Because the gain is a million and not infinite, an amplifier that should give −5 V gives
−4.99999 V. That is correct, not an error.

### Why it needed new ideas in the solver

- **Solutions that balance on a point.** A Schmitt trigger sends its output back to its + input.
  Its equations have three solutions: high, low, and exactly in between. The one in between is
  like a pencil standing on its tip. It satisfies every equation, but nothing real stays there.
  The solver checks how a small push would grow around the loop. If it would grow, it pushes the
  op-amp to one side and solves again. That is also how oscillators start.
- **A very steep curve.** A few tens of microvolts at the input take it from the middle to its limit, so
  Newton's method can jump back and forth between them. Its steps are limited, as they are
  for diodes. If that fails, the output is given a small imaginary delay and the circuit settles.
- **Lost digits.** A gain of a million magnifies rounding. Each solution is improved once more
  by working out what the equations still miss and correcting for it.

One new test circuit, the precision rectifier, also exposed a gap in the older code. The first
time step after a corner in a source was not checked for how sharply the waveform bends. Now it is,
for every circuit.

### Can it be trusted?

- **22 new circuits**, chosen before the solver could run them: 11 DC, 6 transient, 5 AC. All agree
  with ngspice, and 19 also with an exact formula.
- **Two of them jump in no time**, the Schmitt trigger and the oscillator. A tiny difference in
  when they jump looks like a 30 V error. For those two a value also counts if our waveform has it
  within 0.01% of the run of that instant. The rule was set before the results.
- **400 random DC circuits:** no wrong answers among the 389 checked. 4 were refused: Komvos said
  that it found no solution. 7 got a warning about an absurd current and were not checked.
  In 120, ngspice found a different solution, and ours also satisfies the equations.
- **200 random circuits over time:** all 154 that ngspice finished agree within 1%.

### What it does not do

- No delay. A real op-amp needs time to swing its output, so fast signals look too good here.
- No limit on the output current. A real one gives some tens of milliamperes.
- No supply pins. You type the limits instead.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Three pins, limits as numbers | Simple drawings, as in a textbook | Cannot show what the supplies deliver |
| A smooth curve instead of corners | Newton's method can follow it | The output bends slightly before its limit |
| Gain of a million, not infinite | One rule for amplifiers and comparators | Answers end in 4.99999 instead of 5 |
| Refusing balanced states | Triggers and oscillators behave as in the lab | One more check for every circuit with op-amps |

## After version 1: the MOSFET

A MOSFET is a valve for current. The voltage on its gate opens it, and the gate itself takes no
current. Processors and phone chargers are full of them. Komvos has both kinds: an NMOS
opens when its gate is above its source, and a PMOS when its gate is below.

### The model

For an NMOS, let `x` be how far the gate is above the source, less the threshold, and `y` the same
measured from the drain. Either one counts as zero if it is negative. Then

`current = KP / 2 * (x² - y²) * (1 + LAMBDA * |drain-to-source voltage|)`

This one line covers every case in a textbook:

| Case | Name | What it does |
|---|---|---|
| `x` and `y` both zero | off | No current, apart from a leak of a picoampere per volt |
| both above zero | linear region | Acts like a resistor set by the gate: a switch |
| only `x` above zero | saturation region | The drain hardly matters: an amplifier |
| `y` larger than `x` | backwards | Current flows the other way, by the same rule |

Beware of a word: a *saturated* NPN is fully on, but a MOSFET in *saturation* is amplifying.
The panel therefore always adds what it means. A PMOS is the same with every voltage and
current reversed.

### What was new for the solver

- **A flat part.** Below the threshold the tangent is flat, so it says nothing about how strongly the
  MOSFET will conduct. Newton's method may enter the open part by half a volt at most, and then follows the parabola.
- **Latches.** Two inverters that drive each other can balance with both outputs half way: again a pencil on its
  tip. The solver imagines a little charge at every node, gives it a push and sees whether the push grows. If it does,
  it follows it until the circuit rests. You then see one of the lasting states and a
  **warning** that there are others. This check also covers NPN latches, which used to be
  shown balanced.
- **150,000 steps for nothing.** One random circuit spent its first 50 µs with every current at zero, and the check for
  sharp bends mistook rounding noise for a waveform. Bends under 1 nV or 1 pA are now ignored. That circuit
  takes about 200 steps, and rectifiers also need up to a quarter fewer.
- **A false alarm removed.** A coil switched by a MOSFET could give a warning that its current was cut off at
  once, although a diode carried it on. The check now compares the coil's voltage with the sources.

### Can it be trusted?

- **26 new circuits**, chosen before the solver could run them: 14 DC, 7 transient, 5 AC. All agree with
  ngspice, and 15 also with an exact formula. The worst is a ring oscillator, 0.29% of
  its range away. The limit is 1%.
- **400 random circuits at DC and 200 over time:** all agree with ngspice, and none was refused.
- ngspice puts a diode inside each MOSFET. We switch it off there, so that both programs solve the same circuit.

### What it does not do

- **No diode between source and drain.** A real MOSFET always has one, and it matters with coils, motors and bridges.
  Draw one beside it if you need it.
- **The gate's charge** was missing at first and was added [next](#after-version-1-charge).
- **No current below the threshold**, and no separate body pin. Modern chips need a far more detailed model.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Square law | Matches textbook formulas, three numbers to set | Wrong for very small modern transistors |
| Three pins | Simple drawings | No body effect |
| No hidden diode | What you see is what is solved | You must remember to draw it |
| Show one state of a latch | Never an answer that no real circuit has | You must choose the state with an input or starting values |

## After version 1: charge

Until now a diode or transistor switched in no time. Real ones hold charge that has to be brought in
and taken out, and that is what limits how fast a circuit can be. Now they do here too.

### The model

It is the standard one, the same as in SPICE. A junction holds charge for two reasons:

- **Stored carriers.** A conducting diode is full of charge: `storage time * current`. Until it is gone the
  diode keeps conducting, even backwards. This is why a diode is slow to turn off.
- **The junction itself** acts as a small capacitor, `C = CJO / (1 - v/VJ)^M`. A larger reverse voltage pulls
  its plates apart, so it shrinks. Radios are tuned with this. Near `VJ` the formula would give infinity, so from half of `VJ`
  on it continues as a straight line, as in SPICE.

An NPN is two such junctions. A MOSFET gets two plain capacitors at its gate, one to the source and one to the drain.

### Three things to see on the site

- **Transistor that is slow to turn off.** Its input drops at 1.1 µs, but the collector takes 136 ns
  to get half way up. The base is full of charge that can only leave through its resistor. With 47 pF
  across that resistor it takes 4 ns.
- **The Miller plateau.** A power MOSFET's gate voltage stops rising while the drain falls, because all the gate
  current goes into the gate-drain capacitance. Chargers and motor drives lose much of their heat there.
- **The cascode.** An amplifier that stops at about 400 kHz reaches about 5 MHz when a second transistor holds
  the first one's collector still. The gain stays the same.

### What was new for the solver

- **A different time step for charge.** Capacitors use the trapezoidal method, which preserves a ringing
  circuit but can also preserve a false swing for ever. A junction can settle a thousand times faster than the
  step, and one test circuit then needed over 200,000 steps. Charge therefore uses *BDF2*, or Gear's method: it
  puts a parabola through the last two charges and the new one. False swings die out.
- **Smaller errors allowed.** Switching magnifies small mistakes in charge. A boost converter was almost 2% from
  ngspice at first, and came closer as the steps shrank, so the steps were the cause and not the equations. Circuits
  with charge now have a tolerance ten times stricter. They take more steps.
- **A false alarm removed.** A circuit in which no current flows could get a warning about rounding. The check now
  compares with the tiny leaks that every junction has.

### Can it be trusted?

- **22 new circuits**, chosen before the solver could run them: 14 transient and 8 AC. All agree with ngspice.
  The worst is an amplifier at 5 MHz, 0.31% of its range away. 7 also agree with an exact formula.
- One of them, a ring oscillator, was changed before our solver ever ran it: ngspice showed that its start was
  impossible, with a current of 45 A.
- **200 random circuits over time:** 199 compared, all within 1% (the worst 0.96%, half of them within 0.01%). ngspice
  did not finish the other one. **200 random AC circuits:** the worst is 2 parts in a million away.

### Old circuits do not change

A part without these numbers stores nothing, exactly as before. Saved drawings, shared links and the older examples
give the same results. All 123 older test netlists were run through the solver from before and after the change: every voltage and
current is identical, to the last digit. Only newly placed parts get typical values, close to a 1N4148, 2N3904 and 2N7000.

### What it does not do

- A MOSFET's gate capacitances are constant. In a real one they change several times over with the voltage.
- No series resistance and no breakdown. A real transistor's base resistance also slows it down.
- The gate-drain capacitance is the only link between the two sides of a MOSFET. A real one also has a drain-source capacitance.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Standard SPICE model | Can be checked against ngspice, and numbers from data sheets fit | Four to seven numbers per part |
| BDF2 for charge, trapezoidal for the rest | No false ringing in junctions, and none of the damping in filters | Two methods to explain and test |
| Tolerance ten times stricter with charge | Switching converters agree with ngspice | More steps: up to a second for the longest test circuit |
| Old drawings store none | Nothing that was shared changes | A new part and an old one can behave differently |

## After version 1: more parts

Six new parts: a PNP transistor, a Zener diode, an LED, a switch, a potentiometer and a transformer. A menu also fills in
the numbers of 17 common parts, such as the 1N4148 and the 2N3904.

### The parts

- **PNP transistor.** An NPN with every voltage and current reversed, as a PMOS is to an NMOS.
- **Zener diode.** Every diode gives way at some reverse voltage. A Zener is made to do so at a useful one, and then
  holds it. The current grows with the same exponential as in the forward direction, starting from the breakdown voltage.
- **LED.** A diode with a higher forward voltage. On the drawing it glows with its current. Its colour follows its voltage, because
  a blue photon carries more energy than a red one.
- **Switch.** 10 mΩ when closed and 1 TΩ when open. It can flip once, at a time you choose.
- **Potentiometer.** Two resistors that share one resistance. It is only a drawing: the solver sees the two.
- **Transformer.** Two coils that share their magnetic field: `v1 = L1 di1/dt + M di2/dt`, and the same for the other. `M` comes from the
  coupling, 0.99 for a good one. It passes no steady current, exactly like a real one.

Diodes, LEDs and transformers also have a series resistance now.

### What was new for the solver

- **A switch is a new equation.** Written as a resistor, a closed switch would find its current from the difference of two almost equal
  voltages and lose digits. It has its own current instead, like a voltage source, and is right to 13 digits.
- **After a flip.** The moment is hit exactly. Then come short, damped steps until the voltages have settled, because
  opening a coil's circuit gives a spike that the usual method would turn into ringing.
- **Coils that swap current.** When the first coil of a transformer is cut off, its current jumps to the second one. That looks
  like a mistake for a single coil. The *magnetic flux* is what cannot jump, so the solver checks that.
- **Impossible couplings are refused.** If coil 1 is close to 2, and 2 to 3, then 1 cannot be far from 3.
- **Series resistance** adds a hidden point inside the part. The results leave it out, but *Show the maths* shows it.

### Can it be trusted?

- **40 new circuits**, chosen before the solver ran them: 16 DC, 16 transient and 8 AC. 17 have an exact formula.
- **38 of the 40 agree with ngspice** within the limits. The other two are published as known misses:
  - *62-high-voltage-breakdown.* ngspice finds the breakdown current we gave it too small, replaces it without
    stopping, and ends 0.4 V away in 1000 V. Our answer matches the exact formula.
  - *60-flyback-converter.* Two coils ring at 15 MHz with nothing to damp them. After thousands of swings a tiny error in
    the frequency has put the two programs out of step, by 41% at the worst moment. ngspice has the same trouble: its own answers
    differ by 24% between two step sizes. The output voltage agrees to 0.07%. With the damping that a real converter has
    (*63-flyback-with-snubbers*) everything agrees to 0.015%.
- Three circuits were changed before our solver ran them, because ngspice could not solve them (54, 57 and 64), and two were
  added late: 63 after 60 turned out to ring, and 64 for an example on the site.
- **600 random circuits** with the new parts: 200 DC, 200 over time and 200 AC. All agree; the worst is 0.47% over time.
- Every older test circuit gives the same result as before, to the last digit.

### The named parts

Their numbers are chosen so that our models come close to the data sheets, and a test compares each of them at one
point: the forward voltage, the voltage between base and emitter, or the resistance when fully on. They are
**approximate**, and the site says so. A real transistor's gain, for example, falls at large currents, and ours does not.

### What it does not do

- A transformer's iron does not saturate or heat up. Its second coil's resistance follows from the first one's.
- A switch cannot be flipped while a transient runs. That needs a live mode.
- Breakdown exists in diodes only, not in transistors.
- The storage time of a diode counts forward current only. A diode in breakdown stores nothing extra.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Two coupled coils, not an ideal transformer | Shows why a transformer loses low and high frequencies, and why it blocks DC | You must give an inductance, and both sides need a ground |
| A switch with a flip time | Works with the solver as it is, and the result can be repeated | Not something you click while it runs |
| Named parts as plain numbers | Nothing hidden: you see and can change them | Not the makers' own models |
| Potentiometer and transformer built from simple parts | Very little new solver code | Their parts have names of their own in the plot, such as `LT1_1` |

## After version 1: sweeps

One answer says what a circuit does. Many answers side by side say *why*, and what would happen with other parts. **Sweep**
solves the same circuit again and again with something changed, and draws all the answers together.

### Three kinds

- **Along the axis (DC).** A source, a resistor or a slider goes from one value to another in 200 steps. This gives the
  classic pictures of electronics: the curve of a diode, or the load that takes the most power.
- **One curve for each value.** Four capacitors charging, or resonance with five resistors. Together with the first kind it gives
  the curves of a transistor. Click a value and the drawing shows that circuit.
- **Parts within a tolerance.** A 1 kΩ resistor with 5% tolerance can be anything from 950 to 1050 Ω. The solver builds the circuit
  a hundred times with random parts, and shows the lowest, average and highest result.

### How it works (`sweep.cpp`)

- **The solver runs the sweep, not the site.** The command line program does the same with `.dc`, `.step` and `.mc` lines.
- **Each DC point starts from the answer before it.** The next answer is close by, which helps Newton's method. More
  important, a circuit with a *memory* behaves correctly. A Schmitt trigger whose input rises switches at +7.5 V. When the input falls it
  switches at -7.5 V. Solving every point from scratch would lose that.
- **When a state ends.** At the switching point the old answer stops existing. The solver then lets the circuit find its own way
  from there in small steps of imaginary time, as a real one would.
- **Random, but repeatable.** The value of a part comes from three things: a seed, the number of the run, and the name of the part. So a
  shared link shows everyone the same hundred circuits, and adding a resistor does not change the values of the others.
- **Every run keeps its own status.** Where there is no answer the curve has a gap, and the status line says which value
  failed and why. A line is never drawn across a gap.
- **Slow sweeps** show how many runs are done, and can be cancelled. A change to the circuit stops them too.

### Two problems that the tests found in the solver

Both refused good answers. Neither showed a wrong one.

- **Too strict about its own leftovers.** Elimination with one very strong transistor left a small imbalance in 2 of 4000 random
  circuits. The solver now refines such an answer once (it solves for what is still missing) and checks
  again. The limit is the same.
- **Circuits in which no current flows.** Take a battery with a resistor connected at one end only. The current is zero, but
  the computer finds something like 0.000000000000000002 A. That is pure rounding, so its *relative* error is 100% or more, and the answer was
  refused. This was not new: it happened in DC and AC with nearly all values that are not round numbers. The transient solver
  already had the right rule: if every current is smaller than its own rounding error, call it zero, and compare the error with
  the smallest current that could matter. DC and AC now use it too.

### Can it be trusted?

- **16 circuits**, chosen before the solver ran them, with 154 runs: 12 DC, 2 over time and 2 AC. All agree with ngspice, and the 8 that have an
  exact formula agree with it.
- For tolerances ngspice was given the values that our solver had picked, so the same circuits were compared.
- **4000 random DC sweeps:** none differs from ngspice by more than 0.1%. The worst differs by 0.019%.
- The site and the native program agree on every run, and each new example matches its validated circuit.

### What it does not do

- The axis has 200 even steps. A sharp jump is placed to within one step.
- Up and down are two separate sweeps: swap the two ends to go the other way.
- Temperature, transistor numbers and transformers cannot be swept.
- Only resistors, capacitors and coils have a tolerance.
- The drawing keeps the value you gave a part beside it, while the readings belong to the selected curve. The panel says which one that is.
- A hundred very long transients can need more memory than the browser gives. They are then refused.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Random parts instead of every extreme combination | Works with any number of parts, and shows what is typical | The true worst case can be worse than the 100 shown |
| Every value within the tolerance equally likely | Simple and cautious | Real parts are more often near the middle |
| At most 8 values | Every curve can be told apart and read at the cursor | More values need a second sweep |
| One run after another | Simple, and results never mix | Slower than several at once |

## After version 1: live mode and instruments

A plot shows what happened. A bench lets you *do* something and watch. **Live** keeps the circuit running until you stop it. Meanwhile
you can flip switches, turn potentiometers, change resistors and sources, and move the probes of an oscilloscope and a multimeter.

### What happens when you flip a switch

- **The solver has two kinds of numbers.** Some have a memory: the voltage of a capacitor, the current of a coil, the charge in a transistor. All the
  others follow from them at every moment.
- **A change keeps the first kind and works out the rest again.** The capacitor still has its 3 V just after the
  switch flips, but the current through it may jump. The solver takes a few extremely short steps to absorb that jump, then goes on normally.
- The same code handles a change planned in advance (a `.change` line in a netlist) and one made by hand. So the
  planned kind can be compared with formulas and with ngspice, and the result holds for live mode too.

### A run without an end (`LiveRun` in `transient.cpp`)

- It takes **exactly the same steps** as an ordinary transient if nobody touches it. A test checks that.
- It hands out the results piece by piece and keeps none, so its memory does not grow.
- **One rule had to change.** A transient judges its errors against the largest signal of the whole run. Without an end, 100 V an hour ago would excuse
  sloppy work on 10 mV now. So only the last one or two screens count.

### Speed

- Most circuits are too fast to watch. The page picks a slow-motion speed at which a screen takes a few seconds, always shows it ("1 s here is 2 ms in the circuit"),
  and has a slider for it.
- The solver stays only 0.05 s of *your* time ahead. That is why a flipped switch acts at once.
- **If the device cannot keep up, time passes more slowly** and the page says so. Accuracy is never lowered to go faster.

### The instruments

- **Oscilloscope:** up to four voltages. The *trigger* starts each picture where the wave crosses a chosen voltage, so a repeating wave
  stands still. Frequency, peak to peak, average and RMS come from the wave on the screen. For a repeating wave they use whole
  periods, because half a period more would change the average.
- **Voltmeter and ammeter:** DC is the average. AC is the RMS of what is left without the average, as on a good meter.
- **Clip-on or wired:** both give the same readings. **Settings** only decides which kind you get when you add one, so a shared circuit looks the same for everyone.
- All are ideal. The oscilloscope and voltmeter are not in the equations at all. A wired ammeter is a 0 V source, as in SPICE.

### Can it be trusted?

- **15 circuits**, against ngspice; 7 also against exact formulas. The first 14 were chosen before the solver ran them. The worst error against a formula is 0.024% of the range, and
  against ngspice 0.075%.
- **One misses.** A Schmitt trigger (13) that starts exactly on its balance point, like a pencil on its tip. ngspice leaves it standing until the first
  change. Our solver lets it fall to one side at once, as noise would in a real circuit. After that first change both agree. The same circuit with a clear start (15), added after we saw this, passes.
- **200 random circuits** with one to six changes each: none differs from ngspice by more than 0.64% of the range, and half by less than 0.03%.
- If a step cannot be solved, the run stops and says why. Nothing is drawn after that point.

### What it does not do

- No AC and no sweeps while live, no sound, no ohmmeter, and the oscilloscope shows voltages only.
- A new part, a new wire or another capacitor starts the run again from zero.
- Only the recent past is kept: about four million numbers. A pause can look back that far.
- While live, dragging a potentiometer turns it. To move it, stop first.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Slow motion, with the speed shown | Fast circuits can be watched, and nothing is faked | A slow circuit, such as a 10 s delay, needs the slider |
| Only resistors, sources and switches change live | What happens to stored energy is always clear | Another capacitor means a restart |
| Accuracy before speed | A live run is as right as a transient | Heavy circuits run slower than asked |
| Ideal instruments | What you read is what the circuit does without them | A real probe loads the circuit a little |

## After version 1: equations step by step, with Copy LaTeX

**Show the maths** already listed the solver's equations as a table. That is how a computer sees them. **Step by step** works the same
equations out the way you would on paper, and lets you copy the result into a report.

### The steps

1. **Name the unknowns:** the voltage of each node, and the current through each voltage source.
2. **Curves become lines** (only with diodes, transistors and op-amps). The formula of the curve, and the straight line that the last round of Newton's method used.
3. **Time becomes steps** (only in a transient). What each capacitor and coil remembers from the start of the time step.
4. **One equation for each node:** the currents that leave it add up to zero. First in letters, then in numbers.
5. **Eliminate one unknown after the other,** then work back.
6. **Check:** put the answers into Kirchhoff's law again.
7. **The general formula** for small circuits, such as R2 / (R1 + R2), or 1 / (1 + jωRC) for a filter.

### How it works (`web/src/maths`)

- **It starts from the solver's own list** of what each part added to each equation, the same list as the table. So it shows the circuit that was solved, not
  a second opinion.
- **It shortens the work as a person would.** A voltage that a source fixes is filled in at once. When a source lies between two nodes, their two equations are
  added, because its unknown current then cancels. Textbooks call this a supernode.
- **The general formula** uses Cramer's rule, but with letters: every number is a sum of products such as R1 C1. The result often has a common factor above
  and below the line, for instance when two circuits share a source. Finding such factors is hard in general. Here no resistor, capacitor or coil is ever squared, so two factors can never
  share a letter. It is enough to find which letters belong together, and then divide.
- **One source for two notations.** A formula is stored as data. The page draws it with MathML, which browsers know themselves, so no library is
  needed. The LaTeX is written from the same data.

### Can it be trusted?

- The steps are worked out separately from the solver's answer and then compared with it. If they differ, they are not shown.
- The general formula is shown only if it gives the solver's answer with the numbers put in.
- **A test reads the formulas back.** It takes the LaTeX and the MathML apart, checks that both say the same, puts in the solver's numbers, and checks that every
  line is true. It does this for the examples of up to 12 unknowns without a sweep, and for 1,713 analyses of random circuits in DC, AC and over time.

### What it does not do

- Every step is shown for up to 4 equations, after known voltages are filled in. Up to 12 unknowns you get the equations, the matrix and the answers, and beyond that a summary.
- No general formula with diodes, transistors or op-amps, over time, or with a transformer. Formulas with more than 12 terms are left out, because nobody can read them.
- Numbers are shown with five digits. If you continue by hand from those, the last digits may differ.
- It does not explain why a method was chosen, or offer others, such as mesh currents.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Start from the solver's equations | The steps cannot disagree with the answer | Always node voltages, even where another method is shorter |
| MathML, drawn by the browser | No library, works offline, readable by screen readers | Looks slightly different in each browser |
| Only formulas that were checked with numbers | No wrong formula is shown | The check covers the current values, not every possible one |
| Our own algebra with letters | Small, and made for circuits | Cannot simplify any formula you like, as a full algebra program can |

## After version 1: digital parts

Gates, flip-flops, a counter and the 555 timer can now be mixed with every other part. A gate can light an LED, switch a transistor or a
relay, and read the slow voltage of a capacitor.

### The model

| Part of a chip | How it behaves |
|---|---|
| Input | Counts as 1 above half the supply. It takes no current |
| Output | A voltage (0 V or the supply) behind a small resistance, 50 Ω at first |
| Delay | After an input changes, the output answers 10 ns later. If the input goes back sooner, the output never moves |

You can set the supply, the resistance and the delay. The Schmitt inverter has two levels, a third and two thirds of the supply, so noise cannot make
it flicker. Flip-flops and the counter act when the clock rises, and start at 0.

**The 555** is built from its real insides: three equal resistors that divide the supply, two comparators, a memory, and switches for its output and its
discharge pin. So its supply and control pins work as on the real chip.

### How logic and voltages meet (`logic.cpp`)

The equations know nothing about 0 and 1. For them an output is a voltage and a resistor. A separate piece of code watches the voltages and decides when an
output switches. In a transient it goes like this:

1. The solver takes a step as usual.
2. **Did an input cross its level during that step?** If so, the solver goes back and takes a shorter step that ends just at the crossing.
3. The chip works out its new output and plans the change for one delay later.
4. The solver lands exactly on that moment, switches the output, and starts again with very short steps, as after a switch flips.

Going back matters. If the crossing were only noticed at the end of the step, every gate would be a little late, and in a ring of gates the lateness adds up.
ngspice does it that way.

### At rest (DC)

Without time, the solver looks for a state in which nothing wants to change: solve the voltages, update the gates, and repeat. There are three outcomes:

- **One state:** that is the answer.
- **More than one,** as in a latch. It is solved from two different starts. If they end differently, you get one of the two, with a warning.
- **None,** as in an inverter that feeds itself. You get a message that names the chips and suggests a transient. No numbers are shown.

### On the site

- Each logic pin shows its **0 or 1** on the drawing, and a counter shows its number.
- **The timing diagram** has one row for each signal, as on a logic analyser. What comes from outside is at the top, then the outputs of each chip.
  **Curves** still shows the voltages.
- Both also work in live mode: click a switch and watch the lamp and the diagram follow.
- **Show the maths** draws each output as a source and a resistance, and says so in a step of its own.

### Can it be trusted?

- 20 new validation circuits, chosen before their results were seen: 3 for DC, 15 over time and 2 in live mode.
- Exact formulas for the oscillators. The period of the 555 agrees with them, delay included.
- 200 randomly wired logic circuits against ngspice. Of these, 193 were compared: 18,809 times at which a signal crosses half the supply. None was more than
  1.4 ns apart. The other 7 reset a flip-flop just while it answers its clock, which the two programs treat differently.
- The native and browser builds switch at the same times, within a hundredth of a nanosecond.
- **Four circuits miss against ngspice,** and the tables say why. Two differ only in the first 100 ns, because ngspice starts every output at 0. One starts
  exactly on a threshold. In the fourth, ngspice's lateness adds up around a ring: its half period is 251.415 ns, ours 251.379 ns, and the exact one 251.380 ns.

### What it does not do

- Real gates have a small gap around their level, and delays that differ from piece to piece. Ours do not.
- Gates take no current from a supply. The 555 has supply pins, but does not show what it needs to run.
- A real flip-flop may start at 0 or at 1. Ours starts at 0. If its data changes at the very moment of the clock, a real one can hesitate. Ours never does.
- In AC a logic output is a fixed voltage. Sweeps and AC show no 0 and 1 on the drawing.
- No converters, displays, memories or truth tables.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Behave like a real chip, not like pure 0 and 1 | Logic and analogue parts mix freely | Slower than a purely digital simulator, so not for thousands of gates |
| Go back to each crossing | Times are right, also in long chains | More steps |
| No supply pins on gates | Drawings stay simple | Cannot show what happens when a supply drops, except with the 555 |
| Start flip-flops at 0 | The same answer every time | Hides that a real one needs a reset |

## After version 1: easier drawing

Four additions that make larger circuits practical: working with several parts at once, copy and paste, names for nets, and pictures for a report. The
solver did not change at all. This is all in the drawing, before the netlist is written.

### Labels: joining without a wire (`netlist.ts`)

The solver needs to know which pins share a node. The site finds that out with **union-find**: at first every pin and wire end is alone, and each wire
merges the groups at its two ends. In the end each group is a node.

A label fits into this with almost no work. **Two labels with the same name merge their groups, exactly as a wire would.** The node then takes the name
of the label, so curves, equations and the exported netlist all say `OUT` instead of `n3`. Three details matter:

- A named node keeps its number unused. Otherwise naming one node would rename all the others.
- A new label gets a name that no other has, so nothing is joined by accident.
- A connection without a wire is easy to miss. So selecting a label highlights the whole net and its other labels.

### Moving a group (`group.ts`)

Parts and wires inside the group move as a solid piece. The work is at its edge, where a wire leads to something that stays:

1. If one wire leads out, it is drawn again from the new place, by the same path finder that single parts use.
2. If several meet there, or another part touches, they stay, and one new wire joins the old place to the new.
3. Stubs of wire that the move leaves behind are removed.

The rule is that **moving never changes what is connected**, unless you drop something right onto something else.

### Copy and paste

A copy is a small circuit file, put on the clipboard as text. So it works between tabs, and pasting goes through the same strict checks as opening a file
from a stranger. Each part gets the next free name. The copy lands on the nearest place where it touches nothing, so it is never joined unnoticed.

### Pictures (`picture.ts`)

The drawing is already SVG, but its colours and fonts live in the page's style sheet. A file must stand alone. So the site makes a light copy, asks the
browser for the final style of every element, writes it into the element in a form that all programs know, and adds the font. The PNG is that SVG,
painted at three times the size. For PDF the browser prints a page with only the picture on it, which keeps lines and text sharp.

### Can it be trusted?

- **Labels:** each of the examples was rebuilt with no wires at all, only labels. The netlist is the same as with wires.
- **Moving:** random groups from every example were moved by random distances, and every connection was compared before and after.
- **Turning:** four quarter turns of a whole circuit give back exactly the drawing it started from.
- **Copying:** a copy of every example is connected like its original, and to nothing else but ground and labels.
- Browser tests select, drag, paste into a second tab, and save all three kinds of picture from a dark page.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Dragging on empty grid selects | Works as in most drawing programs | It used to move the view. Now you scroll, or use the middle button |
| Labels with one name are joined | No long wires, for example to every clock pin | A connection you cannot see as a line, so the site highlights it |
| Pasted labels keep their names | A copied stage is on the same clock and supply at once | Two outputs with one name are joined too. A message says so |
| PDF through the browser's print window | No library, sharp text | One more click, and a whole page instead of a cropped figure |

Left out: reusable sub-circuits, buses, mirrored parts, text notes, and group editing on a phone.

## After version 1: real op-amps, harmonics and distortion

An ideal op-amp answers instantly and never tires. Many lab surprises come from the fact that a real one does neither. This addition gives the op-amp
five optional limits, and a way to measure what they do to a wave.

### Five limits (`devices.cpp`)

| Limit | What it does | LM741 |
|---|---|---|
| Gain-bandwidth | Gain falls as frequency rises: an amplifier of 100 reaches a hundredth of it | 1 MHz |
| Slew rate | The output cannot move faster than this | 0.5 V/µs |
| Output resistance | The output sags under load, before feedback corrects it | 75 Ω |
| Largest output current | A heavy load flattens the peaks | 25 mA |
| Input offset | A small error voltage at the input, amplified with the signal | 1 mV |

A new op-amp is still ideal, and older circuits have not changed. You fill the numbers in, or pick LM741, LM358, TL072 or NE5532.

**The first two are one equation.** Inside an op-amp a small capacitor sets the speed. The input stage charges it with a current that follows the input
at first and then reaches a maximum. So the model says: *the output moves at a speed proportional to how far the input is from what the present output
needs, and never faster than the slew rate.* Two things follow without extra rules. Small signals see a gain that falls evenly with frequency. Large and
fast ones turn into triangles. And at rest nothing moves, so the DC answer does not depend on either number.

To the solver this is one more thing that changes over time, like the charge of a capacitor. The same step control and the same Newton's method handle it.
The output resistance adds a hidden node, and the current limit is a resistor whose current levels off.

### Harmonics (`fourier.cpp`)

Any wave that repeats is a sum of sines at 1, 2, 3... times its basic frequency. **Total harmonic distortion** (THD) compares everything above the first
one with the first. A pure sine has none; a square wave has 48% (45.7% when counting 20 harmonics, as here).

To find one harmonic you multiply the wave by a sine and a cosine of that frequency and take the average over one period. Many programs first read the
wave at evenly spaced moments. We do not need to: our wave is a chain of straight lines, and the integral of a straight line times a sine has an exact formula.
So the sharp edge of a pulse is not blurred.

What remains is the error of the wave itself. The solver runs the circuit again with steps half as long, until no harmonic moves by more than a
ten-thousandth of the largest.

### Knowing when not to answer

A spectrum always *looks* convincing, so this part took the most care.

- **Has the wave settled?** The last two periods are compared. If they differ, a warning says by how much, and which signal.
- **How small a distortion can be seen?** The solver knows its own error from the repeated runs. A sine shows "under 0.00002%", never "0%".
- **Which frequency?** That of the slowest repeating source, or one that you type. The page says which one it took.

### The example worth showing

Load *Distortion: a push-pull stage has a gap around zero*. Two transistors share the work, and both rest while the signal is within 0.6 V of zero. The
distortion is 14.6%. Then load *Distortion: feedback closes that gap*. An op-amp compares the output with the input and corrects it: **0.028%**, five hundred
times less. Click V(n5) to see how. The op-amp's own output is badly distorted (10%), in exactly the way that cancels the gap.

### Can it be trusted?

- 21 new circuits test the op-amp, and 16 the harmonics. All were chosen before their results were seen, and all pass. 13 of the 16 have an exact formula, and the worst is
  off by 0.0018% of the largest harmonic.
- ngspice has no such op-amp built in, so it was given one built from its basic parts, and its own Fourier analysis. It agrees on all.
- 1,000 random circuits: of the 566 whose waves repeat, none is off by more than 0.04%. In the 322 where Komvos warned that the wave had not settled, 6 differ by more than
  0.1%, and the worst by 1.2%.
- That random test first reported 17 mismatches. In the linear ones the exact answer showed that ngspice was further off than Komvos. The cause was **our own test script**, which gave
  ngspice the frequency with only six digits.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| One equation for bandwidth and slew rate | Few numbers, all from a data sheet | Real op-amps have a second, faster lag. Overshoot and oscillation come out too mild |
| Still three pins | Old drawings stay valid, and new ones simple | You set the output limits to suit your supply. No supply current |
| Exact integrals of straight lines | Sharp edges are right | Twice the work or more, to know the error of the wave |
| Named parts from data sheets | Quick to use | Typical values, and simpler than the real part. Three numbers are our estimates (see the README) |

Left out: noise, bias currents, temperature, harmonics in live mode, and spectra of waves that do not repeat.

## After version 1: importing manufacturers' models

Press **J**, open a model file or paste its text, check the pins, and place the part. Manufacturers publish such files for SPICE, the program that most
simulators descend from.

### Two kinds of file

- **One line of numbers** (`.model`), for a diode or a transistor: its saturation current, its gain, its capacitances.
- **A small circuit** (`.subckt`), which behaves like the part from the outside. A file for an op-amp does not hold its 24 real transistors. It has two of
  them at the input, a capacitor that sets the speed, and *controlled sources* for the rest.

A **controlled source** is a voltage or current that is a fixed multiple of another one in the circuit. It is easy for the solver: one more number in the
matrix, the same at every step.

### What a real transistor does (`devices.cpp`)

Our transistor had a constant gain. Data sheets show three things more, and the import needed them:

| Effect | What you see |
|---|---|
| Early effect | The collector current still rises a little with the voltage across the transistor |
| High current | The gain falls, because the base is crowded with carriers |
| Low current | The gain falls, because some carriers are lost on the way |

The first two are one idea: *the current is divided by how full the base is*. The third is one more small diode. The NPN and PNP of the parts list have
fields for the first two as well, and the maths panel shows them.

### Reading a file that nobody standardised (`import.cpp`)

Every SPICE program has its own dialect, so the importer does not pass the file on. It **translates** it into our own format, and our own parser then checks the
result. What it cannot translate falls into one of three groups:

- **Refused, with the reason:** formulas, or a component that Komvos does not have. Guessing would give a wrong part.
- **Listed as missing:** an effect that Komvos leaves out. You may use the part anyway. Its name, its panel, the message below the drawing, the picture and the downloaded netlist then
  say "approximate".
- **Only mentioned:** settings for noise or other temperatures, which change nothing here.

**The order of the pins** is the weak spot. The file numbers them, and only a comment says which is which. So the window shows the comments beside the menus and asks you to check.

### A file may come from anyone

A file is read in a worker of its own, away from the page, and stopped after 20 seconds. Circuits may be 16 deep and hold 20,000 parts. A model in a shared link is checked line by line before use.

The browser build found two bugs that the native tests could not. It turned every "this cannot be used" into a crash, because Emscripten leaves out C++ exceptions unless asked.
And 3,000 circuits inside each other overflowed the small stack that WebAssembly gets.

### Can it be trusted?

- 39 new circuits, chosen before their results were seen: 22 for DC, 9 over time, 8 for AC. All pass.
- 200 random circuits with such parts, in all three analyses: no misses. 60,000 damaged files: no crash.
- **Real files.** The ones in this project were written for it, because manufacturers' own may not be passed on. So the importer was also tried on a public collection, on one computer only:
  2,048 files with 64,791 models. **44% can be used**, 31% with nothing left out.
- 7,276 of those parts were wired at random and compared with ngspice, which read the original file. **99.3% agree within 0.01%.** For 18 of the other 51, the circuit has several valid
  states. In others ngspice changes a number that it finds too small: for one diode with a saturation current of 2.8 × 10⁻³² A, a hand calculation gives Komvos's 1.998 V, not ngspice's 1.786 V.
  Not all 51 were traced.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Translate instead of run as written | Only checked, known parts reach the solver | A new dialect needs new code |
| No formulas (added in the next section) | A small importer that never guesses | Most newer files were refused |
| "Use anyway", but marked | You decide, and nobody is misled | A longer message |
| The model travels inside the drawing | A link or file works on its own | Large models do not fit in a link, and a licence may forbid sharing. The page says so |
| No equations with an imported part | The maths stays readable | Dozens of hidden equations are not shown |

Left out: temperature, noise, JFETs, MOSFET models above level 1, and importing on a phone (opening a circuit with such a part works there).

## After version 1: formulas and settings in model files

Before this, 44% of the models in a public collection could be used. Now it is 67.5%. Newer files describe a part with formulas, and give it settings, and Komvos now reads both.

### What is new

- **Settings.** A file can say `PARAMS: VMAX=275`, and use `{VMAX*1.1}` further down. The importer works these out and writes plain numbers. After you place the part,
  its settings are in the side panel. Change one and the importer reads the file again with your value. An empty box means the value of the file.
- **Formulas.** A source can follow a formula: `I = 0.001*V(a)*V(b)`, a choice such as `if(V(in)>2, 5, 0)`, a table of points, or a polynomial.
- **Switches** controlled by a voltage or current. They do not jump. Between off and on their resistance changes along a smooth curve.

### How a formula gets into the matrix (`formula.cpp`)

The solver only knows straight lines. For a diode, Newton's method draws the tangent at the present guess, solves, and repeats. A formula works the same way, but needs its own
slope, for each voltage and current it looks at.

The usual shortcut is to move a voltage a little and see what changes. That is inexact, and bad for steep formulas. Komvos works the slopes out **exactly**, together with the
value. Each step of the formula passes on its value and its slopes by the rules from school: the slope of a·b is a′b + ab′. This is called *automatic differentiation*.

A steep formula can throw Newton's method far off. So its steps are limited at first, and the helps that diodes use (small conductances, sources turned up slowly) apply here too.
If they all fail, Komvos tries once more with steps of any size, because a formula's only solution can be far away.

### When there is no answer

A diode always has an answer. A formula need not. "The output is 0 if it is above 1, and otherwise 2" has none. Nor has the logarithm of a negative voltage. Komvos then names the
source, says why, and shows no numbers. Two of the test circuits are faulty on purpose, to check this.

### Can it be trusted?

- 21 new circuits, chosen before their results were seen: 11 for DC, 6 over time, 4 for AC. All that have an exact formula match it. One disagrees with ngspice (61, for AC).
  There **ngspice is wrong**: it gives 1.46 V out of a divider that is fed with 1 V, and contradicts its own DC answers.
- 100 random circuits of formulas and files, in all three analyses: no misses. In 3,000 more at DC, Komvos found no solution for one. Its only answer is 234 V, from a 5 V supply.
- **Real files.** 900 random placements of models with formulas from the public collection, with ngspice reading the original file. ngspice or Komvos could not solve, or Komvos gave a
  warning, in 409. Of the 491 compared, **467 (95%) agree within 0.01%**.
- About ten of the other 24 were not traced. In three, the circuit has another valid state or ngspice stops at an absurd voltage, and it stays at Komvos's answer when started there. In the rest that
  were traced, ngspice departs from the file: it takes a setting called `VT` for its own thermal voltage of 0.026 V, makes a broken power of a negative number 0, and scales a transistor's reverse current twice with its area.
- Supplies were random, often the wrong way round. Thirteen of the parts that Komvos could not solve there were tried again in ordinary circuits, wired as intended. It solved all of them, two with a warning.

### Main trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Exact slopes | Fewer iterations, and exact AC results | Every function needs its slope written down |
| Settings become numbers at import | The solver knows nothing of settings | A change means reading the file again |
| Refuse what programs read differently, such as `^`, which can be a power or an exclusive or | Never a silent mistake | Some usable files are refused |
| No formulas of time or frequency | Every analysis stays valid | About 3% of the refused models need them |

Left out: drawing a formula source by hand (you can write one in a netlist for the native program), JFETs, LTspice's own power MOSFET, and MOSFET models above level 1.
