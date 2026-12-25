# MathMod Migration Guide — Qt-free engine (Phase 1 complete)

**Date:** December 2027 · **Status:** Phase 1 done, verified by full app test session.

## Goal

Limit Qt to the GUI layer only, so the math engine (parser, ray tracer,
geometry) can be reused in a native (AppKit/SwiftUI) or non-Qt application
without dragging Qt along.

## Current architecture

| Layer | Qt status | Notes |
|---|---|---|
| `mathmodparser/` | ✅ zero Qt | pure C++ (was already) |
| `raytracer/` | ✅ zero Qt | own `Vec3`, `MmImage`, `std::mutex`, `std::thread` |
| `pariso/` (geometry engine) | ✅ zero Qt | `MmThread` threading, `std::string`, nlohmann JSON |
| `json_parser/` | ✅ engine structs Qt-free | `jcollection` stays Qt **on purpose** (GUI-side container) |
| GUI (`ui_modules/`, `main.cpp`) | 🟡 Qt | widgets, QOpenGLWidget viewer, GUI-internal signals |

## Key replacements (Phase 1)

### Threading — `MmThread` (pariso/parisoobject.h)

`ParisoObject` and `WorkerThread` used to be `QThread` subclasses. They now
inherit `MmThread`:

```cpp
void start();               // spawns std::thread running run()
void wait();                // joins
bool isRunning() const;     // atomic flag
virtual void run() {}       // the work
std::function<void()> onFinished;   // replaces QThread::finished
```

Workers also carry `std::function<void(int)> onProgress` (replaces
`mySignal(int)`). `Iso3D`/`Par3D` carry `onError(int)` and
`onMessage(const std::string&)` (replace `ErrorSignal`/`UpdateMessageSignal`).

**GUI marshaling (main.cpp):** the engine invokes callbacks on its worker
threads; every handler wraps the GUI call in
`QMetaObject::invokeMethod(..., Qt::QueuedConnection)` — exactly what the
old Qt auto-connection did. **Any new callback must do the same.**

### Strings — `std::string` everywhere in the engine

`QString` → `std::string`, `QStringList` → `std::vector<std::string>`.
GUI boundaries convert with `QString::fromStdString(...)` /
`.toStdString()`. Helper: `mmReplaceAll()` in `pariso/commun.h` (the
`QString::replace` equivalent used by the `$X$` substitution blocks).

`QElapsedTimer` → `MmElapsedTimer` (chrono-based, same `restart()`/`elapsed()`
API, in `pariso/commun.h`).

### Vectors/images — `raytracer::Vec3`, `raytracer::MmImage`

- `Vec3`: public double-precision vector (members `x,y,z`, `dot/cross/
  length/normalized/lerp`, operators). Was `QVector3D` in the API.
- `MmImage`: `{int width, height; std::vector<unsigned> pixels;}` with
  `0xAARRGGBB` row-major pixels — **byte-identical to
  `QImage::Format_RGB32`**, so the GUI wraps it with one `memcpy`:
  ```cpp
  QImage q(img.width, img.height, QImage::Format_RGB32);
  memcpy(q.bits(), img.pixels.data(), size_t(img.width)*img.height*4);
  ```
- `RTPreview` uses `std::mutex` + `MmImage`.

### JSON — nlohmann/json (vendored v3.11.3 at `json_parser/nlohmann/json.hpp`)

Engine JSON consumers (`json_parser` read paths, `GenOperation::loadOperation`)
speak `nlohmann::json`. The GUI converts once at the boundary:

```cpp
// ui_modules/drawingoptions.cpp / parametersoptions.cpp
static nlohmann::json mmToJson(const QJsonObject& o);   // object
static nlohmann::json mmToJsonA(const QJsonArray& a);  // array
```

**Lenient accessors are mandatory** in engine JSON code: the GUI builds
some JSON with *string-typed* numbers/bools (the Equation generator appends
scale values as strings). Qt's `QJsonValue::toDouble()` tolerated that;
nlohmann's `get<double>()` **throws**. Use the `jnum`/`jbool`/`jstr`
helpers in `pariso/parisoobject.cpp` and `jgetstr` in `json_parser/*.cpp`
for any new engine JSON reading.

### Intentionally still Qt

- `jcollection` (json_parser/parisodef.h): the GUI's model/texture/material
  lists; its `QJsonArray` members feed the GUI loaders directly. Documented
  in the header.
- The bridge (`ui_modules/raytracerbridge.cpp`) and all widget code.

## Testing checklist after engine changes

1. Execute a script — progress bar moves, status text updates
2. Scale / Thickness / Twist operations (Equation generator)
3. Ray-trace render + progressive preview + image-textured model
4. Examples/collection list + sliders

## Phase 2 status

### 2a — GUI-side JSON → nlohmann (PARTIAL, by design)

Done: the **engine-feeding JSON path is fully nlohmann** —
`json_parser` (jiso/jpar), `GenOperation::loadOperation`, and the bridge's
**Materials/Texture parsing** (`applyScriptMaterial`, `applyPovPreset`,
preset table). The GUI converts QJson→nlohmann once at the edge
(`mmJson` overloads in `raytracerbridge.cpp`, `mmToJson`/`mmToJsonA` in
`drawingoptions.cpp`/`parametersoptions.cpp`). Lenient getters
(`mnum`/`mstr`, `jnum`/`jbool`/`jstr`, `jgetstr`) guard every read —
mandatory, because GUI-built JSON carries string-typed numbers/bools.

**Update (same session): the bridge's RayTrace-option parsing is now also
nlohmann.** The whole `buildScene` parsing body (Glass, Global, Lighting/
Lights, Camera, Atmosphere/Fog, AmbientOcclusion, Background/sky/Sun,
Iridescence, Reflection, ToneMapping, SphereTrace, legacy RT* fallbacks)
speaks nlohmann with the lenient getters (`mnum`/`mstr`/`mbool`/`mv_bool`,
`jobj`/`jarr`, `rgb3`). The script JSON crosses the GUI boundary exactly
once (`mmJson(modelJson)` at the top of `buildScene`); the only Qt left in
the bridge is the boundary itself (the `QJsonObject`/`QString&` parameters,
the `mmJson` converter, and the viewer `QImage` texture path).

