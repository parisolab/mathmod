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

#include "raytracer.h"
#include "../fparser/fparser.hh"

#include <QVector3D>
#include <cctype>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <iostream>

namespace raytracer {

/*****************************************************************************
 **                             small math helpers                          **
 *****************************************************************************/

namespace {

const double kPi = 3.14159265358979323846;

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

struct Ray
{
    Vec3 o, d;
    Vec3 at(double t) const { return o + d * t; }
};

inline double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

inline double saturate(double v) { return clampd(v, 0.0, 1.0); }

/*****************************************************************************
 **                          expression construction                        **
 *****************************************************************************/

// Builds a FunctionParser: registers the global constants ("pi" included),
// links every internal function, parses the expression and sizes the psh/get
// stack. Returns nullptr (and reports to stderr) on a parse error.
FunctionParser* buildParser(const std::string& expr,
                            const std::string& vars,
                            const std::vector<std::pair<std::string, double> >& constants,
                            const std::vector<std::pair<std::string, FunctionParser*> >& funcs)
{
    if (expr.empty())
        return nullptr;
    FunctionParser* p = new FunctionParser();
    p->AddConstant("pi", kPi);
    for (size_t i = 0; i < constants.size(); ++i)
        p->AddConstant(constants[i].first, constants[i].second);
    for (size_t i = 0; i < funcs.size(); ++i)
        p->AddFunction(funcs[i].first, *funcs[i].second);
    p->Parse(expr, vars);
    if (p->GetParseErrorType() != FunctionParser::FP_NO_ERROR)
    {
        std::cerr << "[RayTracer] parse error in \"" << expr << "\" (" << vars
                  << "): " << p->ErrorMsg() << std::endl;
        delete p;
        return nullptr;
    }
    // Size the evaluation / psh-get stacks (mirrors MathMod's setup).
    p->AllocateStackMemory(64, 64);
    return p;
}

/*****************************************************************************
 **                                shading                                  **
 *****************************************************************************/

struct CompiledShading
{
    Shading::Mode mode = Shading::Flat;
    Rgba flatColor{0.75, 0.75, 0.78, 1.0};

    std::vector<FunctionParser*> texture;   // R,G,B[,A]
    FunctionParser* gradient = nullptr;     // pigment ramp position
    std::vector<FunctionParser*> stops;    // flat: [thr,R,G,B,A] * nStops
    FunctionParser* noise = nullptr;

    // Image mode (converted to RGB32 at build time for fast sampling).
    QImage image;
    int imageProjection = 0;
    int flatMode = 0;
    double flatMinX = 0, flatMaxX = 0, flatMinY = 0, flatMaxY = 0;
    double pU0 = 0, pU1 = 1, pV0 = 0, pV1 = 1;   // parametric (u,v) ranges

    // Bilinear sample with wrapping (like GL's REPEAT default).
    Rgba sampleImage(double su, double sv) const
    {
        const int W = image.width(), H = image.height();
        if (W < 1 || H < 1)
            return flatColor;
        auto wrap01 = [](double x) { x -= std::floor(x); return x; };
        const double fx = wrap01(su) * double(W) - 0.5;
        const double fy = wrap01(sv) * double(H) - 0.5;
        const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
        const double tx = fx - x0, ty = fy - y0;
        auto px = [&](int x) { return ((x % W) + W) % W; };
        auto py = [&](int y) { return ((y % H) + H) % H; };
        const QRgb* row0 = reinterpret_cast<const QRgb*>(image.constScanLine(py(y0)));
        const QRgb* row1 = reinterpret_cast<const QRgb*>(image.constScanLine(py(y0 + 1)));
        double r = 0, g = 0, b = 0;
        for (int dy = 0; dy < 2; ++dy)
        {
            const QRgb* row = dy ? row1 : row0;
            const double wy = dy ? ty : (1.0 - ty);
            for (int dx = 0; dx < 2; ++dx)
            {
                const QRgb p = row[px(x0 + dx)];
                const double w = wy * (dx ? tx : (1.0 - tx));
                r += w * qRed(p); g += w * qGreen(p); b += w * qBlue(p);
            }
        }
        return Rgba{r / 255.0, g / 255.0, b / 255.0, 1.0};
    }

