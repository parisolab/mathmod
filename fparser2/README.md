# fparser2 — clean-room rewrite of the MathMod fparser core

**Status: Phases 1 + 2 + 3 complete** — scalar-compatible core + batched
Eval2/Eval4 evaluation + differential test harness + application integration
with a per-script engine switch (`"FP2": true` in a model's Iso3D/Param3D
JSON object routes that script's parsers to fparser2; see
`fp2_bridge.h`).

## Why

The legacy parser fuses parsing, an obfuscated bytecode-optimizer layer
(`fp_opcode_add.inc`), and a ~900-line VM loop (scalar + batched Eval2/Eval4
evaluation, slot management, error handling) into one monolith. That blocks
safe extension (new evaluator policies, batch semantics, ray-tracer
integration). fparser2 separates the concerns:

```
source text ──parse──▶ immutable AST ──evaluate──▶ value
                        (fp2_parse.cc)     (fp2_eval.cc — pluggable policies)
```

- **Explicit contexts** (variables, psh()/get() slots — own or shared,
  error sink, inline-variable environment, recursion/call targets) replace
  the VM's implicit state.
- **Builtin table as data** (`kBuiltins`), not switch-case folklore.
- **Compatibility facade** `fp2::Parser<T>` mirrors the API subset the app
  uses (`Parse`, `Eval`, `EvalC`, `AddConstant/AddUnit/AddFunction`,
  `AllocateStackMemory`, `SetSharedStackSave`, error accessors, epsilon),
  including legacy quirks, so migration can be incremental and
  A/B-tested.
- **Phase 2 (done)**: batched Eval2/Eval4 evaluation as an additional
  evaluator policy over the same AST (`Eval2`, `Eval4`, `Eval2Run` on the
  facade).
- **Phase 3 (done)**: app integration via `fp2_bridge.h` — `MPParser` /
  `MPParserC` wrappers hold either engine (resolved lazily at first use)
  and forward the legacy API subset; the global `fp2switch` flag is set
  from the script's `"FP2"` key at JSON ingestion (drawingoptions) and at
  ray-tracer scene build (raytracerbridge). Legacy and fparser2 are both
  compiled into the app, so the same script can be rendered under either
  engine for comparison.

## Files

| File | Role |
|---|---|
| `fp2.h` | Public API: enums (identical values to legacy), `BuiltinId`, `Parser<T>` facade, aliases `RealParser`/`ComplexParser`. |
| `fp2_ops.h` | Numeric ops mirroring legacy `fp_*` exactly: constants, real ops (custom pow/exp2/log2/log10/cbrt/hypot/int), complex ops (std-based trig/sqrt/exp/log; manual asin/.../pow/cbrt/mod; per-component floor/ceil/...; hybrid erf), epsilon-tolerant comparisons, scalarize-comparison rules, deg/rad. |
| `fp2_internal.h` | `Node<T>` (kind/aux/lit/kids), `ParserData<T>` (name tables, AST arena, slots), `ExprParser<T>` declaration. |
| `fp2_parse.cc` | Builtin table + recursive-descent parser mirroring the legacy `Compile*` chain: precedence, chained-comparison quirk (`1<x<2` → `((1<x)<2)`), unit suffixes, `e^x`/`2^x` folding, inline variables (`name := expr ;`, last-definition-wins), degree-mode angle wrapping, hex/exponent literals, legacy UTF-8 identifier bytes, exact error types/positions. |
| `fp2_eval.cc` | Tree-walking evaluator + facade implementation. Legacy error semantics: abort-with-0 everywhere except slot overflow (7); `eval()` recursion errors and sub-parser errors abort with 0; `psh()` returns 1; slots shared via `SetSharedStackSave`. Includes eval-time replicas of the legacy parse-time pow expansions (see "Compatibility" below). |
| `tests/difftest.cc` | Differential harness: Part A (real expression suite), Part A2 (complex suite), Part B (every Iso3D model of `mathmodcollection.js` through the exact app parser pipeline), Part C (batched Eval2/Eval4: status protocol, recursion/peel, slots), Part D (Eval4 peel continuation semantics: eval(...)+continuation, long prefixes, multi-level cascades vs scalar). |

