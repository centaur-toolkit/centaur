# Centaur

[![CI](https://github.com/centaur-toolkit/centaur/actions/workflows/ci.yml/badge.svg)](https://github.com/centaur-toolkit/centaur/actions/workflows/ci.yml)

Centaur is a C++ prototype for symbolic analog-circuit analysis and topology
rewriting. The goal is Herbie-like exploration for circuit structure: keep the
input close to textbook circuits, infer useful equivalent forms, and produce
readable expressions such as `vdiv`, `par`, and simplified Thevenin results.

Centaur currently focuses on linear DC/resistive circuits with independent and
linear dependent sources. It combines three pieces:

- a SPICE-like netlist parser
- symbolic modified nodal analysis (MNA)
- equality-saturation and topology rewrite passes

## Status

Implemented today:

- symbolic expressions with local simplification
- egg-style e-graph rewrites for common analog forms
- Thevenin equivalent calculation
- operating-point node voltages, branch currents, powers, and source seen
  resistance
- constraint solving for backward design queries, including inequality bounds,
  multiple equality roots, and coupled linear equality systems
- topology rewrites for series/parallel resistors and ideal-source patterns
- independent voltage/current sources
- voltage-controlled voltage/current sources
- current-controlled current sources using component current references
- regression examples from Schaum Basic Circuit Analysis exercises 3.20-3.50,
  3.52-3.90, and 4.1-4.67

This is still a prototype. The current solver is linear and DC-oriented; AC
impedance forms are present in the expression rewrite layer, but not yet a full
frequency-domain circuit frontend.

## Build

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
ctest --test-dir build --output-on-failure -R exercise_4_
```

The command-line regression cases live in `tests/cli_cases.txt`, one short
block per case: the arguments as typed in a shell and the output lines they
must produce.

```text
test exercise_3_20_queries
  run --solve examples/exercise_3_20.cir --current R10 --current R25 --voltage top n15
  expect I R10: 9
  expect I R25: 1.5
  expect V top n15: 67.5
```

Each case is its own CTest test, so `ctest -R exercise_3_20` works; adding a
block to the file adds a test. To run them all outside CTest:

```sh
./build/centaur_cli_tests tests/cli_cases.txt ./build/centaur
```

CI also builds with `-DCENTAUR_WARNINGS_AS_ERRORS=ON` (GCC and Clang) and
runs the tests under AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCENTAUR_WARNINGS_AS_ERRORS=ON -DCENTAUR_SANITIZERS=address,undefined
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

The main executable is:

```sh
./build/centaur
```

## Quick Examples

Optimize a symbolic expression:

```sh
./build/centaur '(mul Vin (div R2 (add R1 R2)))'
```

Output:

```text
(vdiv Vin R1 R2)
```

Compute a Thevenin equivalent:

```sh
./build/centaur --thevenin examples/voltage_divider.cir out 0
```

Output:

```text
Vth out 0: (vdiv Vin R1 R2)
Rth out 0: (par R1 R2)
```

Solve selected textbook quantities:

```sh
./build/centaur --solve examples/exercise_3_28.cir \
  --voltage a 0 \
  --current R9 \
  --current R13
```

Output:

```text
V a 0: -35
I R9: 0
I R13: 0
```

Use `--explain` to see topology trace lines and expression rewrite activity:

```sh
./build/centaur --explain --solve examples/exercise_3_28.cir --voltage a 0
```

Infer an unknown resistance from a target equivalent resistance:

```sh
./build/centaur --solve-rth-for examples/exercise_3_35.cir a 0 R \
  '(eq Rth 12000)'
```

Output:

```text
R: -15000
```

## Exact Results

All arithmetic is exact: numbers are arbitrary-precision rationals, so there
are no rounding tolerances anywhere in the solver. Results print exactly by
default, as decimals when the expansion terminates and as reduced fractions
otherwise. Irrational roots stay symbolic:

```sh
./build/centaur '(add 7 8 (par 10 (add (par 3 8) (par 5 4))))'
./build/centaur --solve-for R '(eq (mul R R) 2)'
```

Output:

```text
12875/713
R: (neg (sqrt 2)) or (sqrt 2)
```

Add `--digits N` to any command to show numeric values as decimals rounded
to `N` significant digits. Rounding happens only when printing:

```sh
./build/centaur --digits 6 '(add 7 8 (par 10 (add (par 3 8) (par 5 4))))'
./build/centaur --digits 4 --solve-for R '(eq (mul R R) 2)'
```

Output:

```text
18.0575
R: -1.414 or 1.414
```

Numeric literals may be integers, decimals, scientific (`4.7e-9`) or ratios
(`1/3`). Use ratio literals for values such as 1/6 ohm rather than a rounded
decimal, which is taken at its exact face value.

Symbolic values are exact too. Internally every value is a rational function
(a quotient of polynomials with rational coefficients) kept in lowest terms,
so a symbolic quantity is zero exactly when it is identically zero, and
results come out fully cancelled before the rewrite rules look for idioms:

```sh
./build/centaur '(sub Vin (vdiv Vin R1 R2))'
./build/centaur '(div (add (mul R1 R2) (mul R1 R3) (mul R2 R3)) (add R1 R2))'
./build/centaur '(add (mul R1 R3) (mul R1 R4) (mul R2 R3) (mul R2 R4))'
```

Output:

```text
(vdiv Vin R2 R1)
(add R3 (par R1 R2))
(mul (add R1 R2) (add R3 R4))
```

Structural values from the topology pass, such as `(par R1 R2)`, are kept
whole as long as they are independent of everything else, so results stay in
terms of the reduced circuit. Expanding a large fully symbolic circuit can
take exponential space; past a fixed work budget the solver falls back to
elimination on expression trees, which is still exact but not reduced.

## Netlist Format

The parser accepts a compact SPICE-like format:

```text
Rname node+ node- value
Vname node+ node- value
Iname node+ node- value
Ename node+ node- ctrl+ ctrl- gain
Gname node+ node- ctrl+ ctrl- gain
Fname node+ node- control-component gain
```

Component meanings:

- `R`: resistor
- `V`: independent voltage source
- `I`: independent current source
- `E`: voltage-controlled voltage source
- `G`: voltage-controlled current source
- `F`: current-controlled current source

For `F`, the control is another component name. For example:

```text
Fdep v1 0 R16 0.5
```

means:

```text
I(Fdep from v1 to 0) = 0.5 * I(R16)
```

Values may be numeric atoms such as `10`, or symbolic atoms such as `R1`,
`Vin`, and `gm`. Component values and `.constraint` expressions accept SPICE
scale suffixes, case-insensitive: `T` (1e12), `G` (1e9), `MEG` (1e6), `K`
(1e3), `M` (1e-3), `MIL` (25.4e-6), `U` (1e-6), `N` (1e-9), `P` (1e-12) and
`F` (1e-15). As in SPICE, `M` is milli and `F` is femto, and trailing unit
letters are ignored, so `10kohm`, `4.7uF` and `5V` read as 10000, 4.7e-6
and 5.

Ground may be written as `0`, `gnd`, or `GND`.

## Dimensions

Every symbol in a netlist has a physical dimension, inferred from how it is
used. A component's role fixes its value: a resistor's is a resistance, a
source's a voltage or a current, an `E` or `F` gain a plain number and a `G`
gain a conductance. Sums and comparisons force both sides to agree, and
products combine. A netlist whose uses cannot all hold is rejected:

```text
V1 in 0 Vin
R1 in out R1
R2 out 0 Vin
```

```text
error: dimension mismatch in the value of R2 (line 3): it must be a resistance, but Vin is a voltage
  Vin is a voltage (the value of V1 (line 1))
```

`--types` lists what was inferred:

```sh
./build/centaur --types examples/voltage_divider.cir
```

```text
R1: resistance (ohm)
R2: resistance (ohm)
Vin: voltage (V)
```

A symbol that appears only in constraints, or only multiplied by numbers,
is not pinned down by its uses. Declare it:

```text
.type Vload voltage
.type I1 I2 I3 current
```

The names are `voltage`, `current`, `resistance`, `conductance`, `power`,
`gain`, `time`, `frequency`, `capacitance`, `inductance`, `charge` and
`energy`.

Numbers carry unwritten units: in `(mul 0.4 R1)` the 0.4 may well be amperes.
The check therefore never rejects something a number's unit could explain,
and it only reports a dimension as known when the uses prove it. Add
`--no-dimension-check` to skip the check.

## Commands

Solve an operating point:

```sh
./build/centaur --solve file.cir
```

With no explicit queries, Centaur prints node voltages relative to ground and
resistor currents. With explicit queries, it prints only the requested values:

```sh
./build/centaur --solve file.cir \
  --voltage node+ node- \
  --current component \
  --power component \
  --seen-resistance Vsource
```

Compute a Thevenin equivalent:

```sh
./build/centaur --thevenin file.cir node+ node-
```

Solve a one-variable symbolic constraint:

```sh
./build/centaur --solve-for R '(eq (par 10000 20000 R) 12000)'
```

Inequality constraints are supported with `lt`/`<`, `le`/`<=`, `gt`/`>`, and
`ge`/`>=`. They are solved exactly over all real numbers, so the answer can be
a union of intervals; poles such as `R = -0.3` below are never included:

```sh
./build/centaur --solve-for R '(le (div (sub 15 12) (add R 0.3)) 2)'
./build/centaur --solve-for R '(gt (div 1 R) 2)'
```

Output:

```text
R < -0.3 or R >= 1.2
0 < R < 0.5
```

Physical assumptions are ordinary constraints. Adding `(gt R 0)` (or a
`.constraint (gt R 0)` line in a netlist) keeps only the positive branch.
Constraints that no value satisfies print `R: no solution`, and constraints
every value satisfies print `R: any value`.

Equalities may produce more than one discrete solution:

```sh
./build/centaur --solve-for R \
  '(eq (mul R (div 240 (add R 100)) (div 240 (add R 100))) 80)'
```

Output:

```text
R: 20 or 500
```

Use circuit-derived values directly inside a constraint:

```sh
./build/centaur --solve-constraint examples/exercise_3_57.cir R
```

Output:

```text
R >= 1.2
```

The netlist carries the observable inside the constraint, together with the
physical assumption that the limiter resistance is positive:

```text
.constraint (le (current Rlimit) 2)
.constraint (gt R 0)
```

The observable forms are `(current component)`, `(voltage node+ node-)`,
`(power component)`, and `(rth node+ node-)`.
Multiple `.constraint` lines are treated as a conjunction when a solve command
asks for a variable; equality-only linear systems may contain additional
intermediate variables.

Infer a value from a target Thevenin resistance:

```sh
./build/centaur --solve-rth-for file.cir node+ node- R '(eq Rth 12000)'
```

The `Rth` atom may appear anywhere in the constraint expression:

```sh
./build/centaur --solve-rth-for file.cir node+ node- R '(eq (inv Rth) 1.75)'
```

Run only the topology prepass:

```sh
./build/centaur --rewrite-topology file.cir protected-node ...
```

Protected nodes are observed terminals; the topology pass avoids removing or
contracting them.

## Topology Rewrites

Topology rewrites operate on the circuit graph before symbolic MNA. They are
symbolic: resistor values such as `R1` and `R2` are preserved and combined into
expressions such as `(par R1 R2)` and `(add R1 R2)`.

Current rules:

- parallel resistors with the same two terminals become one resistor with
  `(par ...)`
- series resistors through an unprotected degree-2 node become one resistor
  with `(add ...)`
- shorted resistors are removed
- unprotected independent `0 V` sources are removed by merging their two nodes
- dangling resistor branches ending at unprotected nodes are removed
- a resistor in series with an ideal current source is removed and the source is
  reconnected across the branch
- a resistor in parallel with an ideal voltage source is removed
- a voltage source behind a series resistor and loaded by a shunt resistor is
  replaced by its Thevenin equivalent (source transformation), when neither
  of its nodes is observed

The solve path is query-aware. Explicit `--voltage` queries protect their nodes;
explicit `--current`, `--power`, and `--seen-resistance` queries protect their
components. This lets Centaur simplify the circuit for a `Vab` query while still
keeping a resistor if the user asks for that resistor current.

Example:

```sh
./build/centaur --explain --rewrite-topology examples/exercise_3_28.cir a 0
```

The topology summary reports two current-source series resistor removals and
one voltage-source parallel resistor removal. For ladder-style reductions,
`--explain` also prints each topology rewrite step:

```sh
./build/centaur --explain --rewrite-topology examples/exercise_3_41.cir a 0
```

Example trace line:

```text
series-resistors: R4 inner tail 4 + R8 tail right 8 through tail -> Rser2 inner right (add 4 8)
```

Source transformation is what keeps ladder-like circuits readable. Solved as
one system, a symbolic ladder's output is a ratio of polynomials whose size
grows exponentially with the number of stages. Reduced stage by stage, the
way it is done by hand, it is a nest of dividers:

```sh
./build/centaur --solve examples/symbolic_ladder.cir --voltage n3 0
./build/centaur --thevenin examples/symbolic_ladder.cir n3 0
```

Output:

```text
V n3 0: (vdiv (vdiv (vdiv Vin Ra1 Rb1) (add Ra2 (par Ra1 Rb1)) Rb2) (add Ra3 (par Rb2 (add Ra2 (par Ra1 Rb1)))) Rb3)
Vth n3 0: (vdiv (vdiv (vdiv Vin Ra1 Rb1) (add Ra2 (par Ra1 Rb1)) Rb2) (add Ra3 (par Rb2 (add Ra2 (par Ra1 Rb1)))) Rb3)
Rth n3 0: (par Rb3 (add Ra3 (par Rb2 (add Ra2 (par Ra1 Rb1)))))
```

## Expression Language

Expressions use s-expressions:

```text
(add a b)
(sub a b)
(mul a b)
(div a b)
(neg a)
(inv a)
(par R1 R2 ...)
(vdiv Vin Rtop Rbot)
(zc C1)
(zl L1)
```

The rewrite rules include algebraic identities, parallel impedance forms,
voltage-divider recognition, capacitor/inductor impedance forms, RC low-pass
forms, and a common-source gain idiom.

Constraint queries are ordinary expressions:

```text
(eq (par 10000 20000 R) 12000)
(eq Rth 12000)
(eq (inv Rth) 1.75)
(le (div (sub 15 12) (add R 0.3)) 2)
(lt (current Rlimit) 2)
```

## Textbook Examples

The `examples/` directory includes checked examples from Schaum Basic Circuit
Analysis:

```sh
./build/centaur --solve examples/exercise_3_20.cir \
  --current R10 --current R25 --voltage top n15

./build/centaur --solve examples/exercise_3_26.cir \
  --voltage v1 0 --current R16 --current Fdep

./build/centaur --solve examples/exercise_3_28.cir \
  --voltage a 0 --current R9 --current R13

./build/centaur --solve-rth-for examples/exercise_3_35.cir \
  a 0 R '(eq Rth 12000)'

./build/centaur --solve-rth-for examples/exercise_3_36.cir \
  a 0 R '(eq (inv Rth) 1.75)'

./build/centaur --solve-constraint examples/exercise_3_57.cir R

./build/centaur --solve-constraint examples/exercise_3_58.cir R

./build/centaur --solve examples/exercise_3_59.cir \
  --power R2 --power R4 --power R6

./build/centaur --solve examples/exercise_3_60.cir --voltage a 0

./build/centaur --solve examples/exercise_3_60.cir \
  --voltage bottom_left bottom_mid

./build/centaur --solve examples/exercise_3_62.cir --voltage n5 n6

./build/centaur --solve examples/exercise_3_63.cir --current R2

./build/centaur --solve examples/exercise_3_64.cir \
  --voltage out_plus out_minus

./build/centaur --solve-constraint examples/exercise_3_65.cir I1
./build/centaur --solve-constraint examples/exercise_3_65.cir I2
./build/centaur --solve-constraint examples/exercise_3_65.cir I3
./build/centaur --solve-constraint examples/exercise_3_65.cir I4

./build/centaur --solve examples/exercise_3_66.cir --current V_I

./build/centaur --solve examples/exercise_3_67.cir --voltage out_top 0

./build/centaur '(par (add 4 4) 4)'

./build/centaur --solve-constraint examples/exercise_3_69.cir R

./build/centaur --thevenin examples/exercise_3_70.cir a 0

./build/centaur --solve-constraint examples/exercise_3_71.cir R

./build/centaur --solve-constraint examples/exercise_3_72.cir R

./build/centaur '(par (add (par 24 48) 24) 10)'

./build/centaur '(par (add (par 6 12) (par 10 40)) (add 6 2))'

./build/centaur --explain --rewrite-topology examples/exercise_3_75.cir a 0

./build/centaur --thevenin examples/exercise_3_75.cir a 0

./build/centaur --thevenin examples/exercise_3_76.cir a 0

./build/centaur --thevenin examples/exercise_3_77a.cir in 0

./build/centaur --thevenin examples/exercise_3_77b.cir in 0

./build/centaur --solve examples/exercise_3_78.cir --current R4 --current R6 --current R8 --current R12

./build/centaur --solve examples/exercise_3_79.cir --current R8 --current R12 --current R16 --current R24

./build/centaur --solve examples/exercise_3_80.cir --current R24_i1 --current R24_i2 --current R8_i3 --current R24_i4 --current R20_i5

./build/centaur --solve-constraint examples/exercise_3_81.cir R1

./build/centaur --solve-constraint examples/exercise_3_81.cir R2

./build/centaur --solve examples/exercise_3_82.cir --current R1

./build/centaur --solve examples/exercise_3_83.cir --current R10

./build/centaur --solve-constraint examples/exercise_3_84.cir R

./build/centaur --solve examples/exercise_3_85.cir --current R40

./build/centaur --solve-constraint examples/exercise_3_86.cir Vs

./build/centaur --solve examples/exercise_3_87.cir --current R70 --power Fdep

./build/centaur --solve examples/exercise_3_88.cir --voltage out 0

./build/centaur --solve examples/exercise_3_89a.cir --current Vload

./build/centaur --solve examples/exercise_3_89b.cir --current Rload

./build/centaur --solve examples/exercise_3_89c.cir --current Rload

./build/centaur --solve examples/exercise_3_90.cir --current R30
```

These are also covered by CTest.

## Project Direction

Near-term work:

- add more source-control forms, including current-controlled voltage sources
- generalize constraints to multiple variables with a solver backend and
  verified observable lowering
- use symbol dimensions beyond checking: units in results, and idiom
  recognition that knows a voltage from a resistance
- extend the frontend toward impedance-domain `Z` circuits
- integrate `c-spice` as an optional parser/simulation frontend
- grow the textbook regression suite into a rule-discovery harness
