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

// rtscene — shared Qt-free scene module. See rscene.h for the scope.
// The option parsing is the raytracerbridge.cpp block, extracted verbatim;
// the floor builder is the MathMod::rayTraceCurrentModel block (flat-sum
// expression form + sphere tracing, the Phase-3 parity fixes); the bounds /
// camera / light helpers are the bridge's "no mesh bounds" paths.

#include "rtscene/rscene.h"
#include "mathmodparser/mmp_bridge.h"   // mmpswitch::setBatchMode (header-only)

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace rtscene {

using namespace raytracer;

static const double kPi = 3.14159265358979323846;

//============================================================================
// Lenient JSON getters
//============================================================================

bool jnum(const nlohmann::json& j, const char* k, double& out)
{
    if (!j.is_object() || !j.contains(k)) return false;
    const nlohmann::json& v = j[k];
    if (v.is_number()) { out = v.get<double>(); return true; }
    if (v.is_string())
    {
        char* end = nullptr;
        const std::string s = v.get<std::string>();
        const double d = std::strtod(s.c_str(), &end);
        if (end && end != s.c_str()) { out = d; return true; }
    }
    return false;
}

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

bool jbool(const nlohmann::json& j, const char* k, bool& out)
{
    return j.is_object() && j.contains(k) && mv_bool(j[k], out);
}

std::string jstr(const nlohmann::json& j, const char* k)
{
    return (j.is_object() && j.contains(k) && j[k].is_string())
           ? j[k].get<std::string>() : std::string();
}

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

bool rgb3(const nlohmann::json& v, double& r, double& g, double& b)
{
    if (!v.is_array() || v.size() < 3) return false;
    if (!v[0].is_number() || !v[1].is_number() || !v[2].is_number())
        return false;
    r = v[0].get<double>(); g = v[1].get<double>(); b = v[2].get<double>();
    return true;
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string lower(const std::string& s)
{
    std::string o = s;
    for (auto& ch : o) ch = (char)std::tolower((unsigned char)ch);
    return o;
}

bool ieq(const std::string& a, const char* b)
{
    size_t i = 0;
    for (; a[i] && b[i]; ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
            return false;
    return a[i] == '\0' && b[i] == '\0';
}

//============================================================================
// Viewer appearance state — per-component shading resolution (moved from
// the bridge in step 3a; the logic is the viewer's precedence unchanged).
//============================================================================

static std::string squeezeWs(const std::string& s)
{
    std::string o;
    for (char ch : s)
        if (ch != '\n' && ch != '\t' && ch != ' ')
            o += ch;
    return o;
}

// Parse one per-component procedural slot (the raw Texture/Pigment JSON
// block held by the viewer) into ray-tracer shading. Returns false when the
// slot is unusable.
static bool slotToShading(const nlohmann::json& slot, bool isPigment,
                          Shading& sh)
{
    if (!isPigment)
    {
        sh.mode = Shading::Texture;
        std::string joined;
        for (const nlohmann::json& cv : jarr(slot, "Colors"))
        {
            std::string s = cv.is_string() ? cv.get<std::string>() : std::string();
            joined += s + ";";
            const size_t eq = s.find('=');     // strip the "R=" style prefix
            if (eq != std::string::npos) s = s.substr(eq + 1);
            s = trim(s);
            if (!s.empty()) sh.texture.push_back(s);
        }
        // HSV textures: same detection as DrawingOptions::LoadTexture.
        if (joined.find("H=") != std::string::npos) sh.hsv = true;
    }
    else
    {
        sh.mode = Shading::Pigment;
        sh.gradient = squeezeWs(jstr(slot, "Gradient"));
        for (const nlohmann::json& cv : jarr(slot, "Colors"))
            for (const nlohmann::json& vv : jarr(jobj(cv, "Color"), "Vrgba"))
                if (vv.is_string())
                    sh.stops.push_back(vv.get<std::string>());
    }
    const std::string noiseStr = squeezeWs(jstr(slot, "Noise"));
    if (!noiseStr.empty()) sh.noise = noiseStr;
    if (isPigment)
        return !sh.gradient.empty() && sh.stops.size() >= 5;
    return !sh.texture.empty();
}

Shading componentShading(const ViewerState& viewer, int component,
                         const Shading& globalShading,
                         bool isIso, bool hasMeshBounds,
                         const Vec3& meshMin, const Vec3& meshMax)
{
    Shading sh;
    const size_t ci = component >= 0 ? size_t(component) : 0;   // single-type model: local == global index
    if (viewer.imageTextureEnabled
        && ci < viewer.componentImages.size()
        && !viewer.componentImages[ci].isNull())
    {
        sh.mode = Shading::Image;
        sh.image = viewer.componentImages[ci];
        sh.imageProjection = viewer.imageTextureProjection;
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
    if (ci < viewer.components.size()
        && !viewer.components[ci].texture.is_null()
        && slotToShading(viewer.components[ci].texture,
                         viewer.components[ci].isPigment, sh))
        return sh;
    if (globalShading.mode != Shading::Flat)
    {
        Shading g = globalShading;
        // The HSV flag lives on the global shading (set by the caller from
        // the model's texture string) and/or on a component slot — keep
        // whichever is set; sh.hsv alone is false on this path.
        g.hsv = g.hsv || sh.hsv;
        return g;
    }
    // Nothing procedural: the viewer draws with the component color —
    // frontcols on front faces, backcols on back faces (palette form: RGBA
    // quadruples per component).
    if (component >= 0)
    {
        const size_t c4 = size_t(component) * 4;
        if (c4 + 3 < viewer.frontcols.size() && c4 + 3 < viewer.backcols.size())
        {
            sh.flatColor = Rgba{double(viewer.frontcols[c4]),
                                double(viewer.frontcols[c4 + 1]),
                                double(viewer.frontcols[c4 + 2]),
                                double(viewer.frontcols[c4 + 3])};
            sh.hasBackColor = true;
            sh.backColor = Rgba{double(viewer.backcols[c4]),
                                double(viewer.backcols[c4 + 1]),
                                double(viewer.backcols[c4 + 2]),
                                double(viewer.backcols[c4 + 3])};
        }
    }
    return sh;
}

//============================================================================
// Model classification
//============================================================================

ModelKind classifyModel(const nlohmann::json& J)
{
    ModelKind k;
    k.pariso = J.is_object() && J.contains("ParIso") && J["ParIso"].is_array();
    k.iso = J.is_object() && J.contains("Iso3D") && J["Iso3D"].is_object();
    k.complexSurface =
        (J.is_object() && J.contains("Param3D_C") && J["Param3D_C"].is_object())
        || (J.is_object() && J.contains("Param4D_C") && J["Param4D_C"].is_object());
    k.parametric =
        (J.is_object() && J.contains("Param3D") && J["Param3D"].is_object())
        || k.complexSurface
        || (J.is_object() && J.contains("Param4D") && J["Param4D"].is_object());
    return k;
}

//============================================================================
// Bounds
//============================================================================

void Bounds::absorb(double x0, double y0, double z0,
                    double x1, double y1, double z1)
{
    minx = std::min(minx, x0); maxx = std::max(maxx, x1);
    miny = std::min(miny, y0); maxy = std::max(maxy, y1);
    minz = std::min(minz, z0); maxz = std::max(maxz, z1);
    have = true;
}

void Bounds::replace(double x0, double y0, double z0,
                     double x1, double y1, double z1)
{
    minx = x0; maxx = x1;
    miny = y0; maxy = y1;
    minz = z0; maxz = z1;
    have = true;
}

bool Bounds::valid() const
{
    return have && minx < maxx && miny < maxy && minz < maxz;
}

Vec3 Bounds::center() const
{
    return Vec3(float((minx + maxx) / 2), float((miny + maxy) / 2),
                float((minz + maxz) / 2));
}

double Bounds::radius() const
{
    double radius = 0.5 * std::sqrt((maxx - minx) * (maxx - minx)
                                  + (maxy - miny) * (maxy - miny)
                                  + (maxz - minz) * (maxz - minz));
    if (!(radius > 1e-6) || !std::isfinite(radius))
        radius = 1.0;
    return radius;
}

void Bounds::fallbackUnitBox()
{
    if (!have)
    {
        minx = -1; maxx = 1;
        miny = -1; maxy = 1;
        minz = -1; maxz = 1;
        have = true;
    }
}

bool applyDomainBounds(Surface& s, Bounds& scene,
                       double x0, double y0, double z0,
                       double x1, double y1, double z1)
{
    if (!(x0 <= x1 && y0 <= y1 && z0 <= z1))
        return false;
    s.hasBound = true;
    s.boundCenter = Vec3((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
    s.boundRadius = 0.5 * std::sqrt((x1 - x0) * (x1 - x0)
                                  + (y1 - y0) * (y1 - y0)
                                  + (z1 - z0) * (z1 - z0));
    // Domain box: the JSON sampling domain, inflated by 3% per axis
    // (mesher grid-edge poke-through) + 1e-3. Without the box the tracer
    // sphere-traces min() expressions far outside the domain — seam
    // artifacts (black notches) and many extra steps per ray.
    s.hasBox = true;
    {
        const float ex = float(x1 - x0) * 0.03f + 1e-3f;
        const float ey = float(y1 - y0) * 0.03f + 1e-3f;
        const float ez = float(z1 - z0) * 0.03f + 1e-3f;
        s.boxMin = Vec3(x0 - ex, y0 - ey, z0 - ez);
        s.boxMax = Vec3(x1 + ex, y1 + ey, z1 + ez);
    }
    scene.absorb(x0, y0, z0, x1, y1, z1);
    return true;
}

//============================================================================
// Script materials (POV-style presets + explicit keys) — moved verbatim
// from the bridge.
//============================================================================

static void applyPovPreset(const std::string& rawName, Surface& s)
{
    const std::string n = trim(rawName);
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
    if (ieq(n, "BumpYellow"))
    {   // starter.pov: pigment Yellow + normal { bumps 0.3 scale 0.1 }
        s.hasTint = true; s.tint = Rgba{1, 1, 0, 1};
        s.hasBumps = true; s.bumpAmount = 0.3; s.bumpScale = 0.1;
        s.hasShininess = true; s.shininess = 60;
    }
    else if (ieq(n, "Jade"))
    {   // Jade + finish { phong .5 phong_size 20 }
        s.hasTint = true; s.tint = Rgba{0.22, 0.55, 0.40, 1};
        s.hasShininess = true; s.shininess = 20;
    }
    else if (ieq(n, "PinkAlabaster"))
    {   s.hasTint = true; s.tint = Rgba{0.92, 0.78, 0.75, 1};
        s.hasShininess = true; s.shininess = 10; }
    else if (ieq(n, "NBglass"))
        glassPreset(0.90, 0.93, 0.97, 1.5);
    else if (ieq(n, "Ruby_Glass"))
        glassPreset(0.85, 0.05, 0.10, 1.0);
    else if (ieq(n, "Yellow_Glass"))
        glassPreset(0.95, 0.80, 0.15, 1.0);
    else if (ieq(n, "Vicks_Bottle_Glass"))
        glassPreset(0.70, 0.90, 0.72, 1.2);
    else if (ieq(n, "Silver_Metal"))
        metalPreset(0.76, 0.76, 0.76, 0.28, 200);
    else if (ieq(n, "Gold_Metal"))
        metalPreset(1.00, 0.78, 0.30, 0.32, 150);
    else if (ieq(n, "Copper_Metal"))
        metalPreset(0.92, 0.52, 0.30, 0.32, 150);
    else if (ieq(n, "Polished_Chrome"))
        metalPreset(0.90, 0.90, 0.92, 0.22, 300);
    else if (ieq(n, "New_Brass"))
        metalPreset(0.88, 0.70, 0.30, 0.32, 150);
    else if (ieq(n, "Bright_Bronze"))
        metalPreset(0.80, 0.52, 0.28, 0.32, 120);
    else if (ieq(n, "Soft_Silver"))
        metalPreset(0.82, 0.82, 0.85, 0.30, 25);
    // Honey/jelly/amber presets: TINTED GLASS with a waxy inner glow —
    // the real recipe for these materials. Beer-Lambert absorption
    // (fade colour = the pigment) gives thickness-dependent depth (thin
    // edges glow bright, thick cores go deep) and chord-aware coloured
    // shadows; the subsurface term adds the soft internal glow that pure
    // glass lacks; Glow > default keeps the body luminous. Wax stays a
    // pure diffuse-SSS material (real wax is opaque).
    // Override the colour with an explicit "Pigment" to recolour.
    else if (ieq(n, "Honey"))
    {   s.hasTint = true; s.tint = Rgba{0.92, 0.55, 0.08, 1};
        s.glass = true; s.glassIor = 1.47;
        s.glassFadeDist = 0.55; s.glassFadePower = 2.0;
        s.glassGlow = 0.35;
        s.subsurface = 0.5;
        s.hasShininess = true; s.shininess = 90; }
    else if (ieq(n, "Jelly"))
    {   s.hasTint = true; s.tint = Rgba{0.88, 0.08, 0.14, 1};
        s.glass = true; s.glassIor = 1.41;   // gelatin
        s.glassFadeDist = 0.65; s.glassFadePower = 2.0;
        s.glassGlow = 0.4;
        s.subsurface = 0.6;
        s.hasShininess = true; s.shininess = 70; }
    else if (ieq(n, "Amber"))
    {   s.hasTint = true; s.tint = Rgba{0.80, 0.42, 0.08, 1};
        s.glass = true; s.glassIor = 1.55;
        s.glassFadeDist = 0.45; s.glassFadePower = 2.0;
        s.glassGlow = 0.25;
        s.subsurface = 0.35;
        s.hasShininess = true; s.shininess = 120; }
    else if (ieq(n, "Wax"))
    {   s.hasTint = true; s.tint = Rgba{0.93, 0.87, 0.75, 1};
        s.subsurface = 0.95;
        s.hasShininess = true; s.shininess = 8; }
}

void applyScriptMaterial(const nlohmann::json& mat, Surface& s)
{
    if (!mat.is_object() || mat.empty())
        return;
    applyPovPreset(jstr(mat, "Name"), s);
    // Subsurface translucency weight (0..1) — explicit key, overrides
    // any preset value.
    {
        double v;
        if (jnum(mat, "Subsurface", v))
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
    const nlohmann::json nor = jobj(mat, "Normal");
    {
        double v;
        if (jnum(nor, "Bumps", v))
        {   s.hasBumps = true; s.bumpAmount = v; }
        if (jnum(nor, "Scale", v) && v > 0.0)
            s.bumpScale = v;
        const std::string ex = trim(jstr(nor, "Expr"));
        if (!ex.empty())
            s.bumpExpr = ex;
    }
    const nlohmann::json fin = jobj(mat, "Finish");
    {
        double v;
        if (jnum(fin, "PhongSize", v) && v > 0.0)
        {   s.hasShininess = true; s.shininess = v; }
        double a = 0.0, d = 0.0;
        const bool hasA = jnum(fin, "Ambient", a);
        const bool hasD = jnum(fin, "Diffuse", d);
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
        if (jnum(go, "Ior", v) && v > 1.0)
            s.glassIor = v;
        if (jnum(go, "FadeDistance", v) && v > 0.0)
            s.glassFadeDist = v;
        if (jnum(go, "FadePower", v) && v > 0.1)
            s.glassFadePower = v;
        if (jnum(go, "Glow", v))
            s.glassGlow = v;
    }
}

//============================================================================
// Floor
//============================================================================

bool parseFloor(const nlohmann::json& rtObj, FloorOptions& out)
{
    if (!rtObj.is_object() || !rtObj.contains("Floor"))
        return false;
    out.present = true;
    const nlohmann::json& fv = rtObj["Floor"];
    bool b = false;
    if (mv_bool(fv, b)) { out.on = b; return true; }
    if (fv.is_object())
    {
        out.on = true;
        bool chk = true;
        jbool(fv, "Checker", chk);
        out.on = chk;
        double v;
        if (jnum(fv, "Low", v))   out.low  = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
        if (jnum(fv, "High", v))  out.high = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
        double cells;
        if (jnum(fv, "Cells", cells))
            out.cells = std::max(2, std::min(512, int(cells)));
        out.pattern = lower(jstr(fv, "Pattern"));
        if (jnum(fv, "DistanceFade", v))
            out.fade = v > 0.0 ? v : 0.0;
    }
    return true;
}

static std::string fmt6(double v)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.6f", v);
    return b;
}

Surface buildFloor(const FloorOptions& fo,
                   double minx, double miny, double minz,
                   double maxx, double maxy, double maxz,
                   const Vec3& upIn)
{
    const double ex = maxx - minx, ey = maxy - miny, ez = maxz - minz;
    const double E = std::max(ex, std::max(ey, ez));
    Surface floor;
    if (E <= 1e-9) return floor;   // .implicitExpr stays empty -> caller skips

    Vec3 up = upIn;
    if (up.length() < 1e-6) up = Vec3(0, 0, 1);
    up = up.normalized();

    const Vec3 cen((minx + maxx) * 0.5, (miny + maxy) * 0.5,
                   (minz + maxz) * 0.5);
    // HALF extent of the model box projected on the floor normal (half of
    // each axis extent, summed by absolute value), then a small margin so
    // the plane sits just under the model.
    const double halfUp = 0.5 * (std::fabs(ex * up.x) + std::fabs(ey * up.y)
                                 + std::fabs(ez * up.z));
    const double margin = std::max(0.02 * halfUp, 0.005 * E);
    const Vec3 org = cen - up * (halfUp + margin);

    // Two orthonormal in-plane axes for the checker grid.
    const Vec3 ref = std::fabs(up.z) < 0.9 ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
    const Vec3 axT = up.cross(ref).normalized();
    const Vec3 axB = up.cross(axT).normalized();
    const double cell = E / std::max(2, fo.cells);
    const std::string cellS = fmt6(cell);

    // (p - org) . axis, as a FLAT sum. NOTE: the expression parser rejects
    // the per-term-parenthesised form "((x-A)*(B))+((y-C)*(D))..." with
    // decimal operands ("Operator expected"); the flat sum parses
    // everywhere and the call sites add the parentheses the division /
    // squaring need. A malformed floor expression makes the tracer spin on
    // every ray (minutes per frame) — keep this form.
    auto proj = [&](const Vec3& a) {
        return "(x-(" + fmt6(org.x) + "))*(" + fmt6(a.x) + ")"
             + "+(y-("  + fmt6(org.y) + "))*(" + fmt6(a.y) + ")"
             + "+(z-("  + fmt6(org.z) + "))*(" + fmt6(a.z) + ")";
    };

    floor.kind = Surface::Implicit;
    // Signed distance to the tilted plane: (p - org) . up = 0.
    floor.implicitExpr = "(" + proj(up) + ")";
    // The plane's |F| IS its exact distance field, so DE-aware sphere
    // tracing converges to it in a handful of steps — the fixed-step scan
    // (680 steps over the huge 8.5*E bounding sphere) re-marched the floor
    // on every primary/secondary ray and dominated render time.
    floor.sphereTrace = true;
    floor.hasBound = true;
    floor.boundCenter = org;
    floor.boundRadius = float(8.5 * E);
    // No hasBox: the plane is tilted, a thin axis-aligned slab does not
    // contain it — the bounding sphere clips the scan instead.

    std::string chan;
    if (fo.pattern == "hex")
    {
        // POV-style 3-tone hexagon tiling via the hexId() builtin: the cell
        // colour id 0..2 of the nearest unit hex cell (neighbours always
        // differ), scaled by the cell size. Tone selector kept in
        // step-function form so hexId() is evaluated only TWICE per channel.
        const std::string cexp =
            "(hexId((" + proj(axT) + ")/(" + cellS + "),"
          +        "(" + proj(axB) + ")/(" + cellS + ")))";
        const double mid = 0.5 * (fo.low + fo.high);
        const std::string t0 = fmt6(fo.low);
        const std::string dt1 = fmt6(mid - fo.low);
        const std::string dt2 = fmt6(fo.high - mid);
        chan = "(" + t0 + "+((" + dt1 + ")*(" + cexp + ">0.5))"
             + "+((" + dt2 + ")*(" + cexp + ">1.5)))";
    }
    else
    {
        const std::string chk =
            "(int(abs(" + proj(axT) + ")/(" + cellS + "))"
          + "+int(abs(" + proj(axB) + ")/(" + cellS + ")))" + "%2";
        // Matte checker: the parity expression returns 0/1, mapped
        // linearly per channel — 0 -> gray square, 1 -> matte white.
        chan = "(" + fmt6(fo.low) + "+(("
             + fmt6(fo.high - fo.low) + ")*(" + chk + ")))";
    }
    // Radial distance fade (optional): darken the far floor.
    if (fo.fade > 0.0)
    {
        const std::string pu = proj(axT);
        const std::string pv = proj(axB);
        chan = "((" + chan + ")/(1+" + fmt6(fo.fade) + "*((" + pu + ")*(" + pu
             + ")+(" + pv + ")*(" + pv + "))))";
    }
    // NOT emissive: the floor receives the lights so shadows — including
    // the glass-tinted coloured shadows — land on it. noReflection still
    // keeps it out of the reflection passes; ignoreColorOverride keeps the
    // checker visible under dark material presets.
    floor.shading.mode = Shading::Texture;
    floor.shading.texture = { chan, chan, chan };
    floor.emissive = false;
    floor.noReflection = true;
    floor.ignoreColorOverride = true;
    return floor;
}

//============================================================================
// ScriptOptions parsing
//============================================================================

bool ScriptOptions::sphereTraceFor(int component) const
{
    if (sphereAll)
        return true;
    bool perComp = false;
    if (component >= 0 && component < int(sphereArr.size()))
        mv_bool(sphereArr[size_t(component)], perComp);
    return perComp;
}

void parseScriptOptions(const nlohmann::json& J, ScriptOptions& out)
{
    const nlohmann::json& rtObj      = jobj(J, "RayTrace");
    const nlohmann::json& rtGlobal   = jobj(rtObj, "Global");
    const nlohmann::json& rtLighting = jobj(rtObj, "Lighting");
    const nlohmann::json& rtCamera   = jobj(rtObj, "Camera");
    const nlohmann::json& rtFog      = jobj(jobj(rtObj, "Atmosphere"), "Fog");

    // Batch mode (Eval2 vs Eval4) — shared with the viewer path.
    {
        bool ev2 = false;
        jbool(rtGlobal, "Eval2", ev2);
        if (!ev2) jbool(jobj(J, "Iso3D"), "Eval2", ev2);
        if (!ev2) jbool(jobj(J, "Param3D"), "Eval2", ev2);
        if (!ev2) jbool(jobj(J, "Param3D_C"), "Eval2", ev2);
        if (!ev2) jbool(jobj(J, "Param4D"), "Eval2", ev2);
        if (!ev2) jbool(jobj(J, "Param4D_C"), "Eval2", ev2);
        out.eval2 = ev2;
    }
    // Batch size (rays per batched evaluation; clamped to [1, 1024] at
    // application time).
    {
        double v;
        bool haveB = jnum(rtGlobal, "Batch", v);
        if (!haveB) haveB = jnum(jobj(J, "Iso3D"), "RTBatch", v);
        if (!haveB) haveB = jnum(jobj(J, "Param3D"), "RTBatch", v);
        if (!haveB) haveB = jnum(jobj(J, "Param3D_C"), "RTBatch", v);
        if (!haveB) haveB = jnum(jobj(J, "Param4D"), "RTBatch", v);
        if (!haveB) haveB = jnum(jobj(J, "Param4D_C"), "RTBatch", v);
        if (haveB)
            out.batch = v;
    }
    // Glass/transmission: true, or an object with the optional keys Ior,
    // FadeDistance, FadePower (POV interior fade), Glow and Spec.
    // NOTE: the absent-key case must yield a NULL json, not an empty object
    // — the object-form truthiness check (gjv.is_object()) would otherwise
    // turn glass ON for every script without a "RayTrace" object (the
    // "default material" regression: all surfaces rendered as clear glass).
    {
        const bool hasGlass = rtObj.is_object() && rtObj.contains("Glass");
        const nlohmann::json gjv = hasGlass ? rtObj["Glass"] : nlohmann::json();
        out.glass.present = hasGlass;
        bool gb = false;
        out.glass.on = mv_bool(gjv, gb) ? gb : gjv.is_object();
        if (gjv.is_object())
        {
            double v;
            if (jnum(gjv, "Ior", v) && v > 1.0)
                out.glass.ior = v;
            if (jnum(gjv, "FadeDistance", v) && v > 0.0)
                out.glass.fadeDist = v;
            if (jnum(gjv, "FadePower", v) && v > 0.1)
                out.glass.fadePower = v;
            if (jnum(gjv, "Glow", v))
                out.glass.glow = v;
            // Direct dielectric specular weight (POV phong).
            if (jnum(gjv, "Spec", v))
                out.glass.spec = v;
        }
    }
    // Anti-aliasing samples per side (1..8 -> side^2 rays per pixel).
    {
        double smp;
        if (jnum(rtGlobal, "Samples", smp))
        {
            int side = int(std::llround(smp));
            side = side < 1 ? 1 : (side > 8 ? 8 : side);
            out.aaSide = side;
        }
    }
    // Shadow rays + soft-shadow radius. An explicit "Shadows" value wins
    // over the app toggle in both directions; the legacy RTShadows keys
    // keep their enable-only behaviour (the FIRST present value wins, even
    // when false). A positive SoftRadius implies shadows unless Shadows
    // says otherwise.
    {
        out.shadowsExplicit = jbool(rtLighting, "Shadows", out.shadows);
        if (!out.shadowsExplicit)
        {
            bool svb = false;
            if      (jbool(jobj(J, "Iso3D"), "RTShadows", svb))     out.legacyShadows = svb;
            else if (jbool(jobj(J, "Param3D"), "RTShadows", svb))   out.legacyShadows = svb;
            else if (jbool(jobj(J, "Param3D_C"), "RTShadows", svb)) out.legacyShadows = svb;
            else if (jbool(jobj(J, "Param4D"), "RTShadows", svb))   out.legacyShadows = svb;
            else if (jbool(jobj(J, "Param4D_C"), "RTShadows", svb)) out.legacyShadows = svb;
        }
        double srv;
        if (jnum(rtLighting, "SoftRadius", srv) && srv > 0.0)
            out.softRadius = srv;
        // Area light: widen every light into a disk of this world-unit
        // radius (broad soft highlights). Only meaningful without a
        // multi-light rig (a rig brings its own per-light Radius).
        const bool lightsIsArray =
            rtLighting.is_object() && rtLighting.contains("Lights")
            && rtLighting["Lights"].is_array();
        double rar;
        if (jnum(rtLighting, "AreaRadius", rar) && rar > 0.0 && !lightsIsArray)
            out.areaRadius = rar;
        // Multi-light rig (POV-Ray light_source-style array).
        for (const nlohmann::json& lo : jarr(rtLighting, "Lights"))
        {
            Light L;
            L.ambient = Rgba{0.0, 0.0, 0.0, 1.0};
            L.diffuse = Rgba{0.62, 0.62, 0.62, 1.0};
            L.specular = Rgba{0.50, 0.50, 0.50, 1.0};
            L.shininess = 24.0;
            bool defPos = true;
            const std::string type = lower(jstr(lo, "Type"));
            if (type == "directional" || type == "parallel" || type == "sun")
                L.directional = true;
            const auto arr3 = [&lo](const char* key, float* outv) -> bool
            {
                double r = 0.0, g = 0.0, b = 0.0;
                if (!rgb3(jarr(lo, key), r, g, b))
                    return false;
                outv[0] = float(r); outv[1] = float(g);
                outv[2] = float(b);
                return true;
            };
            float p[3] = {0, 0, 0}, dv3[3] = {0, 0, 0};
            if (arr3("Position", p)) { L.position = Vec3(p[0], p[1], p[2]); defPos = false; }
            if (arr3("Direction", dv3))
                L.direction = Vec3(dv3[0], dv3[1], dv3[2]);
            // Camera-relative rig: the light tracks the render camera
            // (+x right, +y up, +z behind the camera); point/area lights
            // orbit the look-at point at |offset| distance.
            float co[3] = {0, 0, 0};
            if (arr3("CameraOffset", co))
            {
                L.camRelative = true;
                L.camOffset = Vec3(co[0], co[1], co[2]);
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
                    L.diffuse = Rgba{dr, dg, db, 1.0};
                double sr2, sg2, sb2;
                if (rgb3(jarr(lo, "Specular"), sr2, sg2, sb2))
                    L.specular = Rgba{sr2, sg2, sb2, 1.0};
            }
            double inten;
            if (jnum(lo, "Intensity", inten))
            {
                L.diffuse.r *= inten; L.diffuse.g *= inten;
                L.diffuse.b *= inten;
                L.specular.r *= inten; L.specular.g *= inten;
                L.specular.b *= inten;
            }
            double ar, ag, ab;
            if (rgb3(jarr(lo, "Ambient"), ar, ag, ab))
                L.ambient = Rgba{ar, ag, ab, 1.0};
            double sv2;
            if (jnum(lo, "Shininess", sv2))
                L.shininess = sv2;
            double rad2;
            if (jnum(lo, "Radius", rad2))
                L.radius = rad2 > 0.0 ? rad2 : 0.0;
            if ((type == "area" || type == "surface") && L.radius <= 0.0)
                L.radius = 0.25;
            const nlohmann::json& att = jobj(lo, "Attenuation");
            double fct, dst;
            if (jnum(att, "Factor", fct))
                L.attenFactor = fct;
            if (jnum(att, "Distance", dst) && dst > 0.0)
                L.attenDistance = dst;
            out.lights.push_back(std::make_pair(L, defPos));
        }
    }
    // POV-Ray style mirror reflection override block (only the fields
    // present override the caller's base settings; applied at
    // applyScriptOptions time, where rt.reflection() is the base).
    out.reflection = jobj(rtObj, "Reflection");
    // Pinned scene camera ("Camera": { Position, Target, Up, FOV }) — needs
    // both Position and Target.
    {
        double px, py, pz, tx, ty, tz;
        if (rgb3(jarr(rtCamera, "Position"), px, py, pz)
            && rgb3(jarr(rtCamera, "Target"), tx, ty, tz))
        {
            out.hasCamera = true;
            out.cam.position = Vec3(px, py, pz);
            out.cam.target = Vec3(tx, ty, tz);
            double ux, uy, uz;
            out.cam.up = rgb3(jarr(rtCamera, "Up"), ux, uy, uz)
                         ? Vec3(ux, uy, uz) : Vec3(0, 0, 1);
            if (out.cam.up.length() < 1e-6)
                out.cam.up = Vec3(0, 0, 1);
            double fov;
            if (jnum(rtCamera, "FOV", fov))
                out.cam.fovDegrees = fov;   // else the Camera default (60)
        }
        // Thin-lens depth of field (aperture radius; focus distance <= 0 or
        // missing -> the camera target plane). An explicit Aperture (even 0)
        // overrides the app toggle.
        double ap;
        if (jnum(rtCamera, "Aperture", ap))
        {
            out.hasAperture = true;
            out.aperture = ap;
            double fd = 0.0;
            jnum(rtCamera, "FocusDistance", fd);
            out.focusDistance = fd;
        }
    }
    // Exponential distance fog (color defaults to a neutral haze; an
    // explicit Density — including 0 — overrides the app toggle).
    {
        double dens;
        if (jnum(rtFog, "Density", dens))
        {
            out.hasFog = true;
            out.fogDensity = dens;
            double cr, cg, cb;
            if (rgb3(jarr(rtFog, "Color"), cr, cg, cb))
            {
                out.fogColor.r = cr;
                out.fogColor.g = cg;
                out.fogColor.b = cb;
            }
        }
    }
    // Ambient occlusion (an explicit Radius — even 0 — overrides the app
    // toggle; Intensity defaults to 1, Samples to 8).
    {
        const nlohmann::json& rtAO = jobj(rtObj, "AmbientOcclusion");
        double rad;
        if (jnum(rtAO, "Radius", rad))
        {
            out.hasAO = true;
            out.aoRadius = rad;
            double inten = 1.0, smp = 8.0;
            jnum(rtAO, "Intensity", inten);
            jnum(rtAO, "Samples", smp);
            out.aoIntensity = inten;
            out.aoSamples = int(smp);
        }
    }
    // Background (the colour every miss resolves to) / sky gradient / sun.
    {
        const nlohmann::json bgv = jobj(rtObj, "Background");
        {
            // Flat colour: a bare array, or { "Color": [...] }.
            const nlohmann::json bgCol = bgv.is_array() ? bgv : jarr(bgv, "Color");
            double r, g, b;
            if (rgb3(bgCol, r, g, b))
            {
                out.hasFlatBg = true;
                out.flatBg = Rgba{r, g, b, 1.0};
            }
        }
        if (bgv.is_object())
        {
            double tr, tg, tb, br2, bg2, bb;
            if (rgb3(jarr(bgv, "Top"), tr, tg, tb)
                && rgb3(jarr(bgv, "Bottom"), br2, bg2, bb))
            {
                out.hasSky = true;
                out.skyTop = Rgba{tr, tg, tb, 1.0};
                out.skyBottom = Rgba{br2, bg2, bb, 1.0};
                double ax, ay, az;
                if (rgb3(jarr(bgv, "Axis"), ax, ay, az))
                    out.skyAxis = Vec3(ax, ay, az);
                double gp;
                if (jnum(bgv, "GradientPower", gp))
                    out.skyPower = gp;
            }
            // Procedural clouds over the gradient (0..1) — parsed and
            // applied independently of the gradient keys (bridge behavior).
            double cv;
            if (jnum(bgv, "Clouds", cv))
                out.skyClouds = cv;
            // HDR sun disc.
            const nlohmann::json& so = jobj(bgv, "Sun");
            double sd0, sd1, sd2;
            if (rgb3(jarr(so, "Direction"), sd0, sd1, sd2))
            {
                out.hasSun = true;
                out.sunDir = Vec3(sd0, sd1, sd2);
                double sr3, sg3, sb3;
                if (rgb3(jarr(so, "Color"), sr3, sg3, sb3))
                    out.sunColor = Rgba{sr3, sg3, sb3, 1};
                jnum(so, "Angle", out.sunAngle);
                jnum(so, "Feather", out.sunFeather);
            }
        }
    }
    // Tone mapping: "Global"."ToneMapping": none|reinhard|filmic|aces.
    out.toneMapping = lower(jstr(rtGlobal, "ToneMapping"));
    // Thin-film iridescence (oil-slick hue sweep on the reflections).
    {
        const nlohmann::json& ir = jobj(rtObj, "Iridescence");
        double amt;
        if (jnum(ir, "Amount", amt))
        {
            out.hasIridescence = true;
            out.irAmount = amt;
            jnum(ir, "Thickness", out.irThickness);
            jnum(ir, "Ior", out.irIor);
        }
    }
    // Script "Materials" array: POV-style per-component materials, index-
    // aligned with the model components.
    out.materials = (J.is_object() && J.contains("Materials")
                     && J["Materials"].is_array())
                    ? J["Materials"] : nlohmann::json::array();
    // Per-component DE-aware sphere tracing: "RayTrace"."Tracing"."SphereTrace"
    // — true for every component, or an array indexed by component; the
    // legacy Iso3D["RTSphereTrace"] key still works.
    {
        nlohmann::json v = jobj(jobj(rtObj, "Tracing"), "SphereTrace");
        if (!v.is_boolean() && !v.is_array())
        {
            const nlohmann::json& isoJ = jobj(J, "Iso3D");
            if (isoJ.contains("RTSphereTrace"))
                v = isoJ["RTSphereTrace"];
        }
        bool b = false;
        if (mv_bool(v, b)) out.sphereAll = b;
        else if (v.is_array()) out.sphereArr = v;
    }
    // The floor (the apps consume it: they own the "up" direction).
    parseFloor(rtObj, out.floor);
}

//============================================================================
// ScriptOptions application
//============================================================================

void applyScriptOptions(raytracer::RayTracer& rt, const ScriptOptions& o)
{
    // Batch mode (Eval2 vs Eval4).
    mmpswitch::setBatchMode(o.eval2 ? mmpswitch::BATCH_EVAL2
                                    : mmpswitch::BATCH_EVAL4);
    // Batch size (clamped to [1, 1024] inside setBatchSize).
    if (o.batch)
    {
        const double bvv = *o.batch;
        rt.setBatchSize(unsigned(bvv < 1 ? 1
                                 : (bvv > 1024 ? 1024
                                    : std::llround(bvv))));
    }
    // Anti-aliasing (side^2 rays per pixel).
    if (o.aaSide)
        rt.setAntiAliasing(unsigned(*o.aaSide) * unsigned(*o.aaSide));
    // Glass glow / spec are scene-wide tracer settings.
    if (o.glass.glow)
        rt.setGlassGlow(*o.glass.glow);
    if (o.glass.spec)
        rt.setGlassSpec(*o.glass.spec);
    // Shadows: an explicit script value wins; the legacy keys enable only.
    if (o.shadowsExplicit)
        rt.setShadows(o.shadows);
    else if (o.legacyShadows)
        rt.setShadows(true);
    if (o.softRadius)
    {
        rt.setSoftShadows(*o.softRadius);
        if (!o.shadowsExplicit)
            rt.setShadows(true);
    }
    if (o.areaRadius)
        rt.setLightAreaRadius(*o.areaRadius);
    // Reflection override block: only the fields present override the
    // caller's base (the UI values in the Qt app).
    if (!o.reflection.empty())
    {
        auto c01 = [](double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); };
        Reflection refl = rt.reflection();
        double v; bool b;
        if (jnum(o.reflection, "Max", v))        refl.amountMax = c01(v);
        if (jnum(o.reflection, "Min", v))        refl.amountMin = c01(v);
        if (jbool(o.reflection, "Fresnel", b))   refl.fresnel = b;
        if (jnum(o.reflection, "Ior", v))        refl.ior = v;
        if (jnum(o.reflection, "Falloff", v))    refl.falloff = v;
        if (jbool(o.reflection, "Metallic", b))  refl.metallic = b;
        if (jnum(o.reflection, "Exponent", v))   refl.exponent = v;
        if (jnum(o.reflection, "Depth", v))
        {
            const int dp = int(std::llround(v));
            refl.maxDepth = dp < 1 ? 1 : (dp > 8 ? 8 : dp);
        }
        rt.setReflection(refl);
    }
    // Thin-lens depth of field.
    if (o.hasAperture)
        rt.setDepthOfField(o.aperture, o.focusDistance);
    // Exponential distance fog.
    if (o.hasFog)
        rt.setFog(o.fogColor, o.fogDensity);
    // Ambient occlusion.
    if (o.hasAO)
        rt.setAmbientOcclusion(o.aoRadius, o.aoIntensity, o.aoSamples);
    // Background / sky gradient / sun.
    if (o.hasFlatBg)
        rt.setBackground(o.flatBg);
    if (o.hasSky)
    {
        rt.setSkyGradient(o.skyTop, o.skyBottom, o.skyAxis);
        if (o.skyPower)
            rt.setSkyGradientPower(*o.skyPower);
    }
    if (o.skyClouds)
        rt.setSkyClouds(*o.skyClouds);
    if (o.hasSun)
        rt.setSun(o.sunDir, o.sunColor, o.sunAngle, o.sunFeather);
    // Tone mapping.
    if (o.toneMapping == "reinhard")          rt.setToneMapping(1);
    else if (o.toneMapping == "filmic"
          || o.toneMapping == "aces")         rt.setToneMapping(2);
    // Thin-film iridescence.
    if (o.hasIridescence)
        rt.setIridescence(o.irAmount, o.irThickness, o.irIor);
}

//============================================================================
// Per-surface decoration
//============================================================================

void applyGlass(Surface& s, const GlassOptions& g)
{
    if (!g.on)
        return;
    s.glass = true;
    s.glassIor = g.ior;
    s.glassFadeDist = g.fadeDist;
    s.glassFadePower = g.fadePower;
}

void decorateSurface(Surface& s, int component, const ScriptOptions& o)
{
    applyGlass(s, o.glass);
    if (component >= 0 && component < int(o.materials.size()))
        applyScriptMaterial(o.materials[size_t(component)], s);
}

//============================================================================
// Camera + light placement
//============================================================================

Camera autoCamera(const Vec3& center, double radius)
{
    Camera cam;
    cam.target = center;
    cam.up = Vec3(0, 1, 0);
    cam.fovDegrees = 45.0;
    const double dist = radius / std::sin(cam.fovDegrees * 0.5 * kPi / 180.0) * 1.15;
    const Vec3 dir = Vec3(0.9, 0.55, 1.0).normalized();
    cam.position = center + dir * dist;
    return cam;
}

void placeLights(raytracer::RayTracer& rt, const ScriptOptions& o,
                 const Vec3& center, double radius)
{
    if (!o.lights.empty())
    {
        // Script-driven multi-light rig replaces the studio default light.
        rt.clearLights();
        const Vec3 keyDir = Vec3(0.5, 1.0, 0.7).normalized();
        for (size_t si = 0; si < o.lights.size(); ++si)
        {
            Light L = o.lights[si].first;
            if (o.lights[si].second && !L.directional)
                L.position = center + keyDir * double(radius * 2.5);
            rt.addLight(L);
        }
    }
    else
    {
        Light light;
        light.position = center + Vec3(0.5, 1.0, 0.7).normalized()
                          * double(radius * 2.5);
        light.ambient = Rgba{0.16, 0.16, 0.18, 1.0};
        light.diffuse = Rgba{0.62, 0.62, 0.62, 1.0};
        light.specular = Rgba{0.50, 0.50, 0.50, 1.0};
        light.shininess = 24.0;
        rt.setLight(light);
    }
}

void applyScriptCamera(raytracer::RayTracer& rt, const ScriptOptions& o)
{
    if (o.hasCamera)
        rt.setCamera(o.cam);
}

} // namespace rtscene