    // Variables fed to the color expressions: x,y,z,u,v,t.
    Rgba eval(double x, double y, double z, double u, double v, double t) const
    {
        if (mode == Shading::Flat)
            return flatColor;

        if (mode == Shading::Image)
        {
            if (image.isNull())
                return flatColor;
            double su = 0.5, sv = 0.5;
            if (imageProjection == 1)
            {
                // Spherical equirectangular, like the viewer's shader.
                const double len = std::sqrt(x*x + y*y + z*z);
                if (len > 1e-9)
                {
                    const double theta = std::atan2(y, x);
                    const double phi = std::acos(std::max(-1.0, std::min(1.0, z / len)));
                    su = theta / (2.0 * kPi) + 0.5;
                    sv = phi / kPi;
                }
            }
            else if (flatMode == 1)
            {
                // Planar (x,y) normalized by the mesh bounds (isosurfaces).
                if (flatMaxX > flatMinX) su = (x - flatMinX) / (flatMaxX - flatMinX);
                if (flatMaxY > flatMinY) sv = (y - flatMinY) / (flatMaxY - flatMinY);
            }
            else
            {
                // Parametric (u,v) normalized by the surface ranges.
                if (pU1 > pU0) su = (u - pU0) / (pU1 - pU0);
                if (pV1 > pV0) sv = (v - pV0) / (pV1 - pV0);
            }
            return sampleImage(su, sv);
        }

        double cx = x, cy = y, cz = z, cu = u, cv = v;
        if (noise)
        {
            double vals[6] = {x, y, z, u, v, t};
            double warp = noise->Eval(vals);
            if (std::isfinite(warp))
            {
                cx = x * warp; cy = y * warp; cz = z * warp;
                cu = u * warp; cv = v * warp;
            }
        }
        double vals[6] = {cx, cy, cz, cu, cv, t};

        if (mode == Shading::Texture)
        {
            Rgba c{0, 0, 0, 1};
            if (texture.size() > 0) c.r = texture[0]->Eval(vals);
            if (texture.size() > 1) c.g = texture[1]->Eval(vals);
            if (texture.size() > 2) c.b = texture[2]->Eval(vals);
            if (texture.size() > 3) c.a = texture[3]->Eval(vals);
            c.r = saturate(c.r); c.g = saturate(c.g);
            c.b = saturate(c.b); c.a = saturate(c.a);
            return c;
        }

        // Pigment: sample the gradient, then interpolate between stops.
        if (!gradient || stops.size() < 5)
            return flatColor;

        double g = gradient->Eval(vals);
        size_t nStops = stops.size() / 5;
        if (nStops == 0)
            return flatColor;

        // Evaluate every stop's threshold + color at this point.
        std::vector<double> thr(nStops), col(nStops * 4);
        for (size_t s = 0; s < nStops; ++s)
        {
            double sv[6] = {cx, cy, cz, cu, cv, t};
            thr[s] = stops[s * 5 + 0]->Eval(sv);
            col[s * 4 + 0] = stops[s * 5 + 1]->Eval(sv);
            col[s * 4 + 1] = stops[s * 5 + 2]->Eval(sv);
            col[s * 4 + 2] = stops[s * 5 + 3]->Eval(sv);
            col[s * 4 + 3] = stops[s * 5 + 4]->Eval(sv);
        }

        Rgba c{0, 0, 0, 1};
        if (g <= thr[0])
        {
            c.r = col[0]; c.g = col[1]; c.b = col[2]; c.a = col[3];
        }
        else if (g >= thr[nStops - 1])
        {
            size_t s = nStops - 1;
            c.r = col[s * 4 + 0]; c.g = col[s * 4 + 1];
            c.b = col[s * 4 + 2]; c.a = col[s * 4 + 3];
        }
        else
        {
            for (size_t s = 0; s + 1 < nStops; ++s)
            {
                if (g < thr[s + 1] || s + 1 == nStops - 1)
                {
                    double span = thr[s + 1] - thr[s];
                    double f = (std::fabs(span) < 1e-12) ? 0.0 : (g - thr[s]) / span;
                    f = saturate(f);
                    c.r = col[s * 4 + 0] + (col[(s + 1) * 4 + 0] - col[s * 4 + 0]) * f;
                    c.g = col[s * 4 + 1] + (col[(s + 1) * 4 + 1] - col[s * 4 + 1]) * f;
                    c.b = col[s * 4 + 2] + (col[(s + 1) * 4 + 2] - col[s * 4 + 2]) * f;
                    c.a = col[s * 4 + 3] + (col[(s + 1) * 4 + 3] - col[s * 4 + 3]) * f;
                    break;
                }
            }
        }
        c.r = saturate(c.r); c.g = saturate(c.g);
        c.b = saturate(c.b); c.a = saturate(c.a);
        return c;
    }
};

/*****************************************************************************
 **                          parametric surface                             **
 *****************************************************************************/

struct ParametricSurface
{
    FunctionParser *fx = nullptr, *fy = nullptr, *fz = nullptr;
    double u0 = 0, u1 = 1, v0 = 0, v1 = 1;

    // Precomputed (u,v) sample grid + bounding sphere (rebuilt per render).
    int nu = 0, nv = 0;
    std::vector<double> su, sv;      // sample parameters (nu*nv)
    std::vector<Vec3> pts;           // sample positions
    Vec3 bCenter;
    double bRadius = 0;

    Vec3 eval(double u, double v, double t) const
    {
        double vals[3] = {u, v, t};
        double x = fx ? fx->Eval(vals) : 0;
        double y = fy ? fy->Eval(vals) : 0;
        double z = fz ? fz->Eval(vals) : 0;
        return Vec3(x, y, z);
    }

