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

#ifndef RAYTRACER_H
#define RAYTRACER_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

/***************************************************************************
 *  A standalone ray tracer for MathMod's parametric and implicit surfaces.
 *
 *  Unlike the OpenGL viewer, this tracer never touches the triangle mesh:
 *  it evaluates the mathematical expressions themselves (through the very
 *  same expression parser, mathmodparser, that MathMod uses) to find where rays
 *  meet the surfaces:
 *
 *    - implicit surfaces   F(x,y,z,t) = 0   -> Newton/sphere tracing along
 *                                              the ray, normal = grad(F);
 *    - parametric surfaces S(u,v,t)=(Fx,Fy,Fz) -> sphere tracing against a
 *                                              distance-to-surface estimator
 *                                              (nearest point on the surface
 *                                              found by a coarse-to-fine
 *                                              (u,v) search refined by
 *                                              Gauss-Newton), normal =
 *                                              dS/du x dS/dv.
 *
 *  Surfaces are colored with MathMod's own model: a flat color, a texture
 *  (R,G,B[,A] expressions evaluated at the hit point) or a pigment (a
 *  gradient expression sampled between color stops), optionally warped by a
 *  noise expression. Shading is Blinn-Phong (ambient + diffuse + specular),
 *  matching the viewer's fragment shader, and the camera is a simple
 *  look-at perspective camera.
 *
 *  Expressions use MathMod's syntax and built-ins (if, psh, get, floor,
 *  sqrt, ... plus user-defined internal functions such as G1(u,v,t)).
 ***************************************************************************/

namespace raytracer {

//----------------------------------------------------------------------------
// A color with alpha. Components live in [0,1].
//----------------------------------------------------------------------------
struct Rgba
{
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;
};

// Qt-free 3D vector (was Vec3 in the public API; the engine's
// internal math vector, promoted to public for camera/light/surface
// fields). Plain members x,y,z by design.
struct Vec3
{
    double x = 0, y = 0, z = 0;
    Vec3() {}
    Vec3(double a, double b, double c): x(a), y(b), z(c) {}
    Vec3 operator+(const Vec3& o) const { return Vec3(x + o.x, y + o.y, z + o.z); }
    Vec3 operator-(const Vec3& o) const { return Vec3(x - o.x, y - o.y, z - o.z); }
    Vec3 operator*(double s) const { return Vec3(x * s, y * s, z * s); }
    Vec3 operator-() const { return Vec3(-x, -y, -z); }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3& o) const
    {
        return Vec3(y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x);
    }
    double length() const { return std::sqrt(x * x + y * y + z * z); }
    Vec3 normalized() const
    {
        double l = length();
        if (l < 1e-12) return Vec3(0, 0, 0);
        return Vec3(x / l, y / l, z / l);
    }
    Vec3 lerp(const Vec3& o, double t) const
    {
        return Vec3(x + (o.x - x) * t, y + (o.y - y) * t, z + (o.z - z) * t);
    }
};

// Qt-free image: row-major 0xAARRGGBB pixels — the exact layout of
// QImage::Format_RGB32, so the GUI can wrap it in a QImage with one
// memcpy (QImage(bits, w, h, Format_RGB32).copy()).
struct MmImage
{
    int width = 0, height = 0;
    std::vector<unsigned> pixels;
    bool isNull() const { return width <= 0 || height <= 0; }
    unsigned* scanLine(int y) { return pixels.data() + std::size_t(y) * std::size_t(width); }
    const unsigned* scanLine(int y) const { return pixels.data() + std::size_t(y) * std::size_t(width); }
};

