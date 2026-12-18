# MathMod Script Collection — Reference

Reference for the MathMod model/script format as used by
`mathmodcollection.js` (~400 models) and `advancedmodels.js` in the repo
root. This is the canonical description of what a "MathMod script" is:
JSON blocks of surface definitions written in the MathMod expression
language (compiled by the `mathmodparser` engine).

> Sources: the collection files themselves, `json_parser/`,
> `ui_modules/parametersoptions.cpp`, `ui_modules/drawingoptions.cpp`,
> `pariso/commun.h`, and `mathmodparser/` (built-in name table in
> `mathmodparser/mmp_parse.cc`).

---

## 1. File format

- Extension `.js` but the content is **JSON** (top-level object).
- It is *JS-flavored* JSON: string values may contain **raw control
  characters** (e.g. a raw tab inside a Description). Strict JSON parsers
  need `strict=False` (Python) or equivalent. Always parse leniently.
- **`DOTSYMBOL` placeholder**: decimal points are written as the literal
  string `DOTSYMBOL` (e.g. `0DOTSYMBOL5` = `0.5`). The loader replaces
  `DOTSYMBOL` with the locale decimal separator *before* any parsing
  (`parametersoptions.cpp:66,309,389`, `ParisoMathObject.cpp:49`).
  `mathmodcollection.js` mostly uses plain `.` (fractions like `1/100`);
  `advancedmodels.js` uses `DOTSYMBOL` extensively. When *writing*
  scripts, `.` or fractions are fine for the main collection.
- Numbers are stored as **strings** (`"Xmax": ["3/2"]`) — every field
  value is an array of expression strings; the app evaluates them.
- Empty arrays/strings are meaningful (e.g. `""` in a parallel `Cnd`
  array means "no condition for this component").

## 2. Top-level structure

```json
{
  "MathModels":   [ <model entry>, ... ],   // ~400 entries
  "TexturesList": [ {"Texture": <texture object>}, ... ],  // 14
  "PigmentsList": [ {"Pigment": <pigment object>}, ... ]   // 5
}
```

`mathmodcollection_empty.js` is just `{ "MathModels": [] }` — the
template copied to the user file on first run. New models created in the
UI are *appended* to the user file's `MathModels` array
(`DrawingOptions::SaveToFile_CurentMathModel`).

### Model entry

Each `MathModels[i]` object contains **one surface block** (key = type)
plus any combination of the auxiliary blocks `Sliders`, `Texture`,
`Pigment`:

| Surface key | Models | Meaning |
|---|---|---|
| `Iso3D` | 154 | implicit surface `F(x,y,z[,t]) = 0` in a bounding box |
| `Param3D` | 129 | parametric surface `(Fx,Fy,Fz)(u,v,t)` |
| `Param4D` | 6 | 4-D parametric `(Fx,Fy,Fz,Fw)(u,v,t)` (hypercube slice view) |
| `Param3D_C` | 1 | complex-valued surface (uses `Z`, `real`, `psh`/`get`) |
| `Param4D_C` | 1 | complex 4-D |
| `ParIso` | 2 | **composite**: an array mixing `Param*` and `Iso3D` objects, rendered together (see §6) |

An entry may also carry a top-level `"Name": ["..."]` (the two `ParIso`
entries do; the display name otherwise comes from the surface block).
The loader only *requires* a name to display the model; all surface
fields are read if present (`json_parser/jiso.cpp`, `jpar.cpp`).

## 3. Surface block fields

All array fields are **parallel**: entry *i* of each array describes
component *i* of the model. A single-component model has arrays of
length 1; a two-surface model has length 2 in every parallel array.
(Component counts observed: 1 up to 20; one 6-component Param3D, etc.)

### Iso3D

| Field | Req. | Notes |
|---|---|---|
| `Name` | – | display name (array of 1 string per component, usually shared) |
| `Component` | – | component label(s), e.g. `"Moebius"` |
| `Description` | – | prose, may contain URLs |
| `Const` | – | `["a=2/6", "b=1/250", ...]` named constants available in all expressions |
| `Funct` | – | `["G1=(...)", "Fx=(...)", ...]` user functions, defined in order; may call earlier entries, themselves (recursion), and `Const` values |
| `Import` | – | names of app-internal functions to import, e.g. `["NoiseW"]` (see §5.3) |
| `Fxyz` | **core** | the implicit equation(s) in `x,y,z` (`t` = animation time) |
| `Xmin Xmax Ymin Ymax Zmin Zmax` | **core** | bounding box, one string per component |
| `Cnd` | – | per-component boolean *region* condition in `x,y,z` (keep points where true); `""` = none |
| `Grid` | – | grid resolutions, e.g. `["150"]` |
| `Vect` | – | per-point scratch slots for `psh`/`get` (§5.2): `"N"` allocates N slots (0..N-1); **required** whenever the model uses `psh`/`get`, otherwise slot memory is empty and the calls fail with VAR_OVERFLOW (7) |
| `Eval2` | – | select the abort-on-divergence batch evaluator (`true`); the default is the divergence-tolerant `Eval4`. Affects the viewer mesh and the ray tracer. See §9.8 |
| `RTSphereTrace` | – | ray-tracer-only opt-in (`true` or per-component bool array): DE-aware sphere tracing. See §9.8 |
| `RTBatch` | – | ray-tracer-only (integer): rays per `Eval4` batch, clamped to [1, 1024], default 128. See §9.8 |

### Param3D (and Param3D_C)

| Field | Req. | Notes |
|---|---|---|
| `Name`, `Component`, `Description`, `Const`, `Funct`, `Import`, `Grid`, `Vect` | – | as Iso3D |
| `Fx Fy Fz` | **core** | coordinate functions in `u,v` (`t` = time) |
| `Umin Umax Vmin Vmax` | **core** | parameter domain, one string per component. Bounds may be *expressions* (`"(umax-umin)+umax"`) |
| `Cnd` | – | rarely used |

