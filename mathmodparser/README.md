# mathmodparser — bytecode/VM rewrite of the MathMod fparser core

`mathmodparser` is **the** MathMod expression engine: a **single
bytecode/VM engine** — one program format, one executor, one divergence
concept. Every calculation — viewer and ray tracer — runs on mmp.
It exists to be maintainable and
debuggable.

## Files

| file             | contents                                                   |
|------------------|------------------------------------------------------------|
| `mmp.h`          | public API: `mmp::Parser<T>` facade + error enums          |
| `mmp_internal.h` | `ParserData`, `MmpProgram`, instruction set, parser class  |
| `mmp_ops.h`      | numeric operations (exact MathMod semantics) |
| `mmp_parse.cc`   | driver TU: includes the parse sections; keeps `df()` + the top-level parse and the explicit instantiations |
| `mmp_vm.cc`      | driver TU: includes the VM sections + the explicit instantiations |
| `impl/mmp_vm_arena.h`   | VM run state: instrumented counter, scratch arena, computed stack depth, run context, slot addressing |
| `impl/mmp_vm_exec.h`    | execution core: the dispatch loop (`mmpExecuteBody`), divergence partitioning, loops, if()/eval() |
| `impl/mmp_vm_program.h` | linked sub-parsers: back-link detection + deep-copy bookkeeping |
| `impl/mmp_vm_api.h`     | `Parser<T>` facade: construction/copy, Parse, Eval, stack/slot management |
| `impl/mmp_vm_batch.h`   | batched entry points: `mmpRunBatch`, `Eval2`/`Eval4` |
| `impl/mmp_parse_tables.h` | builtin function table, complex traits, builtin lookup |
| `impl/mmp_parse_grammar.h` | `ExprParser` core: construction, identifiers, emission helpers, grammar rules |
| `impl/mmp_parse_expr.h`    | element parsing: compile-time binop fusion, identifier resolution, call arguments, literals, elements |
| `mmp_bridge.h`   | `MPParser` / `MPParserC` — the app wrapper + batch-mode key |
| `tests/mmptest.cc` | self-consistency + golden-fingerprint harness            |
| `tests/mmp_golden.txt` | golden fingerprints (266 components) — the regression gate |

### Source layout (why `impl/` is included, not compiled)

The two big implementation files were split into single-responsibility
sections under `impl/`, but each section is a **header included by its
driver `.cc`**, not a separate translation unit. That is deliberate:

* `Parser<T>` / `ExprParser<T>` are compiled through **explicit
  instantiation** (`template class Parser<double>;` …) in the driver —
  splitting member definitions across TUs would break that model.
* One TU keeps the **cross-section helpers inlinable** (the dispatch
  body, slot helpers, arena access): the reorganization is a pure
  code-organization change with zero performance impact (verified — the
  compiled test binary is byte-identical and the golden fingerprints
  match).

So "edit the VM loop" means opening `impl/mmp_vm_exec.h`, "edit the
facade" means `impl/mmp_vm_api.h`, and so on — each section carries a
banner explaining its responsibility.

## Architecture (the whole design in one paragraph)

`Parse` runs a recursive-descent parser over the MathMod dialect and
emits **flat bytecode directly** (no AST layer). Every evaluation —
scalar (`Eval`), batched (`Eval2`/`Eval4`) — runs the **same virtual
machine** `mmpExecute` over a column-major operand stack (`stack[row*n +
col]`). There is no second evaluation path that can drift apart.

### Divergence: column partitioning (fork), not peel machinery

The operand stack is a set of rows, one per batch column. At a batched
`if()` whose condition is not uniform across columns (`Eval4` mode), the
columns are **partitioned** into the two branch groups; each group runs
its branch — from the branch target, on its copied operand-stack rows —
**to the end of the enclosing program scope** as one vectorized recursive
`mmpExecute` call, and the results are merged back per column. Because
the groups are disjoint, the total work of a divergent region stays
linear in (columns × program depth); there are no resume points,
snapshots, guards, frozen sets or exclusion sets to reason about.
`Eval2` keeps the abort semantics: a divergent `if()` aborts the
batch with status 5.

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
  (LET prefixes re-bind per recursion level — inline-environment
  semantics). The call's value is the **top row** of
  the nested run (an expression may leave leftover rows — psh() chains).
* linked sub-parsers — `I_PCALL`: same structure, running the sub's own
  program with the sub's own slot storage; an unparsed sub evaluates to
  0, a set sub error code is copied and the call aborts with 0.
* raw C functions — `I_RAW`: called per column with a dense argument
  array.

### Built-in derivative: `df(f, k[, h])`

Scripts used to hand-roll finite differences for every script function
(`DFxu=((Fx(u+du,v,t)-Fx(u,v,t))/du)`). `df` replaces that block:

* `df(Fx, 1)` → ∂Fx/∂(1st parameter) at the CALLER's current variable
  values (`df(Fx, 2)` → ∂/∂(2nd parameter), …); `f` may be a linked
  sub-parser (Funct) or a raw C function.
