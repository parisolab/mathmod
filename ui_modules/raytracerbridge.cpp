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

#include "raytracerbridge.h"
#include "mathmod.h"   // pulls in Iso3D.h / Model3D.h / ParisoMathObject.h
                      // (those headers have no include guards — include them
                      //  only through mathmod.h)
#include "../raytracer/raytracer.h"
#include "../pariso/parisoobject.h"

#include <QJsonArray>
#include <QJsonDocument>
#include "../json_parser/nlohmann/json.hpp"
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace mathmodbridge {

using namespace raytracer;

namespace {

const double kPi = 3.14159265358979323846;

// Evaluate a bound expression (e.g. "-4", "pi/2", "L") with the model's
// constants and sliders. "pi" is supplied as a variable. Sets ok=false on
// failure.
double evalScalar(const std::string& expr, MasterThread* mt, bool& ok)
{
    ok = false;
    if (expr.empty())
        return 0.0;
    // Fast path: a plain number.
    {
        const char* c = expr.c_str();
        char* end = nullptr;
        double v = std::strtod(c, &end);
        if (end && end != c && *end == '\0') { ok = true; return v; }
    }
    MPParser p;
    for (size_t j = 0; j < mt->ConstNames.size() && j < mt->ConstValues.size(); ++j)
        if (mt->ConstNames[j] != "pi")
            p.AddConstant(mt->ConstNames[j], mt->ConstValues[j]);
    for (size_t k = 0; k < mt->SliderNames.size() && k < mt->SliderValues.size(); ++k)
        p.AddConstant(mt->SliderNames[k], mt->SliderValues[k]);
    p.Parse(expr, "pi");
    if (p.GetParseErrorType() != mmp::FP_NO_ERROR)
        return 0.0;
    double vals[1] = {kPi};
    double v = p.Eval(vals);
    if (!std::isfinite(v))
        return 0.0;
    ok = true;
    return v;
}

// ---- POV-style per-component materials (script "Materials" array) --------
// textures.inc-style presets by Name, plus explicit keys that override or
// extend a preset:
//   "Name": "Ruby_Glass" | "Gold_Metal" | ... (built-in table below)
//   "Pigment": { "Rgb": [r,g,b] }     — flat pigment (replaces albedo)
//   "Normal":  { "Bumps": A, "Scale": S, "Expr": "f(x,y,z,t)" }
//   "Finish":  { "PhongSize": N, "Ambient": A, "Diffuse": D }
//   "Metal": true                     — tinted mirror body
//   "Glass": true | { "Ior": R, "FadeDistance": D, "FadePower": P }
// Viewer QImage -> engine MmImage (0xAARRGGBB rows; the engine no longer
// depends on Qt, so texture images cross the boundary as plain buffers).
static raytracer::MmImage qimageToMm(const QImage& im)
{
    raytracer::MmImage out;
    if (im.isNull())
        return out;
    const QImage rgb = im.convertToFormat(QImage::Format_RGB32);
    out.width = rgb.width();
    out.height = rgb.height();
    const unsigned* src = reinterpret_cast<const unsigned*>(rgb.constBits());
    out.pixels.assign(src, src + std::size_t(out.width) * std::size_t(out.height));
    return out;
}

// ---- engine-JSON boundary helpers (phase 2a: the material path feeds
// engine structs, so it speaks nlohmann; the QJson conversion happens once
// at the GUI edge). --------------------------------------------------------
static nlohmann::json mmJson(const QJsonObject& o)
{
    return nlohmann::json::parse(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

static nlohmann::json mmJson(const QJsonArray& a)
{
    return nlohmann::json::parse(QJsonDocument(a).toJson(QJsonDocument::Compact));
}

static std::string mmTrim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

static bool mmIEq(const std::string& a, const char* b)
{
    size_t i = 0;
    for (; a[i] && b[i]; ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
            return false;
    return a[i] == '\0' && b[i] == '\0';
}

static void applyPovPreset(const std::string& rawName, raytracer::Surface& s)
{
    using namespace raytracer;
    const std::string n = mmTrim(rawName);
    if (n.empty())
        return;
    // Glass presets: the pigment IS the interior fade colour.
    auto glassPreset = [&s](double r, double g, double b, double fadeDist)
    {
        s.glass = true; s.glassIor = 1.5;
        s.glassFadeDist = fadeDist; s.glassFadePower = 2.0;
        s.hasTint = true; s.tint = Rgba{r, g, b, 1.0};
    };
    auto metalPreset = [&s](double r, double g, double b,
                            double body, double shine)
    {
        s.isMetal = true;
        s.hasTint = true; s.tint = Rgba{r, g, b, 1.0};
        s.shadingScale = body; s.hasShininess = true; s.shininess = shine;
    };
    if (mmIEq(n, "BumpYellow"))
    {   // starter.pov: pigment Yellow + normal { bumps 0.3 scale 0.1 }
        s.hasTint = true; s.tint = Rgba{1, 1, 0, 1};
        s.hasBumps = true; s.bumpAmount = 0.3; s.bumpScale = 0.1;
        s.hasShininess = true; s.shininess = 60;
    }
    else if (mmIEq(n, "Jade"))
    {   // Jade + finish { phong .5 phong_size 20 }
        s.hasTint = true; s.tint = Rgba{0.22, 0.55, 0.40, 1};
        s.hasShininess = true; s.shininess = 20;
    }
    else if (mmIEq(n, "PinkAlabaster"))
    {   s.hasTint = true; s.tint = Rgba{0.92, 0.78, 0.75, 1};
        s.hasShininess = true; s.shininess = 10; }
    else if (mmIEq(n, "NBglass"))
        glassPreset(0.90, 0.93, 0.97, 1.5);
    else if (mmIEq(n, "Ruby_Glass"))
        glassPreset(0.85, 0.05, 0.10, 1.0);
    else if (mmIEq(n, "Yellow_Glass"))
        glassPreset(0.95, 0.80, 0.15, 1.0);
    else if (mmIEq(n, "Vicks_Bottle_Glass"))
        glassPreset(0.70, 0.90, 0.72, 1.2);
    else if (mmIEq(n, "Silver_Metal"))
        metalPreset(0.76, 0.76, 0.76, 0.28, 200);
    else if (mmIEq(n, "Gold_Metal"))
        metalPreset(1.00, 0.78, 0.30, 0.32, 150);
    else if (mmIEq(n, "Copper_Metal"))
        metalPreset(0.92, 0.52, 0.30, 0.32, 150);
    else if (mmIEq(n, "Polished_Chrome"))
        metalPreset(0.90, 0.90, 0.92, 0.22, 300);
    else if (mmIEq(n, "New_Brass"))
        metalPreset(0.88, 0.70, 0.30, 0.32, 150);
    else if (mmIEq(n, "Bright_Bronze"))
        metalPreset(0.80, 0.52, 0.28, 0.32, 120);
    else if (mmIEq(n, "Soft_Silver"))
        metalPreset(0.82, 0.82, 0.85, 0.30, 25);
    // Honey/jelly/amber presets: TINTED GLASS with a waxy inner glow —
    // the real recipe for these materials. Beer-Lambert absorption
    // (fade colour = the pigment) gives thickness-dependent depth (thin
    // edges glow bright, thick cores go deep) and chord-aware coloured
    // shadows; the subsurface term adds the soft internal glow that pure
    // glass lacks; Glow > default keeps the body luminous. Wax stays a
    // pure diffuse-SSS material (real wax is opaque).
    // Override the colour with an explicit "Pigment" to recolour.
    else if (mmIEq(n, "Honey"))
    {   s.hasTint = true; s.tint = Rgba{0.92, 0.55, 0.08, 1};
        s.glass = true; s.glassIor = 1.47;
        s.glassFadeDist = 0.55; s.glassFadePower = 2.0;
        s.glassGlow = 0.35;
        s.subsurface = 0.5;
        s.hasShininess = true; s.shininess = 90; }
    else if (mmIEq(n, "Jelly"))
    {   s.hasTint = true; s.tint = Rgba{0.88, 0.08, 0.14, 1};
        s.glass = true; s.glassIor = 1.41;   // gelatin
        s.glassFadeDist = 0.65; s.glassFadePower = 2.0;
        s.glassGlow = 0.4;
        s.subsurface = 0.6;
        s.hasShininess = true; s.shininess = 70; }
    else if (mmIEq(n, "Amber"))
    {   s.hasTint = true; s.tint = Rgba{0.80, 0.42, 0.08, 1};
        s.glass = true; s.glassIor = 1.55;
        s.glassFadeDist = 0.45; s.glassFadePower = 2.0;
        s.glassGlow = 0.25;
        s.subsurface = 0.35;
        s.hasShininess = true; s.shininess = 120; }
    else if (mmIEq(n, "Wax"))
    {   s.hasTint = true; s.tint = Rgba{0.93, 0.87, 0.75, 1};
        s.subsurface = 0.95;
        s.hasShininess = true; s.shininess = 8; }
}

// Lenient nlohmann getters (the GUI's material JSON may carry numeric
// strings — see MIGRATION.md: nlohmann's get<T>() throws on a type
// mismatch, so every read is guarded).
namespace {
bool mnum(const nlohmann::json& j, const char* k, double& out)
{
    return j.is_object() && j.contains(k) && j[k].is_number()
           && (out = j[k].get<double>(), true);
}
std::string mstr(const nlohmann::json& j, const char* k)
{
    return (j.is_object() && j.contains(k) && j[k].is_string())
           ? j[k].get<std::string>() : std::string();
}
// Value-level lenient bool: real booleans, numbers (!= 0), and the string
// forms "true"/"1"/"yes" (the script JSON is type-lenient; QJson's toBool
// silently ignored non-booleans — these getters keep that forgiving spirit).
bool mv_bool(const nlohmann::json& v, bool& out)
{
    if (v.is_boolean()) { out = v.get<bool>(); return true; }
    if (v.is_number())  { out = v.get<int>() != 0; return true; }
    if (v.is_string())
    {
        std::string t = v.get<std::string>();
        for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch);
        out = (t == "true" || t == "1" || t == "yes");
        return true;
    }
    return false;
}
bool mbool(const nlohmann::json& j, const char* k, bool& out)
{
    return j.is_object() && j.contains(k) && mv_bool(j[k], out);
}
// Sub-object / sub-array accessors: never throw, never insert — a missing or
// wrongly-typed key yields a shared empty object/array.
const nlohmann::json& jobj(const nlohmann::json& j, const char* k)
{
    static const nlohmann::json kEmpty = nlohmann::json::object();
    return (j.is_object() && j.contains(k) && j[k].is_object()) ? j[k] : kEmpty;
}
const nlohmann::json& jarr(const nlohmann::json& j, const char* k)
{
    static const nlohmann::json kEmpty = nlohmann::json::array();
    return (j.is_object() && j.contains(k) && j[k].is_array()) ? j[k] : kEmpty;
}
// Lenient [r,g,b] / [x,y,z] triple.
bool rgb3(const nlohmann::json& v, double& r, double& g, double& b)
{
    if (!v.is_array() || v.size() < 3) return false;
    if (!v[0].is_number() || !v[1].is_number() || !v[2].is_number())
        return false;
    r = v[0].get<double>(); g = v[1].get<double>(); b = v[2].get<double>();
    return true;
}
std::string mlower(const std::string& s)
{
    std::string o = s;
    for (auto& ch : o) ch = (char)std::tolower((unsigned char)ch);
    return o;
}
} // namespace

static void applyScriptMaterial(const nlohmann::json& mat, raytracer::Surface& s)
{
    using namespace raytracer;
    if (!mat.is_object() || mat.empty())
        return;
    applyPovPreset(mstr(mat, "Name"), s);
    // Subsurface translucency weight (0..1) — explicit key, overrides
    // any preset value.
    {
        double v;
        if (mnum(mat, "Subsurface", v))
            s.subsurface = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
    }
    // Explicit keys (override / extend the preset).
    if (mat.contains("Pigment") && mat["Pigment"].is_object()
        && mat["Pigment"].contains("Rgb") && mat["Pigment"]["Rgb"].is_array()
        && mat["Pigment"]["Rgb"].size() >= 3
        && mat["Pigment"]["Rgb"][0].is_number()
        && mat["Pigment"]["Rgb"][1].is_number()
        && mat["Pigment"]["Rgb"][2].is_number())
    {   s.hasTint = true;
        s.tint = Rgba{mat["Pigment"]["Rgb"][0].get<double>(),
                      mat["Pigment"]["Rgb"][1].get<double>(),
                      mat["Pigment"]["Rgb"][2].get<double>(), 1.0}; }
    const nlohmann::json nor = mat.contains("Normal") ? mat["Normal"] : nlohmann::json::object();
    {
        double v;
        if (mnum(nor, "Bumps", v))
        {   s.hasBumps = true; s.bumpAmount = v; }
        if (mnum(nor, "Scale", v) && v > 0.0)
            s.bumpScale = v;
        const std::string ex = mmTrim(mstr(nor, "Expr"));
        if (!ex.empty())
            s.bumpExpr = ex;
    }
    const nlohmann::json fin = mat.contains("Finish") ? mat["Finish"] : nlohmann::json::object();
    {
        double v;
        if (mnum(fin, "PhongSize", v) && v > 0.0)
        {   s.hasShininess = true; s.shininess = v; }
        double a = 0.0, d = 0.0;
        const bool hasA = mnum(fin, "Ambient", a);
        const bool hasD = mnum(fin, "Diffuse", d);
        if (hasA || hasD)
        {
            const double sc = 0.5 * (a + d);
            if (sc > 0.0 || hasD)
                s.shadingScale = sc < 0.0 ? 0.0 : (sc > 4.0 ? 4.0 : sc);
        }
    }
    if (mat.contains("Metal") && mat["Metal"].is_boolean())
        s.isMetal = mat["Metal"].get<bool>();
    const nlohmann::json gjv = mat.contains("Glass") ? mat["Glass"] : nlohmann::json();
    if (gjv.is_boolean() && gjv.get<bool>())
        s.glass = true;
    const nlohmann::json go = gjv.is_object() ? gjv : nlohmann::json::object();
    if (!go.empty())
    {
        s.glass = true;
        double v;
        if (mnum(go, "Ior", v) && v > 1.0)
            s.glassIor = v;
        if (mnum(go, "FadeDistance", v) && v > 0.0)
            s.glassFadeDist = v;
        if (mnum(go, "FadePower", v) && v > 0.1)
            s.glassFadePower = v;
        if (mnum(go, "Glow", v))
            s.glassGlow = v;
    }
}

// Parse one per-component procedural slot (the raw Texture/Pigment JSON
// block held by the viewer) into ray-tracer shading. Returns false when the
// slot is unusable.
static std::string mmSqueeze(const std::string& s)
{
    std::string o;
    for (char ch : s)
        if (ch != '\n' && ch != '\t' && ch != ' ')
            o += ch;
    return o;
}

static bool slotToShading(const nlohmann::json& slot, bool isPigment,
                          raytracer::Shading& sh)
{
    if (!isPigment)
    {
        sh.mode = raytracer::Shading::Texture;
        std::string joined;
        for (const nlohmann::json& cv : jarr(slot, "Colors"))
        {
            std::string s = cv.is_string() ? cv.get<std::string>() : std::string();
            joined += s + ";";
            const size_t eq = s.find('=');     // strip the "R=" style prefix
            if (eq != std::string::npos) s = s.substr(eq + 1);
            s = mmTrim(s);
            if (!s.empty()) sh.texture.push_back(s);
        }
        // HSV textures: same detection as DrawingOptions::LoadTexture.
        if (joined.find("H=") != std::string::npos) sh.hsv = true;
    }
    else
    {
        sh.mode = raytracer::Shading::Pigment;
        sh.gradient = mmSqueeze(mstr(slot, "Gradient"));
        for (const nlohmann::json& cv : jarr(slot, "Colors"))
            for (const nlohmann::json& vv : jarr(jobj(cv, "Color"), "Vrgba"))
                if (vv.is_string())
                    sh.stops.push_back(vv.get<std::string>());
    }
    const std::string noiseStr = mmSqueeze(mstr(slot, "Noise"));
    if (!noiseStr.empty()) sh.noise = noiseStr;
    if (isPigment)
        return !sh.gradient.empty() && sh.stops.size() >= 5;
    return !sh.texture.empty();
}

// Resolve one component's shading, mirroring the viewer's precedence:
// image-as-texture > per-component procedural slot > global texture >
// global pigment > component color (frontcols) > default.
static raytracer::Shading componentShading(MathMod* viewer, uint component,
                                           const raytracer::Shading& globalShading,
                                           bool isIso, bool hasMeshBounds,
                                           const raytracer::Vec3& meshMin,
                                           const raytracer::Vec3& meshMax)
{
    raytracer::Shading sh;
    if (viewer)
    {
        const uint ci = component;   // single-type model: local == global index
        if (viewer->imageTextureEnabled
            && ci < uint(viewer->m_imageTextureComponents.size())
            && !viewer->m_imageTextureComponents[ci].image.isNull())
        {
            sh.mode = raytracer::Shading::Image;
            sh.image = qimageToMm(viewer->m_imageTextureComponents[ci].image);
            sh.imageProjection = viewer->imageTextureProjection;
            if (isIso && hasMeshBounds)
            {
                // FLAT on an isosurface: planar (x,y) within the mesh bounds
                // (the viewer's UVs are the same normalized planar projection).
                sh.flatMode = 1;
                sh.flatMinX = meshMin.x; sh.flatMaxX = meshMax.x;
                sh.flatMinY = meshMin.y; sh.flatMaxY = meshMax.y;
            }
            return sh;
        }
        if (ci < uint(viewer->m_componentTextures.size())
            && !viewer->m_componentTextures[ci].json.isEmpty()
            && slotToShading(mmJson(viewer->m_componentTextures[ci].json),
                             viewer->m_componentTextures[ci].isPigment, sh))
            return sh;
    }
    if (globalShading.mode != raytracer::Shading::Flat)
    {
        raytracer::Shading g = globalShading;
        // The HSV flag lives on the global shading (set in buildScene from
        // the model's texture string) and/or on a component slot — keep
        // whichever is set; sh.hsv alone is false on this path.
        g.hsv = g.hsv || sh.hsv;
        return g;
    }
    // Nothing procedural: the viewer draws with the component color —
    // frontcols on front faces, backcols on back faces.
    if (viewer)
    {
        const int c4 = int(component) * 4;
        if (c4 + 3 < 400)
        {
            sh.flatColor = raytracer::Rgba{double(viewer->LocalScene.frontcols[c4]),
                                           double(viewer->LocalScene.frontcols[c4 + 1]),
                                           double(viewer->LocalScene.frontcols[c4 + 2]),
                                           double(viewer->LocalScene.frontcols[c4 + 3])};
            sh.hasBackColor = true;
            sh.backColor = raytracer::Rgba{double(viewer->LocalScene.backcols[c4]),
                                           double(viewer->LocalScene.backcols[c4 + 1]),
                                           double(viewer->LocalScene.backcols[c4 + 2]),
                                           double(viewer->LocalScene.backcols[c4 + 3])};
        }
    }
    return sh;
}

} // anonymous namespace

bool buildScene(const QJsonObject& modelJson, Iso3D* iso, Par3D* par,
                RayTracer& rt, QString& error,
                bool hasMeshBounds,
                const raytracer::Vec3& meshMin,
                const raytracer::Vec3& meshMax,
                MathMod* viewer)
{
    // Phase 2a: the script JSON crosses the GUI boundary ONCE (QJsonObject ->
    // nlohmann) and the whole parsing body below is Qt-free.
    const nlohmann::json J = mmJson(modelJson);
    const bool isPariso = J.contains("ParIso") && J["ParIso"].is_array();
    const bool isIso = J.contains("Iso3D") && J["Iso3D"].is_object();
    const bool isParC = J.contains("Param3D_C") && J["Param3D_C"].is_object();
    const bool isPar = (J.contains("Param3D") && J["Param3D"].is_object()) || isParC;

    if (isPariso)
    { error = "ParIso (mixed implicit+parametric) models are not supported by the ray tracer yet."; return false; }
    if (!isIso && !isPar)
    { error = "The current model is not a supported Iso3D / Param3D formula."; return false; }

    MasterThread* mt = nullptr;
    if (isIso)
    {
        if (!iso || !iso->masterthread) { error = "No implicit model is loaded."; return false; }
        mt = iso->masterthread;
    }
    else
    {
        if (!par || !par->masterthread) { error = "No parametric model is loaded."; return false; }
        mt = par->masterthread;
    }

    // Complex parametric models (Param3D_C): fx/fy/fz and texture formulas
    // are complex; internal functions use the fixed vars "u,v,t,Z".
    const bool isComplex = !isIso && par != nullptr && par->masterthread != nullptr
                        && (par->masterthread->param3d_C || par->masterthread->param4d_C);
    const std::string fvars = isIso ? "x,y,z,t" : (isComplex ? "u,v,t,Z" : "u,v,t");

    // ---- constants (skip pi / ThreadId, the tracer provides them) --------
    for (size_t j = 0; j < mt->ConstNames.size() && j < mt->ConstValues.size(); ++j)
    {
        const std::string& nm = mt->ConstNames[j];
        if (nm == "pi" || nm == "ThreadId")
            continue;
        rt.addConstant(nm, mt->ConstValues[j]);
    }
    // ---- sliders (frozen at their current value) -------------------------
    for (size_t k = 0; k < mt->SliderNames.size() && k < mt->SliderValues.size(); ++k)
        rt.addConstant(mt->SliderNames[k], mt->SliderValues[k]);

    // ---- user-defined internal functions (definition order) --------------
    for (uint j = 0; j < mt->FunctSize && j < mt->Functs.size() && j < mt->FunctNames.size(); ++j)
    {
        // Recursive eval() helpers are registered like any other function:
        // mathmodparser implements eval() as a built-in (cEval opcode,
        // recursive re-run of the owning parser), and each render thread
        // compiles private parser copies, so the recursion is thread-safe.
        if (mt->Functs[j].empty())
            continue;
        if (isComplex)
            rt.addInternalFunctionC(mt->FunctNames[j], mt->Functs[j]);
        else
            rt.addInternalFunction(mt->FunctNames[j], fvars, mt->Functs[j]);
    }

    // ---- imported internal functions (MathMod built-ins, e.g. NoiseW) ----
    // The model's "Import" list references C++ entry points already resolved
    // by the mesher; link them into the ray tracer's parsers so formulas
    // that call them (Fxyz / Texture Noise) parse instead of failing.
    for (size_t j = 0; j < mt->ImportedInternalFunctions.size(); ++j)
    {
        const InternalFuncDefinition& def = mt->ImportedInternalFunctions[j];
        rt.addInternalFunctionPtr(def.name, def.ptr, def.param);
    }

    // ---- shading (the model's global texture / pigment / noise) ----------
    Shading shading;
    shading.flatColor = Rgba{0.72, 0.74, 0.78, 1.0};
    if (mt->RgbtSize >= 3 && mt->Rgbts.size() >= 3)
    {
        shading.mode = Shading::Texture;
        for (uint c = 0; c < mt->RgbtSize && c < mt->Rgbts.size() && c < 4; ++c)
            if (!mt->Rgbts[c].empty())
                shading.texture.push_back(mt->Rgbts[c]);
    }
    else if (mt->VRgbtSize > 0 && mt->VRgbts.size() >= 5 && !mt->GRADIENT_STR.empty())
    {
        shading.mode = Shading::Pigment;
        shading.gradient = mt->GRADIENT_STR;
        for (size_t c = 0; c < mt->VRgbts.size(); ++c)
            shading.stops.push_back(mt->VRgbts[c]);
    }
    // HSV detection mirrors DrawingOptions::LoadTexture ("H=" in the joined
    // texture string) and is computed from the CURRENT model — the viewer's
    // componentsinfos.hsv vector accumulates across loads and would leak
    // the HSV flag to models without HSV textures.
    if (!mt->RGBT_STR.empty() && mt->RGBT_STR.find("H=") != std::string::npos)
        shading.hsv = true;
    if (!mt->NOISE_STR.empty())
        shading.noise = mt->NOISE_STR;

    // ---- ray tracer options: the "RayTrace" object (POV-Ray style) --------
    // "RayTrace": {
    //   "Global":     { "Batch": N, "Eval2": bool, "Samples": N },
    //   "Glass":      true | { "Ior": R },   // refractive glass (transmission)
    //   "Tracing":    { "SphereTrace": bool | [per-component] },
    //   "Lighting":   { "Shadows": bool, "SoftRadius": R, "AreaRadius": R,
    //                   "Lights": [ { "Type": "point|area|directional",
    //                                 "Position": [x,y,z], "Direction": [...],
    //                                 "CameraOffset": [x,y,z],
    //                                 "Color": [r,g,b], "Intensity": R,
    //                                 "Radius": R, "Attenuation": {...} } ] },
    //   "Reflection": { "Max": R, "Min": R, "Fresnel": bool, "Ior": R,
    //                   "Falloff": R, "Metallic": bool, "Exponent": R,
    //                   "Depth": N },
    //   "Camera":     { "Aperture": R, "FocusDistance": D },
    //   "Atmosphere": { "Fog": { "Color": [r,g,b], "Density": D } },
    //   "AmbientOcclusion": { "Radius": R, "Intensity": I, "Samples": N },
    //   "Iridescence":   { "Amount": 0..1, "Thickness": nm, "Ior": n },
    //   "Global".{ "ToneMapping": "none"|"reinhard"|"filmic" }
    //   "Background":   { "Color": [r,g,b] } | [r,g,b] | { gradient, "Clouds": R,
    //                   "Sun": { "Direction": [...], "Color": [...], "Angle": d } }
    //                   | { "Top": [r,g,b], "Bottom": [r,g,b], "Axis": [x,y,z] },
    //   "Material":   "<MaterialList name>" | { inline material object },
    //   "Floor":      bool | { "Checker": bool, "Low": a, "High": b,
    //                         "Cells": n }  (consumed in mathmod.cpp)
    // ("Material" and "Floor" are consumed by MathMod::rayTraceCurrentModel,
    //  not here: they decorate the scene rather than configure the tracer.)
    // The legacy top-level keys (RTBatch / RTSphereTrace / RTShadows / Eval2)
    // keep working as fallbacks; the RayTrace object takes precedence. These
    // are scene-level options and apply to every model kind (Iso3D, Param3D,
    // Param3D_C, ...). Per-component SphereTrace is resolved in the Iso3D
    // surface loop below.
    // Script "Materials" array: POV-style per-component materials
    // (textures.inc-style presets by Name, or explicit Pigment/Normal/
    // Finish/Metal/Glass keys). Index-aligned with the model components.
    // Converted to nlohmann once at the GUI edge (phase 2a).
    const nlohmann::json scriptMaterials =
        (J.contains("Materials") && J["Materials"].is_array())
        ? J["Materials"] : nlohmann::json::array();
    // Script-driven multi-light rig ("Lighting"."Lights") — parsed here,
    // installed once the bounding volume gives center/radius for default
    // positions. bool = position defaulted (filled at install time).
    std::vector<std::pair<raytracer::Light, bool> > scriptLights;
    // Glass/transmission ("Glass": true | { "Ior": R }) — applied to every
    // surface of the model below.
    bool rtGlass = false;
    double rtGlassIor = 1.5;
    double rtGlassFadeD = 0.0;   // 0 = tracer default
    double rtGlassFadeP = 0.0;
    {
        const nlohmann::json& rtObj      = jobj(J, "RayTrace");
        const nlohmann::json& rtGlobal   = jobj(rtObj, "Global");
        const nlohmann::json& rtLighting = jobj(rtObj, "Lighting");
        const nlohmann::json& rtCamera   = jobj(rtObj, "Camera");
        const nlohmann::json& rtFog      = jobj(jobj(rtObj, "Atmosphere"), "Fog");

        // Batch mode (Eval2 vs Eval4) — shared with the viewer path.
        {
            bool ev2 = false;
            mbool(rtGlobal, "Eval2", ev2);
            if (!ev2) mbool(jobj(J, "Iso3D"), "Eval2", ev2);
            if (!ev2) mbool(jobj(J, "Param3D"), "Eval2", ev2);
            if (!ev2) mbool(jobj(J, "Param3D_C"), "Eval2", ev2);
            if (!ev2) mbool(jobj(J, "Param4D"), "Eval2", ev2);
            if (!ev2) mbool(jobj(J, "Param4D_C"), "Eval2", ev2);
            mmpswitch::setBatchMode(ev2 ? mmpswitch::BATCH_EVAL2
                                        : mmpswitch::BATCH_EVAL4);
        }
        // Batch size (rays per batched evaluation; default 128, clamped to
        // [1, 1024] inside setBatchSize).
        {
            double bvv = 0.0;
            bool haveB = mnum(rtGlobal, "Batch", bvv);
            if (!haveB) haveB = mnum(jobj(J, "Iso3D"), "RTBatch", bvv);
            if (!haveB) haveB = mnum(jobj(J, "Param3D"), "RTBatch", bvv);
            if (!haveB) haveB = mnum(jobj(J, "Param3D_C"), "RTBatch", bvv);
            if (!haveB) haveB = mnum(jobj(J, "Param4D"), "RTBatch", bvv);
            if (!haveB) haveB = mnum(jobj(J, "Param4D_C"), "RTBatch", bvv);
            if (haveB)
                rt.setBatchSize(unsigned(bvv < 1 ? 1
                                         : (bvv > 1024 ? 1024
                                            : llround(bvv))));
        }
        // Glass/transmission: true, or an object with the optional keys
        // Ior, FadeDistance, FadePower (POV interior fade) and Glow.
        {
            const nlohmann::json gjv =
                (rtObj.is_object() && rtObj.contains("Glass"))
                ? rtObj["Glass"] : nlohmann::json();
            bool gb = false;
            rtGlass = mv_bool(gjv, gb) ? gb : gjv.is_object();
            if (gjv.is_object())
            {
                const nlohmann::json& go = gjv;
                double v;
                if (mnum(go, "Ior", v) && v > 1.0)
                    rtGlassIor = v;
                if (mnum(go, "FadeDistance", v) && v > 0.0)
                    rtGlassFadeD = v;
                if (mnum(go, "FadePower", v) && v > 0.1)
                    rtGlassFadeP = v;
                if (mnum(go, "Glow", v))
                    rt.setGlassGlow(v);
                // Direct dielectric specular weight (POV phong).
                if (mnum(go, "Spec", v))
                    rt.setGlassSpec(v);
            }
        }
        // Anti-aliasing samples per side (1..8 -> side² rays per pixel; the
        // UI slider covers 1..4). Overrides the UI value when present.
        {
            double smp;
            if (mnum(rtGlobal, "Samples", smp))
            {
                int side = int(llround(smp));
                side = side < 1 ? 1 : (side > 8 ? 8 : side);
                rt.setAntiAliasing(unsigned(side) * unsigned(side));
            }
        }
        // Shadow rays + soft-shadow radius. An explicit "Shadows" value in
        // the RayTrace object wins over the UI toggle in both directions;
        // the legacy RTShadows key keeps its enable-only behaviour. A
        // positive SoftRadius implies shadows unless Shadows says otherwise.
        {
            bool svb = false;
            const bool shadowsExplicit = mbool(rtLighting, "Shadows", svb);
            if (shadowsExplicit)
                rt.setShadows(svb);
            else
            {
                // Legacy keys keep their enable-only behaviour: the FIRST
                // present value wins (even when false).
                if      (mbool(jobj(J, "Iso3D"), "RTShadows", svb)) { if (svb) rt.setShadows(true); }
                else if (mbool(jobj(J, "Param3D"), "RTShadows", svb)) { if (svb) rt.setShadows(true); }
                else if (mbool(jobj(J, "Param3D_C"), "RTShadows", svb)) { if (svb) rt.setShadows(true); }
                else if (mbool(jobj(J, "Param4D"), "RTShadows", svb)) { if (svb) rt.setShadows(true); }
                else if (mbool(jobj(J, "Param4D_C"), "RTShadows", svb)) { if (svb) rt.setShadows(true); }
            }
            double srv;
            if (mnum(rtLighting, "SoftRadius", srv) && srv > 0.0)
            {
                rt.setSoftShadows(srv);
                if (!shadowsExplicit)
                    rt.setShadows(true);
            }
            // Area light: widen every light into a disk of this world-unit
            // radius (broad soft highlights). MathMod::rayTraceCurrentModel
            // re-applies it after installing the viewer-driven light.
            double rar;
            const bool lightsIsArray =
                rtLighting.is_object() && rtLighting.contains("Lights")
                && rtLighting["Lights"].is_array();
            if (mnum(rtLighting, "AreaRadius", rar) && rar > 0.0 && !lightsIsArray)
                rt.setLightAreaRadius(rar);
            // Multi-light rig (POV-Ray light_source-style array). Each entry:
            //   { "Type": "point"|"area"|"surface"|"directional"|"parallel"|"sun",
            //     "Position": [x,y,z], "Direction": [x,y,z],
            //     "Color": [r,g,b], "Diffuse": [...], "Specular": [...],
            //     "Ambient": [...], "Intensity": R, "Shininess": N,
            //     "Radius": R, "Attenuation": { "Factor": F, "Distance": D },
            //     "CameraOffset": [x, y, z] }
            // Color/Intensity multiply the light's diffuse+specular; a
            // missing Position defaults to the studio key position (filled
            // once the bounding volume is known).
            for (const nlohmann::json& lo : jarr(rtLighting, "Lights"))
            {
                raytracer::Light L;
                L.ambient = raytracer::Rgba{0.0, 0.0, 0.0, 1.0};
                L.diffuse = raytracer::Rgba{0.62, 0.62, 0.62, 1.0};
                L.specular = raytracer::Rgba{0.50, 0.50, 0.50, 1.0};
                L.shininess = 24.0;
                bool defPos = true;
                const std::string type = mlower(mstr(lo, "Type"));
                if (type == "directional" || type == "parallel" || type == "sun")
                    L.directional = true;
                const auto arr3 = [&lo](const char* key, float* out) -> bool
                {
                    double r = 0.0, g = 0.0, b = 0.0;
                    if (!rgb3(jarr(lo, key), r, g, b))
                        return false;
                    out[0] = float(r); out[1] = float(g);
                    out[2] = float(b);
                    return true;
                };
                float p[3] = {0, 0, 0}, dv3[3] = {0, 0, 0};
                if (arr3("Position", p)) { L.position = raytracer::Vec3(p[0], p[1], p[2]); defPos = false; }
                if (arr3("Direction", dv3))
                    L.direction = raytracer::Vec3(dv3[0], dv3[1], dv3[2]);
                // Camera-relative rig: the light tracks the render camera
                // (+x right, +y up, +z behind the camera); point/area
                // lights orbit the look-at point at |offset| distance.
                float co[3] = {0, 0, 0};
                if (arr3("CameraOffset", co))
                {
                    L.camRelative = true;
                    L.camOffset = raytracer::Vec3(co[0], co[1], co[2]);
                    defPos = false;   // position is derived at render time
                }
                const auto mulRgb = [&lo, &L](const char* key) -> bool
                {
                    double r, g, b;
                    if (!rgb3(jarr(lo, key), r, g, b))
                        return false;
                    L.diffuse.r *= r; L.diffuse.g *= g; L.diffuse.b *= b;
                    L.specular.r *= r; L.specular.g *= g; L.specular.b *= b;
                    return true;
                };
                if (!mulRgb("Color"))
                {
                    // Explicit Diffuse/Specular replace the defaults.
                    double dr, dg, db;
                    if (rgb3(jarr(lo, "Diffuse"), dr, dg, db))
                        L.diffuse = raytracer::Rgba{dr, dg, db, 1.0};
                    double sr2, sg2, sb2;
                    if (rgb3(jarr(lo, "Specular"), sr2, sg2, sb2))
                        L.specular = raytracer::Rgba{sr2, sg2, sb2, 1.0};
                }
                double inten;
                if (mnum(lo, "Intensity", inten))
                {
                    L.diffuse.r *= inten; L.diffuse.g *= inten;
                    L.diffuse.b *= inten;
                    L.specular.r *= inten; L.specular.g *= inten;
                    L.specular.b *= inten;
                }
                double ar, ag, ab;
                if (rgb3(jarr(lo, "Ambient"), ar, ag, ab))
                    L.ambient = raytracer::Rgba{ar, ag, ab, 1.0};
                double sv2;
                if (mnum(lo, "Shininess", sv2))
                    L.shininess = sv2;
                double rad2;
                if (mnum(lo, "Radius", rad2))
                    L.radius = rad2 > 0.0 ? rad2 : 0.0;
                if ((type == "area" || type == "surface") && L.radius <= 0.0)
                    L.radius = 0.25;
                const nlohmann::json& att = jobj(lo, "Attenuation");
                double fct, dst;
                if (mnum(att, "Factor", fct))
                    L.attenFactor = fct;
                if (mnum(att, "Distance", dst) && dst > 0.0)
                    L.attenDistance = dst;
                scriptLights.push_back(std::make_pair(L, defPos));
            }
        }
        // POV-Ray style mirror reflection (finish{reflection{...}} /
        // interior{ior}). Only the fields present are overridden; the UI
        // values (applied before buildScene) are the base. The whole block
        // overrides the UI reflection settings when present.
        {
            const nlohmann::json& rr = jobj(rtObj, "Reflection");
            if (!rr.empty())
            {
                auto c01 = [](double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); };
                Reflection refl = rt.reflection();
                double v; bool b;
                if (mnum(rr, "Max", v))        refl.amountMax = c01(v);
                if (mnum(rr, "Min", v))        refl.amountMin = c01(v);
                if (mbool(rr, "Fresnel", b))   refl.fresnel = b;
                if (mnum(rr, "Ior", v))        refl.ior = v;
                if (mnum(rr, "Falloff", v))    refl.falloff = v;
                if (mbool(rr, "Metallic", b))  refl.metallic = b;
                if (mnum(rr, "Exponent", v))   refl.exponent = v;
                if (mnum(rr, "Depth", v))
                {
                    const int dp = int(llround(v));
                    refl.maxDepth = dp < 1 ? 1 : (dp > 8 ? 8 : dp);
                }
                rt.setReflection(refl);
            }
        }
        // Thin-lens depth of field (aperture radius; focus distance <= 0 or
        // missing -> the camera target plane). An explicit Aperture (even 0)
        // overrides the UI toggle.
        {
            double ap, fd = 0.0;
            if (mnum(rtCamera, "Aperture", ap))
                rt.setDepthOfField(ap,
                                   mnum(rtCamera, "FocusDistance", fd) ? fd : 0.0);
        }
        // Exponential distance fog (color defaults to a neutral haze; an
        // explicit Density — including 0 — overrides the UI toggle).
        {
            double dens;
            if (mnum(rtFog, "Density", dens))
            {
                Rgba fogCol{0.62, 0.66, 0.72, 1.0};
                double cr, cg, cb;
                if (rgb3(jarr(rtFog, "Color"), cr, cg, cb))
                {
                    fogCol.r = cr;
                    fogCol.g = cg;
                    fogCol.b = cb;
                }
                rt.setFog(fogCol, dens);
            }
        }
        // Ambient occlusion (an explicit Radius — even 0 — overrides the UI
        // toggle; Intensity defaults to 1, Samples to 8, both clamped in the
        // setter).
        {
            const nlohmann::json& rtAO = jobj(rtObj, "AmbientOcclusion");
            double rad;
            if (mnum(rtAO, "Radius", rad))
            {
                double inten = 1.0, smp = 8.0;
                mnum(rtAO, "Intensity", inten);
                mnum(rtAO, "Samples", smp);
                rt.setAmbientOcclusion(rad, inten, int(smp));
            }
        }
        // Background (the colour every miss resolves to). Mirror and glossy
        // surfaces mostly reflect the upper hemisphere, so a bright background
        // is the difference between dark charcoal and convincing chrome — the
        // tracer default is near-black. The object form also accepts a sky
        // gradient: { "Top": [...], "Bottom": [...], "Axis": [x,y,z] } (axis
        // defaults to +Z); the miss colour then blends along the ray
        // direction instead of staying flat.
        {
            const nlohmann::json bgv =
                (rtObj.is_object() && rtObj.contains("Background"))
                ? rtObj["Background"] : nlohmann::json();
            {
                // Flat colour: a bare array, or { "Color": [...] }.
                const nlohmann::json bgCol =
                    bgv.is_array() ? bgv : jarr(bgv, "Color");
                double r, g, b;
                if (rgb3(bgCol, r, g, b))
                    rt.setBackground(raytracer::Rgba{r, g, b, 1.0});
            }
            if (bgv.is_object())
            {
                const nlohmann::json& bo = bgv;
                double tr, tg, tb, br2, bg2, bb;
                if (rgb3(jarr(bo, "Top"), tr, tg, tb)
                    && rgb3(jarr(bo, "Bottom"), br2, bg2, bb))
                {
                    raytracer::Vec3 axis(0.0, 0.0, 1.0);
                    double ax, ay, az;
                    if (rgb3(jarr(bo, "Axis"), ax, ay, az))
                        axis = raytracer::Vec3(ax, ay, float(az));
                    rt.setSkyGradient(raytracer::Rgba{tr, tg, tb, 1.0},
                                      raytracer::Rgba{br2, bg2, bb, 1.0},
                                      axis);
                    // Blend sharpening (POV sky_sphere look).
                    double gp;
                    if (mnum(bo, "GradientPower", gp))
                        rt.setSkyGradientPower(gp);
                }
                // Procedural clouds over the gradient (0..1).
                double cv;
                if (mnum(bo, "Clouds", cv))
                    rt.setSkyClouds(cv);
                // HDR sun disc: { "Direction": [x,y,z], "Color": [r,g,b],
                //                 "Angle": deg, "Feather": deg }.
                const nlohmann::json& so = jobj(bo, "Sun");
                double sd0, sd1, sd2;
                if (rgb3(jarr(so, "Direction"), sd0, sd1, sd2))
                {
                    raytracer::Rgba scol{1, 1, 1, 1};
                    double sr3, sg3, sb3;
                    if (rgb3(jarr(so, "Color"), sr3, sg3, sb3))
                        scol = raytracer::Rgba{sr3, sg3, sb3, 1};
                    double ang = 1.0, fea = 0.5;
                    mnum(so, "Angle", ang);
                    mnum(so, "Feather", fea);
                    rt.setSun(raytracer::Vec3(sd0, sd1, sd2), scol, ang, fea);
                }
            }
        }
        // Tone mapping: "Global"."ToneMapping": "none"|"reinhard"|"filmic".
        {
            const std::string tm = mlower(mstr(rtGlobal, "ToneMapping"));
            if (tm == "reinhard")      rt.setToneMapping(1);
            else if (tm == "filmic" || tm == "aces") rt.setToneMapping(2);
        }
        // Thin-film iridescence (oil-slick hue sweep on the reflections).
        {
            const nlohmann::json& ir = jobj(rtObj, "Iridescence");
            double amt;
            if (mnum(ir, "Amount", amt))
            {
                double th = 420.0, irIor = 1.45;
                mnum(ir, "Thickness", th);
                mnum(ir, "Ior", irIor);
                rt.setIridescence(amt, th, irIor);
            }
        }
    }

    // ---- surfaces + bounding volume --------------------------------------
    double bminx = 1e30, bminy = 1e30, bminz = 1e30;
    double bmaxx = -1e30, bmaxy = -1e30, bmaxz = -1e30;
    bool haveBounds = false;
    uint surfaceCount = 0;

    if (isIso)
    {
        IsoMasterThread* imt = iso->masterthread;
        uint n = imt->componentsNumber;
        // DE-aware sphere tracing opt-in: "RayTrace".Tracing.SphereTrace —
        // true for every component, or an array indexed by component; the
        // legacy Iso3D["RTSphereTrace"] key still works. See Surface::
        // sphereTrace. (Scene-level options — batch, shadows, DOF, fog — are
        // read from the "RayTrace" object at model level, above.)
        bool rtSphereAll = false;
        nlohmann::json rtSphereArr = nlohmann::json::array();
        {
            const nlohmann::json rtJ = jobj(J, "RayTrace");
            nlohmann::json v = jobj(jobj(rtJ, "Tracing"), "SphereTrace");
            if (!v.is_boolean() && !v.is_array())
            {
                const nlohmann::json& isoJ = jobj(J, "Iso3D");
                if (isoJ.contains("RTSphereTrace"))
                    v = isoJ["RTSphereTrace"];
            }
            bool b = false;
            if (mv_bool(v, b)) rtSphereAll = b;
            else if (v.is_array()) rtSphereArr = v;
        }
        for (uint i = 0; i < n && i < imt->ImplicitStructs.size(); ++i)
        {
            const ImplicitStructure& is = imt->ImplicitStructs[i];
            if (is.fxyz.empty())
                continue;

            Surface s;
            s.kind = Surface::Implicit;
            s.implicitExpr = is.fxyz;
            s.condition = is.cnd;
            s.shading = componentShading(viewer, i, shading, true,
                                         hasMeshBounds, meshMin, meshMax);
            s.colorComponent = int(i);
            bool perComp = false;
            if (int(i) < int(rtSphereArr.size()))
                mv_bool(rtSphereArr[size_t(i)], perComp);
            s.sphereTrace = rtSphereAll || perComp;
            // Mirror the viewer's CND triangle-block toggles (both blocks are
            // drawn by default).
            if (viewer)
                s.cndAccept = static_cast<unsigned char>((viewer->LocalScene.cndoptions[0] ? 1 : 0)
                                          | (viewer->LocalScene.cndoptions[1] ? 2 : 0));

            if (hasMeshBounds)
            {
                // The viewer's mesh bounds are the real surface extent in
                // model space — tighter and more reliable than the JSON
                // Xmin..Zmax (which may be missing, oversized, or fail to
                // evaluate). Inflate 5% so sheets the mesher may have missed
                // are still covered.
                const raytracer::Vec3 c = (meshMin + meshMax) * 0.5;
                s.hasBound = true;
                s.boundCenter = c;
                // (meshMax - c) is already the center-to-corner half-diagonal;
                // no extra 0.5 factor here (that halved the sphere and clipped
                // asymmetric/large models to their center).
                s.boundRadius = float((meshMax - c).length() * 1.05f);
                // Domain box: the mesher's coverage — implicit tracing is
                // clipped to it so the render matches the viewer.
                s.hasBox = true;
                // Inflate by 3% per axis: mesher vertices stop up to about
                // one grid cell short of the analytic surface's extrema, so
                // an exact box clips rays grazing those poke-through regions
                // (holes at lobe tips / bounding-box limits).
                {
                    const raytracer::Vec3 ext = (meshMax - meshMin) * 0.03;
                    s.boxMin = meshMin - ext;
                    s.boxMax = meshMax + ext;
                }
                // Per-component JSON sampling domain: the mesher meshes each
                // component inside its own Xmin..Zmax. Periodic formulas
                // (e.g. CheckerTexture's Schwarz/Sinus sheets) must not be
                // traced outside it or they smear lattices across the whole
                // scene ("components mixed"). Clip to the tighter of the
                // mesh-bounds box and the component domain, and tighten the
                // bounding sphere to match. Falls back to the mesh-bounds
                // box when a domain is missing or fails to evaluate.
                {
                    bool dokx, doky, dokz;
                    const double dx0 = evalScalar(is.xmin, mt, dokx), dx1 = evalScalar(is.xmax, mt, dokx);
                    const double dy0 = evalScalar(is.ymin, mt, doky), dy1 = evalScalar(is.ymax, mt, doky);
                    const double dz0 = evalScalar(is.zmin, mt, dokz), dz1 = evalScalar(is.zmax, mt, dokz);
                    if (dokx && doky && dokz && dx0 < dx1 && dy0 < dy1 && dz0 < dz1)
                    {
                        const raytracer::Vec3 ib(std::max(s.boxMin.x, dx0),
                                           std::max(s.boxMin.y, dy0),
                                           std::max(s.boxMin.z, dz0));
                        const raytracer::Vec3 iX(std::min(s.boxMax.x, dx1),
                                           std::min(s.boxMax.y, dy1),
                                           std::min(s.boxMax.z, dz1));
                        if (ib.x < iX.x && ib.y < iX.y && ib.z < iX.z)
                        {
                            s.boxMin = ib;
                            s.boxMax = iX;
                            const raytracer::Vec3 c2 = (ib + iX) * 0.5;
                            s.boundCenter = c2;
                            s.boundRadius = float((iX - c2).length() * 1.02f);
                        }
                    }
                }
                bminx = std::min(bminx, meshMin.x); bmaxx = std::max(bmaxx, meshMax.x);
                bminy = std::min(bminy, meshMin.y); bmaxy = std::max(bmaxy, meshMax.y);
                bminz = std::min(bminz, meshMin.z); bmaxz = std::max(bmaxz, meshMax.z);
                haveBounds = true;
            }
            else
            {
                bool okx, oky, okz;
                double x0 = evalScalar(is.xmin, mt, okx), x1 = evalScalar(is.xmax, mt, okx);
                double y0 = evalScalar(is.ymin, mt, oky), y1 = evalScalar(is.ymax, mt, oky);
                double z0 = evalScalar(is.zmin, mt, okz), z1 = evalScalar(is.zmax, mt, okz);
                if (okx && oky && okz && x0 <= x1 && y0 <= y1 && z0 <= z1)
                {
                    s.hasBound = true;
                    s.boundCenter = raytracer::Vec3(double((x0 + x1) / 2), double((y0 + y1) / 2),
                                                       double((z0 + z1) / 2));
                    s.boundRadius = float(0.5 * std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)
                                                          + (z1 - z0) * (z1 - z0)));
                    // Domain box: the JSON sampling domain, inflated by 3%
                    // per axis (mesher grid-edge poke-through, see above).
                    s.hasBox = true;
                    {
                        const float ex = float(x1 - x0) * 0.03f + 1e-3f;
                        const float ey = float(y1 - y0) * 0.03f + 1e-3f;
                        const float ez = float(z1 - z0) * 0.03f + 1e-3f;
                        s.boxMin = raytracer::Vec3(x0 - ex, y0 - ey, z0 - ez);
                        s.boxMax = raytracer::Vec3(x1 + ex, y1 + ey, z1 + ez);
                    }
                    bminx = std::min(bminx, x0); bmaxx = std::max(bmaxx, x1);
                    bminy = std::min(bminy, y0); bmaxy = std::max(bmaxy, y1);
                    bminz = std::min(bminz, z0); bmaxz = std::max(bmaxz, z1);
                    haveBounds = true;
                }
            }
            if (rtGlass) { s.glass = true; s.glassIor = rtGlassIor;
                           s.glassFadeDist = rtGlassFadeD; s.glassFadePower = rtGlassFadeP; }
            if (int(i) < (int)scriptMaterials.size())
                applyScriptMaterial(scriptMaterials[int(i)], s);
            rt.addSurface(s);
            ++surfaceCount;
        }
    }
    else
    {
        ParMasterThread* pmt = par->masterthread;
        uint n = pmt->componentsNumber;
        for (uint i = 0; i < n && i < pmt->ParamStructs.size(); ++i)
        {
            const ParStruct& ps = pmt->ParamStructs[i];
            if (ps.fx.empty() || ps.fy.empty() || ps.fz.empty())
                continue;

            Surface s;
            s.kind = Surface::Parametric;
            s.complexSurface = isComplex;
            s.fx = ps.fx; s.fy = ps.fy; s.fz = ps.fz;
            s.uMin = ps.umin; s.uMax = ps.umax;
            s.vMin = ps.vmin; s.vMax = ps.vmax;
            s.condition = ps.cnd;
            s.shading = componentShading(viewer, i, shading, false,
                                         false, raytracer::Vec3(), raytracer::Vec3());
            s.colorComponent = int(i);
            // Mirror the viewer's CND triangle-block toggles.
            if (viewer)
                s.cndAccept = static_cast<unsigned char>((viewer->LocalScene.cndoptions[0] ? 1 : 0)
                                          | (viewer->LocalScene.cndoptions[1] ? 2 : 0));
            if (rtGlass) { s.glass = true; s.glassIor = rtGlassIor;
                           s.glassFadeDist = rtGlassFadeD; s.glassFadePower = rtGlassFadeP; }
            if (int(i) < (int)scriptMaterials.size())
                applyScriptMaterial(scriptMaterials[int(i)], s);
            rt.addSurface(s);
            ++surfaceCount;
        }
        // Bounds chain. Par3D computes native mesh bounds ONLY in the
        // 4D-rotation path (boite_englobante4D), so ordinary models leave
        // MINX.. at their initial values; without a valid bound the
        // unit-cube fallback puts the camera INSIDE the geometry — rays
        // then graze at extreme angles and tunnel through steep/thin
        // regions (the black sliver artifacts).
        //  1) the viewer's fitted model-space bounds (PutObjectInsideCube);
        //  2) Par3D's native bounds (4D path);
        //  3) a coarse-grid sample of the surface formulas (last resort).
        if (hasMeshBounds)
        {
            bminx = meshMin.x; bmaxx = meshMax.x;
            bminy = meshMin.y; bmaxy = meshMax.y;
            bminz = meshMin.z; bmaxz = meshMax.z;
            haveBounds = true;
        }
        else if (par->MINX < par->MAXX && par->MINX < 1e11
              && par->MINY < par->MAXY && par->MINZ < par->MAXZ)
        {
            bminx = par->MINX; bmaxx = par->MAXX;
            bminy = par->MINY; bmaxy = par->MAXY;
            bminz = par->MINZ; bmaxz = par->MAXZ;
            haveBounds = true;
        }
        else
        {
            const int NS = 48;   // samples per axis
            double sminx = 1e30, sminy = 1e30, sminz = 1e30;
            double smaxx = -1e30, smaxy = -1e30, smaxz = -1e30;
            const std::string fvars = isComplex ? "u,v,t,Z" : "u,v,t";
            for (uint i = 0; i < n && i < pmt->ParamStructs.size(); ++i)
            {
                const ParStruct& ps = pmt->ParamStructs[i];
                if (ps.fx.empty() || ps.fy.empty() || ps.fz.empty())
                    continue;
                bool ok = false;
                double u0 = evalScalar(ps.umin, mt, ok); if (!ok) u0 = -1.0;
                double u1 = evalScalar(ps.umax, mt, ok); if (!ok) u1 = u0 + 1.0;
                double v0 = evalScalar(ps.vmin, mt, ok); if (!ok) v0 = -1.0;
                double v1 = evalScalar(ps.vmax, mt, ok); if (!ok) v1 = v0 + 1.0;

                // Parse the model's functions once, then the three channels.
                // (mmp Parse returns a NEGATIVE value on success.)
                std::vector<MPParser>  fctR, prec(3);
                std::vector<MPParserC> fctC, pccx(3);
                for (uint j = 0; j < mt->FunctSize && j < mt->FunctNames.size(); ++j)
                {
                    if (mt->Functs[j].empty())
                        continue;
                    if (isComplex)
                    {
                        MPParserC f;
                        for (uint cj = 0; cj < mt->ConstNames.size() && cj < mt->ConstValues.size(); ++cj)
                            f.AddConstant(mt->ConstNames[cj], mt->ConstValues[cj]);
                        if (f.Parse(mt->Functs[j], fvars.c_str()) >= 0)
                            continue;
                        fctC.push_back(f);
                    }
                    else
                    {
                        MPParser f;
                        for (uint cj = 0; cj < mt->ConstNames.size() && cj < mt->ConstValues.size(); ++cj)
                            f.AddConstant(mt->ConstNames[cj], mt->ConstValues[cj]);
                        if (f.Parse(mt->Functs[j], fvars.c_str()) >= 0)
                            continue;
                        fctR.push_back(f);
                    }
                }
                bool compileOk = true;
                for (int ch = 0; ch < 3 && compileOk; ++ch)
                {
                    const std::string& e = ch == 0 ? ps.fx : (ch == 1 ? ps.fy : ps.fz);
                    if (isComplex)
                    {
                        pccx[ch] = MPParserC();
                        for (size_t j = 0; j < fctC.size(); ++j)
                            pccx[ch].AddFunction(mt->FunctNames[j], fctC[j]);
                        if (pccx[ch].Parse(e, fvars.c_str()) >= 0)
                            compileOk = false;
                    }
                    else
                    {
                        prec[ch] = MPParser();
                        for (size_t j = 0; j < fctR.size(); ++j)
                            prec[ch].AddFunction(mt->FunctNames[j], fctR[j]);
                        if (prec[ch].Parse(e, fvars.c_str()) >= 0)
                            compileOk = false;
                    }
                }
                if (!compileOk)
                    continue;

                for (int gi = 0; gi <= NS; ++gi)
                {
                    const double u = u0 + (u1 - u0) * double(gi) / NS;
                    for (int gj = 0; gj <= NS; ++gj)
                    {
                        const double v = v0 + (v1 - v0) * double(gj) / NS;
                        double x, y, z;
                        if (isComplex)
                        {
                            MPParserC::Cplx cv[4] = { MPParserC::Cplx(u, 0.0),
                                MPParserC::Cplx(v, 0.0), MPParserC::Cplx(0.0, 0.0),
                                MPParserC::Cplx(u, v) };
                            x = pccx[0].Eval(cv).real();
                            y = pccx[1].Eval(cv).real();
                            z = pccx[2].Eval(cv).real();
                        }
                        else
                        {
                            double var[3] = { u, v, 0.0 };
                            x = prec[0].Eval(var);
                            y = prec[1].Eval(var);
                            z = prec[2].Eval(var);
                        }
                        if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
                        {
                            sminx = std::min(sminx, x); smaxx = std::max(smaxx, x);
                            sminy = std::min(sminy, y); smaxy = std::max(smaxy, y);
                            sminz = std::min(sminz, z); smaxz = std::max(smaxz, z);
                        }
                    }
                }
            }
            if (sminx < smaxx && sminy < smaxy && sminz < smaxz)
            {
                bminx = sminx; bmaxx = smaxx;
                bminy = sminy; bmaxy = smaxy;
                bminz = sminz; bmaxz = smaxz;
                haveBounds = true;
            }
        }
    }

    if (surfaceCount == 0)
    { error = "The model produced no ray-traceable surface."; return false; }

    if (!haveBounds)
    { bminx = -1; bmaxx = 1; bminy = -1; bmaxy = 1; bminz = -1; bmaxz = 1; }

    // ---- camera + light placed from the bounding volume ------------------
    raytracer::Vec3 center(float((bminx + bmaxx) / 2), float((bminy + bmaxy) / 2),
                           float((bminz + bmaxz) / 2));
    double radius = 0.5 * std::sqrt((bmaxx - bminx) * (bmaxx - bminx) + (bmaxy - bminy) * (bmaxy - bminy)
                                    + (bmaxz - bminz) * (bmaxz - bminz));
    if (!(radius > 1e-6) || !std::isfinite(radius))
        radius = 1.0;

    Camera cam;
    cam.target = center;
    cam.up = raytracer::Vec3(0, 1, 0);
    cam.fovDegrees = 45.0;
    double dist = radius / std::sin(cam.fovDegrees * 0.5 * kPi / 180.0) * 1.15;
    raytracer::Vec3 dir = raytracer::Vec3(0.9, 0.55, 1.0).normalized();
    cam.position = center + dir * double(dist);
    rt.setCamera(cam);

    if (!scriptLights.empty())
    {
        // Script-driven multi-light rig replaces the studio default light.
        rt.clearLights();
        const raytracer::Vec3 keyDir = raytracer::Vec3(0.5, 1.0, 0.7).normalized();
        for (size_t si = 0; si < scriptLights.size(); ++si)
        {
            raytracer::Light L = scriptLights[si].first;
            if (scriptLights[si].second && !L.directional)
                L.position = center + keyDir * double(radius * 2.5);
            rt.addLight(L);
        }
    }
    else
    {
        Light light;
        light.position = center + raytracer::Vec3(0.5, 1.0, 0.7).normalized()
                          * double(radius * 2.5);
        light.ambient = Rgba{0.16, 0.16, 0.18, 1.0};
        light.diffuse = Rgba{0.62, 0.62, 0.62, 1.0};
        light.specular = Rgba{0.50, 0.50, 0.50, 1.0};
        light.shininess = 24.0;
        rt.setLight(light);
    }

    return true;
}

} // namespace mathmodbridge