`Param3D_C` additionally relies on the complex machinery (§5.4):
`Fx="u"`, `Fy="v"`, `Fz="psh((0), real(1/(Z*Z+1))) * if(get(0)>A, A, ...)"`.

### Param4D / Param4D_C

Same as Param3D plus `Fw` (the 4th coordinate). Used for 4-D slice
visualizations (e.g. `4DTorus`: `Fx=sin(u) Fy=cos(u) Fz=sin(v) Fw=cos(v)`).

## 4. Auxiliary blocks

### `Sliders` (top-level, alongside the surface block)

UI sliders that bind to the model's `Const` names at run time:

```json
"Sliders": {
  "SetNames": ["Lyria", "Wentletrap", "Conus", ...],  // preset sets (optional)
  "Name":     ["alpha", "beta", "N", "umin", ...],    // Const names, one per slider
  "Min":      ["-200", ...], "Max": ["200", ...],
  "Step":     [...], "Position": [...]                // per-slider
}
```

All six keys observed: `SetNames Name Max Min Step Position`, parallel
arrays. `SetNames` is a list of *named value sets* — choosing a set
fills all sliders at once (used for multi-shape models where the same
`Const`s parametrize different animals).

**Integer-only values**: every entry of `Min`/`Max`/`Step`/`Position`
must be an **integer** — the UI sliders are QScrollBar-based and only
support integer ranges/steps, so fractional entries (e.g. `1/100`) do
not work; all models in the collection use integers. For finer control,
keep the slider integral and scale inside the expression instead: e.g.
a slider `-20..20` step `1` used as `Cx/20` (see `Mandelbulb_eval`).
Note that at load time the slider `Position` values override same-named
`Const`s (sliders are added to the parsers after the constants), so keep
both consistent.

### `Texture` (top-level)

```json
"Texture": {
  "Name": "square",
  "Colors": ["R=...", "G=...", "B=...", "T=1"],   // R/G/B/T channel expressions
  "Noise": "NoiseW(x,y,z,(1),(2),(0))"            // optional scalar field
}
```

`Colors` may use the surface variables *plus* `i_indx` / `j_indx` (grid
line indices — the workhorse of "wireframe/line" textures, e.g.
`R=if((i_indx)%(M)>P|(j_indx)%(M)>P,(8/10),(8/10))`).
`TexturesList[i].Texture` has the same shape (a shared palette of 14).