    void buildGrid(int res, double t)
    {
        nu = nv = res < 4 ? 4 : res;
        su.resize(size_t(nu) * nv);
        sv.resize(size_t(nu) * nv);
        pts.resize(size_t(nu) * nv);
        bCenter = Vec3(0, 0, 0);
        double sx = 0, sy = 0, sz = 0;
        double count = 0;
        for (int i = 0; i < nu; ++i)
        {
            double u = u0 + (u1 - u0) * double(i) / double(nu - 1);
            for (int j = 0; j < nv; ++j)
            {
                double v = v0 + (v1 - v0) * double(j) / double(nv - 1);
                size_t k = size_t(i) * nv + j;
                su[k] = u; sv[k] = v;
                Vec3 p = eval(u, v, t);
                if (!std::isfinite(p.x)) p = Vec3(0, 0, 0);
                pts[k] = p;
                sx += p.x; sy += p.y; sz += p.z;
                ++count;
            }
        }
        if (count > 0)
            bCenter = Vec3(sx / count, sy / count, sz / count);
        bRadius = 0;
        for (size_t k = 0; k < pts.size(); ++k)
            bRadius = std::max(bRadius, (pts[k] - bCenter).length());
    }

    // Nearest point on the surface to p: coarse grid scan for a good starting
    // (u,v), then Gauss-Newton refinement using the surface Jacobian.
    // Returns the distance; writes the parameters to outU/outV.
    double nearest(const Vec3& p, double t, double& outU, double& outV) const
    {
        // Coarse scan (stride keeps it cheap) over the sample grid.
        int stride = nu > 16 ? 2 : 1;
        double bestD2 = std::numeric_limits<double>::max();
        double bu = su[0], bv = sv[0];
        for (int i = 0; i < nu; i += stride)
        {
            for (int j = 0; j < nv; j += stride)
            {
                size_t k = size_t(i) * nv + j;
                Vec3 d = pts[k] - p;
                double d2 = d.dot(d);
                if (d2 < bestD2) { bestD2 = d2; bu = su[k]; bv = sv[k]; }
            }
        }
        // Gauss-Newton on f(u,v) = |S(u,v) - p|^2.
        double h = 1e-5;
        for (int iter = 0; iter < 12; ++iter)
        {
            Vec3 S = eval(bu, bv, t);
            Vec3 r = S - p;
            // Jacobian columns by central differences.
            Vec3 Su = (eval(bu + h, bv, t) - eval(bu - h, bv, t)) * (1.0 / (2 * h));
            Vec3 Sv = (eval(bu, bv + h, t) - eval(bu, bv - h, t)) * (1.0 / (2 * h));
            double a = Su.dot(Su), b = Su.dot(Sv), c = Sv.dot(Sv);
            double drU = Su.dot(r), drV = Sv.dot(r);
            double det = a * c - b * b;
            if (std::fabs(det) < 1e-14)
                break;
            double du = (-drU * c + b * drV) / det;
            double dv = (b * drU - a * drV) / det;
            // Limit the step for stability.
            double maxStep = std::max(u1 - u0, v1 - v0) * 0.25;
            du = clampd(du, -maxStep, maxStep);
            dv = clampd(dv, -maxStep, maxStep);
            bu = clampd(bu + du, u0, u1);
            bv = clampd(bv + dv, v0, v1);
            if (std::fabs(du) + std::fabs(dv) < 1e-10)
                break;
        }
        outU = bu; outV = bv;
        Vec3 S = eval(bu, bv, t);
        return (S - p).length();
    }

    // Outward normal at (u,v): normalize(dS/du x dS/dv).
    Vec3 normal(double u, double v, double t) const
    {
        double h = 1e-5;
        Vec3 Su = (eval(u + h, v, t) - eval(u - h, v, t)) * (1.0 / (2 * h));
        Vec3 Sv = (eval(u, v + h, t) - eval(u, v - h, t)) * (1.0 / (2 * h));
        Vec3 n = Su.cross(Sv);
        if (n.length() < 1e-12)
            return Vec3(0, 0, 1);
        return n.normalized();
    }
};

/*****************************************************************************
 **                            implicit surface                             **
 *****************************************************************************/

struct ImplicitSurface
{
    FunctionParser* F = nullptr;

    double field(const Vec3& p, double t) const
    {
        double vals[4] = {p.x, p.y, p.z, t};
        double f = F->Eval(vals);
        return std::isfinite(f) ? f : 0.0;
    }

