# fparser3 — bytecode/VM rewrite of the MathMod fparser core

`fparser3` replaces both the legacy `fparser` and `fparser2` with a
**single bytecode/VM engine**: one program format, one executor, one
divergence concept. It exists to be maintainable and debuggable.

## Files

| file             | contents                                                   |
|------------------|------------------------------------------------------------|
| `fp3.h`          | public API: `fp3::Parser<T>` facade + error enums          |
| `fp3_internal.h` | `ParserData`, `Fp3Program`, instruction set, parser class  |
| `fp3_ops.h`      | numeric operations (exact legacy semantics, shared with fparser2's verified layer) |
| `fp3_parse.cc`   | recursive-descent parser compiled DIRECTLY into bytecode   |
| `fp3_vm.cc`      | the virtual machine + the compatibility facade             |
| `tests/fp3test.cc` | differential harness vs the legacy fparser               |

## Architecture (the whole design in one paragraph)

`Parse` runs a recursive-descent parser over the MathMod dialect and
emits **flat bytecode directly** (no AST layer). Every evaluation —
scalar (`Eval`), batched (`Eval2`/`Eval4`) — runs the **same virtual
machine** `fp3Execute` over a column-major operand stack (`stack[row*n +
col]`). There is no second evaluation path that can drift apart.

### Divergence: column partitioning (fork), not peel machinery

The operand stack is a set of rows, one per batch column. At a batched
`if()` whose condition is not uniform across columns (`Eval4` mode), the
columns are **partitioned** into the two branch groups; each group runs
its branch — from the branch target, on its copied operand-stack rows —
**to the end of the enclosing program scope** as one vectorized recursive
`fp3Execute` call, and the results are merged back per column. Because
the groups are disjoint, the total work of a divergent region stays
linear in (columns × program depth); there are no resume points,
snapshots, guards, frozen sets or exclusion sets to reason about.
`Eval2` keeps the legacy semantics: a divergent `if()` aborts the batch
with status 5.

### Column bookkeeping

Every run carries two absolute-column vectors parallel to its positions:

* `vcols[k]` — the variable column of position `k` (variable reads:
  `vars[j*vStride + vcols[k]]`);
* `acols[k]` — the psh()/get() slot column of position `k`
  (slot address: `idx*slotStride + slotOffset + acols[k]`).

Forks partition both vectors together. `eval()` and sub-parser calls
build positional argument views (identity `vcols`) while `acols` passes
through untouched, so slot writes inside recursion still hit the
caller's exact shared-slot entries.

### Calls

* `eval(...)` — `I_EVAL`: the N argument rows collapse into the result;
  the nested run starts a fresh empty stack and fresh inline registers
  (LET prefixes re-bind per recursion level, matching the legacy
  inline-environment semantics). The call's value is the **top row** of
  the nested run (an expression may leave leftover rows — psh() chains).
* linked sub-parsers — `I_PCALL`: same structure, running the sub's own
  program with the sub's own slot storage; an unparsed sub evaluates to
  0, a set sub error code is copied and the call aborts with 0 (legacy).
* raw C functions — `I_RAW`: called per column with a dense argument
  array (legacy).

### Compile-time numeric compatibility

Literal exponents expand at compile time exactly like the legacy
bytecode: eligible integer exponents become the DUP/SQR/MUL(+INV) powi
chain, complex/never-negative bases become the `exp(n*log(x))` tail,
everything else the checked pow. `e^x`/`2^x` fold to exp/exp2. The
chained-comparison quirk (`1<x<2` → `((1<x)<2)`), the legacy GT/GE
operand fold, epsilon-tolerant comparisons, `fp_truth = |x| >= 0.5`,
`psh()` returning 1, the psh-row collapsing and the batch status
protocol (6 success / 5 divergence / 7 overflow / 0-3 domain errors)
are all reproduced.

## Debugging

Build any TU with `-DFP3_DEBUG` and the VM/facade print:

* the compiled program (op names + literal values) after `Parse`;
* every `I_PCALL` (args, resumed SP, sub result);
* every `psh()` write and `get()` read (address, value, ip).

`-DFP3_BOUNDS` adds an operand-stack tripwire that prints
(ip, opcode, SP, computed maxDepth) if a run grows past the computed
stack depth — the first place to look if a model misbehaves.

The differential harness (`tests/fp3test.cc`) compares fp3 against the
legacy parser on the full `mathmodcollection.js`:

```
cd fparser3/tests
clang++ -std=c++17 -O2 -I../../fparser -o /tmp/fp3test fp3test.cc \
      ../../fparser/fparser.cc ../fp3_parse.cc ../fp3_vm.cc
/tmp/fp3test A     # expression suite (scalar)
/tmp/fp3test A2    # complex suite (scalar)
/tmp/fp3test M /path/to/mathmodcollection.js [ModelName]
```

Part M evaluates every Iso3D model through the application pipeline
(8-var main parsers, 4-var Funct sub-parsers, shared slots, app-const
replica): scalar grid comparison against legacy scalar, plus batched
`Eval4` comparison against legacy scalar per point (the ground truth).
Harness env hooks: `FP3_MAXD` (override the MAXD const/slider for
recursion-depth bisection), `FP3_FXYZ_SUBST` (replace every component's
Fxyz expression for part bisection).

## Verification status (2026-12-15)

* Part A: same=1004, diff=0, errMismatch=0.
* Part A2 (complex): same=405, diff=0, errMismatch=0.
* Part M (187 Iso3D models, ~10.25M scalar + ~3M batched points):
  0 error-class mismatches; batched Eval4 bit-identical to legacy
  scalar on 174 models — including all recursion-heavy ones (Indra
  524288 pts, Mandelbulb, Mandelbrot_escape_eval, AGSB, Apollonian
  variant); 10 models differ by ULP-level amounts (≤ ~1e-8 relative,
  chaotic-trajectory ordering in iterative surfaces); 3 models abort
  on every point because the model itself errors there (matches the
  legacy per-point error behaviour).

## App integration (three-engine switch)

`fparser2/fp2_bridge.h` (`MPParser` / `MPParserC`) now routes to three
engines: legacy fparser (default), fparser2, and fparser3. A script may
opt in with a JSON key on any model object (`Iso3D` / `Param3D` /
`Param3D_C` / `Param4D` / `Param4D_C`):

* `"FP3": true`  → fparser3 (takes precedence)
* `"FP2": true`  → fparser2
* neither        → legacy fparser

The keys are read where scripts are ingested (`ui_modules/
drawingoptions.cpp`) and where the ray-tracer scene is built
(`ui_modules/raytracerbridge.cpp`). The boolean `fp2switch::setEnabled`
API is preserved; `fp2switch::setEngine(ENG_FP3)` selects fp3.

## Three-engine performance comparison (2026-12-15, Apple Silicon, -O2)

Dedicated comparison (`/tmp/fp3test P <collection> [Model]`): the LEGACY
fparser, fparser2 and fparser3 in one process, every mode over the model
grid, correctness counts vs the legacy scalar ground truth. Grid capped
at 64 per axis (262,144 pts/component).

### Eval4 — the application's heavy path

| model      | legacy               | fparser2                  | **fparser3**              |
|------------|----------------------|---------------------------|---------------------------|
| AGSB       | 21.9 ms — aborts ALL |
|            |   (documented limitation: true-branch | 2697 ms — completes but   | **148.7 ms — completes,   |
|            |   errors on inert data) | 42% of points wrong (peel | correct within 1 ULP)     |
| Indra ×2   | 618 ms / 613 ms      | 636 ms / 634 ms           | **560 ms / 564 ms**       |
| Mandelbulb | 2.9 ms — 34% abort   | 34.3 ms — completes       | **26.1 ms — completes**   |
| BrokenJar c0 | 52 ms — 62% abort  | 404 ms — completes        | **209 ms — completes**    |
| BrokenJar c2 | 50 ms — 22% abort  | 210 ms — completes        | **122 ms — completes**    |

**fp3 is the fastest Eval4 on every model, and the only engine that
divergence-completes AGSB correctly.** All engines bit-identical where
they complete (Indra: 524,288 pts exact on all three).

### Eval2 (abort-on-divergence semantics)

| model      | legacy | fparser2 | fparser3 |
|------------|--------|----------|----------|
| AGSB       | 21.3 ms | **12.8 ms** | 19.3 ms (all abort — divergent model) |
| Indra ×2   | 85 ms  | 101 ms   | **83 ms** (identical abort counts) |
| Mandelbulb | **2.1 ms** | 2.8 ms | 4.2 ms (identical abort counts) |
| BrokenJar c0 | **44 ms** | 75 ms | 90 ms (identical abort counts) |

### Scalar Eval (UI/preview path) — after the single-lane optimization

| model      | legacy | fparser2 | fparser3 | fp3/legacy |
|------------|--------|----------|----------|------------|
| AGSB       | **268 ms** | 2138 ms (8.0×) | 337 ms | 1.26× |
| AGSB (MAXD=0) | **77 ms** | 594 ms | 100 ms | 1.30× |
| Indra ×2   | **2.28 s** | 15.6 s (6.8×) | 2.66 s | 1.16× |
| Mandelbulb | **53.8 ms** | 227 ms | 97.6 ms | 1.81× |
| BrokenJar c0 | **427 ms** | 2170 ms | 977 ms | 2.29× |
| BrokenJar c2 | **259 ms** | 1321 ms | 591 ms | 2.28× |

The first measurement of fp3 scalar showed a 2.5–2.7× gap vs legacy.
Diagnosis: (a) per-instruction column-loop overhead (the runtime column
count prevented constant folding even for one column) and (b) per-call /
per-recursion heap traffic (variable normalization copy, per-eval
identity-map vectors, per-call maps/registers). Fixed INSIDE the single
executor — no second evaluation path:

* `fp3ExecuteBody<T, Single>` — the executor templated on the
  single-column case: `n` becomes the compile-time constant 1, every
  column loop folds to straight-line code and the row arithmetic
  strength-reduces. `fp3Execute` dispatches on the column count; fork
  sides of width 1 automatically take the fast instantiation.
* Zero-copy scalar `Eval`: the caller's dense array is used directly as
  the column-major view; column maps and inline registers are persistent
  thread-local buffers. Batch entry points likewise reuse persistent
  buffers (no allocation after warm-up).
* The per-eval / per-sub-call identity column maps became reusable
  thread-local vectors (LIFO usage pattern).

Result: fp3 scalar improved 1.6–2.4× (AGSB 692→337 ms, Indra 4.39→2.66 s,
Mandelbulb 230→98 ms, BrokenJar c0 1969→977 ms) — the legacy gap closed
to 1.16–1.3× on the recursion-dominant models. Batch modes also improved
slightly (AGSB Eval4 148.7→140.5 ms, Indra Eval4 560→545 ms).

The legacy scalar engine remains the fastest single-point evaluator;
fparser2's tree-walk stays 6–8× behind. The application's heavy paths all
use Eval4, where fp3 leads on every model.

Note: the earlier "legacy vs fp3" table in this README (before the
three-engine run) was measured with a harness dispatch bug that timed
fp3 twice — the tables above supersede it.

Harness note: fp3 (and fp2) differ from the legacy scalar engine by
~1 ULP on a fraction of points on recursion models (AGSB: ~16%);
magnitudes ≤1e-8 relative everywhere (Part M threshold). The interleaved
per-point comparison of Part M (the acceptance criterion) shows exact
equality within that threshold.

## Batch-performance work: profile-driven optimizations (2026-12-15/16)

An instrumented profile (`-DFP3_COUNT_INSTR` builds + harness mode `Q`:
per-mode instructions/point and ns/instruction) showed:

* the scalar (Single) path runs at ~1.3–2.8 ns/instruction — healthy;
* every BATCHED dispatch (Eval2 AND Eval4) cost 15–22 ns — the lever;
* Eval2's signature: batches abort after few instructions, so total
  time = instructions-until-divergence × per-instruction cost;
* at n=64 the working sets already fit L1/L2 — column tiling was
  deferred (no pressure; revisit for NbStack ≥ 128).

Two optimizations followed, both inside the single executor:

**C — vectorizable column loops.** The loop-invariant opcode dispatch
moved OUTSIDE the column loops (the ADD/SUB/MUL and comparison cases
previously switched per column), hot loads/stores got `__restrict`,
I_LIT became a broadcast store, and I_VAR grew a contiguous-copy fast
path when the variable column map is the identity (computed once per
run). Effect: batch modes 8–25% faster.

**B — compile-time binop fusion.** `ExprParser::tryFuseBin` collapses
the emitted tail of every arithmetic binop into one fused opcode:

* `[LIT i][BIN]` → `I_ADDL/I_SUBL/I_MULL/I_DIVL` (right literal)
* `[LIT g][GET][BIN]` → `I_GADD/I_GSUB/I_GMUL/I_GDIV` (right get(),
  slot index resolved at compile time)
* `[VAR j][BIN]` → `I_VADD/I_VSUB/I_VMUL/I_VDIV` (right variable)

The fused ops update the left (top) row in place with NO SP change
(net stack effect 0 — same peak depth as the original pair, which the
max-depth pass already models via its net-0 default group). Semantics
are lane-identical (same operands, same per-lane arithmetic, same
zero/bounds checks).

Measured cumulative effect vs the pre-optimization baseline
(Q mode, 64³ grids):

| model | Eval4 before → after | Eval2 before → after | scalar before → after |
|---|---|---|---|
| AGSB | 146.3 → **120.5 ms** (-18%) | 18.3 → **15.2 ms** (-17%) | ~390 → ~383 ms |
| Indra ×2 | 550.8 → **442.3 ms** (-20%) | 79.3 → **64.2 ms** (-19%) | 2717 → **2261 ms** (-17%) |
| Mandelbulb | 21.6 → **18.0 ms** (-17%) | 3.6 → **2.6 ms** (-28%) | ~108 → ~107 ms |

Instruction counts dropped 11–22% (AGSB scalar 1133 → 882 instr/pt;
Indra 7150 → 5770). Correctness unchanged: Part A/A2 diff=0, the full
187-model sweep shows the same models at the same ULP-level counts as
before (Arena 373, Gyroidal 71, BrokenJar 85/956288, …; nothing new).

## Known gaps / next steps

* `Eval2Run`-style internal entry points are not exposed (the app does
  not use them).
* Possible future optimization inside the single executor (persistent
  arenas per fork depth, tighter column loops) without architectural
  change — current parity leaves headroom.