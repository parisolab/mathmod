/***************************************************************************
 *   Copyright (C) 2027 by Abderrahman Taha                                *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA          *
 ***************************************************************************/

#ifndef RSCENE_H
#define RSCENE_H

// ===========================================================================
// rtscene — the SHARED, Qt-free ray-tracer scene module (migration step 2).
//
// Everything that turns a MathMod script's JSON into ray-tracer state used
// to live in two divergent copies: the Qt app (ui_modules/raytracerbridge.cpp
// + the floor/camera/light block of MathMod::rayTraceCurrentModel) and the
// native viewer (mm_native/main.mm). The two drifted repeatedly (the
// Phase-3 "black notches" hunt was three such drifts: string-typed domain
// bounds, the gamma default, the floor distance field). This module is the
// single source of truth for:
//
//   - the lenient nlohmann JSON getters (script JSON is type-lenient —
//     numeric strings everywhere; get<T>() throws, so every read is one of
//     these helpers — see MIGRATION.md),
//   - "RayTrace" option parsing + application (batch / AA / glass / shadows
//     / soft shadows / area radius / multi-light rig / reflection / camera
//     aperture / fog / ambient occlusion / background / sky / sun / tone
//     mapping / iridescence),
//   - the script "Materials" array (POV-style presets + explicit keys),
//   - per-component SphereTrace resolution (RayTrace.Tracing + legacy keys),
//   - the per-surface bounding sphere + domain box from a sampling domain,
//   - the scene bounding volume, the auto-framed camera and the default /
//     script light placement,
//   - the checker / hex floor builder.
//
// What stays OUT (deliberately):
//   - registering the model's constants / internal functions / imports into
//     the tracer (input is a pariso MasterThread — Qt-app side; the bridge
//     does it before calling in here),
//   - the viewer's mesh-bounds path and the per-component viewer shading
//     (image textures, procedural slots, front/back colors — GUI state),
//   - the apps' own default camera presentation (the Qt viewer reuses its
//     rotation; the native viewer orbits) — this module only provides the
//     script-pinned camera and the bridge's auto-framing fallback.
//
// Dependencies: raytracer/raytracer.h, json_parser/nlohmann/json.hpp,
// mathmodparser/mmp_bridge.h (for the mmpswitch batch-mode knob). No Qt.
// ===========================================================================

#include "raytracer/raytracer.h"
#include "json_parser/nlohmann/json.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rtscene {

using raytracer::Camera;
using raytracer::Light;
using raytracer::Rgba;
using raytracer::Surface;
using raytracer::Vec3;

// ---------------------------------------------------------------------------
// Lenient JSON getters. The GUI builds some script JSON with STRING-typed
// numbers/bools (the Equation generator appends scale values as strings;
// domain bounds are stored as strings), so every read is guarded. Numbers
// also accept numeric strings ("1.5") — the union of the two former
// getter families (bridge mnum + native jnum).
// ---------------------------------------------------------------------------
bool        jnum(const nlohmann::json& j, const char* k, double& out);
bool        jbool(const nlohmann::json& j, const char* k, bool& out);
std::string jstr(const nlohmann::json& j, const char* k);
// Value-level lenient bool: real booleans, numbers (!= 0), and the string
// forms "true"/"1"/"yes".
bool        mv_bool(const nlohmann::json& v, bool& out);
// Sub-object / sub-array accessors: never throw, never insert.
const nlohmann::json& jobj(const nlohmann::json& j, const char* k);
const nlohmann::json& jarr(const nlohmann::json& j, const char* k);
// Lenient [r,g,b] / [x,y,z] triple.
bool        rgb3(const nlohmann::json& v, double& r, double& g, double& b);
std::string trim(const std::string& s);
std::string lower(const std::string& s);
bool        ieq(const std::string& a, const char* b);

// ---------------------------------------------------------------------------
// Model classification (script top level).
// ---------------------------------------------------------------------------
struct ModelKind
{
    bool pariso = false;    // "ParIso" array — mixed, not ray-traceable
    bool iso = false;       // "Iso3D" object
    bool complexSurface = false;   // "Param3D_C" / "Param4D_C" object
    bool parametric = false;       // "Param3D" / "Param3D_C" / "Param4D(_C)"
};
ModelKind classifyModel(const nlohmann::json& J);

// ---------------------------------------------------------------------------
// Viewer appearance state — the GUI-side facts that affect how a component
// shades (colors, procedural texture slots, image-as-texture, CND block
// toggles), captured as PLAIN data. The GUI fills one of these when the
// model is drawn/loaded; the scene builder consumes it, so scene assembly
// never touches widget state (step 3a: the Qt app's bridge becomes Qt-free).
// ---------------------------------------------------------------------------
struct ComponentTextureSlot
{
    // The procedural texture/pigment slot in script-JSON form
    // (null = none).
    nlohmann::json texture;
    bool isPigment = false;
};

struct ViewerState
{
    // Per-component colors, MathMod palette form: RGBA quadruples
    // (frontcols drawn on front faces, backcols on back faces), up to 100
    // components. Empty = no palette (the tracer default applies).
    std::vector<float> frontcols;
    std::vector<float> backcols;