    Vec3 gradient(const Vec3& p, double t) const
    {
        double h = 1e-6 * (1.0 + p.length());
        double vals[4];
        vals[0] = p.x; vals[1] = p.y; vals[2] = p.z; vals[3] = t;
        double fx = F->Eval(vals);
        vals[0] = p.x + h; double gx = (F->Eval(vals) - fx) / h; vals[0] = p.x;
        vals[1] = p.y + h; double gy = (F->Eval(vals) - fx) / h; vals[1] = p.y;
        vals[2] = p.z + h; double gz = (F->Eval(vals) - fx) / h;
        Vec3 g(gx, gy, gz);
        if (g.length() < 1e-12)
            return Vec3(0, 0, 0);
        return g;
    }
};

/*****************************************************************************
 **                             compiled surface                            **
 *****************************************************************************/

struct Hit
{
    bool found = false;
    double t = 0;
    Vec3 pos, normal;
    int surface = -1;
    double u = 0, v = 0;
};

struct CompiledSurface
{
    Surface::Kind kind;
    bool visible = true;
    std::unique_ptr<ImplicitSurface> implicitSurf;
    std::unique_ptr<ParametricSurface> paramSurf;
    CompiledShading shading;

    // Optional clipping condition (MathMod Cnd), variables x,y,z,u,v,t.
    FunctionParser* condition = nullptr;
    // Optional bounding sphere used to clip ray marching.
    bool hasBound = false;
    Vec3 boundCenter{0, 0, 0};
    double boundRadius = 0;

    // True when the point passes the clipping condition (or when there is none).
    bool conditionTrue(double x, double y, double z, double u, double v) const
    {
        if (!condition)
            return true;
        double vals[6] = {x, y, z, u, v, timeValue};
        double c = condition->Eval(vals);
        return std::isfinite(c) && c > 0.5;
    }

    // Clip [tMin,tMax] to a sphere; returns false if the ray misses it.
    static bool clipToSphere(const Ray& ray, const Vec3& center, double radius,
                             double tMin, double tMax, double& tEnter, double& tExit)
    {
        Vec3 oc = ray.o - center;
        double b = oc.dot(ray.d);
        double c = oc.dot(oc) - radius * radius;
        double disc = b * b - c;
        if (disc < 0)
            return false;
        double sq = std::sqrt(disc);
        double t0 = -b - sq, t1 = -b + sq;
        if (t1 < t0) std::swap(t0, t1);
        tEnter = std::max(tMin, t0);
        tExit = std::min(tMax, t1);
        return tEnter < tExit;
    }

    // Implicit: forward coarse-march when a CND condition is present (so
    // clipped crossings are skipped), otherwise the fast Newton march.
    bool traceImplicit(const Ray& ray, double tMin, double tMax,
                       int maxSteps, double threshold, Hit& hit) const
    {
        double tEnter = tMin, tExit = tMax;
        if (hasBound && !clipToSphere(ray, boundCenter, boundRadius, tMin, tMax, tEnter, tExit))
            return false;
        if (condition)
            return traceImplicitScan(ray, tEnter, tExit, hit, 600);
        if (hasBound)
        {
            // Bounded scene: use the uniform fixed-step scan instead of the
            // Newton march. Newton steps (|F|/|grad.dir|) can jump over thin
            // sheets or sign dips between samples (e.g. Clebsch_2 clipped at
            // the unit sphere), tunneling rays through the surface.
            return traceImplicitScan(ray, tEnter, tExit, hit, 240);
        }

        double t = tEnter;
        double prevT = t;
        const double minStep = 1e-6, maxStep = 2.0;
        for (int step = 0; step < maxSteps; ++step)
        {
            Vec3 p = ray.at(t);
            double f = implicitSurf->field(p, timeValue);
            if (std::fabs(f) < threshold)
            {
                hit.found = true; hit.t = t; hit.pos = p;
                Vec3 n = implicitSurf->gradient(p, timeValue);
                hit.normal = (n.length() > 1e-12) ? n.normalized() : Vec3(0, 0, 1);
                return true;
            }
            Vec3 g = implicitSurf->gradient(p, timeValue);
            double denom = std::fabs(g.dot(ray.d));
            double dist = std::fabs(f) / std::max(denom, 1e-9);
            double stepSize = clampd(dist, minStep, maxStep);
            t += stepSize;
            if (t > tExit)
                return false;
            double fNow = implicitSurf->field(ray.at(t), timeValue);
            if ((f > 0) != (fNow > 0))
            {
                // Bracketed the surface: bisect to a precise point.
                double lo = prevT, hi = t;
                double flo = f;
                for (int b = 0; b < 48; ++b)
                {
                    double mid = 0.5 * (lo + hi);
                    double fm = implicitSurf->field(ray.at(mid), timeValue);
                    if ((flo > 0) == (fm > 0)) { lo = mid; flo = fm; }
                    else hi = mid;
                    if (hi - lo < 1e-9) break;
                }
                double tf = 0.5 * (lo + hi);
                Vec3 hp = ray.at(tf);
                // Root validation: a converged "zero" whose |F| is still
                // large is a jump discontinuity (e.g. an if()-based clip in
                // the expression), not a surface — keep marching past it.
                if (std::fabs(implicitSurf->field(hp, timeValue)) <= 1e-3)
                {
                    hit.found = true; hit.t = tf; hit.pos = hp;
                    Vec3 n = implicitSurf->gradient(hp, timeValue);
                    hit.normal = (n.length() > 1e-12) ? n.normalized() : Vec3(0, 0, 1);
                    return true;
                }
                prevT = t;
                continue;
            }
            prevT = t;
        }
        return false;
    }