//----------------------------------------------------------------------------
// How a surface is colored. Mirrors MathMod's color model:
//
//   Flat    - a single constant color (flatColor).
//   Texture - up to four expressions (R,G,B[,A]) evaluated at the hit point.
//             The expressions may use x,y,z (hit position), u,v (parametric
//             coordinates of parametric surfaces), t, and any constants /
//             internal functions registered on the tracer.
//   Pigment - a gradient expression gives a position along a color ramp; the
//             ramp is a list of stops "threshold,R,G,B,A" and the color is
//             linearly interpolated between the two surrounding stops
//             (exactly like MathMod's VRgbts + Gradient).
//
//   noise   - an optional expression; when present it multiplies the (x,y,z)
//             (and u,v) fed to the color expressions, like MathMod's
//             NoiseParser coordinate warping.
//----------------------------------------------------------------------------
struct Shading
{
    enum Mode { Flat, Texture, Pigment, Image };

    Mode mode = Flat;
    Rgba flatColor{0.75, 0.75, 0.78, 1.0};
    // Flat mode only: color for back-facing hits (the viewer draws
    // frontcols on front faces and backcols on back faces). When unset,
    // back-facing hits use flatColor like the front.
    bool hasBackColor = false;
    Rgba backColor{0.75, 0.75, 0.78, 1.0};

    std::vector<std::string> texture;   // R,G,B[,A]   (Texture mode)
    std::string gradient;               //              (Pigment mode)
    // Pigment ramp, flat like MathMod's VRgbts: the entries are grouped in
    // fives (threshold, R, G, B, A); each entry is a single-value expression
    // (a plain number is a valid expression). The gradient value is sampled
    // between the two surrounding stops and linearly interpolated.
    std::vector<std::string> stops;     //              (Pigment mode)
    std::string noise;                  // optional coordinate warp

    // HSV textures: when true the texture channels are H,S,V[,A] and are
    // converted to RGB per pixel (same formula as the viewer's per-vertex
    // HsvChannelsToRgb). Texture mode only.
    bool hsv = false;

    // Image mode (image-as-texture): sample this image at the hit point
    // (implicitly shared; typically owned by the viewer). The projection
    // follows MathMod's image-texture projection choice:
    //   0 = FLAT      — parametric: normalized (u,v) of the surface ranges;
    //                   implicit: planar (x,y) within the box
    //                   [flatMinX..flatMaxX] x [flatMinY..flatMaxY]
    //                   (the viewer's mesh bounds).
    //   1 = SPHERICAL — equirectangular mapping from the hit position.
    MmImage image;
    int imageProjection = 0;
    int flatMode = 0;                    // 0 = (u,v), 1 = planar (x,y) box
    double flatMinX = 0, flatMaxX = 0, flatMinY = 0, flatMaxY = 0;
};

//----------------------------------------------------------------------------
// A surface to ray trace: either an implicit level set or a parametric patch.
//----------------------------------------------------------------------------
struct Surface
{
    enum Kind { Implicit, Parametric };

    Kind kind = Implicit;

    // Implicit: the level-set expression F(x,y,z,t); the surface is F = 0.
    std::string implicitExpr;

    // Parametric: S(u,v,t) = (fx(u,v,t), fy(u,v,t), fz(u,v,t)).
    std::string fx, fy, fz;

    // Param3D_C style: fx/fy/fz and the texture expressions are complex
    // (evaluated in std::complex<double> with Z = u + i*v bound by the
    // tracer); the real part of each result is used.
    bool complexSurface = false;

    // Parametric domain. Numeric strings (e.g. "0", "6.28318") or any constant
    // expression; defaults to [0,1] x [0,1].
    std::string uMin = "0", uMax = "1";
    std::string vMin = "0", vMax = "1";

    Shading shading;
    bool visible = true;