    // CND triangle-block toggles (the viewer draws both blocks by default).
    bool cndVerify = true;
    bool cndNotVerify = true;

    // Image-as-texture (an image mapped onto components with the viewer's
    // UVs).
    bool imageTextureEnabled = false;
    int  imageTextureProjection = 0;   // 0 = FLAT (u,v)/planar, 1 = SPHERICAL
    // Per-component procedural slots and image textures, indexed by
    // component (empty vectors = no per-component state).
    std::vector<ComponentTextureSlot> components;
    std::vector<raytracer::MmImage> componentImages;
};

// Resolve one component's shading, mirroring the viewer's precedence:
// image-as-texture > per-component procedural slot > global texture >
// global pigment > component color (front/back palette) > default.
raytracer::Shading componentShading(const ViewerState& viewer, int component,
                                    const raytracer::Shading& globalShading,
                                    bool isIso, bool hasMeshBounds,
                                    const raytracer::Vec3& meshMin,
                                    const raytracer::Vec3& meshMax);

// ---------------------------------------------------------------------------
// The scene bounding volume (model space). Mirrors the bridge's accumulator:
// starts empty; absorb() widens it; center()/radius() derive the framing
// sphere (radius falls back to 1.0 on a degenerate box).
// ---------------------------------------------------------------------------
struct Bounds
{
    bool have = false;
    double minx =  1e30, miny =  1e30, minz =  1e30;
    double maxx = -1e30, maxy = -1e30, maxz = -1e30;

    void absorb(double x0, double y0, double z0, double x1, double y1, double z1);
    void replace(double x0, double y0, double z0, double x1, double y1, double z1);
    bool valid() const;                       // non-degenerate extents
    Vec3 center() const;
    // 0.5 * the box diagonal (the bridge's framing sphere), 1.0 fallback.
    double radius() const;
    // -1..1 unit box when nothing was absorbed (the bridge's fallback).
    void fallbackUnitBox();
};

// ---------------------------------------------------------------------------
// Per-surface domain bounds. Sets the surface's bounding sphere (half the
// domain diagonal) and the domain box (inflated 3% per axis + 1e-3, the
// mesher poke-through margin) and widens the scene bounding volume — the
// shared "no mesh bounds" path of the bridge, which the native viewer now
// mirrors exactly. Returns false (nothing set) on a degenerate domain.
// ---------------------------------------------------------------------------
bool applyDomainBounds(Surface& s, Bounds& scene,
                       double x0, double y0, double z0,
                       double x1, double y1, double z1);

// ---------------------------------------------------------------------------
// Glass ("RayTrace"."Glass": true | { Ior, FadeDistance, FadePower, Glow,
// Spec }) — scene-level, applied to every surface of the model.
// ---------------------------------------------------------------------------
struct GlassOptions
{
    bool present = false;   // the key exists
    bool on = false;        // glass enabled
    double ior = 1.5;
    double fadeDist = 0.0;  // 0 = tracer default
    double fadePower = 0.0;
    std::optional<double> glow;   // -> RayTracer::setGlassGlow (scene-wide)
    std::optional<double> spec;   // -> RayTracer::setGlassSpec  (scene-wide)
};

// ---------------------------------------------------------------------------
// The checker / hex floor ("RayTrace"."Floor": bool | { Checker, Low, High,
// Cells, Pattern, DistanceFade }).
// ---------------------------------------------------------------------------
struct FloorOptions
{
    bool present = false;   // the key exists (overrides the UI toggle)
    bool on = false;
    double low = 0.35;
    double high = 0.90;
    int cells = 8;
    std::string pattern;    // ""/"checker" | "hex"
    double fade = 0.0;      // radial 1/(1 + fade*r^2) darkening
};
// Parse from the model's "RayTrace" object. Returns whether the key was
// present; `out` holds the defaults otherwise.
bool parseFloor(const nlohmann::json& rtObj, FloorOptions& out);

// Build the floor surface under a bounding box, with the plane normal `up`
// (the viewer's screen-up in model space, or a pinned camera's Up). The
// plane's |F| IS its exact distance field, so sphere tracing is on.
// Returns a surface with an empty implicitExpr when the box is degenerate
// (the caller then skips it).
Surface buildFloor(const FloorOptions& fo,
                   double minx, double miny, double minz,
                   double maxx, double maxy, double maxz,
                   const Vec3& up);

// ---------------------------------------------------------------------------
// Script "Materials" — POV-style per-component materials (textures.inc-style
// presets by Name, plus explicit Pigment/Normal/Finish/Metal/Glass keys).
// Index-aligned with the model components.
// ---------------------------------------------------------------------------
void applyScriptMaterial(const nlohmann::json& mat, Surface& s);

