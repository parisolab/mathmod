// mm_native — Phase 3: a native macOS MathMod script viewer.
//
// Loads a MathMod JSON script and renders it through the FULLY Qt-FREE engine
// stack (nlohmann parse -> raytracer), faithfully mirroring the Qt app's
// scene assembly: Iso3D implicit + Param3D parametric surfaces (incl. the
// RTSphereTrace DE-aware mode), the script's light rig, sky-with-sun, hex /
// checker floor with radial fade, ambient occlusion, glass + Spec, and the
// pinned or auto-framed camera. No Qt anywhere.
//
//   build:  clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
//             raytracer/raytracer.cpp mathmodparser/mmp_parse.cc \
//             mathmodparser/mmp_vm.cc -I. -framework AppKit \
//             -framework CoreGraphics -o mm_native/mm_native
//   run:    mm_native/mm_native --script mymodel.json      (window + orbit)
//           mm_native/mm_native --script mymodel.json --render out.png
//           mm_native/mm_native                            (built-in demo)

#import <AppKit/AppKit.h>
#include "raytracer/raytracer.h"
#include "json_parser/nlohmann/json.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace raytracer;
using nlohmann::json;

static const double kPi = 3.14159265358979323846;

//============================================================================
// Lenient JSON helpers (the script JSON is type-lenient; nlohmann's get<T>()
// throws on a mismatch — see MIGRATION.md).
//============================================================================