Exactly 4 channel expressions are required — the app only parses a
`Texture` block with 4 channels (R/G/B/T in RGB mode, H/S/V/T in HSV
mode). The texture expressions are also compiled against the model's
`Const`s, sliders, `Import`s and `Funct`s (defined functions are usable
in textures since the #326 change), so a texture can call, e.g., a
`NoiseW`-using helper. The `cmpId` variable — not `CmpId(0)` — is the
correct way to make a color depend on the component (see §8).

An image-as-texture can additionally be assigned per component from the
Appearance → Colors/Textures tab (see §9.1); the image is drawn in place of
this procedural texture, per component.

### `Pigment` (top-level)

Color palette driven by a *gradient* field:

```json
"Pigment": {
  "Name": "Pigment_1",
  "Colors": [ {"Color": {"Name": "Red", "Vrgba": ["V=2/10","R=4/10","G=4/10","B=7/10","A=1"]}}, ... ],
  "Gradient": "3*cos((x*x+y*y)*pi)*sin((y*y+z*z)*pi)",  // scalar field in x,y,z
  "Noise":    "NoiseW(x,y,z,(1),(2),(0))"               // optional
}
```

Each `Vrgba` entry is a control point: `V` = gradient value position,
`R,G,B,A` = color. `PigmentsList[i].Pigment` same shape (5 shared).

## 5. The expression language

Compiled by the mathmodparser engine (`mathmodparser/mmp_parse.cc`, `Parse()`
returns **-1 on success**, `>=0` = error position).

### 5.1 Variables

| var | where | meaning |
|---|---|---|
| `x y z` | Iso3D, textures, pigments | spatial coordinates |
| `u v` | Param3D/4D | parameters (2-D surface); bounds `Umin..Vmax` |
| `t` | everywhere | **animation time**; loop range is model-dependent (idiom `sin(t*pi)` → `t` over `0..2`; `2*t*pi` → `t` over `0..1`) |
| `w` | Param4D | 4th spatial coordinate |
| `Z` | `*_C` models | complex value `u + i*v` (see §5.4) |
| `i_indx j_indx` | Texture `Colors` (parametric) | integer grid line indices |
| `cmpId` | Texture/Pigment color expressions | the *current* component index (set per vertex by `CalculateColorsPoints`) — use this instead of `CmpId(0)`, which reads a stale global (§8) |
| `indx max_i max_j` | Texture `Colors` (parametric) | vertex/grid index and grid dimensions |
| `indx max_ijk x_step y_step z_step x_sup y_sup z_sup x_inf y_inf z_inf` | Texture `Colors` (Iso3D) | vertex index, grid maximum, and the iso-surface bounds/steps |

Constants the app adds to **every** parser (field parsers and all
`Funct` sub-parsers, before `Parse`): `pi` — the app's own value
`314159265/1e8 = 3.14159265` (`pariso/commun.h:27`, 9 significant
digits, **not** full-precision π — relevant only for sub-ULP
sensitivity) — and `ThreadId` (0-based render thread index; 0 in
single-thread mode). On top of those: every `Const` name and every
`Sliders` name of the model. There are **no other built-in constants**
(`E` is *not* available; `exp(1)` gives e if you need it).

### 5.2 Built-in functions (verified by parse-probe against the real engine)

1-arg: `abs acos acosh asin asinh atan atanh cbrt ceil cos cosh cot coth
csc csch exp exp2 floor int log log10 log2 round sec sech sin sign sinh
sqrt tan tanh trunc`

2-arg: `atan2 hypot max min pow psh`

3-arg: `if(c, a, b)` — the conditional (§5.5).

Slot read: `get(slot)` — reads the per-point slot written by
`psh(slot, value)` (§5.4). The model **must** declare
`"Vect": ["N"]` to allocate N per-point slots (the app uses the first
entry, `vect[0]`, as the slot count — `pariso/isosurface/Iso3D.cpp:1359`);
without it the slot memory is empty and `psh`/`get` abort evaluation
with VAR_OVERFLOW (error 7). Slot values persist across evaluations
(including across `eval()` recursion levels), and the engine's scalar
and batch modes use different slot layouts, so code that reads stale
slot values should normalize them branchlessly (e.g.
`psh(0, get(0) - MAXD*floor(get(0)/MAXD) + 1)` maps any stale value
back into the valid range) to keep batch evaluation uniform.
Caveat — a slot-based depth counter only works when **every point
recurses to the same depth**: a point that terminates early leaves an
arbitrary stale value and corrupts the next point's depth budget. For
data-dependent termination (e.g. escape-time fractals), pass the
counter as an `eval` argument instead — stateless, no `Vect` needed;
e.g. `1 + floor(z)*(1 - min(1, 100*abs(z - floor(z))))` maps any
non-integer top-level argument to 1 and increments exact integers by
1, so each recursion level sees the level number.

**Shared slots between `Funct` (Iso3D and Param3D/Param4D, since the
shared-slot engine build).** In `Iso3D` models all parsers of the
model — `Fxyz`, every `Funct` definition, the bound/condition and
texture parsers — share one per-thread slot storage (one vector per
render thread); `Param3D`/`Param4D` models are wired the same way
(every `Fx/Fy/Fz/Fw` and `Funct` parser of the model shares one
per-thread storage, plus the master-side bound/condition/texture
parsers). So a function can **read slots written by its caller**: the
old write-before-read-within-the-same-body rule no longer applies. Typical
pattern: the caller writes its point into slots and calls the helper,
which reads them back, e.g. `D0=psh(13,x)*psh(14,y)*psh(15,z)*Proj(P*floor(x/P+0.5),...)*...` with `Proj` reading `get(13..15)`.
Every `psh/get` chain is evaluated strictly left-to-right (calls are
opaque to the optimizer), so a `get` sees the `psh` values written
earlier in the chain — including those written by an already-finished
caller call. Slots are per-point scratch space: a helper should only
read slots its caller chain is guaranteed to have written for the
current point (branchless code does this by construction; an `if()`
branch that skips a `psh` can expose a stale value from another
point). Real `Param3D`/`Param4D` models share the real slot storage;
complex `Param3D_C`/`Param4D_C` models share a separate complex one —
a real and a complex parser never share slots.

**Complex-only** (available in the `*_C` models' complex parser, not in
the real one): `real`, `imag`, `conj`, `arg` (1-arg), `polar(r, phi)`
(2-arg).

Note: `pow(x,y)` is **not** libm `pow` — mathmodparser uses repeated
squaring for integer exponents and `exp(y*log(x))` for `x > 0`
(`r_pow`/`c_pow` in `mathmodparser/mmp_ops.h`); it is bit-identical to
`x^y`. See the `mathmodparser/tests/` harness.

Newer additions to the MathMod dialect:

- `coth(x) = 1/tanh(x)`, `sech(x) = 1/cosh(x)`, `csch(x) = 1/sinh(x)` —
  exact reciprocals, real and complex. `coth(0)` and `csch(0)` are
  division by zero: the evaluation (or batch) aborts with error code 1;
  `sech(0) = 1` is fine.
- `round(x)` — round to nearest integer, halves away from zero
  (`std::round`), e.g. `round(2.5) = 3`, `round(-2.5) = -3`.
  Semantically the same as the pre-existing `int(x)` (both round half
  away from zero), backed by `std::round`.
- `sign(x)` — `1` / `-1` / `0` (0 at `x = 0`, also for NaN).
- `erf(x)` — the (real) error function, `std::erf`. Also available in
  the `*_C` complex parser; since the standard library has no complex
  `std::erf`, the fork implements one (hybrid: Taylor series,
  imaginary-axis erfi series, near-axis expansion, Stieltjes continued
  fraction, with per-component overflow tracking; verified against
  mpmath). For complex `z`, `erf(-z) = -erf(z)` and
  `erf(conj(z)) = conj(erf(z))` hold exactly.
- In the complex parser, `round(z)` and `sign(z)` are applied
  component-wise (there is no standard definition for the sign of a
  complex number).
- `get(N)` — renamed from `csd(N)`: reads the per-point scratch slot
  written by `psh(N, val)` (§5.4). `csd` is no longer a built-in.
- `eval(a1, ..., aN)` — recursive call of the function being evaluated:
  re-runs the whole function with the given arguments; `N` must equal
  the number of variables of the function (enforced at parse time). The
  interpreter state is restored after each recursive call, and `psh`/`get`
  slots inside the recursion are self-consistent per run level. Must be
  called inside `if(...)` to avoid infinite recursion. In batch mode
  (Eval2) the recursion succeeds only if every point of the batch
  recurses to the same depth; otherwise the batch aborts with error code
  5 (IF_FUNCT_ERROR) and the app falls back to scalar evaluation.
  Verified by the `mathmodparser/tests/mmptest.cc` harness (scalar real,
  complex and batch paths).

### 5.3 Importable app-internal functions

Declared per model via `"Import": ["NoiseW", ...]` (names must match
exactly). Registry: `pariso/commun.h` `InternalFunctions[]`
(name → C++ function, arity):

| name | arity | name | arity |
|---|---|---|---|
| `NoiseW` (turbulent Worley) | 6 | `MarbleP` | 4 |
| `NoiseP` (turbulent Perlin) | 6 | `LegendreA` | 3 |
| `mandelbulb` | 4 | `LaguerreA` | 3 |
| `MandelFractal` | 3 | `JuliaFractal` | 5 |
| `JuliaFractal` | 5 | `CmpId` | 1 |
| `fhelix1` / `fhelix2` | 10 | `f_hex_y` | 4 |
| `fmesh` | 8 | `p_skeletal_int` | 3 |

Typical noise call shape: `NoiseW(x,y,z,(4),(2),(0))` — first 3 args
spatial (often scaled), last 3 control (octaves/seed-style).
`CmpId(i)` returns the *current component id* — used to make each
component of a multi-component model behave differently. In Fxyz/Fx
(geometry) expressions it tracks the component being evaluated; in
`Texture`/`Pigment` color expressions it is stale (always the last
component index) — use the `cmpId` variable there instead (see
§8 Quirks).

### 5.4 Complex support (`*_C` models)

- `Z` is the complex point `u + i·v`.
- `real(...)` / `imag(...)` / `conj(...)` / `polar(...)` extract/convert.
- `psh(slot, value)` stores `value` into a per-point scratch slot;
  `get(slot)` reads it back (the model must declare `"Vect"` to
  allocate the slots — §5.2). Idiom for computing one complex value and
  reusing it in several coordinate expressions (e.g.
  `Fz="psh((0), real(1/(Z*Z+1))) * if(get(0)>A, A, if(get(0)<-A, -A, get(0)))"`
  — store Re(f(Z)), then clamp it). Slots are numbered, per point.

### 5.5 Operators

`+ - * /` (binary), unary `-`, `^` (power), `%` (modulo),
comparisons `< > <= >=` and **`=` as equality** (single equals inside
`if` conditions, e.g. `if(M=1, ..., if(M=2, ...))` — chains like this
are the collection's "switch" idiom), `&` (logical and), `|` (logical
or). Comparison results are 1/0 and used multiplicatively
(`(x-y-(3/2)*z<0)` as a mask).

`if(cond, a, b)` — the only conditional. In batch evaluation
(`Eval2`) a condition that varies within a tile forces the scalar
fallback (error code 5 = `IF_FUNCT_ERROR`); a uniform condition runs in
batch.

### 5.6 User-defined functions (`Funct`) and constants (`Const`)

- `Const`: `"name=expr"` — a plain named value (may reference other
  consts, sliders, or built-ins). Added to every parser (field parsers
  *and* all `Funct` sub-parsers) before parsing.
- `Funct`: **`"name=body"` — there is no argument-list syntax.** The
  compiler splits each entry at the *first* `=`
  (`ParMasterThread::HowManyVariables`, Model3D.cpp:1209): the name is
  the raw text before `=`, the body is the rest. All 2749 `Funct`
  entries in the collection are `Name=body`; zero use an
  `name(args)=` form (and such a name could not even be linked —
  parentheses are not valid identifier characters for `AddFunction`).
- The body is parsed against the **surface's variable list**:
  `u,v,t` (Param3D, `ParFunctParameters` Model3D.cpp:42),
  `u,v,t,Z` (`*_C`, Model3D.cpp:43), `x,y,z,t` (Iso3D
  `BasicFunctParameters` Iso3D.cpp:136, used at Iso3D.cpp:909).
  A "function" is thus a *named sub-expression in the surface
  variables*.
- **Calls bind positionally to that list**: `Fx(a,b,c)` evaluates the
  body with `u←a, v←b, t←c`. This is how the finite-difference idiom
  works: after `Fx=u`, the entry
  `DFxu=(Fx(u+c,v,t)-Fx(u,v,t))/c` calls `Fx` twice with shifted `u`.
- **Linking rules** (Model3D.cpp:582-591): entry *i* links to entry
  *j* iff `FunctNames[j]` occurs in body *i* as a **substring**
  (`std::string::find`) and **j < i** (textual order). Callees must be
  defined *before* callers; keep names from being substrings of
  unrelated names (a function named `S` would over-link into `sin`).
  The field→`Funct` link for `Fx/Fy/Fz` uses the same substring test.
- **Name redefinition is allowed** and is the "chained" idiom (e.g.
  `Moebius_Spheres`, `Interlocked_Tori`): a later `Name=...` entry
  updates the binding (`AddFunction` replaces same-type names; links
  are added in ascending *j*, so the *last* earlier definition wins). Thus `Fx=Fx(u, v+shift, t)` creates a *shifted
  copy* of the earlier `Fx` (the body calls the previous definition),
  and entries after it resolve `Fx` to the shifted version.
- **No true self-recursion**: an entry cannot call its own name (the
  link loop is `j < i`); the collection contains none (mathmodparser also
  rejects cyclic parser links).
- `pi` and `ThreadId` (plus all `Const` and slider names) are added to
  every sub-parser before `Parse`.
- `Funct` is **optional**: 200 of the 402 surface blocks in the
  collection have none — the fields are then bare expressions (the
  style of `Helicoid_To_Catenoid`).

## 6. `ParIso` composite models

`"ParIso": [ <Param3D object>, <Iso3D object>, ... ]` plus a
top-level `"Name"`. The array holds full surface blocks (each with its
own `Name`/`Fxyz` or `Fx..`/etc.); they are rendered as one combined
scene (e.g. `Pariso_01` = a `Param3D` torus family + implicit
companions; `Pariso_02` = `Param3D` "Blobby_Torus" + `Iso3D`
"Models_Intersection" with `Cnd` masks and `t`-animated bounds like
`"Xmax": ["4+4*sin(t*pi)", "6"]`).

## 7. Recurring idioms (memorize these)

1. **Finite-difference derivatives** — the workhorse of thick surfaces:
   ```
   c=1/10000                       (Const)
   Fx=u ; Fy=v ; Fz=-sin(pi*(u^2+v^2))/3
   DFxu=(Fx(u+c,v,t)-Fx(u,v,t))/c
   DFyv=(Fy(u,v+c,t)-Fy(u,v,t))/c   (and all 6 combos)
   ```
   (calls to the *earlier-defined* `Fx`/`Fy`/… — positional binding,
   §5.6; same pattern with `dv` for v-derivatives, second derivatives
   `DFxv2` for curvature.)
2. **Normal + thick surface** —
   `n1=(DFyu*DFzv-DFzu*DFyv)` (cross product), `R=...norm...`,
   offset `Gx=Fx+T*n1/R`, boundary masking via
   `if(u<umax & (v=vmin|v=vmax|u=umin), Fx, Gx)`.
3. **Noise displacement** — multiply the whole parametric expression by
   `(1-NoiseW(Fx,Fy,Fz,(1),(2),(0)))` (feed the *surface point* into
   the noise so the displacement follows the geometry).
4. **Animation** — everything time-dependent goes through `t`; typical
   loops use `sin(t*pi)` / `cos(t)` so `t∈[0,2]` or `[0,2*pi]` loops
   cleanly; bounds can be animated too (`"Xmax": ["4+4*sin(t*pi)"]`).
5. **Region masks** — implicit regions via `Cnd` (`"sqrt(x^2+y^2+z^2)<4"`)
   or multiplied in via comparisons (`*(atan2(y,x)<(pi/2))`).
6. **Component switch** — `if(M=1, ..., if(M=2, ..., ...))` with `M` a
   `Const`/slider selects among shapes.
7. **Grid-line textures** — `int(i_indx)%(M)>P` style conditions on
   `i_indx`/`j_indx` in `Texture.Colors`.
8. **Fractional literals** — the collection prefers exact-looking
   fractions: `a=2/6`, `T=0.1` → `T=(1/10)`, `c=1/10000`.

## 8. Quirks & gotchas

- **(Historical)** older revisions of the collection carried ~77
  duplicate `"Description "` keys with a trailing space, invisible to
  the loader, which reads only `Description` (no space). These were
  normalized and the file corrected in commit `cdb8c6c` (#180 Code
  cleaning); the current file uses only `"Description"`. If you ever
  diff against old revisions or import third-party files, watch for the
  space-suffixed duplicate and keep the clean key.
- Parallel arrays: if you add a component, **every** parallel array
  (`Component`, `Fxyz`/`Fx..`, all six bounds, `Cnd`...) must grow by
  the same amount; `""` = "none" for `Cnd`.
- `=` inside conditions is *equality*, not assignment; `:=` does not
  exist.
- `Grid` semantics are per-axis resolution ints; for multi-component
  models it can have 1, 2 or per-component entries (observed 2 up to
  338-element arrays — one value per grid line direction, sometimes
  repeated per component).
- `Vect` holds small ints (`"1"`, `"4"`, `"5"`); the first entry is the
  per-point `psh`/`get` slot count (§5.2) — it allocates scratch memory,
  it is not a display option.
- The two `ParIso` entries keep their display name at top level
  (`"Name": ["Pariso_01"]`), not inside the surface block.
- Do not "fix" `DOTSYMBOL` strings in `advancedmodels.js` by hand —
  they are placeholders, not typos.
- The mathmodparser `Eval2` batch interpreter returns: 6 = no error,
  5 = `IF_FUNCT_ERROR`, 7 = `VAR_OVERFLOW`, 1 = division by zero,
  0 = domain errors (2..4); `Vars` are point-major
  (`Vars[e*NbVar+v]`). See `mathmodparser/tests/` for the verification
  harness.
- **`CmpId(0)` does not work in `Texture`/`Pigment` color expressions**
  (Iso3D models). The `CmpId` function reads the global `ComponentId`,
  which is only updated during the per-component voxel loop
  (`Iso3D::IsoBuild`); by the time colors are evaluated (mesh phase,
  `Iso3D::CalculateColorsPoints`) it still holds the *last* component
  index, so every component gets the last component's color branch.
  Use the `cmpId` **variable** instead — it is in
  `ColorFunctParameters` and `CalculateColorsPoints` sets it
  per-vertex (Texture and Pigment paths).
- **`max`/`min` are CSG operators on solid regions**: `max(f,g) <= 0`
  is the *intersection* (AND — inside both), `min(f,g) <= 0` is the
  *union* (OR — inside either). Combining disjoint spheres with a
  `max(...)` chain yields an empty solid (value > 0 everywhere, no
  zero crossing) → `Vertices[0]`, an invisible component. Both are
  binary; nest them: `min(min(f,g),h)`. (The collection's own
  `CSG`/`CSG_Spheres` models use these idioms correctly.)

- **HSV textures (`H=`/`S=`/`V=` channels) are converted to RGB per-vertex
  on the CPU** (`HsvChannelsToRgb`, same formula as the old shader-side
  `hsv2rgb`). This matters for domain coloring: `H=arg(...)` has branch
  cuts where the hue VALUE jumps a full turn — interpolating the raw hue
  between vertices tears the mesh into crack-like seam bands, while the
  converted colors stay continuous. Hue is still a fraction of the color
  wheel: `arg()` returns radians, so normalize with `H=arg(...)*k/(2*pi)`
  (any integer `k` — e.g. `k=1` for the classic one-cycle-per-winding
  domain coloring, `k=6` ≈ raw-radians density).

## 9. App-level rendering features

These features live in the application (the Appearance tab and the 3D
viewer), not in the script JSON. They change how an already-loaded model is
drawn — the script's own geometry, bounds, texture and pigment blocks are
unchanged.

### 9.1 Image-as-texture

The **Appearance → Colors/Textures** tab has a **"Use image texture"** checkbox.
Enabling it draws the surface with a user-chosen image instead of the
procedural (R/G/B/T) texture, **one image per component**:

- Use the shared **Component** combo in the **Colors/Textures** tab to pick
  the target: **All** (every component), **Selected** (the component(s) selected
  in the viewer) or a single component name. **Choose Image…** loads the file
  (PNG/JPEG/BMP/GIF/PPM/SVG/…) into every component in the target, **Clear**
  removes it from every component in the target, and the label shows the loaded
  path (the shared path when the target components all carry the same image,
  `(mixed)` when they differ, `(no image)` when none carries one). A model with N
  components shows N image slots; only components with an image are textured —
  the rest keep the procedural texture/colors.
- **Projection** (the **Projection** combo, Flat / Spherical):
  - **Flat** — for parametric surfaces, the `(u,v)` parameter coordinates are
    used as image UVs; for isosurfaces, a planar projection of the vertex
    positions is used (positions are normalized to the object-space
    bounding box).
  - **Spherical** — equirectangular mapping from the object-space position
    (azimuth/elevation → U/V).
- The image is stored as a `QImage` and uploaded to the GPU lazily in the
  draw loop; one slot per component.
- Alpha channel: if any component's image has an alpha channel, the surface is
  drawn with back-to-front transparency sorting (the same mechanism used for
  semi-transparent materials).
- Parametric surfaces: the image UVs are built inside
  `CalculateColorsPoints` (one (u,v) pair per grid vertex, plus interpolated
  pairs for CND-appended clipping vertices), not in `ParamBuild`/`CNDCalculation`
  — so they stay aligned with the mesh across morphs and per-component redraws.
  Isosurfaces keep position-based UVs (planar projection in
  `RebuildImageTextureUVs`).

### 9.2 Per-component colors

- **Front/back surface colors are per component** (up to 100 components). The
  **Appearance → Colors/Textures** tab selects the target via the shared
  **Component** combo (**All** / **Selected** / a single component) plus the
  **Front Surface** / **Back Surface** / **Grid** / **BackGround** combo:
  Front/Back apply to every component in the target; Grid and BackGround are
  global and shared by all components. The sliders show the stored values of
  the primary target component (the viewer's primary when it is in the target
  set, otherwise the first target component).
- Changing the color of one component does not affect the others, **including
  for models with a CND** (region condition): the CND blocks are drawn per
  component, so per-component colors stay correct after the condition-based
  split.

### 9.3 Camera pan (mouse controls)

The 3D viewport is controlled with the mouse:

- **Left-button drag** — rotate the view around the object's center.
- **Right-button drag** — zoom in/out.
- **Middle-button drag** — pan the camera: the camera moves up/down and
  left/right in the same direction as the pointer, independently of the
  current rotation of the axes. The surface stays placed at the axis center
  and the rotation stays relative to the object center.
- **Middle-button double-press** (two presses within ~0.35 s) — re-center the
  view on the mathematical object's center.
- **Pinch gesture** (touch) — zoom in/out.

### 9.4 Mesh visualizations

- **Triangles** — wireframe triangle mesh.
- **Minimal topology** — the merged polygons (triangles/quads) derived from
  the triangle mesh.
- **Mesh** — filled mesh with the current colors.

### 9.5 Compound selection in the viewer (Alt+Left-Click)

The 3D viewer supports *compound (component) selection* — the exact same
selection the user gets by picking the component in the **Model Details**
combos, routed through the same flow:

- **Alt+Left-Click** a compound in the viewer selects it. The pick uses a CPU
  ray–triangle intersection against the current scene mesh (visible
  components only, double-sided, nearest hit wins); it never starts a
  rotation drag.
- **Ctrl+Alt+Left-Click** toggles the compound in the selection — the
  compound is added if not selected, or removed if already selected — so
  several compounds can be selected at once.
- **Alt+Left-Click on a selected compound removes just that one** (the
  yellow lines of the remaining compounds stay). When the last one is
  removed, the shared **Component** combo reverts to **All** (every
  component).
- The selected components' triangle-mesh lines are drawn in a **yellowish**
  colour (`{1.0, 0.82, 0.15}`), on top of the grid. This is the visual
  indication of the selection — and it is drawn **even when the Triangles
  mesh visualization is deactivated** (only the selected compounds' lines
  are shown, never the whole grid).
- The selection is reflected in the shared **Component** combo (the
  Colors/Textures tab): a single selected component shows its name (the
  subsequent color/image-texture/texture-preset edit applies to that
  component); several selected components show **Selected** (the
  subsequent edit applies to the whole selection set). The user can also
  pick **All** (every component) or any single component name in the combo
  as the edit target. The procedural (R/G/B/T) **Texture** and **Pigment**
  presets are driven by the same combo (see §9.6).
- The selection is **cleared whenever a new model is (re)rendered** — no stale
  yellow lines from the previous mesh are kept.
- Selection via the combos, the MCP `select_component` action, or the viewer
  all drive the same yellow mesh lines (the viewer selection lives in
  `MathMod::m_selectedComponents` — a set of global indices across all
  types — with `MathMod::m_selectedComponent` as the "primary").

MCP: `ui_select_component` (with an optional `mode` = `replace` | `add` |
`toggle`) / `ui_deselect_component` (clear all) and the generic
`select_component` / `deselect_component` actions expose the same
selection — see `mcp_server/README.md`. `ui_state` reports the current
selection in `selected_components` (names, global order) and the shared
combo's target in `color_component_target` (`All`, `Selected` or a
component name).

