# fpbc — bytecode/VM compiler parser for MathMod

A from-scratch replacement for the legacy `fparser` (the MathMod-bundled
FunctionParser). It is **not** built on fparser2 and shares no code with it:
a single-pass recursive-descent compiler lexes the source once and emits a
flat bytecode program directly — there is **no AST**. Both execution engines
(the scalar interpreter behind `Eval()` and the column-stack batch engine
behind `Eval2()`/`Eval4()`) run that same program, so parse output, semantics
and performance are shared by construction.

## Layout

| File | Role |
|---|---|
| `fpbc.h` | public facade API (`Parser<T>`, error enums — mirrors the legacy subset MathMod uses) |
| `fpbc_ops.h` | value-type operations (double / complex<double>): pow, mod, degree factors, truth tests |
| `fpbc_internal.h` | shared internals: program/instruction format, name tables, arena, profiling hooks |
| `fpbc_compile.cc` | the compiler: lexer + grammar + emit-time folding → flat bytecode |
| `fpbc_vm.cc` | scalar interpreter + column-stack batch engine (Eval2/Eval4 policy, peel continuation) |
| `fpbc_api.cc` | facade implementation (`Parse`, `AddConstant`, slots, copy-on-write sharing) |
| `tests/difftest_fpbc.cc` | differential test harness vs the legacy fparser (Parts A/B/C/D/I/P/bench) |

## Compatibility policy

Semantics follow the **legacy MathMod fparser** (not fparser2): same grammar
precedence, same builtin table, same error codes and locations, same degree/
complex modes, inline variables (`name := expr;`), units, `psh()`/`get()`
slots, recursion via `eval()`, sub-parser calls. Where a legacy quirk would
corrupt the operand stack (e.g. certain divergent-branch shapes), fpbc fixes
it instead of replicating it — every such deviation is covered by the test
harness and documented in the harness notes.

Notable exactness details that are replicated deliberately:

* literal division folds as `a * (1/b)`, not `a/b` (legacy peephole order);
* legacy epsilon / truth-test conventions (`|d| >= 0.5` for floats);
* hex literals via the strtod-then-hex-scan fallback;
* degree-mode angle wrapping in/out of calls, `e^x → exp(x)`, `2^x → exp2(x)`;
* literal-exponent powers expanded at compile time to DUP/SQR/MUL(+INV)
  chains or an `exp(n*log(x))` tail.

## Performance (measured, MinGW GCC -O2, this machine)

Parse/build benchmark over all 187 Iso3D models of `mathmodcollection.js`
(1036 parsers: 8-var main + 4-var Funct sub-parsers), best of repeated runs:

```
full build : legacy ~2.78 ms   fpbc ~2.00 ms   speedup x1.37–x1.39
parse only : legacy ~1.95 ms   fpbc ~1.46 ms   speedup x1.29–x1.34
```

Per-parser cost breakdown (FPBC_PROF build): variables ≈ 170 ns, compile
≈ 1050 ns for ~102 emitted instructions / ~41 identifier tokens / ~19
literals. Optimizations that got here: O(1) builtin-name hash (packed-u64
open chaining), pointer-based identifier resolution (no per-token strings),
incremental literal folding at emit time, a bit-exact fast decimal scanner
(exact for ≤15-digit significands with |exp| ≤ 22 — both operands exactly
representable, so IEEE mul/div is correctly rounded; everything else falls
back to `strtod`), tabulated opcode stack-deltas, C++17 inline hash table.

Evaluation side (Part P, BrokenJar 7.18M pts): fpbc's batch engine runs at
**x15.8** (Eval2) and **x4.3** (Eval4) over its own scalar `Eval()`; Part I
(Indra dual-engine stress): legacy Eval4 ≈ fpbc Eval4 (56 vs 53 ms), all
engines bit-identical to scalar.

### About the "10x faster" goal — honest status

**Not achieved on the parse side, and not achievable there.** The legacy
parser costs only ~1.9 µs per parser on this corpus; even a zero-cost parser
would cap out around x4–x5, and fpbc reaches x1.3–x1.4 while also fixing the
stack-corruption quirks above. The large multiples in this project live on
the **evaluation** side (batch engines up to x16 over scalar), which fpbc
shares with legacy semantics. No unverified numbers are claimed anywhere in
this document.

## Correctness verification (all green at time of writing)

Run from `fpbc/tests` against the legacy fparser:

* **Part A/A2** — systematic expression suite + complex suite:
  same=1004/407, diff=0, errMismatch=0.
* **Part B** — every Iso3D model of `mathmodcollection.js`, full app pipeline,
  grid evaluation in the model box: diff=0, errdiff=0, parsediff=0, boxBad=0
  (remaining MODEL-ULP/MODEL-REORDER lines are benign last-bit / operation-
  order classes, worst rel ~1e-12 before overflow amplification).
* **Part C/D** — batched Eval2/Eval4 + peel continuation: ALL PASS. The four
  `C-STATUS` lines (old=5 new=6) are the documented legacy-vs-fpbc divergence
  on simple top-level probes; real DE structures match bit-identically.
* **Part I** — Indra dual-engine stress (scalar/Eval2/Eval4, 31k+ points):
  ALL MATCH, zero ULP distance.

## Building the tests

```powershell
$env:PATH = "<mingw64>\bin;" + $env:PATH
g++ -std=c++17 -O2 -Ifpbc -Ifparser fpbc/tests/difftest_fpbc.cc `
    fpbc/fpbc_compile.cc fpbc/fpbc_vm.cc fpbc/fpbc_api.cc fparser/fparser.cc `
    -o difftest_fpbc.exe
# run from fpbc/tests:  modes A | B | C (C+D) | I | P | bench
```

Add `-DFPBC_PROF` for the phase/token breakdown in bench mode.

## Extending

* New builtin: add a row to `kBuiltinTable` + an op case in the VMs — the
  hash table, delta table and descriptor classes pick it up automatically.
* New value type: instantiate `Compiler<T>` / the engines for it (the code is
  fully templated on `T`; only `fpbc_ops.h` needs a specialization).
* The compiler emits exactly one value per grammar rule and tracks operand-
  stack depth precisely (`emit()` contract) — new rules must preserve that.