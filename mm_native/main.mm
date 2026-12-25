// mm_native — Phase 3: a native macOS MathMod script viewer.
//
// Loads a MathMod JSON script and renders it through the FULLY Qt-FREE engine
// stack (nlohmann parse -> raytracer). Since migration step 2 the scene
// ASSEMBLY is the shared rtscene module (rtscene/rscene.h) — the exact code
// the Qt app's bridge runs: option parsing (glass, lights, sky, AO, fog,
// reflection, tone mapping, ...), per-component domain bounds, script
// Materials, the hex/checker floor and the light placement. This file keeps
// only the viewer's own parts: raw-JSON surface extraction, Texture.Colors
// channels, and the AppKit window / orbit interaction. No Qt anywhere.
//
//   build:  clang++ -std=c++17 -fobjc-arc -O2 mm_native/main.mm \
//             rtscene/rscene.cpp scriptmodel/scriptmodel.cpp \
//             scriptmodel/collection.cpp pariso/commun.cpp \
//             pariso/parisoobject.cpp pariso/isosurface/Iso3D.cpp \
//             pariso/parametric/Model3D.cpp pariso/parametric/ND/Matrix4D.cpp \
//             raytracer/raytracer.cpp mathmodparser/mmp_parse.cc \
//             mathmodparser/mmp_vm.cc \
//             -I. -framework AppKit -framework CoreGraphics \
//             -o mm_native/mm_native
//   run:    mm_native/mm_native --script mymodel.json      (window + orbit)
//           mm_native/mm_native --script mymodel.json --render out.png
//           mm_native/mm_native --collection mycollection.js --model Name
//           mm_native/mm_native --script m.js --mesh out.obj [--grid 150]
//           mm_native/mm_native --script m.js --view [out.png] [--grid 150]
//           mm_native/mm_native                            (built-in demo)

#import <AppKit/AppKit.h>
#include "raytracer/raytracer.h"
#include "rtscene/rscene.h"
#include "scriptmodel/scriptmodel.h"
#include "scriptmodel/collection.h"
#include "pariso/isosurface/Iso3D.h"   // implicit mesher (pariso, Qt-free)
#include "pariso/parametric/Model3D.h" // parametric mesher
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
// Script scene
//
// The scene ASSEMBLY lives in the shared rtscene module (step 2); only the
// viewer-specific extraction stays here.
//============================================================================

struct ScriptScene
{
    std::vector<Surface> surfaces;
    // The shared parsed script options ("RayTrace" + legacy RT* keys +
    // "Materials") — identical parse to the Qt app's bridge.
    rtscene::ScriptOptions opts;
    // The Qt-free model facade (step 3b, JSON mode): the script's
    // constants, internal functions and imported built-ins — registered
    // into the tracer before the surfaces, exactly like the Qt app's
    // master-thread mode does.
    scriptmodel::ScriptModel sm;
    // The raw script JSON (the mesher path re-reads its Iso3D node).
    json script;
    // Scene bounding volume (model space) + derived framing sphere.
    rtscene::Bounds bounds;
    Vec3 center{0, 0, 0};
    float radius = 1.0f;
    // Effective camera: the script-pinned one ("RayTrace"."Camera") or the
    // orbit view (set at render time).
    bool hasCamera = false;
    Camera cam;
    // Texture channels (script "Texture".Colors — the viewer-side path).
    std::vector<std::string> texChannels;
    bool texHsv = false;
};