    // Glass/transmission (POV-Ray interior{}): the surface renders as
    // refractive glass — Snell-refracted transmission rays with
    // Beer-Lambert absorption tinted by the surface albedo, total internal
    // reflection, and the mirror reflection weighted by the Fresnel term
    // of glassIor. Script key: "RayTrace"."Glass".
    bool glass = false;
    double glassIor = 1.5;
    // POV-Ray interior fade: transmittance = albedo^((d/fadeDistance)^fadePower).
    // Quadratic in distance (fadePower 2): thick paths go deep, grazing
    // thin paths stay bright. Script keys "Glass"."FadeDistance"/"FadePower";
    // 0 = use the tracer default (setGlassFadeDistance/Power).
    double glassFadeDist = 0.0;
    double glassFadePower = 0.0;
    // Per-surface inner glow (0 = tracer default setGlassGlow). Honey and
    // jelly want more than clear glass: a fraction of the lit body added
    // to the transmission gives the waxy luminous look. Script key
    // "Materials"[]."Glass"."Glow".
    double glassGlow = 0.0;

    // --- POV-style per-surface material overrides (script "Materials") ----
    // pigment: replaces the surface's shaded albedo.
    bool hasTint = false;
    Rgba tint{1, 1, 1, 1};
    // finish { ambient/diffuse }: scales the surface's lit albedo (metals
    // keep almost no diffuse body).
    double shadingScale = 1.0;
    // finish { phong_size }: per-surface specular exponent (0 = light's).
    bool hasShininess = false;
    double shininess = 80.0;
    // Metal: mirror reflection (Fresnel clamped) tinted by the pigment,
    // with the diffuse body suppressed by shadingScale.
    bool isMetal = false;
    // Subsurface translucency (0..1): the hallmark of honey, jelly, wax
    // and amber. The diffuse lobe wraps past the terminator —
    // fd = max(N.L,0)/(1+w) — and back-facing light BLEEDS through the
    // body with a squared-albedo tint, ft = w*max(-N.L,0)/(1+w), giving
    // the reddish/amber glow of thick translucent material. Script key
    // "Materials"."Subsurface" (0 = off). Shiny preset: pair with a
    // high Phong size for the sticky/waxy surface glint.
    double subsurface = 0.0;
    // normal { bumps amount scale }: perturbs the shading normal along the
    // gradient of a bump function (built-in turbulence, or bumpExpr with
    // variables x,y,z,t); bumpScale scales the pattern coordinates.
    bool hasBumps = false;
    double bumpAmount = 0.3;
    double bumpScale = 1.0;
    std::string bumpExpr;

    // Component index this surface belongs to (viewer/model order). Shading
    // parsers get it as the "cmpId" constant, mirroring MathMod's color
    // parsers (e.g. two-tone textures keyed on cmpId).
    int colorComponent = -1;

    // Opt-in DE-aware sphere tracing for implicit surfaces (script key
    // Iso3D["RTSphereTrace"], true or a per-component array). The marcher
    // advances by a relaxed fraction of |F| instead of a fixed step, so a
    // true distance estimator converges in a few dozen iterations (verified:
    // Mandelbulb_eval ~35x faster, identical image). Steps are clamped to
    // [uniform step, span/16] and the iteration budget equals the fixed-step
    // scan's.
    //
    // ONLY enable when |F| is a genuine distance estimate. Fields that are
    // not (scale-distorted DEs, escape-time indicators, layered sign
    // structures) gain nothing and can render WORSE: oversized steps skip
    // layers thinner than the step (missed surfaces), and the divergent
    // sample positions break the batched evaluator's tile locality, forcing
    // the slower scalar path (verified: Indra >2x slower). For those, keep
    // the flag off — the uniform scan is the right marcher.
    bool sphereTrace = false;

    // Optional clipping condition (MathMod's "Cnd"): the surface exists only
    // where this expression evaluates greater than 0.5. It uses the same
    // variables as the shading expressions (x,y,z,u,v,t). When set, implicit
    // surfaces are traced with a forward coarse-march so that clipped hits are
    // skipped instead of being returned (mirrors MathMod dropping vertices
    // where the CND is false).
    std::string condition;