> See `docs/multi-component-selection-analysis.md` for the analysis
> (approaches, recommendation, as-built outline).

### 9.6 Per-component procedural Texture/Pigment

The procedural (R/G/B/T or H/S/V/T) **Texture** and **Pigment** presets
(the texture/pigment combos in the Appearance → Colors/Textures tab) apply
to the **shared Component combo target** — the same target the colors and
the image-as-texture controls use (**All** / **Selected** / a single
component name):

- Choosing a preset writes a per-component slot
  (`MathMod::SetComponentTexture`) into every component in the target.
  Components carrying a slot render with the preset's colors; components
  without one keep the model's own global texture/pigment (or its
  front/back colors when the model carries none).
- The slots are **sticky**: applying a preset to one component does not
  clear other components' slots — only the target set is touched.
- The **Clear** button in the Textures group (below "Save Texture")
  removes the slot from every component in the target, so the cleared
  components render with the model's own colors. ParIso models have no
  refresh path — the preset/Clear stay edit-text only.
- Slots are applied in the combo-activation flow
  (`on_comboBoxTexture_activated` / `on_comboBoxPigment_activated`) and
  re-applied inside `CalculateTexturePoints` / `CalculatePigmentPoints`
  (`ApplyComponentTextureSlots`), not by the model build itself. They are
  kept until cleared or dropped by a shrink of the component count (e.g. a
  different model loaded with fewer components).