static std::string readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::string();
    return std::string((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
}

// The script's top-level "Texture" node (object or empty).
static const json& texNode(const json& j)
{
    static const json kE = json::object();
    return (j.is_object() && j.contains("Texture") && j["Texture"].is_object())
           ? j["Texture"] : kE;
}

// Domain-bound array evaluation, via the model facade's expression
// evaluator (ScriptModel::evalScalar: constants + sliders + pi, the same
// parser flow the Qt bridge uses). Scripts store bounds as arbitrary
// expression strings — plain numbers ("−1.5"), "2*pi", or constant
// expressions ("3/10+umin/100" with umin a slider). Without evaluated
// bounds the surface gets no bounding sphere/box and the tracer falls back
// to the Newton marcher (black notches + slowness), or traces the wrong
// domain.
static std::vector<double> evalNumArr(const json& j, const char* k,
                                      const scriptmodel::ScriptModel& sm)
{
    std::vector<double> out;
    for (const auto& v : rtscene::jarr(j, k))
    {
        std::string s;
        if (v.is_string()) s = v.get<std::string>();
        else if (v.is_number()) { out.push_back(v.get<double>()); continue; }
        if (s.empty()) continue;
        bool ok = false;
        const double d = sm.evalScalar(s, ok);
        if (ok) out.push_back(d);
    }
    return out;
}

// The raw domain string of component i (for the tracer's own domain
// evaluation — Surface::uMin.. accept constant expressions). Empty when
// absent; the Surface defaults ("0"/"1") then apply.
static std::string domainStr(const json& j, const char* k, size_t i)
{
    const json& arr = rtscene::jarr(j, k);
    if (i >= arr.size()) return std::string();
    if (arr[i].is_string()) return arr[i].get<std::string>();
    if (arr[i].is_number()) return std::to_string(arr[i].get<double>());
    return std::string();
}

// True when a texture channel references the MESHER's grid-index variables
// (i_indx / j_indx / indx / max_i / max_j). Collection entries may carry a
// mesher-style top-level "Texture" whose channels are computed per MESH
// VERTEX from the grid indices — the GUI applies those to the mesh's
// vertex colors and NEVER feeds them to the ray tracer (its shading parsers
// know x,y,z,u,v,t + constants + functions only). Such channels are skipped
// here, mirroring the GUI's RT path: a model whose only texture is
// mesher-style renders with flat shading in both apps.
static bool usesMesherIndices(const std::string& s)
{
    static const char* ids[] = {"i_indx", "j_indx", "indx", "max_i", "max_j"};
    auto isIdChar = [](char c) {
        return std::isalnum((unsigned char)c) || c == '_';
    };
    size_t i = 0;
    while (i < s.size())
    {
        if (isIdChar(s[i]))
        {
            size_t j = i;
            while (j < s.size() && isIdChar(s[j])) ++j;
            const std::string word = s.substr(i, j - i);
            for (const char* id : ids)
                if (word == id)
                    return true;
            i = j;
        }
        else ++i;
    }
    return false;
}

// Strip the "R=" / "G=" style prefix from a texture channel string.
static std::string stripPrefix(const std::string& s)
{
    size_t eq = s.find('=');
    if (eq == std::string::npos) return s;
    std::string pre = rtscene::lower(s.substr(0, eq));
    if (pre == "r" || pre == "g" || pre == "b" || pre == "a" || pre == "t"
        || pre == "h" || pre == "s" || pre == "v")
        return s.substr(eq + 1);
    return s;
}

//============================================================================
// Script loading
//============================================================================

static bool loadScriptJson(const json& J, ScriptScene& out, std::string& err)
{
    out.script = J;
    // ---- shared options (step 2: the same parse as the Qt bridge) --------
    rtscene::parseScriptOptions(J, out.opts);
    // ---- model facade (step 3b): Const/Funct/Import registration --------
    out.sm = scriptmodel::ScriptModel::fromJson(J);

    // ---- Iso3D ----
    if (J.contains("Iso3D") && J["Iso3D"].is_object())
    {
        const json& iso = J["Iso3D"];
        const json fx = rtscene::jarr(iso, "Fxyz");
        std::vector<double> xmin = evalNumArr(iso, "Xmin", out.sm),
                            xmax = evalNumArr(iso, "Xmax", out.sm);
        std::vector<double> ymin = evalNumArr(iso, "Ymin", out.sm),
                            ymax = evalNumArr(iso, "Ymax", out.sm);
        std::vector<double> zmin = evalNumArr(iso, "Zmin", out.sm),
                            zmax = evalNumArr(iso, "Zmax", out.sm);
        for (size_t i = 0; i < fx.size(); ++i)
        {
            if (!fx[i].is_string()) continue;
            Surface s;
            s.kind = Surface::Implicit;
            s.implicitExpr = fx[i].get<std::string>();
            // DE-aware sphere tracing (shared resolution: RayTrace.Tracing.
            // SphereTrace true or per-component array + legacy RTSphereTrace).
            s.sphereTrace = out.opts.sphereTraceFor(int(i));
            if (i < xmin.size() && i < xmax.size() && i < ymin.size() &&
                i < ymax.size() && i < zmin.size() && i < zmax.size())
            {
                // Shared domain-bounds path (step 2): bounding sphere = half
                // the domain diagonal, PLUS the 3%-inflated domain box that
                // clips implicit tracing to the component's sampling domain
                // — the Qt bridge's no-mesh-bounds path, verbatim. Without
                // it the tracer sphere-traces min() expressions far outside
                // the domain: seam artifacts (black notches) and many extra
                // steps per ray (the slowness).
                rtscene::applyDomainBounds(s, out.bounds,
                    xmin[i], ymin[i], zmin[i], xmax[i], ymax[i], zmax[i]);
            }
            // Scene glass + the component's script material (shared).
            rtscene::decorateSurface(s, int(i), out.opts);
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
        const json fxs = rtscene::jarr(pm, "Fx"), fys = rtscene::jarr(pm, "Fy"),
                   fzs = rtscene::jarr(pm, "Fz");
        std::vector<double> umin = evalNumArr(pm, "Umin", out.sm),
                            umax = evalNumArr(pm, "Umax", out.sm);
        std::vector<double> vmin = evalNumArr(pm, "Vmin", out.sm),
                            vmax = evalNumArr(pm, "Vmax", out.sm);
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
            // Pass the RAW domain strings to the tracer (Surface::uMin..
            // evaluate constant expressions with the registered constants
            // and sliders — exactly what the Qt bridge hands it); the
            // numeric values above are only for the scene bounds.
            const std::string u0 = domainStr(pm, "Umin", i), u1 = domainStr(pm, "Umax", i);
            if (!u0.empty() && !u1.empty()) { s.uMin = u0; s.uMax = u1; }
            const std::string v0 = domainStr(pm, "Vmin", i), v1 = domainStr(pm, "Vmax", i);
            if (!v0.empty() && !v1.empty()) { s.vMin = v0; s.vMax = v1; }
            // Scene glass + the component's script material (shared).
            rtscene::decorateSurface(s, int(i), out.opts);
            out.surfaces.push_back(s);
        }
        // Scene bounds: coarse-sample the formulas over their domains
        // (the Qt app's NS=48 last-resort path) instead of the origin
        // box — camera framing then matches the actual surface.
        std::string berr;
        rtscene::Bounds sample;
        if (!out.sm.sampleParametricBounds(sample, berr))
            out.bounds.absorb(-2.0, -2.0, -2.0, 2.0, 2.0, 2.0);
        else
            out.bounds = sample;
    }

    if (out.surfaces.empty()) { err = "script has no Iso3D/Param3D surfaces"; return false; }

    // ---- Texture.Colors (top level or RayTrace.Texture) ----
    {
        const json& texTop = texNode(J);
        const json& texRT = rtscene::jobj(rtscene::jobj(J, "RayTrace"), "Texture");
        for (const json* tnode : {&texTop, &texRT})
        {
            if (!out.texChannels.empty()) break;
            if (!tnode->is_object()) continue;
            const json cols = rtscene::jarr(*tnode, "Colors");
            if (cols.empty()) continue;
            std::string ch[4] = {"", "", "", ""};
            bool have[4] = {false, false, false, false};
            for (const auto& v : cols)
            {
                if (!v.is_string()) continue;
                std::string full = v.get<std::string>();
                size_t eq = full.find('=');
                if (eq == std::string::npos) continue;
                std::string p = rtscene::lower(full.substr(0, eq));
                std::string body = stripPrefix(full);
                int idx = -1;
                if (p == "r") idx = 0; else if (p == "g") idx = 1;
                else if (p == "b") idx = 2; else if (p == "a" || p == "t") idx = 3;
                else if (p == "h") { out.texHsv = true; idx = 0; }
                else if (p == "s") { out.texHsv = true; idx = 1; }
                else if (p == "v") { out.texHsv = true; idx = 2; }
                // Mesher-style channels (grid-index variables) are not
            // tracer-eligible — skip them (see usesMesherIndices).
            if (idx >= 0 && !usesMesherIndices(body)) { ch[idx] = body; have[idx] = true; }
            }
            if (have[0] && have[1] && have[2])
                out.texChannels = {ch[0], ch[1], ch[2], have[3] ? ch[3] : std::string("1")};
        }
    }
    if (!out.texChannels.empty())
        for (auto& s : out.surfaces)
        {
            s.shading.mode = Shading::Texture;
            s.shading.texture = out.texChannels;
            s.shading.hsv = out.texHsv;
        }

    // ---- pinned script camera (shared parse) ----
    if (out.opts.hasCamera)
    {
        out.hasCamera = true;
        out.cam = out.opts.cam;
    }

    // ---- framing sphere (shared Bounds: 0.5 * the box diagonal) ----
    out.bounds.fallbackUnitBox();
    out.center = out.bounds.center();
    out.radius = float(out.bounds.radius());
    return true;
}

static bool loadScript(const std::string& path, ScriptScene& out, std::string& err)
{
    const std::string txt = readFile(path);
    if (txt.empty()) { err = "cannot read " + path; return false; }
    json J;
    try { J = json::parse(txt); }
    catch (const std::exception& e) { err = std::string("JSON error: ") + e.what(); return false; }
    return loadScriptJson(J, out, err);
}

//============================================================================
// Scene assembly + rendering
//
// Everything below is shared-module calls; the viewer adds only the
// gamma-1.0 convention (it renders like the Qt app / viewer shader) and
// the orbit default camera.
//============================================================================

static void setupScene(RayTracer& rt, const ScriptScene& sc)
{
    for (const auto& s : sc.surfaces) rt.addSurface(s);

    // Shared script options: batch/AA, glass glow/spec, shadows, soft
    // shadows, area radius, reflection, DOF, fog, AO, background/sky/sun,
    // tone mapping, iridescence — only the keys the script sets.
    rtscene::applyScriptOptions(rt, sc.opts);

    // Floor (shared builder; added after the model surfaces). The pinned
    // camera's Up defines the plane (as in the Qt app); the orbit viewer
    // keeps the default Z-up.
    if (sc.opts.floor.on)
    {
        const Vec3 up = sc.hasCamera ? sc.cam.up : Vec3(0, 0, 1);
        Surface fl = rtscene::buildFloor(sc.opts.floor,
            sc.bounds.minx, sc.bounds.miny, sc.bounds.minz,
            sc.bounds.maxx, sc.bounds.maxy, sc.bounds.maxz, up);
        if (!fl.implicitExpr.empty()) rt.addSurface(fl);
    }

    // Camera: script-pinned (shared), else the viewer's orbit default.
    if (sc.hasCamera)
        rt.setCamera(sc.cam);
    else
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

    // Lights: shared placement — the script rig (default positions filled
    // from the bounding volume) or the default studio light. The same code
    // the Qt bridge runs, so lighting can never drift.
    rtscene::placeLights(rt, sc.opts, sc.center, sc.radius);

    // Match the Qt app exactly (mathmod.cpp rayTraceCurrentModel): the
    // tracer's compiled default gamma is 2.2, but the app renders with
    // gamma 1.0 so script shading responds linearly. Without this, dark
    // glass regions are crushed to black (the "black notch" artifact).
    rt.setGamma(1.0);
}

static MmImage renderScript(const ScriptScene& sc, int W, int H)
{
    RayTracer rt;
    // Model registration FIRST (constants, internal functions, imports) —
    // the surfaces' expressions may call them.
    sc.sm.registerInto(rt);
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

//============================================================================
// Mesh viewport (--view): software rasterizer for mesher output — the
// native viewer's on-screen (or PNG) look at the tessellated surfaces.
// Flat-shaded per face (average vertex normal + vertex colour), z-buffered,
// two-sided Lambert against a fixed world key light.
//============================================================================

struct MeshData
{
    std::vector<Vec3> pos, norms;
    std::vector<Rgba> cols;
    std::vector<std::vector<unsigned>> faces;   // 0-based index lists (>=3)
    Vec3 center{0, 0, 0};
    double radius = 1.0;
};

// Face topology from ObjectProperties — the SINGLE source of truth shared
// by the OBJ writer and the viewport (same rules as the GUI's FramesSave:
// parametric = grid quads from ParametricGrid; implicit = the polygon list
// at the PolyNumber offset, polygons may have >3 vertices after CND).
static std::vector<std::vector<unsigned>> extractMeshFaces(
    const ObjectProperties& ls, bool parametric, unsigned grid)
{
    std::vector<std::vector<unsigned>> faces;
    if (parametric)
    {
        const std::vector<uint>& pg = ls.componentsinfos.ParametricGrid;
        unsigned index = 0;
        bool drew = false;
        for (size_t p = 0; p + 1 < pg.size(); p += 2)
        {
            const unsigned ugrid = pg[p], vgrid = pg[p+1];
            if (ugrid < 2 || vgrid < 2) continue;
            drew = true;
            for (unsigned i = 0; i + 1 < ugrid; ++i)
                for (unsigned j = 0; j + 1 < vgrid; ++j)
                    faces.push_back({ i*vgrid + j + index,
                                      (i+1)*vgrid + j + index,
                                      (i+1)*vgrid + (j+1) + index,
                                      i*vgrid + (j+1) + index });
            index += ugrid * vgrid;
        }
        if (!drew && ls.VertxNumber == grid * grid)
            for (unsigned i = 0; i + 1 < grid; ++i)
                for (unsigned j = 0; j + 1 < grid; ++j)
                    faces.push_back({ i*grid + j, (i+1)*grid + j,
                                      (i+1)*grid + (j+1), i*grid + (j+1) });
    }
    else
    {
        unsigned startpl = ls.PolyNumber;
        for (unsigned p = 0; p < ls.NbPolygnNbVertexPtMin; ++p)
        {
            const unsigned polysize = ls.PolyIndices_localPtMin[p];
            std::vector<unsigned> poly;
            poly.reserve(polysize);
            for (unsigned j = 0; j < polysize; ++j)
                poly.push_back(ls.PolyIndices_localPt[startpl++]);
            faces.push_back(std::move(poly));
        }
    }
    return faces;
}

static bool buildMeshData(const ObjectProperties& ls, bool parametric,
                          unsigned grid, MeshData& out)
{
    if (!ls.VertxNumber || !ls.ArrayNorVer_localPt)
        return false;
    out.faces = extractMeshFaces(ls, parametric, grid);
    if (out.faces.empty())
        return false;
    const float* a = ls.ArrayNorVer_localPt;
    out.pos.resize(ls.VertxNumber);
    out.norms.resize(ls.VertxNumber);
    out.cols.resize(ls.VertxNumber);
    double mnx=1e300, mny=1e300, mnz=1e300, mxx=-1e300, mxy=-1e300, mxz=-1e300;
    for (unsigned i = 0; i < ls.VertxNumber; ++i)
    {
        out.pos[i]   = Vec3(a[i*10+7], a[i*10+8], a[i*10+9]);
        out.norms[i] = Vec3(a[i*10+4], a[i*10+5], a[i*10+6]);
        out.cols[i]  = Rgba{a[i*10+0], a[i*10+1], a[i*10+2], 1.0};
        mnx = std::min(mnx, out.pos[i].x); mxx = std::max(mxx, out.pos[i].x);
        mny = std::min(mny, out.pos[i].y); mxy = std::max(mxy, out.pos[i].y);
        mnz = std::min(mnz, out.pos[i].z); mxz = std::max(mxz, out.pos[i].z);
    }
    out.center = Vec3((mnx+mxx)/2, (mny+mxy)/2, (mnz+mxz)/2);
    const Vec3 diag(mxx-mnx, mxy-mny, mxz-mnz);
    out.radius = std::max(1e-6, diag.length() / 2.0);
    return true;
}

static MmImage renderMeshToImage(const MeshData& m, const Camera& cam,
                                 int W, int H)
{
    MmImage img;
    img.width = W; img.height = H;
    img.pixels.assign(size_t(W) * H, 0xFF1A1C23u);   // viewer-dark background
    std::vector<float> zb(size_t(W) * H, 1e30f);

    const Vec3 fwd = (cam.target - cam.position).normalized();
    const Vec3 right = fwd.cross(cam.up).normalized();
    const Vec3 upv = right.cross(fwd);
    const double scale = 1.0 / std::tan((cam.fovDegrees * 0.5) * kPi / 180.0);
    const double halfH = H * 0.5, halfW = W * 0.5;

    // Two-light rig (world space): key + fill, Blinn-Phong specular,
    // ambient floor — the viewport's studio.
    const Vec3 Lk = Vec3(-0.45, 0.55, 0.75).normalized();
    const Vec3 Lf = Vec3(0.55, -0.35, 0.45).normalized();

    std::vector<Vec3> sp(m.pos.size());
    std::vector<char> valid(m.pos.size(), 0);
    for (size_t i = 0; i < m.pos.size(); ++i)
    {
        const Vec3 d = m.pos[i] - cam.position;
        const double zc = d.dot(fwd);
        if (zc <= 0.05) continue;
        const double xc = d.dot(right), yc = d.dot(upv);
        sp[i] = Vec3(halfW + (xc / zc) * scale * halfH,
                     halfH - (yc / zc) * scale * halfH, zc);
        valid[i] = 1;
    }

    for (const auto& f : m.faces)
        for (size_t t = 1; t + 1 < f.size(); ++t)   // fan-triangulate n-gons
        {
            const unsigned ia = f[0], ib = f[t], ic = f[t + 1];
            if (!valid[ia] || !valid[ib] || !valid[ic]) continue;

            // Gouraud setup: per-vertex normals/colours + the face's view
            // direction (two-sided: the interpolated normal is flipped
            // toward the camera per pixel).
            const Vec3& na = m.norms[ia]; const Vec3& nb = m.norms[ib];
            const Vec3& nc = m.norms[ic];
            const Rgba& ca = m.cols[ia]; const Rgba& cb = m.cols[ib];
            const Rgba& cc = m.cols[ic];
            const Vec3 facePt = (m.pos[ia] + m.pos[ib] + m.pos[ic]) * (1.0/3.0);
            const Vec3 vd = (cam.position - facePt).normalized();
            const Vec3 Hk = (Lk + vd).normalized();   // key half-vector

            const double x0 = std::min({sp[ia].x, sp[ib].x, sp[ic].x});
            const double x1 = std::max({sp[ia].x, sp[ib].x, sp[ic].x});
            const double y0 = std::min({sp[ia].y, sp[ib].y, sp[ic].y});
            const double y1 = std::max({sp[ia].y, sp[ib].y, sp[ic].y});
            const int px0 = std::max(0, int(std::floor(x0)));
            const int px1 = std::min(W - 1, int(std::ceil(x1)));
            const int py0 = std::max(0, int(std::floor(y0)));
            const int py1 = std::min(H - 1, int(std::ceil(y1)));

            const double ex = sp[ib].x - sp[ia].x, ey = sp[ib].y - sp[ia].y;
            const double fx = sp[ic].x - sp[ia].x, fy = sp[ic].y - sp[ia].y;
            const double area = ex * fy - ey * fx;
            if (std::abs(area) < 1e-12) continue;
            const float za = (float)sp[ia].z, zbv = (float)sp[ib].z,
                        zcv = (float)sp[ic].z;

            for (int py = py0; py <= py1; ++py)
            {
                unsigned* row = img.scanLine(py);
                float* zrow = zb.data() + size_t(py) * size_t(W);
                const double oy = py + 0.5 - sp[ia].y;
                for (int px = px0; px <= px1; ++px)
                {
                    const double ox = px + 0.5 - sp[ia].x;
                    const double wB = (ox * fy - oy * fx) / area;
                    const double wC = (ex * oy - ey * ox) / area;
                    const double wA = 1.0 - wB - wC;
                    const bool inside = (area > 0)
                        ? (wA >= 0 && wB >= 0 && wC >= 0)
                        : (wA <= 0 && wB <= 0 && wC <= 0);
                    if (!inside) continue;
                    const float depth = (float)(wA * za + wB * zbv + wC * zcv);
                    if (depth >= zrow[px] - 1e-6f) continue;
                    zrow[px] = depth;

                    // Gouraud: interpolate the normal + vertex colours,
                    // then key/fill Lambert + Blinn-Phong specular.
                    Vec3 n = na * wA + nb * wB + nc * wC;
                    const double nl = n.length();
                    if (nl < 1e-12) continue;
                    n = n * (1.0 / nl);
                    if (n.dot(vd) < 0) n = n - n * 2.0;   // two-sided
                    const double kd = 0.22
                        + 0.62 * std::max(0.0, n.dot(Lk))
                        + 0.18 * std::max(0.0, n.dot(Lf));
                    const double spec = 0.22 * std::pow(
                        std::max(0.0, n.dot(Hk)), 24.0);
                    const double r = (ca.r * wA + cb.r * wB + cc.r * wC) * kd + spec;
                    const double g = (ca.g * wA + cb.g * wB + cc.g * wC) * kd + spec;
                    const double b = (ca.b * wA + cb.b * wB + cc.b * wC) * kd + spec;
                    auto clamp255 = [](double v)
                    { return unsigned(std::min(1.0, std::max(0.0, v)) * 255.0); };
                    row[px] = 0xFF000000u
                        | (clamp255(r) << 16) | (clamp255(g) << 8) | clamp255(b);
                }
            }
        }
    return img;
}

@interface OrbitView : NSView
@end

@implementation OrbitView
{
    NSImage* _img;
    ScriptScene _scene;
    std::shared_ptr<const MeshData> _mesh;   // non-null: mesh viewport mode
    double _yaw, _pitch, _dist;
    Vec3 _center;
    NSPoint _last;
    bool _dragging;
    long _lastSeen;
}

- (instancetype)initWithScene:(const ScriptScene&)sc image:(NSImage*)img
                         yaw:(double)y pitch:(double)p dist:(double)d center:(const Vec3&)c
                         mesh:(std::shared_ptr<const MeshData>)mesh
{
    self = [super initWithFrame:NSMakeRect(0, 0, img ? img.size.width : 800,
                                                  img ? img.size.height : 600)];
    if (self)
    {
        _img = img; _scene = sc; _mesh = std::move(mesh);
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
    cam.up = _scene.hasCamera ? _scene.cam.up : Vec3(0, 0, 1);
    cam.fovDegrees = fov;

    ScriptScene sc = _scene;
    sc.hasCamera = true;
    sc.cam = cam;

    const long req = ++g_job.pending;
    const int W = (int)self.bounds.size.width;
    const int H = (int)self.bounds.size.height;
    std::thread([sc, cam, W, H, req, mesh = _mesh]() {
        MmImage img = mesh ? renderMeshToImage(*mesh, cam, W, H)
                           : renderScript(sc, W, H);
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
    sc.bounds.replace(-1.3, -1.3, -0.05, 1.3, 1.3, 1.7);
    sc.center = Vec3(0, 0, 0.8);
    sc.radius = 2.2f;
    // The demo keeps the viewer's two-light studio — seeded as a script-
    // style rig so it still goes through the shared placement path (the
    // script-less default light is the Qt bridge's dimmer studio key).
    {
        Light key;
        key.position = sc.center + Vec3(-2.5, 4.5, 5.5);
        key.ambient = Rgba{0, 0, 0, 1};
        key.diffuse = Rgba{1.25, 1.22, 1.15, 1};
        key.specular = Rgba{0.9, 0.9, 0.9, 1};
        key.shininess = 70; key.radius = 0.12;
        Light fill;
        fill.position = sc.center + Vec3(4.0, -3.0, 3.0);
        fill.ambient = Rgba{0.07, 0.07, 0.09, 1};
        fill.diffuse = Rgba{0.5, 0.53, 0.62, 1};
        fill.specular = Rgba{0.4, 0.4, 0.4, 1};
        fill.shininess = 30;
        sc.opts.lights = { {key, false}, {fill, false} };
    }
    return sc;
}

//============================================================================
// Implicit mesh export (--mesh): the same pariso mesher the Qt viewer
// uses, driven headlessly. Iso3D models: ScriptModel fills the mesher's
// master-thread inputs, pariso parses + meshes, we write an OBJ. The GL
// viewer's vertex layout is 10 floats: r,g,b,a | nx,ny,nz | x,y,z.
//============================================================================

// The OBJ writer, shared by both mesher paths (the GL viewer's vertex
// layout: r,g,b,a | nx,ny,nz | x,y,z).
static bool writeMeshObj(const std::string& path, unsigned grid,
                         const ObjectProperties& ls, bool parametric)
{
    if (!ls.VertxNumber || !ls.PolyNumber || !ls.ArrayNorVer_localPt)
        return false;
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fprintf(f, "# MathMod native mesh export (grid %u)\n", grid);
    const float* a = ls.ArrayNorVer_localPt;
    for (unsigned i = 0; i < ls.VertxNumber; ++i)
        fprintf(f, "v %.6f %.6f %.6f\n", a[i*10+7], a[i*10+8], a[i*10+9]);
    for (unsigned i = 0; i < ls.VertxNumber; ++i)
        fprintf(f, "vn %.5f %.5f %.5f\n", a[i*10+4], a[i*10+5], a[i*10+6]);
    // Per-vertex colors (the layout's r,g,b — the mesher's texture
    // programs fill them; without one they carry the component's default).
    for (unsigned i = 0; i < ls.VertxNumber; ++i)
        fprintf(f, "vc %.4f %.4f %.4f\n", a[i*10+0], a[i*10+1], a[i*10+2]);
    // Faces. Two formats, exactly like the GUI's FramesSave:
    //  - PARAMETRIC: the vertices are the u-major grid (ugrid x vgrid per
    //    component, in order), so the faces are the grid quads — the
    //    polygon list is NOT the surface for parametrics.
    //  - IMPLICIT: PolyNumber is the START OFFSET of the isosurface
    //    polygons inside the flat index list (the first part holds other
    //    passes' output), the polygon count is NbPolygnNbVertexPtMin and
    //    each polygon's size lives in PolyIndices_localPtMin. Polygons
    //    may have more than 3 vertices (CND clipping) — OBJ n-gons carry.
    // Faces — the SAME topology as the viewport (extractMeshFaces is the
    // single source of truth); the OBJ formats stay exactly as before:
    // parametric = bare quads; implicit = n-gons with normals 1:1.
    const std::vector<std::vector<unsigned>> faces =
        extractMeshFaces(ls, parametric, grid);
    if (parametric)
        for (const auto& q : faces)
            fprintf(f, "f %u %u %u %u\n", q[0]+1, q[1]+1, q[2]+1, q[3]+1);
    else
        for (const auto& poly : faces)
        {
            fprintf(f, "f");
            for (const unsigned idx : poly)
                fprintf(f, " %u//%u", idx + 1, idx + 1);
            fprintf(f, "\n");
        }
    fclose(f);
    fprintf(stderr, "[mm_native] mesh: %u vertices, %u polygons -> %s\n",
            ls.VertxNumber, ls.NbPolygnNbVertexPtMin, path.c_str());
    return true;
}

// The interactive orbit window (shared by the RT path and the mesh
// viewport): initial image + drag-to-orbit background re-render.
static void showOrbitWindow(const ScriptScene& sc, const MmImage& mm,
                            double yaw, double pitch, double dist,
                            const Vec3& center, const std::string& title,
                            std::shared_ptr<const MeshData> mesh,
                            int W, int H)
{
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        MMDelegate* delegate = [[MMDelegate alloc] init];
        [app setDelegate:delegate];

        NSImage* img = imageFromMm(mm);
        OrbitView* view = [[OrbitView alloc] initWithScene:sc image:img
                                                      yaw:yaw pitch:pitch
                                                     dist:dist center:center
                                                     mesh:std::move(mesh)];
        [view setFrame:NSMakeRect(0, 0, W, H)];
        delegate.view = view;

        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, W, H)
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                 | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered defer:NO];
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
}

struct MesherRun { Iso3D* iso = nullptr; Par3D* par = nullptr; };

// Runs the mesher (ScriptModel fills, pariso parses + meshes) and fills
// `ls`. The mesher objects are returned alive — the caller deletes them
// AFTER it is done reading ls (the output buffers are owned by ls, but
// nothing downstream should outlive the object that produced them).
static int runMesher(const ScriptScene& sc, unsigned grid,
                     ObjectProperties& ls, bool& parametric, MesherRun& run)
{
    std::string err;
    if (!sc.sm.valid())
    { fprintf(stderr, "[mm_native] %s\n", sc.sm.error().c_str()); return 1; }

    int pt[5] = {4, 4, 4, 8, 8};   // the GUI's CalculFactor defaults
    unsigned threads = std::thread::hardware_concurrency();
    if (threads < 2) threads = 2;

    parametric = !sc.sm.isIso();
    if (sc.sm.isIso())
    {
        // Implicit mesher: build at the script's "Grid" max (keeps
        // XYZgrid/GridVal consistent); the per-component limits come from
        // the gridnotnull vector (see ScriptModel::fillMesherGrid).
        const unsigned isoGrid = sc.sm.mesherGridHint(grid);
        Iso3D* isoObj = new Iso3D(threads, isoGrid, pt);
        IsoMasterThread* imt = isoObj->masterthread;
        if (!sc.sm.fillIsoMesherInputs(*imt, err))
        { delete isoObj; fprintf(stderr, "[mm_native] %s\n", err.c_str()); return 1; }
        const ErrorMessage e = imt->ParserIso();
        if (e.iErrorIndex >= 0)
        {
            delete isoObj;
            fprintf(stderr, "[mm_native] mesher parse error %d: %s\n",
                    e.iErrorIndex, e.strError.c_str());
            return 1;
        }
        isoObj->ThreadParsersCopy();
        // CND: the per-component "condition empty" flags (the GUI fills
        // componentsinfos.ParisoCondition the same way; CNDCalculation
        // skips clipping for those components).
        ls.componentsinfos.ParisoCondition = sc.sm.mesherCndEmpty();
        isoObj->localScene = &ls;
        isoObj->run();   // -> BuildIso -> IsoBuild
        run.iso = isoObj;
    }
    else if (!sc.sm.isPariso())
    {
        Par3D* parObj = new Par3D(threads, grid, pt);
        ParMasterThread* pmt = parObj->masterthread;
        if (!sc.sm.fillParMesherInputs(*pmt, err))
        { delete parObj; fprintf(stderr, "[mm_native] %s\n", err.c_str()); return 1; }
        const ErrorMessage e = pmt->parse_expression();
        if (e.iErrorIndex >= 0)
        {
            delete parObj;
            fprintf(stderr, "[mm_native] mesher parse error %d: %s\n",
                    e.iErrorIndex, e.strError.c_str());
            return 1;
        }
        parObj->ThreadParsersCopy();
        // CND: same per-component flags as the implicit path.
        ls.componentsinfos.ParisoCondition = sc.sm.mesherCndEmpty();
        parObj->localScene = &ls;
        parObj->run();   // -> ParamBuild
        run.par = parObj;
    }
    else
    {
        fprintf(stderr, "[mm_native] mesher: ParIso models are not supported "
                        "(yet)\n");
        return 1;
    }
    return 0;
}

static int runMeshExport(const ScriptScene& sc, const std::string& path,
                         unsigned grid)
{
    ObjectProperties ls;
    bool parametric = false;
    MesherRun run;
    const int rc = runMesher(sc, grid, ls, parametric, run);
    if (rc) return rc;
    const bool ok = writeMeshObj(path, grid, ls, parametric);
    delete run.iso;
    delete run.par;
    if (!ok)
    { fprintf(stderr, "[mm_native] mesher produced no surface\n"); return 1; }
    return 0;
}

// --view: rasterize the mesher output. With a path: a PNG (same plumbing
// as --render). Without: the interactive orbit window (OrbitView's mesh
// mode re-rasterizes on every drag).
static int runMeshView(const ScriptScene& sc, const std::string& outPath,
                       unsigned grid, int W, int H,
                       const std::string& sourceLabel)
{
    ObjectProperties ls;
    bool parametric = false;
    MesherRun run;
    const int rc = runMesher(sc, grid, ls, parametric, run);
    if (rc) return rc;

    MeshData mesh;
    const bool ok = buildMeshData(ls, parametric, grid, mesh);
    delete run.iso;
    delete run.par;
    if (!ok)
    { fprintf(stderr, "[mm_native] mesher produced no surface\n"); return 1; }

    // Frame the mesh like the RT path frames a camera-less scene.
    const double fov = 45.0;
    const double dist = mesh.radius / std::sin((fov * 0.5) * kPi / 180.0) * 1.05;
    const double yaw = -1.05, pitch = 0.42;
    Camera cam;
    cam.up = Vec3(0, 0, 1);          // MathMod is Z-up
    cam.fovDegrees = fov;
    cam.target = mesh.center;
    cam.position = mesh.center + Vec3(std::cos(pitch) * std::cos(yaw),
                                      std::cos(pitch) * std::sin(yaw),
                                      std::sin(pitch)) * dist;

    MmImage img = renderMeshToImage(mesh, cam, W, H);
    if (!outPath.empty())
    {
        if (renderToFile(img, outPath))
        {
            fprintf(stderr, "[mm_native] saved %s (mesh viewport)\n",
                    outPath.c_str());
            return 0;
        }
        fprintf(stderr, "[mm_native] mesh render failed\n");
        return 1;
    }

    auto shared = std::make_shared<MeshData>(std::move(mesh));
    showOrbitWindow(ScriptScene(), img, yaw, pitch, dist, shared->center,
                    sourceLabel + " — mesh viewport", shared, W, H);
    return 0;
}

int main(int argc, char** argv)
{
    std::string scriptPath, collectionPath, modelName, outPath = "/tmp/mm_native.png";
    std::string meshPath;
    int modelIndex = 0;   // --index: which same-named collection entry
    unsigned meshGrid = 150;
    bool headless = false;
    int W = 800, H = 600;
    bool dumpScene = false;
    bool viewMode = false;
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "--script" && i + 1 < argc) scriptPath = argv[++i];
        else if (a == "--collection" && i + 1 < argc) collectionPath = argv[++i];
        else if (a == "--model" && i + 1 < argc) modelName = argv[++i];
        else if (a == "--index" && i + 1 < argc) modelIndex = std::atoi(argv[++i]);
        else if (a == "--mesh")
            meshPath = (i + 1 < argc && argv[i + 1][0] != '-')
                       ? argv[++i] : std::string("/tmp/mm_native_mesh.obj");
        else if (a == "--grid" && i + 1 < argc) meshGrid = unsigned(std::atoi(argv[++i]));
        else if (a == "--render" && i + 1 < argc) { outPath = argv[++i]; headless = true; }
        else if (a == "--view")
        {
            // --view [out.png]: with a path, a headless PNG of the mesh
            // (same plumbing as --render); without, the orbit window.
            viewMode = true;
            if (i + 1 < argc && argv[i + 1][0] != '-')
            { outPath = argv[++i]; headless = true; }
        }
        else if (a == "--width" && i + 1 < argc) W = std::max(64, std::atoi(argv[++i]));
        else if (a == "--height" && i + 1 < argc) H = std::max(64, std::atoi(argv[++i]));
        else if (a == "--dump-scene") dumpScene = true;
    }

    ScriptScene sc;
    std::string err;
    std::string sourceLabel;
    if (!collectionPath.empty())
    {
        // Collection mode (step 3c): pick one model out of a collection
        // file with the ENGINE-side reader (scriptmodel::Collection).
        scriptmodel::Collection col;
        if (!col.loadFromFile(collectionPath))
        { fprintf(stderr, "[mm_native] %s\n", col.error().c_str()); return 1; }
        fprintf(stderr, "[mm_native] collection: %zu model(s)\n", col.models.size());
        if (modelName.empty())
        {
            fprintf(stderr, "[mm_native] --model is required; first models:\n");
            for (size_t i = 0; i < col.models.size() && i < 20; ++i)
                fprintf(stderr, "  [%zu] %s\n", i, col.models[i].name.c_str());
            return 1;
        }
        // Collections may contain same-named entries (different kinds —
        // e.g. three "Blobby_Torus": two ParIso, one Param3D). --index N
        // (default 0, first match — the GUI list's order) disambiguates.
        std::vector<const scriptmodel::CollectionEntry*> matches;
        for (const scriptmodel::CollectionEntry& e : col.models)
            if (e.name == modelName)
                matches.push_back(&e);
        if (matches.empty())
        {
            fprintf(stderr, "[mm_native] model '%s' not found (%zu available)\n",
                    modelName.c_str(), col.models.size());
            return 1;
        }
        if (modelIndex < 0 || size_t(modelIndex) >= matches.size())
        {
            fprintf(stderr, "[mm_native] '%s' has %zu entr(y/ies); --index 0..%zu\n",
                    modelName.c_str(), matches.size(), matches.size() - 1);
            return 1;
        }
        const scriptmodel::CollectionEntry* entry = matches[modelIndex];
        if (matches.size() > 1)
            fprintf(stderr, "[mm_native] '%s': %zu entries, using --index %d\n",
                    modelName.c_str(), matches.size(), modelIndex);
        sourceLabel = collectionPath + " :: " + modelName;
        if (!loadScriptJson(entry->script, sc, err))
        { fprintf(stderr, "[mm_native] %s\n", err.c_str()); return 1; }
    }
    else if (!scriptPath.empty())
    {
        sourceLabel = scriptPath;
        if (!loadScript(scriptPath, sc, err))
        { fprintf(stderr, "[mm_native] %s\n", err.c_str()); return 1; }
    }
    else
    {
        sourceLabel = "built-in demo";
        sc = demoScene();
        fprintf(stderr, "[mm_native] no script given — using built-in demo\n");
    }
    fprintf(stderr, "[mm_native] loaded %zu surface(s), %zu light(s), floor=%d "
            "sphereTrace=%d from %s\n",
            sc.surfaces.size(), sc.opts.lights.size(), int(sc.opts.floor.on),
            int(sc.surfaces.empty() ? false : sc.surfaces[0].sphereTrace),
            sourceLabel.c_str());

    if (!meshPath.empty())
        return runMeshExport(sc, meshPath, meshGrid);

    if (viewMode)
        return runMeshView(sc, headless ? outPath : std::string(),
                           meshGrid, W, H, sourceLabel);

    fprintf(stderr, "[mm_native] rendering %dx%d (no Qt involved)...\n", W, H);
    if (dumpScene)
    {
        const rtscene::ScriptOptions& o = sc.opts;
        printf("[dump] surfaces=%zu lights=%zu floorOn=%d\n",
               sc.surfaces.size(), o.lights.size(), (int)o.floor.on);
        printf("[dump] camera hasCamera=%d pos=(%.4f,%.4f,%.4f) target=(%.4f,%.4f,%.4f) up=(%.4f,%.4f,%.4f) fov=%.4f\n",
               (int)sc.hasCamera, sc.cam.position.x, sc.cam.position.y, sc.cam.position.z,
               sc.cam.target.x, sc.cam.target.y, sc.cam.target.z,
               sc.cam.up.x, sc.cam.up.y, sc.cam.up.z, sc.cam.fovDegrees);
        printf("[dump] aaSide=%s tone=%s gamma=1.0 shadowsExplicit=%d shadows=%d softRadius=%s AO=%d(r=%.4f i=%.4f)\n",
               o.aaSide ? std::to_string(*o.aaSide).c_str() : "-", o.toneMapping.c_str(),
               (int)o.shadowsExplicit, (int)o.shadows,
               o.softRadius ? std::to_string(*o.softRadius).c_str() : "-",
               (int)o.hasAO, o.aoRadius, o.aoIntensity);
        printf("[dump] glass=%d ior=%.4f fadeD=%.4f fadeP=%.4f glow=%s spec=%s\n",
               (int)o.glass.on, o.glass.ior, o.glass.fadeDist, o.glass.fadePower,
               o.glass.glow ? std::to_string(*o.glass.glow).c_str() : "-",
               o.glass.spec ? std::to_string(*o.glass.spec).c_str() : "-");
        printf("[dump] bounds have=%d min=(%.3f,%.3f,%.3f) max=(%.3f,%.3f,%.3f) center=(%.3f,%.3f,%.3f) radius=%.4f\n",
               (int)sc.bounds.have, sc.bounds.minx, sc.bounds.miny, sc.bounds.minz,
               sc.bounds.maxx, sc.bounds.maxy, sc.bounds.maxz,
               sc.center.x, sc.center.y, sc.center.z, sc.radius);
        for (size_t i = 0; i < sc.surfaces.size(); ++i)
        {
            const Surface& sf = sc.surfaces[i];
            printf("[dump] surf[%zu] kind=%d exprLen=%zu sphereTrace=%d hasBound=%d center=(%.3f,%.3f,%.3f) radius=%.4f hasBox=%d glass=%d\n",
                   i, (int)sf.kind, sf.implicitExpr.size(), (int)sf.sphereTrace, (int)sf.hasBound,
                   sf.boundCenter.x, sf.boundCenter.y, sf.boundCenter.z, sf.boundRadius,
                   (int)sf.hasBox, (int)sf.glass);
        }
        for (size_t i = 0; i < o.lights.size(); ++i)
        {
            const Light& L = o.lights[i].first;
            printf("[dump] light[%zu] type=%s dir=%d pos=(%.3f,%.3f,%.3f) radius=%.4f shininess=%.1f intenDiff=(%.3f,%.3f,%.3f) amb=(%.3f,%.3f,%.3f)\n",
                   i, o.lights[i].second ? "defpos" : "script", (int)L.directional,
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

    const std::string title = sourceLabel == "built-in demo"
        ? std::string("MathMod native viewer (demo)")
        : std::string("MathMod native viewer — ") + sourceLabel;
    showOrbitWindow(sc, mm, yaw, pitch, dist, sc.center, title, nullptr, W, H);
    return 0;
}