    // Optional bounding sphere. When set, ray marching is clipped to it - a
    // large speed-up for implicit surfaces and the range the CND coarse-march
    // walks. Parametric surfaces always derive one from their (u,v) grid.
    bool hasBound = false;
    Vec3 boundCenter{0, 0, 0};
    double boundRadius = 0;

    // Optional axis-aligned domain box (the model's sampling domain: JSON
    // Xmin..Zmax or the viewer's mesh bounds). When set, ray marching is
    // also clipped to it: implicit surfaces are traced analytically, so
    // without the box they would appear everywhere inside the bounding
    // sphere — including regions outside the domain that the mesher never
    // meshed (the viewer shows none of that).
    bool hasBox = false;
    Vec3 boxMin{0, 0, 0};
    Vec3 boxMax{0, 0, 0};

    // CND acceptance mask: bit0 = accept points satisfying the condition,
    // bit1 = accept points violating it. Default 3 (accept both) mirrors the
    // viewer, which by default draws both the CND-verified and the
    // CND-not-verified triangle blocks (LocalScene.cndoptions[0]/[1]).
    unsigned char cndAccept = 3;

    // Material-rendering flags (used by the "MaterialList" presets and the
    // optional checker floor):
    //   emissive            - shade the albedo unlit (full bright), ignoring
    //                         the lights (studio-floor trick that keeps the
    //                         floor bright under dark-finish materials such
    //                         as Mirror/Glass).
    //   noReflection        - this surface never spawns reflection rays (the
    //                         checker floor stays visible instead of turning
    //                         into a mirror under a Mirror material).
    //   ignoreColorOverride - keep the surface's own color even when a
    //                         material preset overrides the albedo.
    bool emissive = false;
    bool noReflection = false;
    bool ignoreColorOverride = false;
};