    // Forward scan for conditioned or bounded implicit surfaces: walking
    // monotonically forward at a uniform step means thin sheets and sign
    // dips cannot hide between samples (Newton steps can jump over them),
    // and CND-rejected crossings are not re-found.
    bool traceImplicitScan(const Ray& ray, double tEnter, double tExit,
                           Hit& hit, int steps) const
    {
        double h = (tExit - tEnter) / double(steps);
        if (h <= 0)
            return false;
        double prevF = implicitSurf->field(ray.at(tEnter), timeValue);
        for (int i = 0; i < steps; ++i)
        {
            double t0 = tEnter + double(i) * h;
            double t1 = t0 + h;
            double f1 = implicitSurf->field(ray.at(t1), timeValue);
            if ((prevF > 0) != (f1 > 0))
            {
                double lo = t0, hi = t1, flo = prevF;
                for (int b = 0; b < 40; ++b)
                {
                    double mid = 0.5 * (lo + hi);
                    double fm = implicitSurf->field(ray.at(mid), timeValue);
                    if ((flo > 0) == (fm > 0)) { lo = mid; flo = fm; }
                    else hi = mid;
                    if (hi - lo < 1e-9) break;
                }
                double tf = 0.5 * (lo + hi);
                Vec3 hp = ray.at(tf);
                // Root validation: a converged "zero" whose |F| is still
                // large is a jump discontinuity, not a surface — skip it and
                // keep scanning (the loop advances monotonically).
                if (std::fabs(implicitSurf->field(hp, timeValue)) <= 1e-3 &&
                    conditionTrue(hp.x, hp.y, hp.z, 0, 0))
                {
                    hit.found = true; hit.t = tf; hit.pos = hp;
                    Vec3 n = implicitSurf->gradient(hp, timeValue);
                    hit.normal = (n.length() > 1e-12) ? n.normalized() : Vec3(0, 0, 1);
                    return true;
                }
            }
            prevF = f1;
        }
        return false;
    }

    // Parametric: sphere tracing against the distance-to-surface estimator.
    bool traceParametric(const Ray& ray, double tMin, double tMax,
                         int maxSteps, double threshold, Hit& hit) const
    {
        // Clip to the bounding sphere for a fast start / early rejection.
        Vec3 oc = ray.o - paramSurf->bCenter;
        double b = oc.dot(ray.d);
        double c = oc.dot(oc) - paramSurf->bRadius * paramSurf->bRadius;
        double disc = b * b - c;
        double tEnter = tMin, tExit = tMax;
        if (disc < 0)
            return false;
        double sq = std::sqrt(disc);
        double t0 = -b - sq, t1 = -b + sq;
        if (t1 < t0) std::swap(t0, t1);
        tEnter = std::max(tMin, t0);
        tExit = std::min(tMax, t1);
        if (tEnter >= tExit)
            return false;

        double t = tEnter;
        double outU = 0, outV = 0;
        const double clipStep = (tExit - tEnter) * 0.005;
        for (int step = 0; step < maxSteps; ++step)
        {
            Vec3 p = ray.at(t);
            double dist = paramSurf->nearest(p, timeValue, outU, outV);
            if (dist < threshold)
            {
                if (conditionTrue(p.x, p.y, p.z, outU, outV))
                {
                    hit.found = true; hit.t = t; hit.pos = p;
                    hit.u = outU; hit.v = outV;
                    hit.normal = paramSurf->normal(outU, outV, timeValue);
                    return true;
                }
                // Clipped by the CND: step forward and keep looking.
                t += std::max(dist + clipStep, clipStep);
                if (t > tExit)
                    return false;
                continue;
            }
            t += std::max(dist * 0.9, 1e-6);
            if (t > tExit)
                return false;
        }
        return false;
    }

    double timeValue = 0;
};

} // end of the anonymous namespace

/*****************************************************************************
 **                              ray tracer impl                            **
 *****************************************************************************/

class RayTracer::Impl
{
public:
    std::vector<std::pair<std::string, double> > constants;
    std::vector<std::pair<std::string, std::pair<std::string, std::string> > > internalFuncs; // name -> (vars, expr)
    std::vector<Surface> surfaces;
    Camera camera;
    std::vector<Light> lights;

    double gamma = 2.2;
    Rgba background{0.02, 0.02, 0.03, 1.0};
    int antiAliasing = 1;
    int implicitMaxSteps = 512;
    double implicitThreshold = 1e-6;
    int paramMaxSteps = 160;
    double paramThreshold = 1e-5;
    int gridRes = 24;
    double time = 0.0;
    std::shared_ptr<std::atomic<int> > progressCounter;
    std::shared_ptr<std::atomic<bool> > cancelFlag;

    Impl() { lights.push_back(Light()); }   // default light so a scene renders out of the box