**drawingoptions.cpp — model-JSON validation cluster converted.** The seven
validators (`VerifiedJsonModel`, `VerifiedIsoJsonModel`, `VerifiedParJsonModel`,
`VerifyIsoEmptySpace`, `VerifyParEmptySpace`, `VerifyIsoFieldEmptySpace`,
`VerifyParFieldEmptySpace`) now speak nlohmann with local lenient getters
(`jarr`/`jget`/`jvalInt`/`jvalUInt`). These are pure structural checks (field
array sizes, Grid/Vect int-ness, mandatory-field non-emptiness) — the kind of
logic that survives unchanged into a native GUI. The script JSON crosses the
boundary once per load (`mmToJson(...)` at the five `VerifiedJsonModel` call
sites). `ObjArrayToString` stays Qt (it produces a display QString).

**uicontrolserver.cpp (TCP control protocol) — JSON layer converted.**
`stateSnapshot`, `dispatchAction` (all ~30 actions), `handleRequest`,
`errJson`, and `findSliderIndex` now speak nlohmann (`jstr`/`jnum`/`jint`/
`jlower`/`jparseInt` lenient getters; `qj()` converts the GUI's
`CurrentJsonObject` once at the boundary). QJsonObject refs 24→2,
QJsonDocument 16→3, QJsonValue/QJsonParseError →0. What remains Qt is all
boundary: QTcpSocket transport, QByteArray HTTP framing, and widget
manipulation (QComboBox/QScrollBar/... — the server's job is to drive the
GUI).

### 2b — native AppKit PoC (DONE)

`mm_native/main.mm`: the Qt-free ray tracer rendering inside a plain AppKit
window — **zero Qt**. Build:

    clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
      raytracer/raytracer.cpp mathmodparser/mmp_parse.cc \
      mathmodparser/mmp_vm.cc -I. -framework AppKit \
      -framework CoreGraphics -o mm_native/mm_native

    mm_native/mm_native                    # opens a window
    mm_native/mm_native --render out.png   # headless PNG

Two macOS gotchas discovered and fixed (documented in the source):
1. `NSBitmapImageRep initWithBitmapDataPlanes:&planes` does **not** update
   the out-parameter on recent macOS — the allocated buffer is only
   reachable via `[rep bitmapData]`.
2. That rep expects memory bytes **R,G,B,A**; MmImage words are
   0xAARRGGBB (memory B,G,R,A) — swap R/B while copying, or colors invert
   (sky pink, amber glass blue).

**Phase 3 started — `mm_native` is now a script viewer.** It loads a real
MathMod JSON script (`--script model.json`), parses it with nlohmann, builds
Iso3D implicit surfaces and/or Param3D parametric surfaces (incl. Param3D_C
complex mode), applies the script's `Texture.Colors` procedural channels and
`RayTrace.Glass`, auto-frames the camera from the bounding sphere (or honors
`RayTrace.Camera`), and renders through the fully Qt-free engine. The windowed
mode adds **mouse-drag orbit** with **background re-rendering** (worker thread
+ mutex-protected result slot + 100 ms poll timer — no Qt, no main-thread
blocking). Headless mode: `--render out.png`.

    mm_native/mm_native --script model.json       # window + orbit
    mm_native/mm_native --script model.json --render out.png

The full interactive *mesh* viewer (QOpenGLWidget → NSOpenGLView/Metal, with
the pariso mesher) remains the large Phase-3 milestone after this.

### 2c — this document (DONE)

### Phase 3 — scene-assembly parity fixes (Red_Glass_Pyramid investigation)

The native viewer's scene assembly was diffed against the Qt app's
(`raytracerbridge.cpp` + `mathmod.cpp rayTraceCurrentModel`) and three real
mismatches were found and fixed in `mm_native/main.mm`:

1. **Gamma** — the tracer's compiled default is `gamma = 2.2`, but the Qt app
   renders with `setGamma(1.0)` (linear, matching the viewer shader). Without
   it the native crushed dark glass regions to pure black — the "black notch"
   artifact on glass scenes. Fixed: `rt.setGamma(1.0)`.
2. **Domain box (`hasBox`)** — the bridge clips implicit tracing to the
   component's sampling domain (inflated 3%/axis + 1e-3) and uses
   `boundRadius = 0.5·sqrt(extents²)`. The native now mirrors this exactly.
3. **Floor expression** — the plane/projection strings must be a *flat sum*
   `(x-(A))*(B)+(y-(C))*(D)+(z-(E))*(F)`; the expression parser rejects the
   per-term-parenthesised form with decimal operands ("Operator expected"),
   and a malformed floor expression makes the tracer spin (minutes per frame).

Investigation notes (verified by controlled renders):
- The remaining dark regions on multi-sphere glass scenes are **physically
  view-dependent**: sight lines that pass through 2+ glass spheres accumulate
  Beer-Lambert absorption (G=0 tint → green dies at the first crossing). They
  nearly vanish from elevated camera angles and are prominent at low ones.
  They originate in the Dec-22-evening glass rework (commit `ceb4b5f`:
  recursive Snell transmission + cumulative fade), *after* the earlier "clean"
  reference renders — the pre-rework tracer (`2e070af`) had no glass system.
- Render cost is dominated by **ambient occlusion + soft shadows** (~60% of
  trace time on the pyramid); glass recursion depth is *not* a significant
  factor (depth 4→1 measured no change).