//----------------------------------------------------------------------------
// Look-at perspective camera.
//----------------------------------------------------------------------------
struct Camera
{
    Vec3 position{0.0f, 0.0f, 3.0f};
    Vec3 target{0.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    double fovDegrees = 60.0;   // vertical field of view
};

//----------------------------------------------------------------------------
// A light. The ambient/diffuse/specular colors and the shininess exponent feed
// the same Blinn-Phong equation as MathMod's fragment shader:
//
//   color = ambient*albedo
//         + diffuse*albedo*max(dot(N,L),0)
//         + specular*albedo*pow(max(dot(N,H),0),shininess)
//----------------------------------------------------------------------------
struct Light
{
    Vec3 position{4.0f, 6.0f, 4.0f};   // world-space point light
    Rgba ambient{0.18, 0.18, 0.20, 1.0};
    Rgba diffuse{0.65, 0.65, 0.65, 1.0};
    Rgba specular{0.50, 0.50, 0.50, 1.0};
    double shininess = 20.0;
    // POV-Ray finish mapping: brilliance sharpens the diffuse falloff
    // (N.L -> pow(N.L, brilliance) when > 0 — harder metallic sheen);
    // specularTinted selects whether the specular highlight takes the
    // surface albedo (metallic, POV-Ray metallic=1) or stays white
    // (dielectric — glass/plastic, metallic=0).
    double brilliance = 0.0;
    bool specularTinted = true;
    // Area-light radius (world units): 0 = point light; > 0 averages the
    // diffuse/specular terms over a disk of this radius around the light
    // position (broad soft highlights). "RayTrace"."Lighting"."AreaRadius".
    double radius = 0.0;
    // --- source type + propagation ---------------------------------------
    // Directional ("parallel"/sun) light: the light position is ignored and
    // the light arrives FROM `direction` (normalised at use). Area sampling
    // (`radius`) still applies, so a directional light can still have an
    // angular size (soft sun).
    bool directional = false;
    Vec3 direction{0.0f, 0.0f, 1.0f};
    // Distance attenuation (POV-Ray attenuation{}): the directional terms
    // scale by 1 / (1 + attenFactor * d / attenDistance), d = distance from
    // the surface to the light position. attenFactor 0 = constant intensity
    // (no falloff); directional lights never attenuate.
    double attenFactor = 0.0;
    double attenDistance = 1.0;
    // Camera-relative placement: when true, the light is positioned from
    // the RENDER camera (resolved at render() time):
    //   w = right*camOffset.x + up*camOffset.y - forward*camOffset.z
    // (+z therefore places the light BEHIND the camera — a headlight).
    // Point/area lights orbit the look-at point at |camOffset| distance
    // (stable attenuation geometry); directional lights arrive from w.
    // Script key: "CameraOffset": [x, y, z] on a Lights[] entry.
    bool camRelative = false;
    Vec3 camOffset{0.0f, 0.0f, 1.0f};
};

//----------------------------------------------------------------------------
// POV-Ray style mirror reflection (finish { reflection { ... } }).
//
// The reflection coefficient blends between amountMin (face-on) and
// amountMax (grazing incidence):
//   - fresnel off: w = pow(1 - cos(theta_i), falloff)
//     (falloff shapes the transition; falloff <= 0 is uniform at amountMax)
//   - fresnel on:  w = Schlick reflectance with F0 = ((ior-1)/(ior+1))^2
// The final amount = amountMin + (amountMax - amountMin) * w.
// metallic tints the reflected color with the surface albedo (POV-Ray's
// metallic=1); exponent applies a per-channel power (contrast) to the
// reflected color; maxDepth limits the reflection recursion.
//----------------------------------------------------------------------------
struct Reflection
{
    double amountMax = 0.0;    // 0..1 — reflection at grazing angles
    double amountMin = 0.0;    // 0..1 — reflection face-on
    bool   fresnel   = false;  // angle-dependent (Schlick) reflection
    double ior       = 1.5;    // index of refraction (fresnel mode)
    double falloff   = 1.0;    // min->max transition rate (no fresnel)
    bool   metallic  = false;  // tint reflection with the surface albedo
    double exponent  = 1.0;    // contrast of the reflected image
    int    maxDepth  = 3;      // recursion depth
};

//----------------------------------------------------------------------------
// The ray tracer.
//
// Typical use:
//
//   raytracer::RayTracer rt;
//   rt.addConstant("a", 1.0);
//   rt.addInternalFunction("G1", "u,v,t", "-(1/2)*u*u + v");
//   raytracer::Surface s;
//   s.kind = raytracer::Surface::Implicit;
//   s.implicitExpr = "x*x+y*y+z*z-1";
//   s.shading.mode = raytracer::Shading::Pigment;
//   ...
//   rt.addSurface(s);
//   rt.setCamera(cam);
//   raytracer::MmImage img = rt.render(800, 600);
//----------------------------------------------------------------------------
class RayTracer
{
public:
    RayTracer();
    ~RayTracer();

    // Register a global constant (like a MathMod "Const"). "pi" is provided
    // automatically. Constants are visible to every expression.
    void addConstant(const std::string& name, double value);

    // Register a user-defined internal function (like MathMod's G1(u,v,t) or
    // H(x,y,z,t)). It can then be called by name from any surface or shading
    // expression. Add internal functions before the surfaces that use them.
    void addInternalFunction(const std::string& name,
                             const std::string& vars,
                             const std::string& expr);

    // Register a complex internal function (Param3D_C models): evaluated in
    // std::complex<double> with the fixed variable list "u,v,t,Z"
    // (Z = u + i*v). Callable from complex surface and texture expressions.
    void addInternalFunctionC(const std::string& name, const std::string& expr);

    // Register a MathMod built-in internal function (a C++ entry point of
    // the shape double(const double*)) — the models' "Import" list (e.g.
    // NoiseW -> TurbulenceWorley). paramCount = number of arguments.
    void addInternalFunctionPtr(const std::string& name,
                                double (*fn)(const double*),
                                unsigned paramCount);