* **Central difference** `(f(+h) − f(−h))/(2h)` — ~2 orders of magnitude
  more accurate than the forward differences scripts use, at the same
  cost (2 evaluations).
* Default step `h = 1e-6 · max(1, |arg|)` per column (scale-aware);
  an optional third argument overrides it with any expression.
* Implementation: a new `I_DERIV` opcode runs the sub program twice over
  the same batch columns (±h on the k-th argument) — vectorizes for free
  in Eval2/Eval4. Real-only (hidden in complex parsers).
* **Name-collision rule:** the built-in yields to a linked sub-parser or
  raw function named `df` (the collection's Lattice models use `df` as an
  ordinary function name and keep resolving as calls).

### Short-arity sub-parser calls

Linked sub-parser calls may now pass FEWER arguments than the sub's
parameter list: `f(a, b)` on a `(x,y,z,t)` function binds `a→x`, `b→y`
and the trailing parameters evaluate to 0. Full-arity calls are
unchanged; too many arguments is still ILL_PARAMS_AMOUNT. The call opcode
carries the ACTUAL argument count and the VM zero-fills the unbound
parameter rows.

### Compile-time numeric compatibility

Literal exponents expand at compile time: eligible integer exponents become the DUP/SQR/MUL(+INV) powi
chain, complex/never-negative bases become the `exp(n*log(x))` tail,
everything else the checked pow. `e^x`/`2^x` fold to exp/exp2. The
chained-comparison quirk (`1<x<2` → `((1<x)<2)`), the GT/GE
operand fold, epsilon-tolerant comparisons, `fp_truth = |x| >= 0.5`,
`psh()` returning 1, the psh-row collapsing and the batch status
protocol (6 success / 5 divergence / 7 overflow / 0-3 domain errors)
are all reproduced.

## Debugging

Build any TU with `-DMMP_DEBUG` and the VM/facade print:

* the compiled program (op names + literal values) after `Parse`;
* every `I_PCALL` (args, resumed SP, sub result);
* every `psh()` write and `get()` read (address, value, ip).

`-DMMP_BOUNDS` adds an operand-stack tripwire that prints
(ip, opcode, SP, computed maxDepth) if a run grows past the computed
stack depth — the first place to look if a model misbehaves.

## Test harness

The harness (`tests/mmptest.cc`) checks **self-consistency** (the batch
paths must reproduce the scalar path exactly) plus the **golden
fingerprints** over the full collection:

```
cd mathmodparser/tests
clang++ -std=c++17 -O2 -I../.. -o /tmp/mmptest mmptest.cc \
      ../mmp_parse.cc ../mmp_vm.cc
/tmp/mmptest A      # expression suite: scalar vs Eval4 over samples
/tmp/mmptest A2     # complex suite: scalar vs Eval4
/tmp/mmptest R      # raw C functions (the Import mechanism's built-ins)
/tmp/mmptest D      # df() derivative built-in + short-arity calls
/tmp/mmptest M /path/to/mathmodcollection.js [ModelName]
/tmp/mmptest GC /path/to/mathmodcollection.js   # capture golden fingerprints
/tmp/mmptest GV /path/to/mathmodcollection.js   # verify against the golden
```

Part M evaluates every Iso3D model through the application pipeline
(8-var main parsers, 4-var Funct sub-parsers, shared slots, app-const
replica) and compares batched `Eval4` against the **mmp scalar** value
per point — they must be bit-identical.

**Golden fingerprints (GC/GV)**: per model/component, FNV-64 hashes of
the exact bit patterns of (a) the scalar grid evaluation (value + error
code per point) and (b) the Eval4 batched results (per-batch status +
result bits), stored tab-separated in `tests/mmp_golden.txt`. GC
rewrites it, GV verifies (`mismatch=0 missing=0` is the acceptance
gate).

Harness env hooks: `MMP_MAXD` (override the MAXD const/slider for
recursion-depth bisection), `MMP_FXYZ_SUBST` (replace every component's
Fxyz expression for part bisection).

## Verification status (2026-12-17, with df() + short-arity calls)

* Part A: diff=0 (scalar vs Eval4, 992 points).
* Part A2 (complex): diff=0 (scalar vs Eval4).
* Part R (raw functions): 640/640 exact (scalar reference, batched
  Eval4 + Eval2, two consecutive calls with different data).
* Part D (df + short arity + fusion guard): 27/27 — sub-parser and raw-function
  derivatives vs analytic values (quadratics exact; trig within the
  central-difference error; raw constants within FD cancellation ~1e-8),
  explicit step, df inside bigger expressions, fewer-param subs, Eval4
  bit-exact vs scalar, parse errors, complex gating; short-arity calls
  bit-exact vs the expanded reference (scalar + Eval4); binop-fusion
  control-flow guard regressions (u+if() true/false paths, if inside a
  PCALL argument, VADD/ADDL fusions still intact).