    QImage render(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return QImage();

        // ---- build the internal-function parsers first (stable addresses) --
        std::vector<std::unique_ptr<FunctionParser> > ownership;
        std::vector<std::pair<std::string, FunctionParser*> > funcLinks;
        for (size_t i = 0; i < internalFuncs.size(); ++i)
        {
            const std::string& name = internalFuncs[i].first;
            const std::string& vars = internalFuncs[i].second.first;
            const std::string& expr = internalFuncs[i].second.second;
            FunctionParser* p = new FunctionParser();
            p->AddConstant("pi", kPi);
            for (size_t c = 0; c < constants.size(); ++c)
                p->AddConstant(constants[c].first, constants[c].second);
            // Link previously defined internal functions (definition order).
            for (size_t f = 0; f < funcLinks.size(); ++f)
                p->AddFunction(funcLinks[f].first, *funcLinks[f].second);
            p->Parse(expr, vars);
            if (p->GetParseErrorType() != FunctionParser::FP_NO_ERROR)
            {
                std::cerr << "[RayTracer] internal function \"" << name << "\" failed: "
                          << p->ErrorMsg() << std::endl;
                delete p;
                continue;
            }
            p->AllocateStackMemory(64, 64);
            ownership.push_back(std::unique_ptr<FunctionParser>(p));
            funcLinks.push_back(std::make_pair(name, p));
        }

        // ---- compile the surfaces -----------------------------------------
        std::vector<std::unique_ptr<CompiledSurface> > compiled;
        for (size_t i = 0; i < surfaces.size(); ++i)
        {
            const Surface& s = surfaces[i];
            std::unique_ptr<CompiledSurface> cs(new CompiledSurface());
            cs->kind = s.kind;
            cs->visible = s.visible;
            cs->timeValue = time;
            cs->hasBound = s.hasBound;
            cs->boundRadius = s.boundRadius;
            cs->boundCenter = Vec3(s.boundCenter.x(), s.boundCenter.y(), s.boundCenter.z());

            if (s.kind == Surface::Implicit)
            {
                cs->implicitSurf.reset(new ImplicitSurface());
                cs->implicitSurf->F = buildParser(s.implicitExpr, "x,y,z,t", constants, funcLinks);
                if (!cs->implicitSurf->F)
                    continue;
            }
            else
            {
                cs->paramSurf.reset(new ParametricSurface());
                cs->paramSurf->fx = buildParser(s.fx, "u,v,t", constants, funcLinks);
                cs->paramSurf->fy = buildParser(s.fy, "u,v,t", constants, funcLinks);
                cs->paramSurf->fz = buildParser(s.fz, "u,v,t", constants, funcLinks);
                if (!cs->paramSurf->fx || !cs->paramSurf->fy || !cs->paramSurf->fz)
                    continue;
                cs->paramSurf->u0 = evalNumeric(s.uMin, constants, funcLinks);
                cs->paramSurf->u1 = evalNumeric(s.uMax, constants, funcLinks);
                cs->paramSurf->v0 = evalNumeric(s.vMin, constants, funcLinks);
                cs->paramSurf->v1 = evalNumeric(s.vMax, constants, funcLinks);
                cs->paramSurf->buildGrid(gridRes, time);
                // Parametric (u,v) ranges for the FLAT image projection.
                cs->shading.pU0 = cs->paramSurf->u0;
                cs->shading.pU1 = cs->paramSurf->u1;
                cs->shading.pV0 = cs->paramSurf->v0;
                cs->shading.pV1 = cs->paramSurf->v1;
            }

            // Shading parsers use x,y,z,u,v,t.
            const std::string shVars = "x,y,z,u,v,t";
            cs->shading.mode = s.shading.mode;
            cs->shading.flatColor = s.shading.flatColor;
            cs->shading.imageProjection = s.shading.imageProjection;
            cs->shading.flatMode = s.shading.flatMode;
            cs->shading.flatMinX = s.shading.flatMinX;
            cs->shading.flatMaxX = s.shading.flatMaxX;
            cs->shading.flatMinY = s.shading.flatMinY;
            cs->shading.flatMaxY = s.shading.flatMaxY;
            if (s.shading.mode == Shading::Image && !s.shading.image.isNull())
                cs->shading.image = s.shading.image.convertToFormat(QImage::Format_RGB32);
            for (size_t c = 0; c < s.shading.texture.size(); ++c)
            {
                FunctionParser* p = buildParser(s.shading.texture[c], shVars, constants, funcLinks);
                if (p) { ownership.push_back(std::unique_ptr<FunctionParser>(p)); cs->shading.texture.push_back(p); }
            }
            if (!s.shading.gradient.empty())
            {
                FunctionParser* p = buildParser(s.shading.gradient, shVars, constants, funcLinks);
                if (p) { ownership.push_back(std::unique_ptr<FunctionParser>(p)); cs->shading.gradient = p; }
            }
            for (size_t c = 0; c < s.shading.stops.size(); ++c)
            {
                FunctionParser* p = buildParser(s.shading.stops[c], shVars, constants, funcLinks);
                if (p) { ownership.push_back(std::unique_ptr<FunctionParser>(p)); cs->shading.stops.push_back(p); }
            }
            if (!s.shading.noise.empty())
            {
                FunctionParser* p = buildParser(s.shading.noise, shVars, constants, funcLinks);
                if (p) { ownership.push_back(std::unique_ptr<FunctionParser>(p)); cs->shading.noise = p; }
            }
            if (!s.condition.empty())
            {
                FunctionParser* p = buildParser(s.condition, shVars, constants, funcLinks);
                if (p) { ownership.push_back(std::unique_ptr<FunctionParser>(p)); cs->condition = p; }
            }
            compiled.push_back(std::move(cs));
        }

        // ---- camera basis --------------------------------------------------
        Vec3 eye(camera.position.x(), camera.position.y(), camera.position.z());
        Vec3 tgt(camera.target.x(), camera.target.y(), camera.target.z());
        Vec3 upv(camera.up.x(), camera.up.y(), camera.up.z());
        Vec3 forward = (tgt - eye).normalized();
        Vec3 right = forward.cross(upv).normalized();
        Vec3 trueUp = right.cross(forward).normalized();
        double halfFov = std::tan(camera.fovDegrees * 0.5 * kPi / 180.0);
        double aspect = double(width) / double(height);

        // ---- trace ---------------------------------------------------------
        QImage image(width, height, QImage::Format_RGB32);
        int samples = antiAliasing < 1 ? 1 : antiAliasing;
        // Sub-pixel sample positions within one pixel, in [0,1).
        std::vector<double> sub;
        if (samples >= 2)
        {
            int side = int(std::ceil(std::sqrt(double(samples))));
            if (side < 2) side = 2;
            sub.resize(side);
            for (int i = 0; i < side; ++i)
                sub[i] = (double(i) + 0.5) / double(side);
        }
        else
        {
            sub.push_back(0.5);
        }

        const double invGamma = 1.0 / (gamma <= 0 ? 2.2 : gamma);

        for (int py = 0; py < height; ++py)
        {
            if (progressCounter)
                progressCounter->store(int(double(py) * 100.0 / double(height)));
            QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(py));
            for (int px = 0; px < width; ++px)
            {
                // Cancellation: abort promptly even inside an expensive row.
                if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
                    return QImage();
                double ar = 0, ag = 0, ab = 0;
                int count = 0;
                for (int sy = 0; sy < int(sub.size()); ++sy)
                {
                    for (int sx = 0; sx < int(sub.size()); ++sx)
                    {
                        double sampleX = px + sub[sx];
                        double sampleY = py + sub[sy];
                        double nx = (2.0 * sampleX / width - 1.0) * aspect * halfFov;
                        double ny = (1.0 - 2.0 * sampleY / height) * halfFov;
                        Vec3 dir = (forward + right * nx + trueUp * ny).normalized();
                        Ray ray{eye, dir};
                        Vec3 col = shadeScene(ray, compiled);
                        ar += col.x; ag += col.y; ab += col.z;
                        ++count;
                    }
                }
                if (count > 0) { ar /= count; ag /= count; ab /= count; }
                // Gamma correction.
                ar = std::pow(saturate(ar), invGamma);
                ag = std::pow(saturate(ag), invGamma);
                ab = std::pow(saturate(ab), invGamma);
                line[px] = qRgb(int(ar * 255.0 + 0.5), int(ag * 255.0 + 0.5),
                                int(ab * 255.0 + 0.5));
            }
        }
        return image;
    }

private:
    // Evaluate a domain bound (number or constant expression). "pi" is passed
    // as a variable here (not a constant) so expressions like "2*pi" work
    // without clashing with buildParser's pi constant.
    static double evalNumeric(const std::string& expr,
                              const std::vector<std::pair<std::string, double> >& constants,
                              const std::vector<std::pair<std::string, FunctionParser*> >& funcs)
    {
        if (expr.empty())
            return 0;
        // Fast path: plain number.
        try {
            size_t pos = 0;
            double v = std::stod(expr, &pos);
            while (pos < expr.size() && std::isspace(unsigned(char(expr[pos])))) ++pos;
            if (pos == expr.size())
                return v;
        } catch (...) {}
        FunctionParser* p = new FunctionParser();
        for (size_t c = 0; c < constants.size(); ++c)
            if (constants[c].first != "pi")
                p->AddConstant(constants[c].first, constants[c].second);
        for (size_t f = 0; f < funcs.size(); ++f)
            p->AddFunction(funcs[f].first, *funcs[f].second);
        p->Parse(expr, "pi");
        if (p->GetParseErrorType() != FunctionParser::FP_NO_ERROR)
        {
            delete p;
            return 0;
        }
        p->AllocateStackMemory(64, 64);
        double vals[1] = {kPi};
        double v = p->Eval(vals);
        delete p;
        return std::isfinite(v) ? v : 0;
    }