    // Add a surface to the scene.
    void addSurface(const Surface& surface);

    // Camera and lighting.
    void setCamera(const Camera& camera);
    void setLight(const Light& light);     // primary light (replaces all)
    void addLight(const Light& light);     // extra light (append)
    void clearLights();                    // remove every light
    Light light() const;                  // primary light (for material presets)

    // Optional flat color override applied to every surface's albedo —
    // material presets ("MaterialList") with their own pigment replace the
    // model colors this way. Cleared by default.
    void setColorOverride(const Rgba& color);
    void clearColorOverride();

    // Render settings.
    void setGamma(double gamma);                    // output gamma (default 2.2)
    void setBackground(const Rgba& color);          // miss color (default near-black)
    // Vertical sky gradient: the miss colour blends from `bottom` (rays
    // pointing along -axis) to `top` (rays along +axis). Script key
    // "RayTrace"."Background": { "Top": [...], "Bottom": [...], "Axis": [...] }.
    void setSkyGradient(const Rgba& top, const Rgba& bottom, const Vec3& axis);
    // Blend sharpening for the sky gradient: the parameter is zoomed
    // about the horizon, t' = saturate(0.5 + (t-0.5)*power). 4-8 keeps a
    // thin white horizon band and reaches the top colour degrees above it
    // (POV sky_sphere look). Script key "RayTrace"."Background".
    // "GradientPower" (1 = linear, default).
    void setSkyGradientPower(double power);
    // Procedural cloud amount over the sky gradient (0 = clear, 0..1).
    // Script key "RayTrace"."Background"."Clouds".
    void setSkyClouds(double amount);
    // Tone mapping applied on the linear, AA-averaged colour before the
    // gamma encode: 0 = none, 1 = Reinhard, 2 = ACES filmic. Script key
    // "RayTrace"."Global"."ToneMapping": "none"|"reinhard"|"filmic".
    void setToneMapping(int mode);
    // Direct dielectric specular weight on glass surfaces (POV finish
    // phong weight): additive white highlights, independent of the glow
    // term, Fresnel and absorption. Script key "RayTrace"."Glass"."Spec"
    // (default 1, 0 disables).
    void setGlassSpec(double weight);
    // HDR sun disc in the sky (direction points TOWARD the sun; angle and
    // feather in degrees). Pairs beautifully with tone mapping — the disc
    // renders at 8x radiance and rolls off filmically. Script key
    // "RayTrace"."Background"."Sun": { "Direction": [...], "Color": [...],
    // "Angle": deg, "Feather": deg }.
    void setSun(const Vec3& dir, const Rgba& color,
                double angleDegrees, double featherDegrees);
    // Thin-film iridescence: tints reflected colours with the oil-slick hue
    // sweep of an interference film (amount 0..1, thickness in nm, film
    // index of refraction). Script key "RayTrace"."Iridescence".
    void setIridescence(double amount, double thicknessNm = 420.0, double ior = 1.45);
    // Area-light radius (world units) applied to every light; 0 = point
    // lights. Script key "RayTrace"."Lighting"."AreaRadius".
    void setLightAreaRadius(double radius);
    // Glass tuning ("RayTrace"."Glass"): FadeDistance/FadePower shape the
    // POV-Ray interior fade (albedo^((d/dist)^power)); Glow = fraction of
    // the surface's lit shading added to the transmission (the material's
    // ambient+diffuse body).
    void setGlassFadeDistance(double d);
    void setGlassFadePower(double p);
    void setGlassGlow(double k);
    void setAntiAliasing(int samplesPerPixel);      // supersampling (default 1)
    // Rays per Eval4 batch. Script key "RTBatch" (integer, in the Iso3D /
    // Param3D / ... block) sets it per model; values are clamped to
    // [1, 1024], default 128. Wider batches amortize the per-call
    // evaluation overhead further; the psh()/get() slot storage scales
    // with it automatically.
    void setBatchSize(unsigned n);
    unsigned batchSize() const;
    void setImplicitQuality(int maxSteps, double hitThreshold);
    void setParametricQuality(int maxSteps, double hitThreshold, int gridRes);
    // Time parameter t used when evaluating the surfaces (default 0).
    void setTime(double t);