### 9.7 Viewer info inside the OpenGLES viewer

The viewer-info text (per-component `Grid[…]`, `Vertices[…]`, `Triangls[…]`,
`Polygons[…]`, `X[…] Y[…] Z[…]` ranges — plus the workers' live progress text,
e.g. `1) Cmp:1/3==> Math calculation`) is shown **inside the viewer**, not in a
separate bottom text panel:

- `MathMod` keeps a `QLabel` overlay (`m_infoOverlay`) pinned to the top-left
  of the GL widget (semi-transparent dark backing, light text, word-wrapped,
  max 72 % of the viewer width, `WA_TransparentForMouseEvents` so it never
  blocks rotation/pan/picking).
- `MathMod::setInfoText(QString)` (the slot fed by the `UpdateMessageSignal`
  connections in `main.cpp`) stores the text, updates the overlay, and is
  also the single source of truth for the screenshot text pass.
- `MathMod::setInfoVisible(bool)` toggles the overlay (the **Infos** action);
  the overlay is **shown by default**. The overlay re-positions/resizes on
  every `resizeEvent`.
- The same text is **painted onto screenshots** — `screenshot()`,
  `Copyscreenshot()` and `FramesSave()` paint it onto the grabbed
  framebuffer (a `QPainter` pass with a semi-transparent backing pill), so
  saved screenshots/video frames carry the info too.