## Build & test

```sh
cd fparser2/tests
clang++ -std=c++17 -O2 -I.. -I../../fparser \
    difftest.cc ../fp2_parse.cc ../fp2_eval.cc ../../fparser/fparser.cc \
    -o /tmp/difftest
/tmp/difftest        # A + A2 + B
/tmp/difftest A      # expression suites only
/tmp/difftest B      # collection models only
FP2_DEBUG_MODEL=<Name> /tmp/difftest B   # dump a model's built pipeline
```

## Compatibility results (current)

**Part A — real suite (≈1000 checks):** bit-identical except 4 checks at
≤1 ulp (legacy immediate-accumulation reorders `*/` chains — see deviations).
0 value diffs, 0 error-code mismatches, 0 parse mismatches.

**Part A2 — complex suite (≈400 checks):** bit-identical except 2 checks at
≤2 ulp. 0 diffs, 0 error mismatches.

**Part B — all 211 legacy-buildable Iso3D models of the collection,
13³-grid sampled inside each model box (≈460 000 point evaluations, full
app pipeline replica: 8-var main parsers, 4-var Funct sub-parsers, Funct
linking by substring, shared slots, const pipeline incl. `pi =
314159265/1e8`, `OpIndex`, `epsilon`, `CutWidth1`, sliders, space
stripping):**

| Outcome | Models |
|---|---|
| bit-identical | 64 |
| ≤ 8 ulp | 9 |
| reorder noise (≤ 1e-10 rel or ≤ 1e-12 abs) | 82 |
| semantic differences | **0** |
| parse / error-code mismatches | **0 / 0** |

Not covered: 24 models using `Import` (internal C++ functions — harness has
no access to the app's function table), 31 models whose box expressions are
not evaluable at the origin, complex/Param3D models (Part A2 covers the
complex op set; a Param3D sweep is a Phase-2 extension of Part B).

### The reorder-noise class is proven, not assumed

At the worst noise points (e.g. `Oloid`, degree-8 polynomial;
`Gyroidal_Tori` finite differences with c=1e-5), old and new were compared
against **exact rational arithmetic**: both implementations sit within a few
1e-15 of the exact value — the divergence is legacy's parse-time algebraic
reordering amplified by ill-conditioned expressions, not a semantic error.

## Documented deviation classes (deliberate)

1. **Comparison truthiness rewrites.** The legacy optimizer rewrites
   single-variable square comparisons — `x*x < N` → `!(x·1/(2√N))`,
   `x*x <= N` → `abs(x) <= √N` (constants folded into the bound). The
   truthiness form uses the 0.5 threshold instead of the comparison
   epsilon, so results differ within ~1e-12 of the boundary. Collection
   impact: 1 model (`Schwarz_P_Sphere`, 17/2197 sampled points, deep
   off-surface). Multi-variable forms (`x*x+y*y<16`) are NOT rewritten by
   legacy and match exactly. Replicating the obfuscated rule set was
   rejected as counterproductive; fparser2 evaluates natural semantics.
2. **Immediate-accumulation reordering** in `*`/`/` chains (legacy folds
   consecutive immediates and rewrites e.g. `5/x*y`): ≤1 ulp effects.
   Measured, bounded, not replicated.
3. **Replicated instead** (bit-exactness mattered, cheap to do faithfully):
   the powi expansion for literal integer exponents (multiplication chain +
   reciprocal; zero base → division-by-zero error 1), the `exp(n·log(x))`
   tail for complex / never-negative real bases (complex arg convention:
   `(-1)^0.5 → +i`), the complex epsilon default (1e-12), `-literal`
   folding into exponents. These live in `fp2_eval.cc` as eval-time
   policies (`fp2PowLiteralPath`), not parse-time bytecode magic.

## Phase 2 — batched Eval2/Eval4

`Eval2`/`Eval4`/`Eval2Run` are implemented as a column-vectorized policy
over the same AST, mirroring the legacy batch VM's observable contract
(source-verified, probe-verified):

- **Status protocol**: success returns `T(6)` (EVAL_NO_ERROR) and leaves
  `EvalError()==6`; div/mod/cInv/reciprocal-pole zero → error 1 + return
  `T(1)` (batch quirk — the scalar VM returns 0 there); sqrt/log/pow →
  2/3 + `T(0)`; asin/acos/atanh → 4 + `T(0)`; if-divergence (Eval2) → 5 +
  `T(5)`; slot overflow → 7 + `T(7)`; sub-run statuses translate at the
  eval()/sub-parser boundaries exactly like the legacy code.
- **Layouts**: point-major Vars (`vStride=1`) at top level, column-major
  for sub-runs; slot addressing `SStride·idx + SlotBase + col` with the
  parent's stride/base inherited through the whole call chain (shared-slot
  parity across linked parsers); tiling with the legacy formula
  `TileSize = 32768/(8·stackDepth)` (AST-computed depth) and single-tile
  segment runs when a colMap is present.