**Root cause of the native viewer's black notches + slowness (found & fixed):**
`numArr()` in `mm_native/main.mm` only accepted JSON *numbers* for the domain
bounds (`Xmin`..`Zmax`), but scripts store them as *strings* (`"Xmin": ["-1.5"]`).
The Qt bridge evaluates those strings through the parser; the native parsed
nothing → the Iso3D surface got **no bounding sphere/box** (`hasBound=0`) → the
tracer's marcher selection fell through to `batchNewtonImplicit` (the unbounded
path), whose Newton steps tunnel through thin/min()-seam sheets (black notches)
and march the whole ray (slow). With bounds parsed, the surface takes the
bounded `batchScanImplicit` sphere-trace path: clean image, and ~38x faster
(33 s vs 749 s at 800x600; 33 s vs the Qt app's 124 s at 1024x768).
Also added `--dump-scene` to print the parsed scene (camera, bounds, glass,
lights) for parity debugging.

## Qt containment — the GUI is the ONLY Qt code — DONE

An audit showed the engine was already Qt-free IN CODE (every non-GUI
match was a comment). The one real leak was `jcollection` (the Qt-typed
GUI view-model with `QList`/`QJsonArray` members) declared in
`json_parser/parisodef.h`. It now lives in `ui_modules/collectionview.h`
(with its ctor/dtor in collectionview.cpp); `parisodef.h/.cpp` are 100%
Qt-free (the `QJsonArray`/`QList` includes are gone). **Boundary rule,
enforced by layout:** everything outside `ui_modules/` (pariso,
mathmodparser, json_parser, raytracer, rtscene, scriptmodel, mm_native)
links into any frontend without Qt; everything Qt lives under
`ui_modules/` and maps the core onto widgets via `collectionview`.
Replacing the Qt frontend = re-implementing `ui_modules/` against the
core's public API (Collection, ScriptModel, rtscene, RayTracer, the
mesher inputs) — nothing else needs to change.

## Step 4 (continued) — script Grid, vertex colors, multi-component faces — DONE

- **Script "Grid"**: `ScriptModel::fillMesherGrid` fills the mesher's
  per-component grid vector (parametric takes it — `ParBuild` reads
  (ugrid, vgrid) per component itself, so script grids apply EXACTLY:
  Trefoil meshes at its script 400x50, Planar_Enneper at 400x800).
  Implicit models build at `mesherGridHint()` (the script's max Grid)
  instead: the per-component `gridnotnull` path needs the worker-grid
  resync the GUI performs and headless frontends do not (the GUI itself
  meshes such models at its slider grid).
- **Per-vertex colors**: the OBJ writer emits `vc` from the layout's
  r,g,b (the mesher's texture programs fill them; untextured models
  carry the component default).
- **Multi-component parametric faces**: `ParamBuild` fills
  `componentsinfos.ParametricGrid` with (ugrid, vgrid) per component —
  the writer emits the FramesSave quad loop over those pairs (the
  polygon list is not the surface for parametrics).
- **The Fct priming fix** (completes the stale-sizing fix above):
  `InitMasterParsers()` primes the function parsers with pi/ThreadId/the
  imported built-ins — at the OLD FunctSize. The resize therefore
  re-applies the same priming to the fresh array (both Iso and Par), so
  function bodies can call imports deterministically (MandelTemple's
  Fxyz-level MandelFractal call meshes; the old code only worked while
  the previous model's size happened to cover the links — the same heap
  luck as the sizing bug).

## Deep convergence (first slice) — CND + mesher textures in the core — DONE

The last pieces of engine knowledge trapped in the GUI's field loader
now live in the core (`ScriptModel`):

- **`fillMesherCnd`** (implicit): the joined `Cnd` expressions become
  `mt.Condition` + `cndnotnull`, and each component's "condition empty
  after stripping" flag is captured (`mesherCndEmpty()`) — exactly what
  the GUI's ISO_CND case puts into `componentsinfos.ParisoCondition`
  (CNDCalculation skips clipping for those). The native viewer assigns
  them before `run()`.
- **`fillMesherTexture`**: the ENTRY-level `Texture` (Colors + Noise)
  becomes `mt.RGBT_STR` / `mt.NOISE_STR` — the same strings the GUI's
  `LoadTexture` feeds — so the mesher's vertex-color channels (RgbtParser,
  which knows the mesher variables via ColorFunctParameters) produce real
  per-vertex colors: OBJ `vc` lines are no longer defaults for textured
  models (JuliaFractal's `R=8*z` evaluates per vertex).

**The "Vect" key — the psh()/get() slot count (the last mesher gap):**
models whose functions use the parser's `psh()`/`get()` vector-evaluation
slots (13 in the default collection, e.g. MandelbrotIsoSpheres'
`MandelbrotSpheres = psh((0),MandelFractal(...))...`) declare `"Vect":
["5"]` — the GUI's ISO_VECT/PAR_VECT cases feed it to
`vectnotnull`/`nbvariables`, which is what `AllocateStackMemory` reserves
per parser. Without it the evaluations produce nothing (empty field →
"no surface", no error anywhere). `ScriptModel::fillMesherVect` now
carries it for both kinds. (An earlier "GUI meshes it" observation was a
STALE state message from the startup model — the GUI's `message` member
keeps the previous text when a model produces nothing; the real GUI mesh
is below.)

**The parity proof — headless mesher == GUI mesher, counts exactly:**

| model | GUI (state message) | native |
|---|---|---|
| Gyroid_Fundamental_Patch (CND) @100 | Vertices[25347] Polygons[26047] | **25347 / 26047** |
| Cayley_1 (CND) @64 | Vertices[11500] Polygons[12750] | **11500 / 12750** |
| Tetrahedral (control) @64 | Vertices[10272] Polygons[10280] | **10272 / 10280** |
| MandelbrotIsoSpheres (Vect+psh, imports-in-Funct, texture) @200 | Vertices[258753] Polygons[123943] | **258753 / 123943** |

Also noteworthy from this investigation: the GUI's stale-size protection
was actually `FunctSize = lst.size() + componentsNumber` PRE-SET by the
field loader (plus the InitMasterParsers priming at the old size) — the
pariso resize+priming fixes now make that belt unnecessary; the parse is
correct on fresh objects regardless of caller.

**Per-component implicit grids + parametric CND — DONE (same round):**
the earlier "no surface" that blocked the per-component grid path turned
out to be the Vect bug, not the grid — with `fillMesherGrid` re-enabled
for implicit models (frontends build at `mesherGridHint()` = the script's
max Grid, keeping XYZgrid/GridVal consistent; `gridnotnull` lets
ParseExpression apply the PER-COMPONENT limits, buffers sized at the max
via initgrid(), workers synced by ThreadParsersCopy), the non-uniform
models mesh and match the GUI EXACTLY:

| model (Grid) | GUI | native |
|---|---|---|
| BrokenJar (150/60/150/60) | Vertices[326453] Polygons[324842] | **326453 / 324842** |
| Models_Intersection (30/20) | Vertices[4600] Polygons[4779] | **4600 / 4779** |
| Bouncing Ball (25/15/5) | Vertices[1241] Polygons[922] | **1241 / 922** |

`ScriptModel::fillMesherParCnd` ports the GUI's PAR_CND case
(`expression_CND` + the same per-component "condition empty" flags);
the native viewer assigns `componentsinfos.ParisoCondition` for both
kinds before `run()`. Parametric CND parity: Shell **13310 ≡ 13310**,
Double Helical curve **28824 ≡ 28824** (exact); Super Formula meshes the
identical surface (bbox X[-0.990,0.909] Y[-0.963,0.963] Z[-0.984,0.984]
— bit-identical to the GUI, proving the same domain and slider `S`) but
its vertex count differed by ~1.5% (16398 vs 16648).

**RESOLVED — the GUI's displayed number comes from churned state, not
the native's.** Instrumented CNDCalculation (temporary fprintfs in the
SHARED pariso code, captured on both frontends) showed the GUI runs
CNDCalculation THREE times for one displayed result, all over the same
12544-vertex base mesh (NbVertexTmp=12544 in every call — so NOT
re-clipping a clipped mesh; each call rebuilds fresh). But the CND
classification CHANGES between calls: call 1 gives evalTrue=4772 /
finalTris=30423 — bit-identical to the native's single deterministic
pass; calls 2-3 give evalTrue=5116 / finalTris=30798 (and the
componentsinfos.ParisoCondition flag vector accumulates 1->2->1 across
them). The native's one-pass result IS the GUI's clean first pass; the
GUI's displayed 16648 comes from a later pass whose evaluation inputs
churned (flag accumulation + changed evaluation inputs — most plausibly
slider re-initialisation on field reload, since the CND itself and the
mesh are identical). A GUI-side state-management follow-up (reset
LocalScene/component state — flags and slider values — before each fresh
calculation) would make the GUI's displayed figure match its own first
pass; the native needs no change and is the deterministic reference.