- The MCP/control server reports the same string via `ui_state` → `message`
  (`MathMod::infoText()`); `iso_message` / `par_message` remain the workers'
  raw progress strings.

### 9.8 Ray-tracer script keys

The ray tracer (**Ctrl+Alt+T** or the *Ray Trace* button) reads three optional
keys. They affect ray-traced rendering only — never the viewer mesh — except
`"Eval2"`, which selects the batch evaluator for **both** the viewer and the
ray tracer.

#### Default: `Eval4` (divergence-tolerant batching)

The ray tracer evaluates the field for a whole batch of rays in one
`Eval4()` call (see the mathmodparser documentation): a non-uniform `if()`
inside the batch — the normal case for escape-time/recursive fields — is
handled by partitioning the columns into branch groups, each run vectorized.
No scalar fallback, no batch aborts; the recursion of `eval()` vectorizes
naturally (this superseded the old `RTEval4` opt-in key, which was removed).

#### `"Eval2": true` — abort-on-divergence batching

Opts into the legacy `Eval2()` contract: a divergent `if()` aborts the batch
(status 5) and the ray tracer falls back to per-point scalar evaluation. Only
useful for comparing behaviour; `Eval4` is faster and always correct. The key
is read from `Iso3D` / `Param3D` / `Param3D_C` / `Param4D` / `Param4D_C`.