* Part M (187 Iso3D models): **batched Eval4 bit-identical to mmp
  scalar on every model** (0 bad points; 3 models abort the whole batch
  on legitimately-erroring grids — abortOK). The Lattice models (linked
  `df` functions) parse and build as before (built-in yields to the
  linked name).
* Golden gate: GV checked=266, mismatch=0, missing=0 — the new features
  are purely additive; no collection model uses the corrupted fusion
  pattern, so the guard fix changed no collection value either. (The
  Apples_on_Moebius script now evaluates bit-identically to the
  pre-fusion MathMod-13.0 rendering: X[0.4867, 0.7138]
  Y[-0.1195, 0.1185] Z[-0.127, 0.1255].)

## App integration (mmp-only)

`mathmodparser/mmp_bridge.h` (`MPParser` / `MPParserC`) wraps
`mmp::Parser<double>` / `mmp::Parser<complex<double>>` with the API
subset MathMod uses. Parsers resolve lazily at first use. The only
per-script key is:

* `"Eval2": true` → batched call sites use `Eval2()` instead of the
  default `Eval4()` (`mmpswitch::setBatchMode` / `useEval2`).

The key is read where scripts are ingested (`ui_modules/
drawingoptions.cpp`) and where the ray-tracer scene is built
(`ui_modules/raytracerbridge.cpp`).

## Performance reference (Apple Silicon, -O2)

Grid capped at 64 per axis (262,144 pts/component).

### Eval4 — the application's heavy path

| model      | **mathmodparser Eval4**          |
|------------|-----------------------------|
| AGSB       | 120.5 ms — completes divergent regions correctly |
| Indra ×2   | 442.3 ms                    |
| Mandelbulb | 18.0 ms — completes         |

### Eval2 (abort-on-divergence semantics)

| model      | mathmodparser Eval2 |
|------------|----------------|
| AGSB       | 15.2 ms        |
| Indra ×2   | 64.2 ms        |
| Mandelbulb | 2.6 ms         |

### Scalar Eval (UI/preview path) — after the single-lane optimization

| model      | mathmodparser scalar |
|------------|-----------------|
| AGSB       | ~337 ms         |
| Indra ×2   | ~2.3 s          |
| Mandelbulb | ~98 ms          |

Early measurements of the mmp scalar path showed a 2.5–2.7×
performance gap. Diagnosis: (a) per-instruction column-loop
overhead (the runtime column count prevented constant folding even for
one column) and (b) per-call / per-recursion heap traffic (variable
normalization copy, per-eval identity-map vectors, per-call
maps/registers). Fixed INSIDE the single executor — no second
evaluation path:

* `mmpExecuteBody<T, Single>` — the executor templated on the
  single-column case: `n` becomes the compile-time constant 1, every
  column loop folds to straight-line code and the row arithmetic
  strength-reduces. `mmpExecute` dispatches on the column count; fork
  sides of width 1 automatically take the fast instantiation.
* Zero-copy scalar `Eval`: the caller's dense array is used directly as
  the column-major view; column maps and inline registers are persistent
  thread-local buffers. Batch entry points likewise reuse persistent
  buffers (no allocation after warm-up).
* The per-eval / per-sub-call identity column maps became reusable
  thread-local vectors (LIFO usage pattern).

## Batch-performance work: profile-driven optimizations (2026-12-15/16)

An instrumented profile (`-DMMP_COUNT_INSTR` builds + harness mode `Q`:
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

**Control-flow guard (bug fix 2026-12-17):** the tail inspection must
never fuse across an `if()` emitted while parsing the right operand —
the tail then belongs to the else-branch, and fusing destroyed the
branch and stranded the binop inside it (`"A(u,v+if(...),t)"` silently
lost the addition — the Apples_on_Moebius star-shape rendering bug).
`tryFuseBin` now receives the program length from before the RHS was
parsed and refuses to fuse when any `I_JZ`/`I_JMP` appears in that
range.

Measured cumulative effect vs the pre-optimization baseline
(Q mode, 64³ grids):

| model | Eval4 before → after | Eval2 before → after | scalar before → after |
|---|---|---|---|
| AGSB | 146.3 → **120.5 ms** (-18%) | 18.3 → **15.2 ms** (-17%) | ~390 → ~383 ms |
| Indra ×2 | 550.8 → **442.3 ms** (-20%) | 79.3 → **64.2 ms** (-19%) | 2717 → **2261 ms** (-17%) |
| Mandelbulb | 21.6 → **18.0 ms** (-17%) | 3.6 → **2.6 ms** (-28%) | ~108 → ~107 ms |

Instruction counts dropped 11–22% (AGSB scalar 1133 → 882 instr/pt;
Indra 7150 → 5770).

## Known gaps / next steps

* `Eval2Run`-style internal entry points are not exposed (the app does
  not use them).
* Possible future optimization inside the single executor (persistent
  arenas per fork depth, tighter column loops) without architectural
  change — current parity leaves headroom.