**Pigments — DONE (same round):** `ScriptModel::fillMesherPigment`
ports the GUI's `LoadPigment`: flattens `Colors[].Color.Vrgba` into
`VRGBT_STR` (trailing `;` included — `HowManyVariables` tolerates it;
the VRgbt parse is gated on `VRgbtSize % 5 == 0`), carries Gradient /
Noise verbatim (stripped), and sets `VRgbtSize` (which sizes the
VRgbtParser array in AllocateMasterParsers). Called AFTER
fillMesherTexture so the pigment's Noise overrides the texture's —
the same order as the GUI's ShowJsonModel. The entry-level Pigment
exists on exactly two models (DuplinCyclides, pseudo_Duplin); both mesh
with counts IDENTICAL to the GUI (DuplinCyclides @64: 17288 ≡ 17288;
pseudo_Duplin @64: 17472/17473 ≡ 17472/17473).

A documented pariso quirk (SHARED by both frontends — verified by GUI
screenshot): for these two models the pigment gradient values fall
outside the V-stop bracket range, so CalculateColorsPoints writes no
interpolated color and the vertices keep the default tint — the GUI
renders them uniformly tinted as well. The strings/parsers/pipeline are
wired identically; the visible-color outcome is pariso's shared
bracket logic, not frontend glue.

## The on-screen native mesh viewport — DONE

The last roadmap item. `--view [out.png]` rasterizes the mesher output;
without a path it opens the interactive orbit window (drag to orbit,
background re-render — OrbitView's new mesh mode).

- **`MeshData` + `buildMeshData`** — vertices (position/normal/color from
  the 10-float layout), faces, bounds center/radius.
- **`extractMeshFaces`** — the face topology is now a SINGLE source of
  truth shared by the OBJ writer and the viewport (parametric: ParametricGrid
  quads + fallback; implicit: the PolyNumber-offset polygon list, n-gons
  included). The OBJ output stayed byte-identical after the refactor
  (verified: Tetra + Super Formula diffs clean).
- **`renderMeshToImage`** — software rasterizer: perspective projection
  (the same Camera as the RT path), fan-triangulated n-gons, z-buffer,
  GOURAUD shading (per-pixel interpolated vertex normals + vertex
  colours), two-sided key/fill Lambert + Blinn-Phong specular against a
  fixed world two-light rig. The mesher's vertex colors show through —
  including the CND clip coloring (Super Formula renders green/magenta
  clipped vs kept regions), which makes the viewport a genuine inspection
  tool, not just a picture.
- **`runMesher` refactor** — the mesher run is now shared by `--mesh`
  (OBJ) and `--view` (rasterize); the mesher objects stay alive until the
  caller is done reading `ls` (same lifetime rule as before).
- **`showOrbitWindow`** — the window block extracted from main(); both
  the RT path and the mesh viewport use it (RT window path re-verified
  alive; RGP RT render byte-identical).

Verified: Tetra / Super Formula / Trefoil_Knot_Sweep `--view` PNGs render
correctly (smooth shading, CND colors, parametric quads); both window
modes launch and stay alive.

Known gaps after this round: the GUI-side adoption of the core fills
(the GUI's LoadMandatoryAndOptionnalFields remains widget/tree plumbing;
its ENGINE knowledge — fields, CND, textures, pigments, grids, sliders,
imports, Vect — now has single-source-of-truth counterparts in ScriptModel
for any frontend to use), the GUI's cumulative re-clip bug on repeated CND
calculations (native is the more correct frontend — see the Super Formula
resolution above), and wiring the viewport's lights to the scene's light rig (the current
fixed two-light studio is deliberate — the viewport frames the mesh, not
the scene).

## Step 4 (first slice) — the native implicit MESHER — DONE

`mm_native --mesh [out.obj] [--grid N]` meshes Iso3D models through the
SAME pariso mesher the Qt viewer uses — headlessly, no Qt:

- `ScriptModel::fillIsoMesherInputs(IsoMasterThread&, error)` fills the
  mesher's master-thread inputs from the script's Iso3D node — exactly
  what the GUI's field loader does (arrays `';'`-joined with whitespace
  stripped per `ObjArrayToString`, `componentsNumber` = Fxyz count,
  `Const`/`Funct` flagged when present, domains only when present).