    // Shade a ray: find the closest hit, then Blinn-Phong against the lights.
    Vec3 shadeScene(const Ray& ray,
                    const std::vector<std::unique_ptr<CompiledSurface> >& compiled)
    {
        Hit best;
        double tMin = 1e-4;
        double tMax = 1e6;
        for (size_t i = 0; i < compiled.size(); ++i)
        {
            const CompiledSurface& cs = *compiled[i];
            if (!cs.visible)
                continue;
            Hit h;
            bool ok = false;
            if (cs.kind == Surface::Implicit && cs.implicitSurf && cs.implicitSurf->F)
                ok = cs.traceImplicit(ray, tMin, tMax, implicitMaxSteps, implicitThreshold, h);
            else if (cs.kind == Surface::Parametric && cs.paramSurf && cs.paramSurf->fx)
                ok = cs.traceParametric(ray, tMin, tMax, paramMaxSteps, paramThreshold, h);
            if (ok && (!best.found || h.t < best.t))
            {
                best = h;
                best.surface = int(i);
            }
        }
        if (!best.found)
            return Vec3(background.r, background.g, background.b);

        // Albedo from the surface shading.
        const CompiledSurface& cs = *compiled[best.surface];
        Rgba albedo = cs.shading.eval(best.pos.x, best.pos.y, best.pos.z,
                                      best.u, best.v, time);

        // Two-sided lighting: make the normal face the viewer.
        Vec3 N = best.normal;
        Vec3 V = (eyeVec() - best.pos).normalized();
        if (N.dot(V) < 0)
            N = -N;

        Vec3 color(0, 0, 0);
        for (size_t li = 0; li < lights.size(); ++li)
        {
            const Light& L = lights[li];
            Vec3 Lv = (lightVec(li) - best.pos).normalized();
            double ndl = N.dot(Lv);
            if (ndl <= 0)
                continue;
            Vec3 H = (Lv + V).normalized();
            double ndh = std::max(N.dot(H), 0.0);
            double spec = (ndh > 0 && L.shininess > 0) ? std::pow(ndh, L.shininess) : 0.0;
            color.x += L.ambient.r * albedo.r + L.diffuse.r * albedo.r * ndl
                     + L.specular.r * albedo.r * spec;
            color.y += L.ambient.g * albedo.g + L.diffuse.g * albedo.g * ndl
                     + L.specular.g * albedo.g * spec;
            color.z += L.ambient.b * albedo.b + L.diffuse.b * albedo.b * ndl
                     + L.specular.b * albedo.b * spec;
        }
        return color;
    }