#### `"RTSphereTrace": true` (or per-component array) — DE-aware sphere tracing

The marcher advances each ray by `clamp(0.5·|F|, fixed-step, span/16)` instead
of fixed steps, crossing empty space in a few large steps; sign changes are
still bisected exactly. Off by default.

- **Requires `|F|` to behave like a true distance estimate (a DE).**
- **Fails on escape-time / level-set fields** where `|F|` is not a distance:
  - `Mandelbulb_eval` (escape-time field returning `R2-4`): sphere tracing
    converges on the wrong surface — a smooth blob with the fractal detail
    lost — so the image is **incorrect**. Do not use.
  - Indra (`|F|` distorted by the `get(8)` scale product): overshoots the thin
    layers and renders far slower. Do not use.
- Enable only for fields that are genuine distance estimators. For escape-time
  / level-set fields the default fixed-step scan (with sign-change bisection)
  is the correct approach.

#### `"RTBatch": N` — rays per evaluation batch (Iso3D; integer, default 128)

How many rays one batched field evaluation covers (pixel tiling follows
automatically: `pixelsPerTile = RTBatch / samples²`). Values are clamped to
[1, 1024]. Wider batches amortize the per-call evaluation overhead further —
measured ~6–8% faster renders going 64 → 128 on the Mandelbulb DE scene, with
no further gain at 256 — and the `psh()`/`get()` slot storage scales with the
setting automatically. Rendered images are bit-identical at every batch width
(it is purely a performance knob).

#### Guidance

- **Recursive fields (Indra, Mandelbulb):** nothing to tune — the default
  `Eval4` path already vectorizes them.