// ---------------------------------------------------------------------------
// Everything the "RayTrace" object (plus the legacy top-level RT* keys)
// says about the scene.
// ---------------------------------------------------------------------------
struct ScriptOptions
{
    // Global / batch
    bool eval2 = false;                 // "Global"."Eval2" | any model RT* Eval2
    std::optional<double> batch;        // "Global"."Batch" | legacy RTBatch
    std::optional<int> aaSide;          // "Global"."Samples" (1..8 per side)

    // Glass (scene-level; per-surface flags via applyGlass)
    GlassOptions glass;

    // Lighting
    bool shadowsExplicit = false;       // "Lighting"."Shadows" present
    bool shadows = true;                // its value
    bool legacyShadows = false;         // legacy RTShadows: first present wins
    std::optional<double> softRadius;   // "Lighting"."SoftRadius" (> 0)
    std::optional<double> areaRadius;   // "Lighting"."AreaRadius" (> 0, no rig)
    // The script-driven multi-light rig ("Lighting"."Lights"); the bool is
    // "position defaulted" (filled at placement time from the bounding
    // volume).
    std::vector<std::pair<Light, bool> > lights;

    // Reflection override block ("Reflection"; empty = no override). Applied
    // onto the caller's base reflection settings (UI values in the Qt app).
    nlohmann::json reflection;

    // Pinned scene camera ("Camera": { Position, Target, Up, FOV }).
    bool hasCamera = false;
    Camera cam;
    // Thin-lens ("Camera"."Aperture" / "FocusDistance").
    bool hasAperture = false;
    double aperture = 0.0;
    double focusDistance = 0.0;

    // Exponential distance fog ("Atmosphere"."Fog").
    bool hasFog = false;
    Rgba fogColor{0.62, 0.66, 0.72, 1.0};
    double fogDensity = 0.0;

    // Ambient occlusion ("AmbientOcclusion").
    bool hasAO = false;
    double aoRadius = 0.1;
    double aoIntensity = 1.0;
    int aoSamples = 8;

    // Background / sky / sun ("Background").
    bool hasFlatBg = false;
    Rgba flatBg{0, 0, 0, 1};
    bool hasSky = false;
    Rgba skyTop{0, 0, 0, 1};
    Rgba skyBottom{0, 0, 0, 1};
    Vec3 skyAxis{0, 0, 1};
    std::optional<double> skyPower;     // "GradientPower"
    std::optional<double> skyClouds;    // "Clouds"
    bool hasSun = false;
    Vec3 sunDir{0.3, 0.8, 0.55};
    Rgba sunColor{1, 1, 1, 1};
    double sunAngle = 1.0;
    double sunFeather = 0.5;

    // Tone mapping ("Global"."ToneMapping": none|reinhard|filmic|aces).
    std::string toneMapping;

    // Thin-film iridescence ("Iridescence"."Amount").
    bool hasIridescence = false;
    double irAmount = 0.0;
    double irThickness = 420.0;
    double irIor = 1.45;

    // The script "Materials" array (empty when absent).
    nlohmann::json materials;

    // Per-component DE-aware sphere tracing ("RayTrace"."Tracing"."SphereTrace"
    // true or per-component array; legacy Iso3D["RTSphereTrace"] fallback).
    bool sphereAll = false;
    nlohmann::json sphereArr;
    bool sphereTraceFor(int component) const;

    // The floor (see FloorOptions).
    FloorOptions floor;
};

// Parse the whole option set from the script JSON (the "RayTrace" object +
// legacy keys + "Materials"). Pure: touches nothing.
void parseScriptOptions(const nlohmann::json& J, ScriptOptions& out);

// Apply the scene-level tracer configuration to `rt`: batch mode/size, AA,
// glass glow/spec, shadows (+ legacy), soft shadows, area radius, reflection
// override (patched onto rt.reflection()), depth of field, fog, AO,
// background/sky/sun, tone mapping, iridescence. Only keys present in the
// script are applied — app defaults (set by the caller before) survive.
void applyScriptOptions(raytracer::RayTracer& rt, const ScriptOptions& o);

// ---------------------------------------------------------------------------
// Per-surface decoration.
// ---------------------------------------------------------------------------
// Scene glass onto one surface (ior + fade; glow/spec are scene-wide).
void applyGlass(Surface& s, const GlassOptions& g);
// Glass + the component's script material (index-aligned "Materials" entry).
void decorateSurface(Surface& s, int component, const ScriptOptions& o);

// ---------------------------------------------------------------------------
// Camera + light placement from the bounding volume (the bridge's behavior).
// ---------------------------------------------------------------------------
// Auto-framed look-at camera: targets `center`, 45 deg vertical FOV, pulled
// back along (0.9, 0.55, 1.0) far enough to frame `radius`.
Camera autoCamera(const Vec3& center, double radius);
// The script light rig when present (default positions filled from
// center + radius), else the default studio key light. Replaces all lights.
void placeLights(raytracer::RayTracer& rt, const ScriptOptions& o,
                 const Vec3& center, double radius);
// Apply the pinned script camera when present (no-op otherwise).
void applyScriptCamera(raytracer::RayTracer& rt, const ScriptOptions& o);

} // namespace rtscene

#endif // RSCENE_H