- The viewer then runs `ParserIso()` (constants, functions, imports,
  domain evaluation — all of pariso's own machinery), `ThreadParsersCopy`
  and `run()` (field + isosurface extraction) and writes an OBJ:
  positions/normals from the GL viewer's 10-float vertex layout
  (`r,g,b,a | nx,ny,nz | x,y,z` — established empirically; v0 of the
  Tetrahedral satisfies its implicit equation to 0.02).
- Native build grows `pariso/parisoobject.cpp` +
  `pariso/isosurface/Iso3D.cpp` (pariso is fully Qt-free — `MmThread`
  replaced the QThread inheritance long ago).

Verified: Tetrahedral 57,480 verts / 344,832 tris (point-cloud preview
shows the exact three-lobed surface the RT renders); Red_Glass_Pyramid
meshes (38 MB OBJ); const-only, funct-only and const+funct scripts mesh
(the `bump` function measurably adds triangulation: 53,832 vs 37,320
verts); RT render byte-identical; Qt app builds clean. NOTE: scripts
with the invalid `Funct` name syntax (`"bump(x,y,z)=..."` instead of
`"bump=..."`) fail at the mesher parse — pariso, the GUI and the native
all register the name verbatim, so this is parity, not a regression.

**Parametric mesher inputs — DONE:** `ScriptModel::fillParMesherInputs`
fills a `ParMasterThread` from the Param3D/Param3D_C/Param4D/Param4D_C
node (Fx/Fy/Fz [+Fw], Umin..Vmax, Const/Funct, the kind flags — ASSIGNED,
because the `Par3D` constructor leaves `param4D` at -1, a truthy value
that would send the parsers down the 4D path). The mesher's sliders are
frozen from the script's `Sliders` defaults (`fillMesherSliders`) —
domain expressions like `"3/10+umin/100"` reference them and the parsers
reject unknown names.

**TWO LATENT PARISO BUGS FOUND AND FIXED (they affect the Qt app too):**
1. *Stale function-parser sizing* — `parse_expression()` / `ParserIso()`
   allocate `Fct`/`Fct_C` and the `UsedFunct`/`UsedFunct2` tables inside
   `InitMasterParsers()`/`initparser()` using the PREVIOUS parse's
   `FunctSize` (zero on a fresh master thread), then compute the CURRENT
   `FunctSize` and write `Fct[i]` beyond the allocation — heap corruption.
   On a fresh process this is deterministic SIGSEGV/bad_alloc for
   function-heavy models (Trefoil_Knot_Sweep: 33 functions, 3/3 crashes;
   Planar_Enneper: 3 functions, ~1-in-5 — heap slack usually hid it,
   which is why the shipped GUI "worked"). Both parse entries now resize
   the function-dependent arrays at the current `FunctSize` before first
   use (nothing links to them yet at that point).
2. *Misread mesher output layout* (native-side, but the trap is in
   pariso's naming): in `ObjectProperties`, `VertxNumber` is the TRUE
   vertex count, `PolyNumber` is the START OFFSET of the isosurface
   polygons inside the flat index list, `NbPolygnNbVertexPtMin` is the
   POLYGON count and `PolyIndices_localPtMin[p]` the polygon sizes — the
   GUI's `FramesSave` is the reference. The native OBJ writer now emits
   exactly that: implicit faces as n-gons from the offset+sizes,
   parametric faces as the u-major GRID QUADS (the polygon list is not
   the surface for parametrics; single-component grids — multi-component
   parametrics are a follow-up).

**Verified:** Trefoil 3/3 stable (was 3/3 crashing), Planar_Enneper 5/5
(was ~1-in-5 crashing), Blobby/Tetrahedral/cf_test mesh with correct
V≈F polygon counts; Trefoil OBJ faces validated (99x99 quads, indices in
range); the Qt app (which shares these pariso files) meshes the
function-heavy models deterministically now and its RT renders stay
byte-identical (`8174a2bb…` / `9d1d34c2…`).

Known follow-ups (step 4 remainder): script `Grid` values (native uses
`--grid`, default 150), multi-component parametric face grids, per-vertex
COLORS in the OBJ (the layout carries them; the texture programs are the
GUI's), CND conditions, and an on-screen mesh viewport (the OBJ is the
deliverable for now).

## GUI convergence (first slice) — the GUI loads through the core — DONE

The GUI's collection load no longer re-derives the file's structure:
`Mathmod` now owns a `scriptmodel::Collection scriptCollection` (the
engine-side reader), and BOTH load paths (`LoadCollectionFileDirect` and
`LoadNewFileModels`) parse through it. `PopulateCollectionFromJson`
(QJsonObject re-walk + `mmToJson` round-trips) is REPLACED by
`PopulateCollection(const scriptmodel::Collection&)`: it maps the core's
typed entries (`isIso`/`isParametric`/`isPariso`, names, kinds) onto the
widget view-model structs (`jiso`/`jpar`/`jpariso`) in file order —
the "which entries exist / what are they called" knowledge now lives in
exactly one place. The RT material-name lookup
(`"RayTrace"."Material": "name"`) goes through
`scriptCollection.findMaterial(...)` — the SAME semantics the native
viewer uses — with a small recursive `qobjFromNlohmann` bridge for
`applyRayTracerMaterial`. `ClearCollectionState` resets the core
collection too. `Collection`'s ParIso naming now prefers the entry-level
`"Name"` (the GUI list's convention), sub-part names as fallback.

**Second slice — the startup flow converged too:**
`Parametersoptions::LoadCollectionModels` (the app-startup loader) no
longer carries its own copy of the model walk (it was the THIRD one):
it now loads the same file (user-configured `JsCollectionFile`, else the
`::/mathmodcollection.js` resource, via the new
`Collection::loadFromString`) into the core and maps the widget structs
through the SHARED `collectionview::populateModels` — a new Qt-glue
module (`ui_modules/collectionview.{h,cpp}`) that is THE single
"core entries -> widget structs" implementation, used by both the
startup and file-load flows. The texture/pigment/material widget lists
(`JTextures`/`JPigments`/`JMaterials` + combo names) are built from the
core's verbatim arrays through the `collectionview` nlohmann->QJson
bridge (the bridge moved out of mathmod.cpp into the shared module).
`LoadNewFileModels` resets the core before loading so a non-collection
file lists nothing, exactly as the old QJsonObject walk did.

**Third slice — the Qt collection parse is GONE.** There is no save
flow in the GUI (the collection is read-only), so `JSONMathModels` had
no legitimate second consumer: `JSON_choice_activated` (the model-
selection handler — the deep QJsonObject-driven field-load pipeline) now
iterates the CORE's entries and converts ONE matched entry via
`collectionview::qobjFromNlohmann` for the field loaders below (branch
conditions keep their exact evaluation order, preserving the
`param3d_C`/`param4D`/... flag side effects). With that, the
`JSONMathModels` member, both `ReadJsonFile` collection loads and
`LoadCollectionModels`' `Jcollection` output are deleted — the
collection file is now parsed EXACTLY ONCE, by the engine-side reader
(`Collection::loadFromString` for the resource load).

A regression this surfaced (and fixed): `Collection`'s ParIso naming
only handled ARRAY-form `Name`; ParIso entries carry a STRING
entry-level `"Name"` (e.g. `"Pariso_01"` — the GUI list's title), so
titles had fallen back to sub-part names. Both forms are handled now.

Still Qt-side (deliberately): the index-based material dropdown (GUI
state) and the property-panel field loaders themselves (they consume the
converted entry — converting THEM to nlohmann is the remaining deep
refactor, if ever worth it).

**Verified (third slice):** all three model-kind branches headless —
Iso (`Tetrahedral`), Parametric (`Planar_Enneper`), ParIso
(`Pariso_01`) — select + mesh fine; `Blobby_Torus` now unambiguously
selects the Param3D entry; Tetrahedral/Red_Glass_Pyramid RT renders
byte-identical (`8174a2bb…` / `9d1d34c2…`); builds clean.

**Verified:** real `mathmodcollection.js` loads through the converged
path headlessly (421 models; `select_model` + mesh `run` fine);
Tetrahedral and Red_Glass_Pyramid RT renders byte-identical
(`8174a2bb…` / `9d1d34c2…`); native RGP byte-identical; both builds
clean.

## Step 3c — the engine-side collection reader — DONE

`scriptmodel/collection.{h,cpp}` reads a MathMod collection file (the
`{"MathModels": [...], "TexturesList", "MaterialList", "PigmentsList"}`
format) into plain nlohmann data — `CollectionEntry { name, script, kind
flags }` + the auxiliary lists, with `findModel(name)` and
`findMaterial(name)` (the RT "Material" preset lookup semantics: trimmed,
case-insensitive, returns the entry's `Material` object). The GUI's
`jcollection` stays Qt-typed ON PURPOSE (its QJsonArray members feed the
widget loaders); this is its engine counterpart for non-Qt frontends, not
a replacement.

**The native viewer gained collection support:**

    mm_native --collection mycollection.js --model Name [--render out.png]

(`--model` omitted → lists the first 20 names). `loadScript` was split
into `loadScriptJson(J, ...)` + a path wrapper so collection entries feed
the exact same scene assembly.

**Verified:** the real `mathmodcollection.js` parses (421 models);
Tetrahedral (Iso3D) and Planar_Enneper (Param3D whose Fx/Fy/Fz reference
the script's constants — proving JSON-mode Const+Funct registration
through the collection path) render; unknown model → clean error; the
`--script` path is byte-identical (`e67a2619…`).

**Mesher-texture-channel filter (follow-up, DONE):** collection entries
may carry a MESHER-style top-level `Texture` (channels using
`i_indx`/`j_indx`/`max_i`/`max_j` grid indices — the GUI computes those
per mesh vertex and NEVER feeds them to the ray tracer, whose real-mode
shading parsers know `x,y,z,u,v,t` + constants + functions only). The
native's `Texture.Colors` flow now skips such channels
(`usesMesherIndices()` in main.mm — identifier-token scan, whole-word
match), mirroring the GUI's RT path: a model whose only texture is
mesher-style renders with flat shading in both apps. Verified:
Planar_Enneper renders with no parse error; RT-style channels (e.g.
Red_Glass_Pyramid) are untouched (byte-identical render).

**Parser-evaluated domains + slider defaults (same follow-up, DONE):**
the filter test exposed that the native's plain-`strtod` bound parsing
also failed on expression domains — `"2*pi"` and constant expressions
like `"3/10+umin/100"` (referencing a SLIDER) silently fell back to the
`[0,1]` defaults, so every native parametric with a symbolic domain
traced the wrong region (Planar_Enneper's `cos(v)/u` diverged at u=0 and
rendered nothing). Fixed in two places:
- `ScriptModel` JSON mode now parses the entry's `"Sliders"` defaults
  (parallel `Name`/`Position` arrays — Position IS the frozen value a
  GUI-less frontend has), so `evalScalar` resolves constant expressions
  that reference sliders, exactly like the bridge freezing
  `SliderValues`.
- the native evaluates every domain (Iso3D `Xmin..Zmax`, Param3D
  `Umin..Vmax`) through `ScriptModel::evalScalar`, and hands the RAW
  domain strings to `Surface::uMin..` (the tracer evaluates constant
  expressions with the registered constants — the same strings the Qt
  bridge passes).
Verified: Planar_Enneper renders its surface (was blank); Blobby_Torus
(2*pi domains) renders; Red_Glass_Pyramid byte-identical. Note:
collections may contain DUPLICATE model names (the default
`mathmodcollection.js` has three "Blobby_Torus" entries — two ParIso);
`findModel` returns the first, like the GUI list, and ParIso entries are
(not yet) ray-traceable — the "no surfaces" error for such a pick is
correct behavior. `--index N` (default 0) disambiguates same-named
entries (`--model Blobby_Torus --index 2` renders the Param3D one); the
name listing prints `[i]` indices.

**Parametric bounds sampling (parity gap CLOSED):** `ScriptModel::
sampleParametricBounds(Bounds&, error, NS=48)` is the Qt app's coarse
sampler, JSON-mode: the model's internal functions are compiled once
(constants + sliders + pi), linked into per-channel parsers
(`MPParser::AddFunction`), and the fx/fy/fz formulas are sampled over
their evaluated domains (first component that samples wins). The native
viewer uses it for the scene bounds instead of the ±2 origin box, so
camera framing now matches the actual surface — same NS=48 last-resort
path as the bridge. Verified: Planar_Enneper bounds `(-2.04,-2.04,-0.75)
.. (2.04,2.04,0.75)` (sampled, was ±2), Blobby_Torus `--index 2` framed
correctly, Red_Glass_Pyramid byte-identical.

## Step 3b — the `ScriptModel` facade — DONE

The Qt app's ray-tracer path no longer goes through a GUI-side bridge at
all: `scriptmodel/scriptmodel.h/.cpp` is a Qt-free facade that owns every
piece of knowledge a frontend needs about a loaded script model, and
`ui_modules/raytracerbridge.{h,cpp}` is DELETED.

- **Two construction modes, one registration path.**
  `ScriptModel(script, iso, par)` — master-thread mode (the Qt app):
  constants, sliders, user functions and the resolved `Import` built-ins
  are copied from the pariso master thread (the source of truth the mesher
  also uses). `ScriptModel::fromJson(script)` — JSON mode (frontends
  without pariso): the script's `Const`/`Funct`/`Import` lists are parsed
  directly (pariso's `';'`-separated `name=expr` format; constants are
  evaluated sequentially with mathmodparser; imports resolve against
  pariso's `InternalFunctions` table with the GUI's matcher semantics).
  Both modes fill the SAME normalized vectors, so `registerInto(rt)` is
  one code path everywhere.
- **`buildScene`** (the old bridge body) is now `ScriptModel::buildScene`
  (master-thread mode); it calls `registerInto` + `globalShading` itself.
  `evalScalar` (model constants + sliders + pi) became a member too — the
  native viewer can adopt it when it needs parser-evaluated domains.
- **The native viewer closed its last registration gap**: `mm_native`
  now links `scriptmodel/scriptmodel.cpp` + `pariso/commun.cpp` (the
  import table's home) and registers the script's constants, internal
  functions and imports before tracing — scripts that call user functions
  or use constants now render natively (they used to fail to parse).
  NOTE the MathMod `Funct` convention: `name=expr` WITHOUT parentheses
  (`"bump=sin(...)"`), matching the collection's `"Fx=u"` style.
- Native build line (updated in `main.mm`'s header):

      clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
        rtscene/rscene.cpp scriptmodel/scriptmodel.cpp \
        pariso/commun.cpp raytracer/raytracer.cpp \
        mathmodparser/mmp_parse.cc mathmodparser/mmp_vm.cc \
        -I. -framework AppKit -framework CoreGraphics -o mm_native/mm_native

**Verified:** Qt app + native both build; Tetrahedral and
Red_Glass_Pyramid Qt renders are byte-identical across the migration
(`8174a2bb…` / `9d1d34c2…`); the native RGP render is byte-identical
(`e67a2619…`); a new native capability test (script with `Const` +
`Funct` called from `Fxyz`) renders correctly, with the constant path
proven by `a=2.0` making `a*8*x*y*z` byte-identical to `16*x*y*z`.
Known JSON-mode gaps (documented): sliders are not registered (no
`Slider` values to freeze without the GUI), and per-model `Texture`
global shading stays the master-thread mode's job (the native viewer has
its own `Texture.Colors` flow).

## Step 3a — Qt-free bridge (`ViewerState`) — DONE

The first step of making the Qt GUI a pure frontend: `mathmodbridge::
buildScene` no longer touches Qt at all.

- **`rtscene::ViewerState`** (rscene.h): a plain-data snapshot of the GUI's
  appearance state that affects shading — front/back palette colors, per-
  component procedural texture/pigment slots (nlohmann form), per-component
  image textures (`MmImage`), the image-texture toggle/projection, and the
  CND block toggles. The GUI fills it in `rayTraceCurrentModel`; the bridge
  consumes it. `rtscene::componentShading` (the viewer's precedence: image >
  component slot > global texture > pigment > component color) moved from
  the bridge into the shared module.
- **`buildScene` signature**: `(const nlohmann::json& J, Iso3D*, Par3D*,
  RayTracer&, std::string& error, hasMeshBounds, meshMin, meshMax,
  const ViewerState*)` — the QJsonObject→nlohmann conversion now happens at
  the GUI's own boundary (mathmod.cpp reuses its existing parse), and the
  error is a `std::string`. The bridge includes the pariso headers directly
  (no `mathmod.h`, no Qt headers, no Qt symbols — verified by grep).
- `qimageToMm` moved to the Qt side (mathmod.cpp).

**Verified:** both reference renders (Tetrahedral — palette path;
Red_Glass_Pyramid — glass/lights/floor/camera path) are **byte-identical**
before and after the refactor (Qt 6.12 app, driven headlessly via the TCP
control protocol).

**What is left before "Qt = frontend":** step 3b — a Qt-free `ScriptModel`
facade over pariso (load/run/mesh/bounds + constants/functions/imports),
which would also close the native viewer's last parity gap (it cannot yet
register the script's constants, internal functions or imports); step 3c —
an nlohmann collection reader beside `jcollection`.

## Step 2 — the shared scene module (`rtscene/`) — DONE

The Phase-3 hunt found three separate drifts between the Qt app and the
native viewer (string-typed bounds, gamma, floor distance field). Step 2
removes the class of bug: the scene assembly that turns a script JSON into
ray-tracer state now lives in ONE Qt-free module, `rtscene/rscene.{h,cpp}`,
and both applications call it.

**What moved into `rtscene/`** (extracted from the Qt bridge — the reference
behavior — and the duplicated native/floor copies):

- the lenient nlohmann getters (`jnum`/`jbool`/`jstr`/`mv_bool`/`jobj`/
  `jarr`/`rgb3`/`trim`/`lower`; `jnum` now also parses numeric strings, the
  union of the two former getter families),
- the whole `"RayTrace"` option parse + apply: batch mode/size, AA samples,
  glass (per-surface flags + scene-wide Glow/Spec), shadows (+ legacy
  `RTShadows`), soft shadows, area radius, the multi-light rig, reflection
  override, depth of field, fog, AO, background/sky/sun, tone mapping,
  iridescence, the pinned `"Camera"`, and `Tracing.SphereTrace` resolution,
- the script `"Materials"` array (POV presets + explicit keys) — the native
  viewer did not support materials at all before,
- the per-surface **domain bounds** (bounding sphere + 3%-inflated box) and
  the scene `Bounds` volume,
- the checker/hex **floor** builder (flat-sum expression form, sphere
  tracing on — the Phase-3 parity fixes; the Qt app's floor now gets the
  floor-sphere-trace speedup too),
- camera/lights from the bounding volume (`autoCamera`, `placeLights`,
  `applyScriptCamera`).

**Callers now:**

- `ui_modules/raytracerbridge.cpp` — keeps only the Qt-side parts: the
  `QJsonObject→nlohmann` boundary, constants/sliders/internal functions/
  imports from the pariso master thread, the viewer's mesh-bounds path,
  per-component viewer shading (image textures, procedural slots,
  front/back colors) and the parametric coarse-sampling bounds fallback.
  1329 → 603 lines.
- `ui_modules/mathmod.cpp rayTraceCurrentModel` — the floor/camera/light
  blocks now read `rtscene::ScriptOptions` (one parse) and call
  `buildFloor`/`applyScriptCamera`; the duplicated QJson floor-expression
  code is gone.
- `mm_native/main.mm` — keeps only raw-JSON surface extraction, the
  `Texture.Colors` channels and the AppKit/orbit UI; everything else is
  `rtscene` calls. Build (note the extra source):

      clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
        rtscene/rscene.cpp raytracer/raytracer.cpp \
        mathmodparser/mmp_parse.cc mathmodparser/mmp_vm.cc \
        -I. -framework AppKit -framework CoreGraphics -o mm_native/mm_native

  (`rscene.cpp` includes `mathmodparser/mmp_bridge.h` for the header-only
  `mmpswitch` batch-mode knob; `MathMod.pro` gained `rtscene/rscene.{h,cpp}`.)

**Verified:** Qt 6.12 app builds and links clean; `Red_Glass_Pyramid.js`
renders identically in geometry/bounds/camera/glass before and after (the
only pixel change is lighting: the native now uses the Qt bridge's script-
light defaults — ambient 0, base diffuse 0.62 — instead of its former
`Light`-struct defaults 0.18/0.65, which WAS a drift); Honey_Drop,
Jelly_Cube and Pov_Starter render correctly through the shared path. The
script-less built-in demo seeds its two-light studio through the shared
light rig (the script-less default light is the Qt bridge's dimmer key).

**Regression found & fixed same day (the "default material" bug):** the
extraction had turned the bridge's absent-`"Glass"` sentinel from a NULL
json into `jobj()`'s empty object — and the glass truthiness check
(`mv_bool(...) ? b : gjv.is_object()`) reads an empty object as "glass
on", so EVERY script without a `"RayTrace"` object rendered as clear
glass (dark, fresnel-glossy) after step 2. Fix in `parseScriptOptions`:
the absent key must yield `nlohmann::json()` (null). Lesson recorded in
the source: **`jobj()` is for READING sub-keys, never for key-presence
truthiness.** Red_Glass_Pyramid (script with Glass) renders
byte-identical before/after the fix.

A second, latent bug surfaced during the same hunt and was fixed in
`MathMod::rayTraceCurrentModel`: the viewer camera AND the viewer-driven
light were both gated on `difMaximum > 0` (the mesh fit). The light only
needs the viewer orientation, and a pinned script camera needs no fit at
all — both are now installed unconditionally (headlight anchors behind
the bounding-box center when no fit exists yet), so a script can never
silently fall back to the bridge's dim default studio light.

**Deliberately still app-side (not drift material):** the apps' default
camera presentation (Qt reuses the viewer rotation; the native orbits),
`gamma 1.0` (both set it), and the viewer-driven light in the Qt app.

**Qt audit after step 2:** the engine (`mathmodparser/`, `raytracer/`,
`pariso/`, `rtscene/`, and `json_parser/` minus the vendored nlohmann) is
now *literally* zero-Qt — the stale `#include <QtCore>` in
`isotransformation.h` and the commented-out QString block in
`Iso3D.cpp::AddThickness` were removed. The only Qt outside `ui_modules/`
is `jcollection` (parisodef.h), Qt on purpose: the GUI's model/texture/
material lists that feed the GUI loaders directly.

**Known remaining gaps (documented, not yet shared):** the native viewer
does not register the script's `Const`/internal functions/`Import` entries
(the bridge pulls those from the pariso master thread — wiring them from
raw JSON is the next parity step), parametric scene bounds differ (the Qt
app coarse-samples the formulas; the native uses a ±2 origin box), and the
bridge still rejects `Param4D` models at the entry check.
