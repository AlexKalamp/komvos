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

### 3. Build the equations (`build` in `dc.cpp`)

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
