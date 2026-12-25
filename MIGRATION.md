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

Still Qt-side (deliberately, for now): `ReadJsonFile`/`JSONMathModels`
(the save/tree flows) and the index-based material dropdown (GUI state).
The file is parsed once by Qt and once by the core during the transition;
collapsing that is a save-flow refactor.

**Verified (second slice):** startup + file-load paths headless (421-model
default and 2-model test collection: select + mesh run fine);
Tetrahedral/Red_Glass_Pyramid RT renders byte-identical
(`8174a2bb…` / `9d1d34c2…`); builds clean.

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