- **True distance estimators:** add `"RTSphereTrace": true` — it reduces the
  *number* of field evaluations (e.g. Mandelbulb ~35× faster with an identical
  image when the field is a genuine DE).
- **Batch width:** leave `"RTBatch"` at its default unless profiling suggests
  otherwise.

## 10. How the app consumes the file (code map)

| File | Role |
|---|---|
| `mathmodcollection.js` / `advancedmodels.js` | data (embedded Qt resource `:/mathmodcollection.js`) |
| `mathmodcollection_empty.js` | user-file template |
| `json_parser/jiso.{h,cpp}` | parse `Iso3D` block → `jiso` (array fields, all optional) |
| `json_parser/jpar.{h,cpp}` | parse `Param*` block → `jpar` |
| `json_parser/parisodef.{h,cpp}` | `jpariso`, `jcollection` aggregates |
| `ui_modules/parametersoptions.cpp` | `LoadCollectionModels()`: file read (user path or resource), `DOTSYMBOL` replacement, dispatch on block key, texture/pigment list population |
| `ui_modules/drawingoptions.cpp` | model selection into `MathmodRef`, `Import` handling, `ParseIso`/`ParsePar` compilation, `SaveToFile_CurentMathModel` (append path), image-texture UI (Choose/Clear/Projection), per-component colors, per-component texture/pigment slots + Clear button, compound selection (multi-select viewer sync, per-component toggle-deselect, combo reflection) |
| `pariso/commun.h` | `InternalFunctions[]` import registry; `PI` |
| `pariso/parametric/Model3D.{h,cpp}` | parametric surfaces: mesh build, CND clipping (`clippedUVInfos`), `CalculateColorsPoints` (per-component colors + image-texture UVs) |
| `pariso/isosurface/Iso3D.cpp` | isosurfaces: voxel mesh build, CND blocks per component |
| `ui_modules/mathmod.{h,cpp}` | 3D viewer: per-component front/back colors, image-texture upload/binding, flat/spherical projection, middle-button camera pan, back-to-front transparency sort, Alt+Click compound picking + selected-components yellow mesh lines, in-viewer info overlay (top-left text, painted onto screenshots) |
| `mathmodparser/` | expression compiler/interpreter (see `mathmodparser/tests/` harness) |

The loader is *permissive*: missing fields are simply absent; only the
model name is effectively required for the UI list. Expression validity
is enforced at compile/eval time by mathmodparser, not by the loader.

## 11. Minimal complete examples

**Single-component implicit (Iso3D):**

```json
{ "Iso3D": {
    "Name": ["MySolid"], "Component": ["Sphere"],
    "Fxyz": ["x^2+y^2+z^2-1"],
    "Xmax": ["1"], "Xmin": ["-1"], "Ymax": ["1"], "Ymin": ["-1"],
    "Zmax": ["1"], "Zmin": ["-1"] } }
```

**Parametric with derivative + thickening (Param3D, abridged).**
Note the `Funct` style: every entry is `name=body` with *no argument
list* — bodies are named sub-expressions in the surface variables
`u,v,t`, and call sites like `Fx(u+c,v,t)` bind the arguments
positionally (see §5.6):

```json
{ "Param3D": {
    "Name": ["ThickTorus"], "Component": ["Torus"],
    "Const": ["T=1/10", "c=1/10000", "umin=-2*pi", "umax=2*pi"],
    "Funct": [
      "Fx=(1+1/2*cos(v+t))*cos(u)",
      "Fy=(1+1/2*cos(v+t))*sin(u)",
      "Fz=1/2*sin(v+t)",
      "DFxu=(Fx(u+c,v,t)-Fx(u,v,t))/c", "DFyu=(Fy(u+c,v,t)-Fy(u,v,t))/c",
      "DFzu=(Fz(u+c,v,t)-Fz(u,v,t))/c",
      "DFxv=(Fx(u,v+c,t)-Fx(u,v,t))/c", "DFyv=(Fy(u,v+c,t)-Fy(u,v,t))/c",
      "DFzv=(Fz(u,v+c,t)-Fz(u,v,t))/c",
      "n1=(DFyu*DFzv-DFzu*DFyv)", "n2=(DFzu*DFxv-DFxu*DFzv)",
      "n3=(DFxu*DFyv-DFyu*DFxv)",
      "R=sqrt(n1(u,v,t)^2+n2(u,v,t)^2+n3(u,v,t)^2)",
      "Gx=Fx(u,v,t)+T*n1(u,v,t)/R(u,v,t)",
      "Gy=Fy(u,v,t)+T*n2(u,v,t)/R(u,v,t)",
      "Gz=Fz(u,v,t)+T*n3(u,v,t)/R(u,v,t)" ],
    "Fx": ["if(v<vmin+1/1000, Gx(u,v,t), Fx(u,v,t))"],
    "Fy": ["if(v<vmin+1/1000, Gy(u,v,t), Fy(u,v,t))"],
    "Fz": ["if(v<vmin+1/1000, Gz(u,v,t), Fz(u,v,t))"],
    "Umin": ["umin"], "Umax": ["umax"],
    "Vmin": ["-pi"], "Vmax": ["pi"] } }
```

**Sliders + texture on an implicit model:**

```json
{ "Iso3D": {
    "Name": ["WobblySphere"],
    "Const": ["A=1"],
    "Import": ["NoiseW"],
    "Fxyz": ["cos(x)+cos(y)+cos(z)-A*NoiseW(x,y,z,(1),(2),(0))"],
    "Xmax": ["2"], "Xmin": ["-2"], "Ymax": ["2"], "Ymin": ["-2"],
    "Zmax": ["2"], "Zmin": ["-2"] },
  "Sliders": { "Name": ["A"], "Min": ["0"], "Max": ["2"],
               "Step": ["1"], "Position": ["1"] } }
```