static const json& jobj(const json& j, const char* k)
{
    static const json kE = json::object();
    return (j.is_object() && j.contains(k) && j[k].is_object()) ? j[k] : kE;
}
static const json& jarr(const json& j, const char* k)
{
    static const json kE = json::array();
    return (j.is_object() && j.contains(k) && j[k].is_array()) ? j[k] : kE;
}
static const json& jget(const json& j, const char* k)
{
    static const json kN;
    return (j.is_object() && j.contains(k)) ? j[k] : kN;
}
static bool jnum(const json& j, const char* k, double& out)
{
    if (!j.is_object() || !j.contains(k)) return false;
    const json& v = j[k];
    if (v.is_number()) { out = v.get<double>(); return true; }
    if (v.is_string())
    {
        char* end = nullptr;
        const double d = std::strtod(v.get<std::string>().c_str(), &end);
        if (end && end != v.get<std::string>().c_str()) { out = d; return true; }
    }
    return false;
}
static bool jbool(const json& j, const char* k, bool& out)
{
    if (!j.is_object() || !j.contains(k)) return false;
    const json& v = j[k];
    if (v.is_boolean()) { out = v.get<bool>(); return true; }
    if (v.is_number())  { out = v.get<int>() != 0; return true; }
    if (v.is_string())
    {
        std::string t = v.get<std::string>();
        for (auto& c : t) c = (char)std::tolower((unsigned char)c);
        out = (t == "true" || t == "1" || t == "yes");
        return true;
    }
    return false;
}
static std::string jstr(const json& j, const char* k)
{
    return (j.is_object() && j.contains(k) && j[k].is_string())
           ? j[k].get<std::string>() : std::string();
}
// [x,y,z] triple.
static bool rgb3(const json& v, double& r, double& g, double& b)
{
    if (!v.is_array() || v.size() < 3) return false;
    if (!v[0].is_number() || !v[1].is_number() || !v[2].is_number()) return false;
    r = v[0].get<double>(); g = v[1].get<double>(); b = v[2].get<double>();
    return true;
}
static std::string fmt6(double v)
{
    char b[64]; std::snprintf(b, sizeof b, "%.6f", v); return b;
}
static std::string toLower(std::string s)
{
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

//============================================================================
// Script scene
//============================================================================

struct ScriptScene
{
    std::vector<Surface> surfaces;
    // bounding box (model space) + derived sphere
    bool haveBox = false;
    double minx = -1, miny = -1, minz = -1, maxx = 1, maxy = 1, maxz = 1;
    Vec3 center{0, 0, 0};
    float radius = 1.0f;
    // camera
    bool hasCamera = false;
    Camera cam;
    // texture / glass
    std::vector<std::string> texChannels;
    bool texHsv = false;
    bool glass = false;
    double glassIor = 1.5, glassFadeD = 0, glassFadeP = 0, glassGlow = 0, glassSpec = 0;
    // lights
    std::vector<std::pair<Light, bool> > lights;   // bool = position defaulted
    bool hasShadows = false; bool shadows = true;
    double softRadius = 0;
    // sky
    bool hasSky = false;
    Rgba skyTop{0.28, 0.32, 0.85, 1}, skyBottom{0.72, 0.74, 0.9, 1};
    Vec3 skyAxis{0, 0, 1};
    double skyPower = 5, skyClouds = 0;
    bool hasFlatBg = false; Rgba flatBg{1, 1, 1, 1};
    bool hasSun = false;
    Vec3 sunDir{0.3, 0.8, 0.55}; Rgba sunColor{1, 1, 1, 1};
    double sunAngle = 1.5, sunFeather = 0.9;
    // floor
    bool floorOn = false;
    double floorLow = 0.35, floorHigh = 0.90;
    int floorCells = 8;
    std::string floorPattern;
    double floorFade = 0;
    // ambient occlusion
    bool hasAO = false;
    double aoRadius = 0.1, aoIntensity = 1.0;
    // global
    int samples = 4;
    std::string toneMapping = "filmic";
};

static std::string readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::string();
    return std::string((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
}

static std::vector<double> numArr(const json& j, const char* k)
{
    std::vector<double> out;
    for (const auto& v : jarr(j, k))
    {
        if (v.is_number()) { out.push_back(v.get<double>()); continue; }
        // Scripts store domain bounds as STRINGS (e.g. "Xmin": ["-1.5"]); the
        // Qt bridge evaluates them through the parser. Parse numeric strings
        // here too — without parsed bounds the surface gets no bounding
        // sphere/box, the tracer falls back to the Newton marcher (which
        // tunnels through thin sheets -> black notches, and is slow) instead
        // of the bounded sphere-trace scan.
        if (v.is_string())
        {
            const std::string s = v.get<std::string>();
            char* end = nullptr;
            const double d = std::strtod(s.c_str(), &end);
            if (end && end != s.c_str()) out.push_back(d);
        }
    }
    return out;
}

// Strip the "R=" / "G=" style prefix from a texture channel string.
static std::string stripPrefix(const std::string& s)
{
    size_t eq = s.find('=');
    if (eq == std::string::npos) return s;
    std::string pre = toLower(s.substr(0, eq));
    if (pre == "r" || pre == "g" || pre == "b" || pre == "a" || pre == "t"
        || pre == "h" || pre == "s" || pre == "v")
        return s.substr(eq + 1);
    return s;
}

//============================================================================
// Floor builder (ported from the Qt app's mathmod.cpp — same hex/checker
// expressions + radial fade; the viewer-rotation term is replaced by the
// pinned camera's Up, which is what the Qt path uses when a camera is set).
//============================================================================

static Surface buildFloor(const ScriptScene& sc)
{
    const double ex = sc.maxx - sc.minx, ey = sc.maxy - sc.miny, ez = sc.maxz - sc.minz;
    const double E = std::max(ex, std::max(ey, ez));
    Surface floor;
    if (E <= 1e-9) return floor;   // .implicitExpr stays empty -> caller skips

    Vec3 up = sc.hasCamera ? sc.cam.up : Vec3(0, 0, 1);
    if (up.length() < 1e-6) up = Vec3(0, 0, 1);
    up = up.normalized();

    const Vec3 cen((sc.minx + sc.maxx) * 0.5, (sc.miny + sc.maxy) * 0.5,
                   (sc.minz + sc.maxz) * 0.5);
    const double halfUp = 0.5 * (std::fabs(ex * up.x) + std::fabs(ey * up.y)
                                 + std::fabs(ez * up.z));
    const double margin = std::max(0.02 * halfUp, 0.005 * E);
    const Vec3 org = cen - up * (halfUp + margin);

    const Vec3 ref = std::fabs(up.z) < 0.9 ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
    const Vec3 axT = up.cross(ref).normalized();
    const Vec3 axB = up.cross(axT).normalized();
    const double cell = E / std::max(2, sc.floorCells);
    const std::string cellS = fmt6(cell);

    // (p - org) . axis, fully parenthesized (balanced — a malformed floor
    // expression makes the tracer spin on every ray, costing minutes).
    // Flat sum (p-org).axis. NOTE: the expression parser rejects the
    // per-term-parenthesised form "((x-A)*(B))+((y-C)*(D))..." with decimal
    // operands ("Operator expected"); the flat sum parses everywhere and the
    // call sites below add the parentheses division / squaring need.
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

    std::string chan;
    if (sc.floorPattern == "hex")
    {
        const std::string cexp =
            "(hexId((" + proj(axT) + ")/(" + cellS + "),"
          +        "(" + proj(axB) + ")/(" + cellS + ")))";
        const double mid = 0.5 * (sc.floorLow + sc.floorHigh);
        const std::string t0 = fmt6(sc.floorLow);
        const std::string dt1 = fmt6(mid - sc.floorLow);
        const std::string dt2 = fmt6(sc.floorHigh - mid);
        chan = "(" + t0 + "+((" + dt1 + ")*(" + cexp + ">0.5))"
             + "+((" + dt2 + ")*(" + cexp + ">1.5)))";
    }
    else
    {
        const std::string chk =
            "(int(abs(" + proj(axT) + ")/(" + cellS + "))"
          + "+int(abs(" + proj(axB) + ")/(" + cellS + ")))" + "%2";
        chan = "(" + fmt6(sc.floorLow) + "+(("
             + fmt6(sc.floorHigh - sc.floorLow) + ")*(" + chk + ")))";
    }
    if (sc.floorFade > 0.0)
    {
        const std::string pu = proj(axT);
        const std::string pv = proj(axB);
        chan = "((" + chan + ")/(1+" + fmt6(sc.floorFade) + "*((" + pu + ")*(" + pu
             + ")+(" + pv + ")*(" + pv + "))))";
    }
    floor.shading.mode = Shading::Texture;
    floor.shading.texture = {chan, chan, chan};
    floor.emissive = false;
    floor.noReflection = true;
    floor.ignoreColorOverride = true;
    return floor;
}

//============================================================================
// Script loading
//============================================================================

static void applySurfaceMaterial(Surface& s, const ScriptScene& sc)
{
    if (!sc.texChannels.empty())
    {
        s.shading.mode = Shading::Texture;
        s.shading.texture = sc.texChannels;
        s.shading.hsv = sc.texHsv;
    }
    if (sc.glass)
    {
        s.glass = true;
        s.glassIor = sc.glassIor;
        s.glassFadeDist = sc.glassFadeD;
        s.glassFadePower = sc.glassFadeP;
        s.glassGlow = sc.glassGlow;
    }
}

static bool loadScript(const std::string& path, ScriptScene& out, std::string& err)
{
    const std::string txt = readFile(path);
    if (txt.empty()) { err = "cannot read " + path; return false; }
    json J;
    try { J = json::parse(txt); }
    catch (const std::exception& e) { err = std::string("JSON error: ") + e.what(); return false; }

    // ---- sphereTrace resolution (RayTrace.Tracing.SphereTrace | legacy) ----
    bool rtSphereAll = false;
    json rtSphereArr = json::array();
    {
        const json rtJ = jobj(J, "RayTrace");
        json v = jobj(jobj(rtJ, "Tracing"), "SphereTrace");
        if (!v.is_boolean() && !v.is_array())
        {
            const json& isoJ = jobj(J, "Iso3D");
            if (isoJ.contains("RTSphereTrace")) v = isoJ["RTSphereTrace"];
        }
        if (v.is_boolean()) rtSphereAll = v.get<bool>();
        else if (v.is_array()) rtSphereArr = v;
    }

    auto absorbBox = [&](double lo, double hi) {
        out.minx = std::min(out.minx, lo); out.maxx = std::max(out.maxx, hi);
        out.haveBox = true;
    };

    // ---- Iso3D ----
    if (J.contains("Iso3D") && J["Iso3D"].is_object())
    {
        const json& iso = J["Iso3D"];
        const json fx = jarr(iso, "Fxyz");
        std::vector<double> xmin = numArr(iso, "Xmin"), xmax = numArr(iso, "Xmax");
        std::vector<double> ymin = numArr(iso, "Ymin"), ymax = numArr(iso, "Ymax");
        std::vector<double> zmin = numArr(iso, "Zmin"), zmax = numArr(iso, "Zmax");
        for (size_t i = 0; i < fx.size(); ++i)
        {
            if (!fx[i].is_string()) continue;
            Surface s;
            s.kind = Surface::Implicit;
            s.implicitExpr = fx[i].get<std::string>();
            bool perComp = false;
            if (int(i) < int(rtSphereArr.size()))
                perComp = rtSphereArr[i].is_boolean() && rtSphereArr[i].get<bool>();
            s.sphereTrace = rtSphereAll || perComp;
            if (i < xmin.size() && i < xmax.size() && i < ymin.size() &&
                i < ymax.size() && i < zmin.size() && i < zmax.size())
            {
                out.minx = std::min(out.minx, xmin[i]); out.maxx = std::max(out.maxx, xmax[i]);
                out.miny = std::min(out.miny, ymin[i]); out.maxy = std::max(out.maxy, ymax[i]);
                out.minz = std::min(out.minz, zmin[i]); out.maxz = std::max(out.maxz, zmax[i]);
                out.haveBox = true;
                // Mirror the Qt bridge's no-mesh-bounds path EXACTLY:
                // bounding sphere = half the domain diagonal, PLUS a domain
                // box (hasBox) that clips implicit tracing to the component's
                // sampling domain (inflated 3%/axis + 1e-3). Without the box
                // the tracer sphere-traces the min() expression far outside
                // the domain — seam artifacts (black notches) and many extra
                // steps per ray (the slowness).
                const double x0 = xmin[i], x1 = xmax[i];
                const double y0 = ymin[i], y1 = ymax[i];
                const double z0 = zmin[i], z1 = zmax[i];
                if (x0 <= x1 && y0 <= y1 && z0 <= z1)
                {
                    s.hasBound = true;
                    s.boundCenter = Vec3((x0 + x1) * 0.5, (y0 + y1) * 0.5,
                                         (z0 + z1) * 0.5);
                    s.boundRadius = float(0.5 * std::sqrt((x1 - x0) * (x1 - x0)
                                        + (y1 - y0) * (y1 - y0)
                                        + (z1 - z0) * (z1 - z0)));
                    s.hasBox = true;
                    const float ex = float(x1 - x0) * 0.03f + 1e-3f;
                    const float ey = float(y1 - y0) * 0.03f + 1e-3f;
                    const float ez = float(z1 - z0) * 0.03f + 1e-3f;
                    s.boxMin = Vec3(x0 - ex, y0 - ey, z0 - ez);
                    s.boxMax = Vec3(x1 + ex, y1 + ey, z1 + ez);
                }
            }
            out.surfaces.push_back(s);
        }
    }

    // ---- Param3D / Param3D_C / Param4D / Param4D_C ----
    for (const char* key : {"Param3D", "Param3D_C", "Param4D", "Param4D_C"})
    {
        if (!(J.contains(key) && J[key].is_object())) continue;
        const bool isComplex = (std::string(key) == "Param3D_C" ||
                                std::string(key) == "Param4D_C");
        const json& pm = J[key];
        const json fxs = jarr(pm, "Fx"), fys = jarr(pm, "Fy"), fzs = jarr(pm, "Fz");
        std::vector<double> umin = numArr(pm, "Umin"), umax = numArr(pm, "Umax");
        std::vector<double> vmin = numArr(pm, "Vmin"), vmax = numArr(pm, "Vmax");
        size_t n = std::max(fxs.size(), std::max(fys.size(), fzs.size()));
        for (size_t i = 0; i < n; ++i)
        {
            if (i >= fxs.size() || i >= fys.size() || i >= fzs.size()) continue;
            if (!fxs[i].is_string() || !fys[i].is_string() || !fzs[i].is_string())
                continue;
            Surface s;
            s.kind = Surface::Parametric;
            s.fx = fxs[i].get<std::string>();
            s.fy = fys[i].get<std::string>();
            s.fz = fzs[i].get<std::string>();
            s.complexSurface = isComplex;
            char ub[64], vb[64];
            if (i < umin.size() && i < umax.size())
            { std::snprintf(ub, sizeof ub, "%g", umin[i]);
              std::snprintf(vb, sizeof vb, "%g", umax[i]);
              s.uMin = ub; s.uMax = vb; }
            if (i < vmin.size() && i < vmax.size())
            { std::snprintf(ub, sizeof ub, "%g", vmin[i]);
              std::snprintf(vb, sizeof vb, "%g", vmax[i]);
              s.vMin = ub; s.vMax = vb; }
            out.surfaces.push_back(s);
        }
        // Parametric domain -> a generous box around the origin.
        out.haveBox = true;
        out.minx = std::min(out.minx, -2.0); out.maxx = std::max(out.maxx, 2.0);
        out.miny = std::min(out.miny, -2.0); out.maxy = std::max(out.maxy, 2.0);
        out.minz = std::min(out.minz, -2.0); out.maxz = std::max(out.maxz, 2.0);
    }

    if (out.surfaces.empty()) { err = "script has no Iso3D/Param3D surfaces"; return false; }

    // ---- Texture.Colors (top level or RayTrace.Texture) ----
    for (const json* tnode : {&jget(J, "Texture"), &jobj(jobj(J, "RayTrace"), "Texture")})
    {
        if (!out.texChannels.empty()) break;
        const json cols = jarr(*tnode, "Colors");
        if (cols.empty()) continue;
        std::string ch[4] = {"", "", "", ""};
        bool have[4] = {false, false, false, false};
        for (const auto& v : cols)
        {
            if (!v.is_string()) continue;
            std::string full = v.get<std::string>();
            size_t eq = full.find('=');
            if (eq == std::string::npos) continue;
            std::string p = toLower(full.substr(0, eq));
            std::string body = stripPrefix(full);
            int idx = -1;
            if (p == "r") idx = 0; else if (p == "g") idx = 1;
            else if (p == "b") idx = 2; else if (p == "a" || p == "t") idx = 3;
            else if (p == "h") { out.texHsv = true; idx = 0; }
            else if (p == "s") { out.texHsv = true; idx = 1; }
            else if (p == "v") { out.texHsv = true; idx = 2; }
            if (idx >= 0) { ch[idx] = body; have[idx] = true; }
        }
        if (have[0] && have[1] && have[2])
            out.texChannels = {ch[0], ch[1], ch[2], have[3] ? ch[3] : std::string("1")};
    }

    // ---- RayTrace ----
    const json& rt = jobj(J, "RayTrace");

    // Glass (+ Spec)
    if (rt.contains("Glass"))
    {
        const json& g = rt["Glass"];
        out.glass = g.is_object() || (g.is_boolean() && g.get<bool>());
        if (g.is_object())
        {
            jnum(g, "Ior", out.glassIor);
            jnum(g, "FadeDistance", out.glassFadeD);
            jnum(g, "FadePower", out.glassFadeP);
            jnum(g, "Glow", out.glassGlow);
            jnum(g, "Spec", out.glassSpec);
        }
    }

    // Lighting: Shadows / SoftRadius / Lights
    const json& lighting = jobj(rt, "Lighting");
    jbool(lighting, "Shadows", out.shadows);
    out.hasShadows = lighting.contains("Shadows");
    jnum(lighting, "SoftRadius", out.softRadius);
    for (const json& lo : jarr(lighting, "Lights"))
    {
        // Use the Light struct's compiled defaults EXACTLY as the Qt
        // bridge does (`Light L;` + script overrides). The struct carries
        // ambient {0.18,0.18,0.20} / diffuse 0.65 / shininess 20 — the
        // ambient term lifts unlit regions; zeroing it (as this viewer
        // used to) leaves dark glass/shadow zones as hard black notches.
        Light L;
        bool defPos = true;
        const std::string type = toLower(jstr(lo, "Type"));
        if (type == "directional" || type == "parallel" || type == "sun")
            L.directional = true;
        double p0, p1, p2;
        if (rgb3(jarr(lo, "Position"), p0, p1, p2))
        { L.position = Vec3(p0, p1, p2); defPos = false; }
        double d0, d1, d2;
        if (rgb3(jarr(lo, "Direction"), d0, d1, d2))
            L.direction = Vec3(d0, d1, d2);
        double c0, c1, c2;
        bool hasColor = rgb3(jarr(lo, "Color"), c0, c1, c2);
        if (hasColor)
        {
            L.diffuse.r *= c0; L.diffuse.g *= c1; L.diffuse.b *= c2;
            L.specular.r *= c0; L.specular.g *= c1; L.specular.b *= c2;
        }
        else
        {
            if (rgb3(jarr(lo, "Diffuse"), c0, c1, c2))
                L.diffuse = Rgba{c0, c1, c2, 1};
            if (rgb3(jarr(lo, "Specular"), c0, c1, c2))
                L.specular = Rgba{c0, c1, c2, 1};
        }
        double inten;
        if (jnum(lo, "Intensity", inten))
        {
            L.diffuse.r *= inten; L.diffuse.g *= inten; L.diffuse.b *= inten;
            L.specular.r *= inten; L.specular.g *= inten; L.specular.b *= inten;
        }
        if (rgb3(jarr(lo, "Ambient"), c0, c1, c2))
            L.ambient = Rgba{c0, c1, c2, 1};
        jnum(lo, "Shininess", L.shininess);
        double rad;
        if (jnum(lo, "Radius", rad)) L.radius = rad > 0 ? rad : 0;
        if ((type == "area" || type == "surface") && L.radius <= 0) L.radius = 0.25;
        const json& att = jobj(lo, "Attenuation");
        jnum(att, "Factor", L.attenFactor);
        double ad; if (jnum(att, "Distance", ad) && ad > 0) L.attenDistance = ad;
        out.lights.push_back(std::make_pair(L, defPos));
    }

    // Background / sky / sun
    if (rt.contains("Background"))
    {
        const json& bg = rt["Background"];
        double r, g, b;
        if (bg.is_array() && rgb3(bg, r, g, b))
        { out.hasFlatBg = true; out.flatBg = Rgba{r, g, b, 1}; }
        if (bg.is_object())
        {
            double tr, tg, tb, br, bg2, bb;
            if (rgb3(jarr(bg, "Top"), tr, tg, tb) && rgb3(jarr(bg, "Bottom"), br, bg2, bb))
            {
                out.hasSky = true;
                out.skyTop = Rgba{tr, tg, tb, 1};
                out.skyBottom = Rgba{br, bg2, bb, 1};
                double ax, ay, az;
                if (rgb3(jarr(bg, "Axis"), ax, ay, az)) out.skyAxis = Vec3(ax, ay, az);
                jnum(bg, "GradientPower", out.skyPower);
                jnum(bg, "Clouds", out.skyClouds);
            }
            const json& sun = jobj(bg, "Sun");
            double sd0, sd1, sd2;
            if (rgb3(jarr(sun, "Direction"), sd0, sd1, sd2))
            {
                out.hasSun = true;
                out.sunDir = Vec3(sd0, sd1, sd2);
                double sr, sg, sb;
                if (rgb3(jarr(sun, "Color"), sr, sg, sb))
                    out.sunColor = Rgba{sr, sg, sb, 1};
                jnum(sun, "Angle", out.sunAngle);
                jnum(sun, "Feather", out.sunFeather);
            }
        }
    }

    // Floor
    if (rt.contains("Floor"))
    {
        const json& fo = rt["Floor"];
        if (fo.is_boolean()) out.floorOn = fo.get<bool>();
        else if (fo.is_object())
        {
            out.floorOn = true;
            bool chk = true; jbool(fo, "Checker", chk); out.floorOn = chk;
            jnum(fo, "Low", out.floorLow);
            jnum(fo, "High", out.floorHigh);
            double cells; if (jnum(fo, "Cells", cells)) out.floorCells = std::max(2, std::min(512, int(cells)));
            out.floorPattern = toLower(jstr(fo, "Pattern"));
            jnum(fo, "DistanceFade", out.floorFade);
        }
    }

    // Ambient occlusion
    const json& ao = jobj(rt, "AmbientOcclusion");
    if (ao.contains("Radius"))
    {
        out.hasAO = true;
        jnum(ao, "Radius", out.aoRadius);
        jnum(ao, "Intensity", out.aoIntensity);
    }

    // Global: samples + tone mapping
    const json& glob = jobj(rt, "Global");
    double smp; if (jnum(glob, "Samples", smp)) out.samples = std::max(1, std::min(8, int(std::round(smp))));
    out.toneMapping = toLower(jstr(glob, "ToneMapping"));

    // Camera
    if (jobj(rt, "Camera").contains("Position"))
    {
        const json& c = jobj(rt, "Camera");
        auto vec = [&](const char* k, Vec3 dflt) -> Vec3 {
            double x, y, z;
            if (rgb3(jarr(c, k), x, y, z)) return Vec3(x, y, z);
            return dflt;
        };
        out.hasCamera = true;
        out.cam.position = vec("Position", Vec3(0, -5, 2));
        out.cam.target   = vec("Target", Vec3(0, 0, 0));
        out.cam.up       = vec("Up", Vec3(0, 0, 1));
        jnum(c, "FOV", out.cam.fovDegrees);
    }

    for (auto& s : out.surfaces) applySurfaceMaterial(s, out);

    // ---- bounding sphere ----
    if (out.haveBox && out.maxx >= out.minx)
    {
        out.center = Vec3((out.minx + out.maxx) * 0.5, (out.miny + out.maxy) * 0.5,
                          (out.minz + out.maxz) * 0.5);
        double dx = out.maxx - out.center.x, dy = out.maxy - out.center.y,
               dz = out.maxz - out.center.z;
        out.radius = (float)(std::sqrt(dx*dx + dy*dy + dz*dz) * 1.05 + 1e-6);
    }
    else { out.center = Vec3(0, 0, 0); out.radius = 1.5f; }
    return true;
}

//============================================================================
// Scene assembly + rendering
//============================================================================

static void setupScene(RayTracer& rt, const ScriptScene& sc)
{
    for (const auto& s : sc.surfaces) rt.addSurface(s);

    // Floor (decorates the scene; added after the model surfaces).
    if (sc.floorOn)
    {
        Surface fl = buildFloor(sc);
        if (!fl.implicitExpr.empty()) rt.addSurface(fl);
    }

    // Camera.
    if (!sc.hasCamera)
    {
        Camera cam;
        const double fov = 45.0;
        const double dist = sc.radius / std::sin((fov * 0.5) * kPi / 180.0) * 1.05;
        const double yaw = -1.05, pitch = 0.42;
        cam.position = sc.center + Vec3(std::cos(pitch) * std::cos(yaw),
                                        std::cos(pitch) * std::sin(yaw),
                                        std::sin(pitch)) * dist;
        cam.target = sc.center;
        cam.up = Vec3(0, 0, 1);
        cam.fovDegrees = fov;
        rt.setCamera(cam);
    }
    else rt.setCamera(sc.cam);

    // Lights: the script's rig when present, else a default studio pair.
    rt.clearLights();
    if (!sc.lights.empty())
    {
        for (auto& lp : sc.lights)
        {
            Light L = lp.first;
            if (lp.second)   // position defaulted -> studio key offset
                L.position = sc.center + Vec3(-2.5, 4.5, 5.5);
            rt.addLight(L);
        }
    }
    else
    {
        Light key;
        key.position = sc.center + Vec3(-2.5, 4.5, 5.5);
        key.ambient = Rgba{0, 0, 0, 1};
        key.diffuse = Rgba{1.25, 1.22, 1.15, 1};
        key.specular = Rgba{0.9, 0.9, 0.9, 1};
        key.shininess = 70; key.radius = 0.12;
        rt.addLight(key);
        Light fill;
        fill.position = sc.center + Vec3(4.0, -3.0, 3.0);
        fill.ambient = Rgba{0.07, 0.07, 0.09, 1};
        fill.diffuse = Rgba{0.5, 0.53, 0.62, 1};
        fill.specular = Rgba{0.4, 0.4, 0.4, 1};
        fill.shininess = 30;
        rt.addLight(fill);
    }

    // Shadows.
    if (sc.hasShadows) rt.setShadows(sc.shadows);
    if (sc.softRadius > 0) { rt.setSoftShadows(sc.softRadius); }

    // Sky / background / sun.
    if (sc.hasFlatBg) rt.setBackground(sc.flatBg);
    if (sc.hasSky)
    {
        rt.setSkyGradient(sc.skyTop, sc.skyBottom, sc.skyAxis);
        rt.setSkyGradientPower(sc.skyPower);
        rt.setSkyClouds(sc.skyClouds);
        if (sc.hasSun) rt.setSun(sc.sunDir, sc.sunColor, sc.sunAngle, sc.sunFeather);
    }

    // Glass global spec.
    if (sc.glassSpec > 0) rt.setGlassSpec(sc.glassSpec);

    // Ambient occlusion.
    // Match the Qt app exactly (mathmod.cpp rayTraceCurrentModel): the
    // tracer's compiled default gamma is 2.2, but the app renders with
    // gamma 1.0 so script shading responds linearly. Without this, dark
    // glass regions are crushed to black (the "wedge" artifact).
    rt.setGamma(1.0);
    if (sc.hasAO) rt.setAmbientOcclusion(sc.aoRadius, sc.aoIntensity, 8);

    // Tone mapping + anti-aliasing.
    if (sc.toneMapping == "reinhard") rt.setToneMapping(1);
    else if (sc.toneMapping == "filmic" || sc.toneMapping == "aces") rt.setToneMapping(2);
    else rt.setToneMapping(0);
    rt.setAntiAliasing(unsigned(sc.samples) * unsigned(sc.samples));
}

static MmImage renderScript(const ScriptScene& sc, int W, int H)
{
    RayTracer rt;
    setupScene(rt, sc);
    return rt.render(W, H);
}

//============================================================================
// MmImage -> NSImage (R/B channel swap: MmImage words are 0xAARRGGBB,
// NSBitmapImageRep expects memory R,G,B,A — verified empirically).
//============================================================================

static void copySwapped(NSBitmapImageRep* rep, const MmImage& mm)
{
    unsigned char* dst = (unsigned char*)[rep bitmapData];
    const unsigned* src = mm.pixels.data();
    for (size_t i = 0; i < mm.pixels.size(); ++i)
    {
        const unsigned p = src[i];
        dst[4*i + 0] = (unsigned char)((p >> 16) & 0xFF);   // R
        dst[4*i + 1] = (unsigned char)((p >> 8) & 0xFF);    // G
        dst[4*i + 2] = (unsigned char)(p & 0xFF);           // B
        dst[4*i + 3] = (unsigned char)((p >> 24) & 0xFF);   // A
    }
}

static NSBitmapImageRep* makeRep(const MmImage& mm)
{
    if (mm.isNull()) return nil;
    return [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:nullptr
                      pixelsWide:(int)mm.width pixelsHigh:(int)mm.height
                   bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                 colorSpaceName:NSDeviceRGBColorSpace
                    bytesPerRow:(int)mm.width * 4 bitsPerPixel:32];
}

static NSImage* imageFromMm(const MmImage& mm)
{
    NSBitmapImageRep* rep = makeRep(mm);
    if (!rep || ![rep bitmapData]) return nil;
    copySwapped(rep, mm);
    return [[NSImage alloc] initWithData:[rep TIFFRepresentation]];
}

static bool renderToFile(const MmImage& mm, const std::string& path)
{
    NSBitmapImageRep* rep = makeRep(mm);
    if (!rep || ![rep bitmapData]) return false;
    copySwapped(rep, mm);
    NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return [png writeToFile:[NSString stringWithUTF8String:path.c_str()] atomically:YES];
}

//============================================================================
// Interactive window (orbit + background re-render)
//============================================================================

struct RenderJob
{
    std::mutex mtx;
    MmImage image;
    std::atomic<long> done{0};
    std::atomic<long> pending{0};
};
static RenderJob g_job;

@interface OrbitView : NSView
@end

@implementation OrbitView
{
    NSImage* _img;
    ScriptScene _scene;
    double _yaw, _pitch, _dist;
    Vec3 _center;
    NSPoint _last;
    bool _dragging;
    long _lastSeen;
}

- (instancetype)initWithScene:(const ScriptScene&)sc image:(NSImage*)img
                         yaw:(double)y pitch:(double)p dist:(double)d center:(const Vec3&)c
{
    self = [super initWithFrame:NSMakeRect(0, 0, img ? img.size.width : 800,
                                                  img ? img.size.height : 600)];
    if (self)
    {
        _img = img; _scene = sc;
        _yaw = y; _pitch = p; _dist = d; _center = c;
        _dragging = false; _lastSeen = 0;
    }
    return self;
}

- (void)drawRect:(NSRect)rect
{
    NSColor* bg = [NSColor colorWithSRGBRed:0.10 green:0.11 blue:0.14 alpha:1];
    [bg setFill];
    NSRectFill(rect);
    if (_img)
    {
        NSSize is = [_img size];
        NSRect r = NSMakeRect((self.bounds.size.width - is.width) * 0.5,
                              (self.bounds.size.height - is.height) * 0.5,
                              is.width, is.height);
        [_img drawInRect:r];
    }
}

- (void)requestRender
{
    Camera cam;
    const double fov = _scene.hasCamera ? _scene.cam.fovDegrees : 45.0;
    cam.position = _center + Vec3(std::cos(_pitch) * std::cos(_yaw),
                                  std::cos(_pitch) * std::sin(_yaw),
                                  std::sin(_pitch)) * _dist;
    cam.target = _center;
    cam.up = Vec3(0, 0, 1);
    cam.fovDegrees = fov;

    ScriptScene sc = _scene;
    sc.hasCamera = true;
    sc.cam = cam;

    const long req = ++g_job.pending;
    const int W = (int)self.bounds.size.width;
    const int H = (int)self.bounds.size.height;
    std::thread([sc, W, H, req]() {
        MmImage img = renderScript(sc, W, H);
        { std::lock_guard<std::mutex> lk(g_job.mtx); g_job.image = img; }
        g_job.done = req;
    }).detach();
}

- (void)mouseDown:(NSEvent*)e { _last = [e locationInWindow]; _dragging = true; }

- (void)mouseDragged:(NSEvent*)e
{
    if (!_dragging) return;
    NSPoint now = [e locationInWindow];
    _yaw   -= (now.x - _last.x) * 0.008;
    _pitch += (now.y - _last.y) * 0.008;
    if (_pitch >  1.48) _pitch =  1.48;
    if (_pitch < -1.48) _pitch = -1.48;
    _last = now;
}

- (void)mouseUp:(NSEvent*)e
{
    if (!_dragging) return;
    _dragging = false;
    [self requestRender];
}

- (void)pollRender
{
    const long d = g_job.done.load();
    if (d == 0 || d == _lastSeen) return;
    _lastSeen = d;
    MmImage img;
    { std::lock_guard<std::mutex> lk(g_job.mtx); img = g_job.image; }
    NSImage* ni = imageFromMm(img);
    if (ni) { _img = ni; [self setNeedsDisplay:YES]; }
}

@end

@interface MMDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) OrbitView* view;
@end

@implementation MMDelegate
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app
{ return YES; }
@end

//============================================================================
// Built-in demo (the honey puddle) when no script is given
//============================================================================

static ScriptScene demoScene()
{
    ScriptScene sc;
    Surface s;
    s.kind = Surface::Implicit;
    s.implicitExpr =
        "min(sqrt(x*x+y*y+((z-0.42)/0.42)*((z-0.42)/0.42))-0.95,"
        "sqrt(x*x+y*y+(z-1.05)*(z-1.05))-0.38)";
    s.hasTint = true; s.tint = Rgba{0.92, 0.55, 0.08, 1};
    s.glass = true; s.glassIor = 1.47;
    s.glassFadeDist = 0.55; s.glassFadePower = 2.0; s.glassGlow = 0.35;
    s.subsurface = 0.5;
    s.hasShininess = true; s.shininess = 90;
    s.hasBound = true; s.boundCenter = Vec3(0, 0, 0.8); s.boundRadius = 2.2;
    sc.surfaces.push_back(s);
    sc.center = Vec3(0, 0, 0.8);
    sc.radius = 2.2f;
    sc.minx = -1.3; sc.maxx = 1.3; sc.miny = -1.3; sc.maxy = 1.3;
    sc.minz = -0.05; sc.maxz = 1.7; sc.haveBox = true;
    return sc;
}

int main(int argc, char** argv)
{
    std::string scriptPath, outPath = "/tmp/mm_native.png";
    bool headless = false;
    int W = 800, H = 600;
    bool dumpScene = false;
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "--script" && i + 1 < argc) scriptPath = argv[++i];
        else if (a == "--render" && i + 1 < argc) { outPath = argv[++i]; headless = true; }
        else if (a == "--width" && i + 1 < argc) W = std::max(64, std::atoi(argv[++i]));
        else if (a == "--height" && i + 1 < argc) H = std::max(64, std::atoi(argv[++i]));
        else if (a == "--dump-scene") dumpScene = true;
    }

    ScriptScene sc;
    std::string err;
    if (!scriptPath.empty())
    {
        if (!loadScript(scriptPath, sc, err))
        { fprintf(stderr, "[mm_native] %s\n", err.c_str()); return 1; }
        fprintf(stderr, "[mm_native] loaded %zu surface(s), %zu light(s), floor=%d "
                "sphereTrace=%d from %s\n",
                sc.surfaces.size(), sc.lights.size(), int(sc.floorOn),
                int(sc.surfaces.empty() ? false : sc.surfaces[0].sphereTrace),
                scriptPath.c_str());
    }
    else
    {
        sc = demoScene();
        fprintf(stderr, "[mm_native] no script given — using built-in demo\n");
    }

    fprintf(stderr, "[mm_native] rendering %dx%d (no Qt involved)...\n", W, H);
    if (dumpScene)
    {
        printf("[dump] surfaces=%zu lights=%zu floorOn=%d\n",
               sc.surfaces.size(), sc.lights.size(), (int)sc.floorOn);
        printf("[dump] camera hasCamera=%d pos=(%.4f,%.4f,%.4f) target=(%.4f,%.4f,%.4f) up=(%.4f,%.4f,%.4f) fov=%.4f\n",
               (int)sc.hasCamera, sc.cam.position.x, sc.cam.position.y, sc.cam.position.z,
               sc.cam.target.x, sc.cam.target.y, sc.cam.target.z,
               sc.cam.up.x, sc.cam.up.y, sc.cam.up.z, sc.cam.fovDegrees);
        printf("[dump] samples=%d tone=%s gamma=1.0 shadows=%d softRadius=%.4f AO=%d(r=%.4f i=%.4f)\n",
               sc.samples, sc.toneMapping.c_str(), (int)sc.shadows, sc.softRadius,
               (int)sc.hasAO, sc.aoRadius, sc.aoIntensity);
        printf("[dump] glass=%d ior=%.4f fadeD=%.4f fadeP=%.4f glow=%.4f spec=%.4f\n",
               (int)sc.glass, sc.glassIor, sc.glassFadeD, sc.glassFadeP, sc.glassGlow, sc.glassSpec);
        for (size_t i = 0; i < sc.surfaces.size(); ++i)
        {
            const Surface& sf = sc.surfaces[i];
            printf("[dump] surf[%zu] kind=%d exprLen=%zu sphereTrace=%d hasBound=%d center=(%.3f,%.3f,%.3f) radius=%.4f hasBox=%d glass=%d\n",
                   i, (int)sf.kind, sf.implicitExpr.size(), (int)sf.sphereTrace, (int)sf.hasBound,
                   sf.boundCenter.x, sf.boundCenter.y, sf.boundCenter.z, sf.boundRadius,
                   (int)sf.hasBox, (int)sf.glass);
        }
        for (size_t i = 0; i < sc.lights.size(); ++i)
        {
            const Light& L = sc.lights[i].first;
            printf("[dump] light[%zu] type=%s dir=%d pos=(%.3f,%.3f,%.3f) radius=%.4f shininess=%.1f intenDiff=(%.3f,%.3f,%.3f) amb=(%.3f,%.3f,%.3f)\n",
                   i, sc.lights[i].second ? "defpos" : "script", (int)L.directional,
                   L.position.x, L.position.y, L.position.z, L.radius, L.shininess,
                   L.diffuse.r, L.diffuse.g, L.diffuse.b, L.ambient.r, L.ambient.g, L.ambient.b);
        }
        return 0;
    }
    MmImage mm = renderScript(sc, W, H);
    if (mm.isNull()) { fprintf(stderr, "[mm_native] render failed\n"); return 1; }

    if (headless)
    {
        if (renderToFile(mm, outPath))
            fprintf(stderr, "[mm_native] saved %s\n", outPath.c_str());
        return 0;
    }

    // Orbit state for the interactive view.
    double dist, yaw = -1.05, pitch = 0.42;
    if (sc.hasCamera)
    {
        const Vec3 d = sc.cam.position - sc.cam.target;
        dist = d.length();
        pitch = std::asin(d.z / (dist > 1e-9 ? dist : 1));
        yaw = std::atan2(d.y, d.x);
    }
    else
    {
        const double fov = 45.0;
        dist = sc.radius / std::sin((fov * 0.5) * kPi / 180.0) * 1.05;
    }

    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        MMDelegate* delegate = [[MMDelegate alloc] init];
        [app setDelegate:delegate];

        NSImage* img = imageFromMm(mm);
        OrbitView* view = [[OrbitView alloc] initWithScene:sc image:img
                                                      yaw:yaw pitch:pitch
                                                     dist:dist center:sc.center];
        [view setFrame:NSMakeRect(0, 0, W, H)];
        delegate.view = view;

        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, W, H)
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                 | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered defer:NO];
        std::string title = scriptPath.empty()
            ? std::string("MathMod native viewer (demo)")
            : std::string("MathMod native viewer — ") + scriptPath;
        [win setTitle:[NSString stringWithUTF8String:title.c_str()]];
        [win setContentView:view];
        [win center];
        [win makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];

        [NSTimer scheduledTimerWithTimeInterval:0.1 target:view
                                       selector:@selector(pollRender)
                                       userInfo:nil repeats:YES];
        [app run];
    }
    return 0;
}
