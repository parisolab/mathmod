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