- **Eval4 peel (state-fork)**: the divergent false-branch columns are
  dispatched as one vectorized sub-run that RESUMES at the else-branch
  instruction with their live operand-stack rows packed through the
  column map — the pre-if() prefix is NOT re-executed (the legacy scheme
  re-ran the whole function per level). The sub-run carries the composed
  slot-column map (slotStride/slotOffset plumbing identical to Eval2) and
  an absolute vars-column map, so its psh()/get() and variable reads
  address exactly the parent's false columns. Peel bookkeeping is scoped
  to the trampoline pass (frame): the frame's hand-off writes the peeled
  columns' sub-run results into the parent's result row, so a function
  whose else branch continues AFTER the recursive eval() call (e.g.
  `eval(...)+1`) yields values identical to scalar evaluation — this fixes
  a continuation-clobbering bug inherited from the original re-execution
  design (legacy avoids the same shapes by falling back to scalar with
  status 5). Covered by harness Part D.
- **Flat bytecode VM** (`fp2_vm.cc`): the AST is compiled once at the end
  of `Parse()` into a flat instruction stream (post-parse mutators never
  touch the AST — literals are baked at parse time — so the program stays
  valid), and the batched engines execute it on a column stack
  `stack[(SP)*E + e]` with tight per-opcode column loops — the legacy
  VM's execution model, rebuilt cleanly. Literal-exponent powers expand
  at COMPILE time into the legacy DUP/SQR/MUL(+INV) chain; the tile size
  uses the exact compile-time max stack depth; temporaries come from a
  chunked bump arena (raw uninitialized 512 KB chunks) that is
  **thread_local and persistent across calls** (reset() reuses the
  chunks — no per-call malloc/free, cache-warm pages, the legacy
  engine's persistent-buffer model); argument slots are stack-buffered
  for arities ≤ 8. eval() self-recursion is **trampolined** inside the
  VM loop (return-context stack + operand-stack block free list) instead
  of one function call per level; single-tile non-divergent runs write
  results directly (no write-back copy). Operation order is unchanged,
  so every result stays bit-identical. Indra (mode `I`, 16 384 points):
  fp2 Eval4 went from 168 ms (AST-walk arena policy) to
  **38 ms — at or slightly ahead of the legacy flat VM (39 ms)** and
  3.9x faster than the legacy scalar fallback (147 ms). Sustained Eval2
  (FP2_E2_REPS bench): +15–20% vs legacy, down from +26%; per-class
  microbenchmarks show fp2 FASTER on arithmetic-heavy and if-heavy
  expressions, ~+10% on slot-dense ones and ~+40 ns fixed overhead on
  tiny scripts — the residual is diffuse. Profiling aids: `FP2_E2_REPS=N`
  (sustained Eval2 loop), `FP2_BENCH_ONLY=1` (skip scalar/Eval4
  sections), `-DFP2_VMCOUNT` (opcode counters).

  Mode `P` (`difftest P`) compares fp2 scalar `Eval()` vs batched `Eval2()`
  on collection Iso3D scripts over the script-defined per-component grids
  (`GridVal^3` points, the app's Iso3D model); `FP2_PERF_SCALE`,
  `FP2_PERF_MAXGRID` and `FP2_PERF_MODEL` control size/selection (Indra
  defaults to a 180-per-axis cap — its 840/680 collection grid is ~907M
  points; BrokenJar runs its full script grid). It times all three engines
  (Eval / Eval2 / Eval4) plus batch-status histograms and an Eval4-vs-
  scalar checksum. Measured (ns/pt and completion): Indra Eval 53022,
  Eval2 746 (78.3% of batches aborted div5), Eval4 2266 (0% aborted,
  checksum delta=0); BrokenJar Eval 5486, Eval2 282 (16.8% aborted),
  Eval4 561 (0% aborted, delta=0). Counting the scalar fallback Eval2
  forces on aborted batches, Eval4 is ~19x faster than Eval2+fallback on
  Indra and ~2x on BrokenJar; on divergence-free components Eval4 costs
  only ~5% over Eval2.

**Part C results** (64-point batches, app-style `AllocateStackMemory`):

| Mode | Result |
|---|---|
| Eval2 | **18/18 bit-identical** — status, EvalError and every element (expressions, poles, div-zero, domain errors, lazy if, chained comparisons, slots, recursion) |
| Eval4 | 15/18 bit-identical; the 3 remaining are the divergent-peel contract class below |

### Eval4 divergence handling (verified, structure-dependent in legacy)

Legacy's Eval4 divergence handling is **not uniform**: on simple top-level
divergent `if()` probes it returns `IF_FUNCT_ERROR=5` (the app then falls
back to scalar), but on real DE-model structure (Indra — divergence inside
`eval()`/sub-parser runs) it returns success (6) with values bit-identical
to scalar on all 16 384 tested points (harness mode `I`). fp2's `Eval4`
implements the **documented** peel semantics (`fparser.hh`: vectorized
recursion, colMap composition) uniformly, and on Indra its values are also
bit-identical to scalar on every point. `Eval2` — the mode the app uses by
default — is bit-identical everywhere (statuses included). If byte-identical
legacy-status behavior is ever required on probe-shaped expressions, the
peel can be disabled behind a flag.

Also note (harness-side finding): legacy `Eval2/Eval4` require
`AllocateStackMemory()` before the first batch call (the ray tracer does
this); calling them without it is out-of-bounds in the legacy engine.

## Known limitations

- `EvalC` on a **real** parser is best-effort (evaluates over real parts);
  the app only calls `EvalC` on complex parsers, like the legacy quirk it
  documents.
- `setDelimiterChar` not implemented (unused by the app).
- Only `double` and `complex<double>` instantiated (legacy app usage).
- Batched evaluation of `Import`-based models not harness-tested (no
  access to the app's internal C function table).

## Legacy semantics replicated (highlights)

`fp_truth = |x| ≥ 0.5`; `psh()` returns 1, slot bounds → error 7 with
eval value 7; error codes 1/2/3/4/7 with legacy abort values; epsilon-
tolerant comparisons (double & complex eps = 1e-12, globally settable);
scalarize comparisons for complex; custom `fp_pow`/`fp_log2`/`fp_cbrt`/...
without C++11 math funcs; degree mode wrapping (AngleIn/AngleOut sets);
chained-comparison quirk; inline variables (reverse lookup); unit suffix
folding; `eval()` recursion with persistent shared slots; sub-parser error
propagation (code copied, abort 0); COW parser semantics (Parse/Add*
detach; AllocateStackMemory/SetSharedStackSave do not); registration rules
(dup same-type replaces, type clashes rejected, recursive-link check);
`Parse()` return convention (-1 / error offsets / INVALID_VARS → strlen).