    Vec3 eyeVec() const
    {
        return Vec3(camera.position.x(), camera.position.y(), camera.position.z());
    }
    Vec3 lightVec(size_t i) const
    {
        const Light& L = lights[i];
        return Vec3(L.position.x(), L.position.y(), L.position.z());
    }
};

/*****************************************************************************
 **                             public API                                  **
 *****************************************************************************/

RayTracer::RayTracer(): d(new Impl()) {}
RayTracer::~RayTracer() { delete d; }

void RayTracer::addConstant(const std::string& name, double value)
{
    d->constants.push_back(std::make_pair(name, value));
}

void RayTracer::addInternalFunction(const std::string& name,
                                    const std::string& vars,
                                    const std::string& expr)
{
    d->internalFuncs.push_back(std::make_pair(name, std::make_pair(vars, expr)));
}

void RayTracer::addSurface(const Surface& surface)
{
    d->surfaces.push_back(surface);
}

void RayTracer::setCamera(const Camera& camera) { d->camera = camera; }

void RayTracer::setLight(const Light& light)
{
    d->lights.clear();
    d->lights.push_back(light);
}

void RayTracer::addLight(const Light& light) { d->lights.push_back(light); }

void RayTracer::setGamma(double gamma) { d->gamma = gamma; }
void RayTracer::setBackground(const Rgba& color) { d->background = color; }
void RayTracer::setAntiAliasing(int samplesPerPixel) { d->antiAliasing = samplesPerPixel; }

void RayTracer::setImplicitQuality(int maxSteps, double hitThreshold)
{
    d->implicitMaxSteps = maxSteps;
    d->implicitThreshold = hitThreshold;
}

void RayTracer::setParametricQuality(int maxSteps, double hitThreshold, int gridRes)
{
    d->paramMaxSteps = maxSteps;
    d->paramThreshold = hitThreshold;
    d->gridRes = gridRes;
}

void RayTracer::setTime(double t) { d->time = t; }

void RayTracer::setProgressCounter(std::shared_ptr<std::atomic<int> > counter)
{
    d->progressCounter = counter;
}

void RayTracer::setCancelFlag(std::shared_ptr<std::atomic<bool> > flag)
{
    d->cancelFlag = flag;
}

QImage RayTracer::render(int width, int height)
{
    return d->render(width, height);
}

} // namespace raytracer