    // POV-Ray style mirror reflection (see the Reflection struct). Disabled
    // by default (amountMax = amountMin = 0).
    void setReflection(const Reflection& reflection);
    Reflection reflection() const;

    // Shadow rays ("RayTrace".Lighting.Shadows, legacy script key
    // "RTShadows"). Off by default: when on, every hit traces one ray per
    // light and a surface in the way blocks that light's diffuse+specular
    // (ambient is uniform and stays lit). Roughly doubles the trace cost for
    // one light, so it is opt-in per model.
    void setShadows(bool enabled);

    // Soft shadow radius (world units). 0 (default) = hard point-light
    // shadows; > 0 samples a small disk around each light (center + 4 rim
    // points) and averages the occlusions, producing penumbrae — 5 shadow
    // rays per light instead of 1.
    void setSoftShadows(double radius);

    // Thin-lens depth of field. apertureRadius 0 (default) = pinhole camera;
    // > 0 jitters ray origins over a lens disk and aims them at the focus
    // point, defocusing everything outside the focal distance. focusDistance
    // <= 0 (default) focuses on the camera target plane.
    void setDepthOfField(double apertureRadius, double focusDistance = 0.0);

    // Exponential distance fog on surface hits: the shaded color blends
    // toward `color` by 1 - exp(-density * t), giving atmospheric depth.
    // density 0 (default) = no fog. The background/miss color is not fogged.
    void setFog(const Rgba& color, double density);

    // Ambient occlusion (script "RayTrace".AmbientOcclusion). radius 0
    // (default) = off; > 0 traces `samples` hemisphere probe rays per hit
    // within `radius` world units — the occluded fraction attenuates the
    // ambient term only (crevice and contact darkening). intensity 0..1
    // scales the effect (default 1). samples is clamped to [2, 32].
    void setAmbientOcclusion(double radius, double intensity = 1.0,
                             int samples = 8);

    // Optional progress reporting for long renders: when a counter is set,
    // render() stores the percent done (0-100) into it as it traces scanlines.
    // The caller keeps its own std::shared_ptr, so the counter stays readable
    // (from another thread) even after render() returns or the RayTracer is
    // destroyed.
    void setProgressCounter(std::shared_ptr<std::atomic<int> > counter);

    // Optional cancellation: when a flag is set, render() checks it while
    // tracing and aborts early (returning a null image) as soon as it
    // becomes true. The caller keeps its own std::shared_ptr, so it can set
    // the flag from another thread (e.g. when its window is closed) while a
    // render is in flight.
    void setCancelFlag(std::shared_ptr<std::atomic<bool> > flag);

    // Progressive preview: when a sink is set, render() keeps a live copy
    // of the image as it traces — each finished scanline is copied into
    // sink->img under sink->mutex and sink->version is incremented. The
    // caller (GUI thread) polls version() and deep-copies img when it
    // changes, showing the render build up tile-region by tile-region.
    // The sink is caller-owned (shared_ptr), so it stays valid even after
    // render() returns or the RayTracer is destroyed.
    struct RTPreview
    {
        std::mutex mutex;
        MmImage img;
        std::atomic<int> version{0};
    };
    void setPreview(std::shared_ptr<RTPreview> sink);

    // Render the scene and return the image. Returns a null image on error.
    MmImage render(int width, int height);

    // Number of worker threads used by the last render() call.
    unsigned threadCount() const;

private:
    class Impl;
    Impl* d;
};

} // namespace raytracer

#endif // RAYTRACER_H