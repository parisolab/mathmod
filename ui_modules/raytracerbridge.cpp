/***************************************************************************
 *   Copyright (C) 2025 by Abderrahman Taha                                *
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
#include "../fparser/fparser.hh"

#include <QJsonArray>
#include <QVector3D>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace mathmodbridge {

using namespace raytracer;

namespace {

const double kPi = 3.14159265358979323846;

// True when an expression relies on MathMod's recursive eval() mechanism,
// which the ray tracer (a plain fparser evaluation) cannot reproduce.
bool usesRecursion(const std::string& s)
{
    return s.find("eval") != std::string::npos;
}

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
    FunctionParser p;
    for (size_t j = 0; j < mt->ConstNames.size() && j < mt->ConstValues.size(); ++j)
        if (mt->ConstNames[j] != "pi")
            p.AddConstant(mt->ConstNames[j], mt->ConstValues[j]);
    for (size_t k = 0; k < mt->SliderNames.size() && k < mt->SliderValues.size(); ++k)
        p.AddConstant(mt->SliderNames[k], mt->SliderValues[k]);
    p.Parse(expr, "pi");
    if (p.GetParseErrorType() != FunctionParser::FP_NO_ERROR)
        return 0.0;
    double vals[1] = {kPi};
    double v = p.Eval(vals);
    if (!std::isfinite(v))
        return 0.0;
    ok = true;
    return v;
}

// Parse one per-component procedural slot (the raw Texture/Pigment JSON
// block held by the viewer) into ray-tracer shading. Returns false when the
// slot is unusable.
static bool slotToShading(const QJsonObject& slot, bool isPigment, raytracer::Shading& sh)
{
    if (!isPigment)
    {
        sh.mode = raytracer::Shading::Texture;
        const QJsonArray colors = slot["Colors"].toArray();
        for (const QJsonValue& cv : colors)
        {
            QString s = cv.toString();
            const int eq = s.indexOf('=');       // strip the "R=" style prefix
            if (eq >= 0) s = s.mid(eq + 1);
            s = s.trimmed();
            if (!s.isEmpty()) sh.texture.push_back(s.toStdString());
        }
    }
    else
    {
        sh.mode = raytracer::Shading::Pigment;
        QString g = slot["Gradient"].toString();
        g.replace("\n", "").replace("\t", "").replace(" ", "");
        sh.gradient = g.toStdString();
        const QJsonArray colors = slot["Colors"].toArray();
        for (const QJsonValue& cv : colors)
        {
            const QJsonArray vrgba = cv.toObject()["Color"].toObject()["Vrgba"].toArray();
            for (const QJsonValue& vv : vrgba)
                sh.stops.push_back(vv.toString().toStdString());
        }
    }
    QString noiseStr = slot["Noise"].toString();
    noiseStr.replace("\n", "").replace("\t", "").replace(" ", "");
    if (!noiseStr.isEmpty()) sh.noise = noiseStr.toStdString();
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
                                           const QVector3D& meshMin, const QVector3D& meshMax)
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
            sh.image = viewer->m_imageTextureComponents[ci].image;
            sh.imageProjection = viewer->imageTextureProjection;
            if (isIso && hasMeshBounds)
            {
                // FLAT on an isosurface: planar (x,y) within the mesh bounds
                // (the viewer's UVs are the same normalized planar projection).
                sh.flatMode = 1;
                sh.flatMinX = meshMin.x(); sh.flatMaxX = meshMax.x();
                sh.flatMinY = meshMin.y(); sh.flatMaxY = meshMax.y();
            }
            return sh;
        }
        if (ci < uint(viewer->m_componentTextures.size())
            && !viewer->m_componentTextures[ci].json.isEmpty()
            && slotToShading(viewer->m_componentTextures[ci].json,
                             viewer->m_componentTextures[ci].isPigment, sh))
            return sh;
    }
    if (globalShading.mode != raytracer::Shading::Flat)
        return globalShading;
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
                const QVector3D& meshMin,
                const QVector3D& meshMax,
                MathMod* viewer)
{
    const bool isPariso = modelJson.contains("ParIso") && modelJson["ParIso"].isArray();
    const bool isIso = modelJson.contains("Iso3D") && modelJson["Iso3D"].isObject();
    const bool isPar = modelJson.contains("Param3D") && modelJson["Param3D"].isObject();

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

    const std::string fvars = isIso ? "x,y,z,t" : "u,v,t";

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
        if (mt->Functs[j].empty() || usesRecursion(mt->Functs[j]))
            continue; // recursive helpers are unavailable to the tracer
        rt.addInternalFunction(mt->FunctNames[j], fvars, mt->Functs[j]);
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
    if (!mt->NOISE_STR.empty())
        shading.noise = mt->NOISE_STR;

    // ---- surfaces + bounding volume --------------------------------------
    double bminx = 1e30, bminy = 1e30, bminz = 1e30;
    double bmaxx = -1e30, bmaxy = -1e30, bmaxz = -1e30;
    bool haveBounds = false;
    uint surfaceCount = 0;

    if (isIso)
    {
        IsoMasterThread* imt = iso->masterthread;
        uint n = imt->componentsNumber;
        for (uint i = 0; i < n && i < imt->ImplicitStructs.size(); ++i)
        {
            const ImplicitStructure& is = imt->ImplicitStructs[i];
            if (is.fxyz.empty())
                continue;
            if (usesRecursion(is.fxyz))
            { error = "Recursive (eval) implicit formulas are not supported by the ray tracer yet."; return false; }

            Surface s;
            s.kind = Surface::Implicit;
            s.implicitExpr = is.fxyz;
            s.condition = is.cnd;
            s.shading = componentShading(viewer, i, shading, true,
                                         hasMeshBounds, meshMin, meshMax);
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
                const QVector3D c = (meshMin + meshMax) * 0.5f;
                s.hasBound = true;
                s.boundCenter = c;
                // (meshMax - c) is already the center-to-corner half-diagonal;
                // no extra 0.5 factor here (that halved the sphere and clipped
                // asymmetric/large models to their center).
                s.boundRadius = float((meshMax - c).length() * 1.05f);
                // Domain box: the mesher's coverage — implicit tracing is
                // clipped to it so the render matches the viewer.
                s.hasBox = true;
                s.boxMin = meshMin;
                s.boxMax = meshMax;
                bminx = std::min(bminx, double(meshMin.x())); bmaxx = std::max(bmaxx, double(meshMax.x()));
                bminy = std::min(bminy, double(meshMin.y())); bmaxy = std::max(bmaxy, double(meshMax.y()));
                bminz = std::min(bminz, double(meshMin.z())); bmaxz = std::max(bmaxz, double(meshMax.z()));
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
                    s.boundCenter = QVector3D(float((x0 + x1) / 2), float((y0 + y1) / 2), float((z0 + z1) / 2));
                    s.boundRadius = float(0.5 * std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)
                                                          + (z1 - z0) * (z1 - z0)));
                    // Domain box: the JSON sampling domain.
                    s.hasBox = true;
                    s.boxMin = QVector3D(float(x0), float(y0), float(z0));
                    s.boxMax = QVector3D(float(x1), float(y1), float(z1));
                    bminx = std::min(bminx, x0); bmaxx = std::max(bmaxx, x1);
                    bminy = std::min(bminy, y0); bmaxy = std::max(bmaxy, y1);
                    bminz = std::min(bminz, z0); bmaxz = std::max(bmaxz, z1);
                    haveBounds = true;
                }
            }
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
            if (usesRecursion(ps.fx) || usesRecursion(ps.fy) || usesRecursion(ps.fz))
            { error = "Recursive (eval) parametric formulas are not supported by the ray tracer yet."; return false; }

            Surface s;
            s.kind = Surface::Parametric;
            s.fx = ps.fx; s.fy = ps.fy; s.fz = ps.fz;
            s.uMin = ps.umin; s.uMax = ps.umax;
            s.vMin = ps.vmin; s.vMax = ps.vmax;
            s.condition = ps.cnd;
            s.shading = componentShading(viewer, i, shading, false,
                                         false, QVector3D(), QVector3D());
            // Mirror the viewer's CND triangle-block toggles.
            if (viewer)
                s.cndAccept = static_cast<unsigned char>((viewer->LocalScene.cndoptions[0] ? 1 : 0)
                                          | (viewer->LocalScene.cndoptions[1] ? 2 : 0));
            rt.addSurface(s);
            ++surfaceCount;
        }
        // The parametric object already computed its native bounds from the
        // mesh vertices (before the viewer's fit normalization).
        if (par->MINX < par->MAXX && par->MINX < 1e11 && par->MINY < par->MAXY && par->MINZ < par->MAXZ)
        {
            bminx = par->MINX; bmaxx = par->MAXX;
            bminy = par->MINY; bmaxy = par->MAXY;
            bminz = par->MINZ; bmaxz = par->MAXZ;
            haveBounds = true;
        }
    }

    if (surfaceCount == 0)
    { error = "The model produced no ray-traceable surface."; return false; }

    if (!haveBounds)
    { bminx = -1; bmaxx = 1; bminy = -1; bmaxy = 1; bminz = -1; bmaxz = 1; }

    // ---- camera + light placed from the bounding volume ------------------
    QVector3D center(float((bminx + bmaxx) / 2), float((bminy + bmaxy) / 2), float((bminz + bmaxz) / 2));
    double radius = 0.5 * std::sqrt((bmaxx - bminx) * (bmaxx - bminx) + (bmaxy - bminy) * (bmaxy - bminy)
                                    + (bmaxz - bminz) * (bmaxz - bminz));
    if (!(radius > 1e-6) || !std::isfinite(radius))
        radius = 1.0;

    Camera cam;
    cam.target = center;
    cam.up = QVector3D(0, 1, 0);
    cam.fovDegrees = 45.0;
    double dist = radius / std::sin(cam.fovDegrees * 0.5 * kPi / 180.0) * 1.15;
    QVector3D dir = QVector3D(0.9f, 0.55f, 1.0f).normalized();
    cam.position = center + dir * float(dist);
    rt.setCamera(cam);

    Light light;
    light.position = center + QVector3D(0.5f, 1.0f, 0.7f).normalized() * float(radius * 2.5);
    light.ambient = Rgba{0.16, 0.16, 0.18, 1.0};
    light.diffuse = Rgba{0.62, 0.62, 0.62, 1.0};
    light.specular = Rgba{0.50, 0.50, 0.50, 1.0};
    light.shininess = 24.0;
    rt.setLight(light);

    return true;
}

} // namespace mathmodbridge