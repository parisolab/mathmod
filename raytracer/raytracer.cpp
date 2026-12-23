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

#include "raytracer.h"
#include "../mathmodparser/mmp_bridge.h"

#include <QVector3D>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <iostream>
#include <functional>

namespace raytracer {

/*****************************************************************************
 **                             small math helpers                          **
 *****************************************************************************/

namespace {

const double kPi = 3.14159265358979323846;

// ---- fBm value noise for the procedural sky clouds -----------------------
// Integer-lattice hash -> trilinear value noise -> 5-octave fBm. The same
// construction POV-Ray's turbulence{} pigment is built from; thresholding
// the result gives fluffy cumulus puffs (see RayTracer::Impl::missColor).
double cloudHash(int i, int j, int k)
{
    unsigned n = unsigned(i) * 374761393u + unsigned(j) * 668265263u
               + unsigned(k) * 1274126177u;
    n ^= n >> 13; n *= 1274126177u; n ^= n >> 16;
    return double(n & 0xFFFFFFu) / double(0x1000000u);
}

double cloudNoise(double x, double y, double z)
{
    const int ix = int(std::floor(x)), iy = int(std::floor(y)), iz = int(std::floor(z));
    const double fx = x - ix, fy = y - iy, fz = z - iz;
    const double ux = fx * fx * (3.0 - 2.0 * fx);
    const double uy = fy * fy * (3.0 - 2.0 * fy);
    const double uz = fz * fz * (3.0 - 2.0 * fz);
    const double c000 = cloudHash(ix,     iy,     iz);
    const double c100 = cloudHash(ix + 1, iy,     iz);
    const double c010 = cloudHash(ix,     iy + 1, iz);
    const double c110 = cloudHash(ix + 1, iy + 1, iz);
    const double c001 = cloudHash(ix,     iy,     iz + 1);
    const double c101 = cloudHash(ix + 1, iy,     iz + 1);
    const double c011 = cloudHash(ix,     iy + 1, iz + 1);
    const double c111 = cloudHash(ix + 1, iy + 1, iz + 1);
    const double x00 = c000 + (c100 - c000) * ux;
    const double x10 = c010 + (c110 - c010) * ux;
    const double x01 = c001 + (c101 - c001) * ux;
    const double x11 = c011 + (c111 - c011) * ux;
    const double y0 = x00 + (x10 - x00) * uy;
    const double y1 = x01 + (x11 - x01) * uy;
    return y0 + (y1 - y0) * uz;
}

double cloudFbm(double x, double y, double z)
{
    // 5 octaves, lacunarity 2, gain 0.5; total amplitude 0.96875.
    double sum = 0.0, amp = 0.5;
    for (int o = 0; o < 5; ++o)
    {
        sum += amp * cloudNoise(x, y, z);
        x *= 2.0; y *= 2.0; z *= 2.0;
        amp *= 0.5;
    }
    return sum;
}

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
    // Smallest ray parameter the marchers may consider (default 1e-4).
    // The transparency retrace pushes it past a see-through hit so the
    // scan cannot re-detect the same surface (seeds are never validated).
    double tMin = 1e-4;
    Vec3 at(double t) const { return o + d * t; }
};

inline double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Deterministic 32-bit hash -> [0,1): used for the depth-of-field aperture
// (lens disk) sampling so every ray gets a stable, well-distributed sample.
inline double rtHash01(unsigned long long x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return double(x & 0xFFFFFFULL) / double(0xFFFFFFULL);
}

// NaN/inf guard: exact singularities (poles/zeros of the color formulas)
// evaluate to non-finite values — map them to 0 instead of letting NaN
// poison the pixel (black speckles).
inline double saturate(double v)
{
    return std::isfinite(v) ? clampd(v, 0.0, 1.0) : 0.0;
}

/*****************************************************************************
 **                          expression construction                        **
 *****************************************************************************/

// A MathMod built-in internal function (C++ entry point of the shape
// double(const double*)) registered for the ray tracer's parsers — the
// model's "Import" list (e.g. NoiseW -> TurbulenceWorley).
struct PtrFuncDef
{
    std::string name;
    MPParser::FunctionPtr fn;
    unsigned param;
};

// Default rays per batch (overridable per script via setBatchSize, the
// "RTBatch" script key). AllocateStackMemory(batch, 64) sizes the
// psh()/get() slot storage for batches of at most `batch` elements (slot
// stride NbStack); larger batches would silently drop slot writes.
static const unsigned kDefaultBatch = 128;
static const unsigned kBatchMin = 1;
static const unsigned kBatchMax = 1024;

// Builds a MPParser: registers the global constants ("pi" included),
// links every internal function, parses the expression and sizes the psh/get
// stack. Returns nullptr (and reports to stderr) on a parse error.
MPParser* buildParser(const std::string& expr,
                            const std::string& vars,
                            const std::vector<std::pair<std::string, double> >& constants,
                            const std::vector<std::pair<std::string, MPParser*> >& funcs,
                            const std::vector<PtrFuncDef>& ptrFuncs,
                            unsigned batchSize = kDefaultBatch,
                            std::vector<double>* sharedSlots = 0)
{
    if (expr.empty())
        return nullptr;
    MPParser* p = new MPParser();
    p->AddConstant("pi", kPi);
    for (size_t i = 0; i < constants.size(); ++i)
        p->AddConstant(constants[i].first, constants[i].second);
    for (size_t i = 0; i < funcs.size(); ++i)
        p->AddFunction(funcs[i].first, *funcs[i].second);
    // Imported built-in functions (the model's "Import" list).
    for (size_t i = 0; i < ptrFuncs.size(); ++i)
        p->AddFunction(ptrFuncs[i].name, ptrFuncs[i].fn, ptrFuncs[i].param);
    p->Parse(expr, vars);
    if (p->GetParseErrorType() != mmp::FP_NO_ERROR)
    {
        std::cerr << "[RayTracer] parse error in \"" << expr << "\" (" << vars
                  << "): " << p->ErrorMsg() << std::endl;
        delete p;
        return nullptr;
    }
    // Size the evaluation / psh-get stacks (mirrors MathMod's setup).
    // First arg = max batch width (batchSize): slot addresses are
    // slot*NbStack+element, so the storage must cover batchSize columns.
    p->AllocateStackMemory(batchSize, 64);
    // Model-wide psh()/get() slots shared with the other parsers of this
    // thread (mirrors MathMod's SharedSlots), so a function reads slots
    // written by its caller.
    if (sharedSlots)
        p->SetSharedStackSave(sharedSlots);
    return p;
}

// Complex variant of buildParser (Param3D_C models): the expressions are
// parsed and evaluated in std::complex<double>; the caller binds Z itself
// (Z = u + i*v). Only linked-function refs are shared with the real side —
// imported C++ built-ins stay real.
MPParserC* buildParserC(const std::string& expr,
                        const std::string& vars,
                        const std::vector<std::pair<std::string, double> >& constants,
                        const std::vector<std::pair<std::string, MPParserC*> >& funcs,
                        unsigned batchSize = kDefaultBatch,
                        std::vector<MPParserC::Cplx>* sharedSlots = 0)
{
    if (expr.empty())
        return nullptr;
    MPParserC* p = new MPParserC();
    p->AddConstant("pi", kPi);
    for (size_t i = 0; i < constants.size(); ++i)
        p->AddConstant(constants[i].first, constants[i].second);
    for (size_t i = 0; i < funcs.size(); ++i)
        p->AddFunction(funcs[i].first, *funcs[i].second);
    p->Parse(expr, vars);
    if (p->GetParseErrorType() != mmp::FP_NO_ERROR)
    {
        std::cerr << "[RayTracer] complex parse error in \"" << expr << "\" ("
                  << vars << "): " << p->ErrorMsg() << std::endl;
        delete p;
        return nullptr;
    }
    p->AllocateStackMemory(batchSize, 64);
    if (sharedSlots)
        p->SetSharedStackSave(sharedSlots);
    return p;
}

// HSV -> RGB with the same formula as the viewer's per-vertex
// HsvChannelsToRgb (hue is a fraction of the color wheel). Writes 3 channels.
static void rtHsvToRgb(double h, double s, double v, double* out)
{
    auto fract = [](double x) { return x - std::floor(x); };
    const double cc[3] = { h + 1.0, h + 2.0 / 3.0, h + 1.0 / 3.0 };
    for (int i = 0; i < 3; ++i)
    {
        double p = std::fabs(fract(cc[i]) * 6.0 - 3.0) - 1.0;
        p = p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p);
        out[i] = v * (1.0 + (p - 1.0) * s);
    }
}

/*****************************************************************************
 **                                shading                                  **
 *****************************************************************************/

struct CompiledShading
{
    Shading::Mode mode = Shading::Flat;
    Rgba flatColor{0.75, 0.75, 0.78, 1.0};
    bool hasBackColor = false;
    Rgba backColor{0.75, 0.75, 0.78, 1.0};

    std::vector<MPParser*> texture;   // R,G,B[,A]
    std::vector<MPParserC*> textureC; // complex channels (Param3D_C)
    bool hsv = false;                 // texture channels are H,S,V[,A]
    MPParser* gradient = nullptr;     // pigment ramp position
    std::vector<MPParser*> stops;    // flat: [thr,R,G,B,A] * nStops
    MPParser* noise = nullptr;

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
        double r = 0, g = 0, b = 0, a = 0;
        for (int dy = 0; dy < 2; ++dy)
        {
            const QRgb* row = dy ? row1 : row0;
            const double wy = dy ? ty : (1.0 - ty);
            for (int dx = 0; dx < 2; ++dx)
            {
                const QRgb p = row[px(x0 + dx)];
                const double w = wy * (dx ? tx : (1.0 - tx));
                r += w * qRed(p); g += w * qGreen(p); b += w * qBlue(p);
                a += w * qAlpha(p);
            }
        }
        return Rgba{r / 255.0, g / 255.0, b / 255.0, a / 255.0};
    }

    // Variables fed to the color expressions: x,y,z,u,v,t. backFacing
    // selects the back color in Flat mode (viewer front/back behavior).
    Rgba eval(double x, double y, double z, double u, double v, double t,
              bool backFacing = false) const
    {
        if (mode == Shading::Flat)
            return (backFacing && hasBackColor) ? backColor : flatColor;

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
            // Unparseable channels fall back to the flat color instead of
            // black (a silent parse failure used to shade the surface black).
            Rgba c = flatColor;
            if (!textureC.empty())
            {
                // Complex channels (Param3D_C): Z is bound to the surface
                // parameters, like MathMod's RgbtParser_C evaluation.
                MPParserC::Cplx cvals[12] = {};
                cvals[0] = cx; cvals[1] = cy; cvals[2] = cz;
                cvals[3] = cu; cvals[4] = cv;
                cvals[11] = MPParserC::Cplx(cu, cv);   // Z (see shVarsC)
                if (textureC.size() > 0) c.r = textureC[0]->Eval(cvals).real();
                if (textureC.size() > 1) c.g = textureC[1]->Eval(cvals).real();
                if (textureC.size() > 2) c.b = textureC[2]->Eval(cvals).real();
                if (textureC.size() > 3) c.a = textureC[3]->Eval(cvals).real();
            }
            else
            {
                if (texture.size() > 0) c.r = texture[0]->Eval(vals);
                if (texture.size() > 1) c.g = texture[1]->Eval(vals);
                if (texture.size() > 2) c.b = texture[2]->Eval(vals);
                if (texture.size() > 3) c.a = texture[3]->Eval(vals);
            }
            if (hsv)
            {
                // HSV texture: per-pixel conversion (no hue-interpolation
                // seams — this is a point evaluation).
                double rgb[3];
                rtHsvToRgb(c.r, c.g, c.b, rgb);
                c.r = rgb[0]; c.g = rgb[1]; c.b = rgb[2];
            }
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
    MPParser *fx = nullptr, *fy = nullptr, *fz = nullptr;
    // Complex (Param3D_C) variant: variables "u,v,t,Z"; eval() takes the
    // real part of each result.
    MPParserC *fxC = nullptr, *fyC = nullptr, *fzC = nullptr;
    bool isComplex = false;
    double u0 = 0, u1 = 1, v0 = 0, v1 = 1;

    // Precomputed (u,v) sample grid + bounding sphere (rebuilt per render).
    int nu = 0, nv = 0;
    std::vector<double> su, sv;      // sample parameters (nu*nv)
    std::vector<Vec3> pts;           // sample positions
    Vec3 bCenter;
    double bRadius = 0;

    Vec3 eval(double u, double v, double t) const
    {
        if (isComplex)
        {
            MPParserC::Cplx cvals[4] = { MPParserC::Cplx(u, 0.0), MPParserC::Cplx(v, 0.0),
                                         MPParserC::Cplx(t, 0.0), MPParserC::Cplx(u, v) };
            double x = fxC ? fxC->Eval(cvals).real() : 0;
            double y = fyC ? fyC->Eval(cvals).real() : 0;
            double z = fzC ? fzC->Eval(cvals).real() : 0;
            return Vec3(x, y, z);
        }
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
    MPParser* F = nullptr;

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
    MPParser* condition = nullptr;
    // Optional bounding sphere used to clip ray marching.
    bool hasBound = false;
    Vec3 boundCenter{0, 0, 0};
    double boundRadius = 0;
    // Optional domain box (see Surface::hasBox).
    bool hasBox = false;
    Vec3 boxMin{0, 0, 0};
    Vec3 boxMax{0, 0, 0};

    // Opt-in DE-aware sphere tracing (see Surface::sphereTrace).
    bool sphereTrace = false;

    // Material-rendering flags (see Surface).
    bool emissive = false;
    bool noReflection = false;
    bool ignoreColorOverride = false;

    // Glass/transmission (see Surface::glass).
    bool glass = false;
    double glassIor = 1.5;
    double glassFadeDist = 1.5;
    double glassFadePower = 2.0;
    double glassGlow = 0.0;   // per-surface inner glow; 0 = tracer default

    // POV-style per-surface material overrides (see Surface).
    bool hasTint = false;
    Rgba tint{1, 1, 1, 1};
    double shadingScale = 1.0;
    bool hasShininess = false;
    double shininess = 80.0;
    bool isMetal = false;
    // Subsurface translucency weight (honey/jelly/wax); 0 = off.
    double subsurface = 0.0;
    bool hasBumps = false;
    double bumpAmount = 0.3;
    double bumpScale = 1.0;
    MPParser* bumpParser = nullptr;   // optional custom bump function

    // CND acceptance mask (see Surface::cndAccept).
    unsigned char cndAccept = 3;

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

    double timeValue = 0;
};

/*****************************************************************************
 **                        batched marching helpers                          **
 **                                                                         **
 ** The marchers below trace a whole batch of rays in lockstep: every round, **
 ** one parser Eval4 call evaluates the field at the current point of every **
 ** active ray, amortizing the bytecode walk over the batch (~3x measured   **
 ** vs scalar Eval). Eval4 completes if()-divergent ray groups via           **
 ** vectorized peels instead of a scalar fallback. Rays leave the batch as   **
 ** soon as they hit or miss. The algorithms mirror the former per-ray       **
 ** marchers exactly, so renders stay bit-identical.                         **
 *****************************************************************************/

// March phases.
enum { PH_MARCH = 0, PH_FNOW = 1, PH_BISECT = 2, PH_VALIDATE = 3, PH_HIT = 4, PH_MISS = 5 };

// Evaluate F at nb point-major variable sets (vars[e*nbvar + v]) into out[e].
// Batched through Eval4 (divergence-tolerant: if()-varying ray groups are
// completed by vectorized peels); on any remaining parser error status
// (division by zero, overflow) the whole batch falls back to scalar
// evaluation, so results always match the scalar marchers exactly.
static void evalBatchRaw(MPParser* F, unsigned nbvar, const std::vector<double>& vars,
                         unsigned nb, double* out)
{
    if (nb == 0)
        return;

    // Adaptive guard: if a parser keeps returning IF_FUNCT_ERROR (possible
    // on engines/shapes the peel cannot complete), the batch falls back to
    // scalar — each failed attempt is pure overhead. After a short streak
    // of failures this parser skips batching entirely (Eval4 and Eval
    // return identical values, so results never change).
    thread_local std::map<MPParser*, unsigned> failStreaks;
    unsigned& streak = failStreaks[F];

    if (streak < 64)
    {
        std::vector<double> res(nb);
        // EvalBatch: Eval4 by default; "Eval2": true scripts abort
        // divergent ray groups (status 5 -> the streak/scalar fallback).
        const double status = F->EvalBatch(&vars[0], nbvar, &res[0], nb);
        if (status == double(mmp::EVAL_NO_ERROR))
        {
            streak = 0;
            for (unsigned e = 0; e < nb; ++e)
                out[e] = res[e];
            return;
        }
        if (double(status) == double(mmp::IF_FUNCT_ERROR))
        {
            if (++streak < 64)
            {
                for (unsigned e = 0; e < nb; ++e)
                    out[e] = F->Eval(&vars[size_t(e) * nbvar]);
                return;
            }
            // Limit reached: stop trying batches for this parser.
        }
        else
        {
            for (unsigned e = 0; e < nb; ++e)
                out[e] = F->Eval(&vars[size_t(e) * nbvar]);
            return;
        }
    }
    for (unsigned e = 0; e < nb; ++e)
        out[e] = F->Eval(&vars[size_t(e) * nbvar]);
}

// Evaluate one parametric surface channel over a batch of (u,v,t) triples.
// Complex (Param3D_C) surfaces bind Z = u + i*v and take the real part; the
// complex parser evaluates per element (the batched Eval2/Eval4 machinery is
// real-only here — the scalar path gives identical results).
static void evalSurfBatch(const ParametricSurface& ps, int chan,
                          const std::vector<double>& vars, unsigned nb, double* out)
{
    if (nb == 0)
        return;
    if (!ps.isComplex)
    {
        MPParser* p = chan == 0 ? ps.fx : (chan == 1 ? ps.fy : ps.fz);
        evalBatchRaw(p, 3, vars, nb, out);
        return;
    }
    MPParserC* p = chan == 0 ? ps.fxC : (chan == 1 ? ps.fyC : ps.fzC);
    if (!p)
    {
        for (unsigned i = 0; i < nb; ++i) out[i] = 0;
        return;
    }
    // Batched complex evaluation: MPParserC is a Parser<Cplx> and shares the
    // real parser's status protocol (6 = success, 5 = Eval2 if-divergence).
    // The bytecode walk is amortized over the batch exactly as for real
    // surfaces; on any parser error the batch falls back to per-element
    // scalar evaluation, guarded by a per-parser streak so a persistently
    // divergent expression stops retrying the batch. Results always match
    // the scalar path (Eval4/Eval return identical values).
    thread_local std::map<MPParserC*, unsigned> cFailStreaks;
    unsigned& cStreak = cFailStreaks[p];
    if (cStreak < 64)
    {
        std::vector<MPParserC::Cplx> cv(nb * 4);
        for (unsigned i = 0; i < nb; ++i)
        {
            const double u = vars[i*3+0], v = vars[i*3+1], t = vars[i*3+2];
            cv[i*4+0] = MPParserC::Cplx(u, 0.0);
            cv[i*4+1] = MPParserC::Cplx(v, 0.0);
            cv[i*4+2] = MPParserC::Cplx(t, 0.0);
            cv[i*4+3] = MPParserC::Cplx(u, v);
        }
        std::vector<MPParserC::Cplx> res(nb);
        const MPParserC::Cplx status = p->EvalBatch(&cv[0], 4, &res[0], nb);
        if (status.real() == double(mmp::EVAL_NO_ERROR))
        {
            cStreak = 0;
            for (unsigned i = 0; i < nb; ++i) out[i] = res[i].real();
            return;
        }
        if (status.real() != double(mmp::IF_FUNCT_ERROR) || ++cStreak < 64)
        {
            // Divergent group (Eval2 mode) or other parser error: scalar.
            for (unsigned i = 0; i < nb; ++i)
            {
                MPParserC::Cplx cv1[4] = { MPParserC::Cplx(vars[i*3+0], 0.0),
                                           MPParserC::Cplx(vars[i*3+1], 0.0),
                                           MPParserC::Cplx(vars[i*3+2], 0.0),
                                           MPParserC::Cplx(vars[i*3+0], vars[i*3+1]) };
                out[i] = p->Eval(cv1).real();
            }
            return;
        }
        // Streak limit reached: always-scalar below.
    }
    for (unsigned i = 0; i < nb; ++i)
    {
        MPParserC::Cplx cv[4] = { MPParserC::Cplx(vars[i*3+0], 0.0),
                                  MPParserC::Cplx(vars[i*3+1], 0.0),
                                  MPParserC::Cplx(vars[i*3+2], 0.0),
                                  MPParserC::Cplx(vars[i*3+0], vars[i*3+1]) };
        out[i] = p->Eval(cv).real();
    }
}

// Same non-finite -> 0 mapping as ImplicitSurface::field().
static inline double mappedField(double raw)
{
    return std::isfinite(raw) ? raw : 0.0;
}

// Clip [tMin,tMax] to an axis-aligned box (slab method); returns false when
// the ray misses it. Used to restrict implicit tracing to the model's
// sampling domain, matching what the mesher (and thus the viewer) covers.
static bool clipToBox(const Ray& ray, const Vec3& bmin, const Vec3& bmax,
                      double tMin, double tMax, double& tEnter, double& tExit)
{
    double t0 = tMin, t1 = tMax;
    for (int a = 0; a < 3; ++a)
    {
        const double o = (a == 0) ? ray.o.x : ((a == 1) ? ray.o.y : ray.o.z);
        const double d = (a == 0) ? ray.d.x : ((a == 1) ? ray.d.y : ray.d.z);
        const double lo = (a == 0) ? bmin.x : ((a == 1) ? bmin.y : bmin.z);
        const double hi = (a == 0) ? bmax.x : ((a == 1) ? bmax.y : bmax.z);
        if (std::fabs(d) < 1e-12)
        {
            if (o < lo || o > hi)
                return false;   // parallel and outside the slab
        }
        else
        {
            double ta = (lo - o) / d, tb = (hi - o) / d;
            if (ta > tb) std::swap(ta, tb);
            if (ta > t0) t0 = ta;
            if (tb < t1) t1 = tb;
            if (t0 >= t1)
                return false;
        }
    }
    tEnter = t0;
    tExit = t1;
    return tEnter < tExit;
}

// Batched gradient of an implicit field at the hit points: one 4-point
// stencil (p, p+hx, p+hy, p+hz) per hit ray in a single batch call, filling
// hit.normal (same formula as ImplicitSurface::gradient).
//
// Degenerate gradients (tangential contacts where the field touches zero
// without crossing it, e.g. product-form "thickened" surfaces at the seam
// of two merged sheets, or noise-level field variation) would normalize to
// garbage and shade as scattered dark specks. Those hits fall back to a
// viewer-facing normal, so thin/degenerate regions shade like the viewer's
// smoothed normals instead.
static void batchImplicitNormals(const CompiledSurface& cs,
                                 const std::vector<Ray>& rays,
                                 std::vector<Hit>& hits)
{
    std::vector<unsigned> idx;
    for (size_t i = 0; i < hits.size(); ++i)
        if (hits[i].found)
            idx.push_back(unsigned(i));
    if (idx.empty())
        return;
    std::vector<double> vars(idx.size() * 16), res(idx.size() * 4);
    for (size_t j = 0; j < idx.size(); ++j)
    {
        const Vec3 p = hits[idx[j]].pos;
        const double h = 1e-6 * (1.0 + p.length());
        double* v = &vars[j * 16];
        v[0]=p.x;   v[1]=p.y;   v[2]=p.z;   v[3]=cs.timeValue;
        v[4]=p.x+h; v[5]=p.y;   v[6]=p.z;   v[7]=cs.timeValue;
        v[8]=p.x;   v[9]=p.y+h; v[10]=p.z;  v[11]=cs.timeValue;
        v[12]=p.x;  v[13]=p.y;  v[14]=p.z+h; v[15]=cs.timeValue;
    }
    // 4 variable sets per ray (p, p+hx, p+hy, p+hz).
    evalBatchRaw(cs.implicitSurf->F, 4, vars, unsigned(idx.size()) * 4, &res[0]);
    for (size_t j = 0; j < idx.size(); ++j)
    {
        const size_t i = idx[j];
        const Vec3 p = hits[i].pos;
        const double h = 1e-6 * (1.0 + p.length());
        const double fx = res[j * 4 + 0];
        Vec3 g((res[j * 4 + 1] - fx) / h, (res[j * 4 + 2] - fx) / h, (res[j * 4 + 3] - fx) / h);
        const double gl = g.length();
        // gl*h is the field change across the stencil: when it is at noise
        // level (tangential/degenerate contact), the direction is meaningless.
        if (!(gl > 1e-12) || gl * h < 1e-9)
            hits[i].normal = -rays[i].d;   // viewer-facing fallback
        else
            hits[i].normal = g.normalized();
    }
}

// Batched fixed-step scan of a bounded or conditioned implicit surface.
// Mirrors the former traceImplicitScan: walk monotonically forward at a
// uniform step (thin sheets and sign dips cannot hide between samples),
// bisect sign changes, validate roots (only non-finite field values are
// rejected — the viewer's mesher renders every sign change as a surface,
// so jump discontinuities such as escape-time / indicator fields are
// accepted too) and honor the clipping condition.
static void batchScanImplicit(const CompiledSurface& cs,
                              std::vector<Ray>& rays, std::vector<Hit>& hits, int steps)
{
    const unsigned R = unsigned(rays.size());
    hits.assign(R, Hit());

    struct St
    {
        double tEnter = 0, tExit = 0, h = 0;
        int m = 0;               // next sample index (t = tEnter + m*h); m==0 seeds prevF
        double prevF = 0;        // mapped F at tEnter + (m-1)*h
        double bracketF = 0;     // f1 saved for the resume-after-rejected-root
        int bracketM = 0;
        int phase = PH_MARCH;
        double lo = 0, hi = 0, flo = 0;
        int biter = 0;
        // DE-aware sphere tracing state (cs.sphereTrace).
        double tCur = 0, tPrev = 0;
        int iter = 0;
    };
    // DE-aware sphere tracing (opt-in per surface): the ray advances by a
    // relaxed fraction of |F| — empty space is crossed in a few large steps
    // and the surface is reached geometrically fast. omega < 1 leaves margin
    // for fields that overestimate the distance; the hit threshold scales
    // with the bounding sphere. The iteration budget equals the fixed-step
    // scan's, so a miss never costs more than the uniform march, and sign
    // changes still bisect exactly as before.
    const double kSphereOmega = 0.5;
    // Max step as a fraction of the marched span: jump fields (|F| huge but
    // not a distance — escape-time indicators) must not leap over the whole
    // volume in one step.
    const double kSphereSpanFrac = 1.0 / 16.0;
    const double epsHit = std::max(1e-6, 1e-5 * cs.boundRadius);
    std::vector<St> st(R);
    for (unsigned i = 0; i < R; ++i)
    {
        double tEnter = 1e-4, tExit = 1e6;
        if (cs.hasBound &&
            !CompiledSurface::clipToSphere(rays[i], cs.boundCenter, cs.boundRadius,
                                           tEnter, tExit, tEnter, tExit))
        { st[i].phase = PH_MISS; continue; }
        if (cs.hasBox &&
            !clipToBox(rays[i], cs.boxMin, cs.boxMax, tEnter, tExit, tEnter, tExit))
        { st[i].phase = PH_MISS; continue; }
        if (rays[i].tMin > tEnter) tEnter = rays[i].tMin;
        st[i].tEnter = tEnter;
        st[i].tExit = tExit;
        st[i].h = (tExit - tEnter) / double(steps);
        st[i].tCur = tEnter;
        st[i].tPrev = tEnter;
        if (st[i].h <= 0)
            st[i].phase = PH_MISS;
    }

    std::vector<unsigned> active, condIdx;
    std::vector<double> vars, res, cvars, cres;
    active.reserve(R); vars.reserve(R * 4); res.reserve(R);

    for (;;)
    {
        active.clear();
        for (unsigned i = 0; i < R; ++i)
            if (st[i].phase == PH_MARCH || st[i].phase == PH_BISECT || st[i].phase == PH_VALIDATE)
                active.push_back(i);
        if (active.empty())
            break;

        vars.resize(active.size() * 4);
        for (size_t j = 0; j < active.size(); ++j)
        {
            const St& s = st[active[j]];
            // Sample points replicate the scalar marcher's float arithmetic
            // exactly: t0 = tEnter + i*h, t1 = t0 + h (a+(b+c) != a+b+c in
            // floating point, and ULP differences move hit points/normals).
            // Sphere tracing samples at its own adaptive position instead.
            const double t = (s.phase == PH_MARCH)
                             ? (cs.sphereTrace
                                    ? s.tCur
                                    : (s.m == 0 ? s.tEnter
                                                : (s.tEnter + double(s.m - 1) * s.h) + s.h))
                             : 0.5 * (s.lo + s.hi);   // bisection midpoint / root
            const Vec3 p = rays[active[j]].at(t);
            vars[j*4+0] = p.x; vars[j*4+1] = p.y; vars[j*4+2] = p.z; vars[j*4+3] = cs.timeValue;
        }
        res.resize(active.size());
        evalBatchRaw(cs.implicitSurf->F, 4, vars, unsigned(active.size()), &res[0]);

        condIdx.clear();
        for (size_t j = 0; j < active.size(); ++j)
        {
            St& s = st[active[j]];
            const double raw = res[j];
            if (s.phase == PH_MARCH)
            {
                if (cs.sphereTrace)
                {
                    const double f = mappedField(raw);
                    if (s.m == 0)
                    {
                        s.prevF = f;       // seed the bracket at tEnter
                        s.tPrev = s.tCur;
                        s.m = 1;
                        s.iter = 1;
                        continue;
                    }
                    if ((s.prevF > 0) != (f > 0))
                    {
                        // Sign change: bisect exactly as the uniform march.
                        s.lo = s.tPrev;
                        s.hi = s.tCur;
                        s.flo = s.prevF;
                        s.biter = 0;
                        s.bracketF = f;
                        s.phase = PH_BISECT;
                    }
                    else if (std::fabs(raw) < epsHit)
                    {
                        // Converged onto the surface (|F| ~ 0).
                        s.lo = s.hi = s.tCur;
                        if (cs.condition)
                            condIdx.push_back(unsigned(j));
                        else
                            s.phase = PH_HIT;
                    }
                    else
                    {
                        // Relaxed DE step clamped to [h, span/16]:
                        // - the floor h (the fixed-step scan's step) keeps at
                        //   least the uniform scan's coverage, so the march
                        //   never misses a surface the uniform scan finds and
                        //   never costs more than it (collapsing/indicator
                        //   fields degrade to the uniform march);
                        // - the ceiling stops jump fields from leaping over
                        //   the volume (|F| huge but not a distance).
                        double step = kSphereOmega * std::fabs(raw);
                        if (step < s.h) step = s.h;
                        const double hiStep = kSphereSpanFrac * (s.tExit - s.tEnter);
                        if (step > hiStep) step = hiStep;
                        if (s.tCur + step >= s.tExit)
                            s.phase = PH_MISS;   // left the volume without converging
                        else
                        {
                            s.tPrev = s.tCur;
                            s.tCur += step;
                            ++s.iter;
                            if (s.iter > steps)
                                s.phase = PH_MISS;
                        }
                    }
                    continue;
                }
                const double f = mappedField(raw);
                if (s.m == 0)
                {
                    s.prevF = f;      // seed the bracket at tEnter
                    s.m = 1;
                    continue;
                }
                if ((s.prevF > 0) != (f > 0))
                {
                    s.lo = s.tEnter + double(s.m - 1) * s.h;
                    s.hi = s.lo + s.h;   // scalar: t1 = t0 + h
                    s.flo = s.prevF;
                    s.biter = 0;
                    s.bracketM = s.m;
                    s.bracketF = f;
                    s.phase = PH_BISECT;
                }
                else
                {
                    s.prevF = f;
                    ++s.m;
                    if (s.m > steps)
                        s.phase = PH_MISS;
                }
            }
            else if (s.phase == PH_BISECT)
            {
                const double fm = mappedField(raw);
                const double mid = 0.5 * (s.lo + s.hi);
                if ((s.flo > 0) == (fm > 0)) { s.lo = mid; s.flo = fm; }
                else s.hi = mid;
                ++s.biter;
                if (s.hi - s.lo < 1e-9 || s.biter == 40)
                    s.phase = PH_VALIDATE;
            }
            else // PH_VALIDATE
            {
                // Viewer parity: MathMod's mesher (marching cubes) renders
                // every sign change as a surface, so a bracketed root is a
                // hit even when the field jumps across it — escape-time and
                // indicator fields (Mandelbulb_eval, Menger_Sponge_eval)
                // never approach zero at the surface. Only non-finite values
                // (NaN/Inf — true evaluation failures) are rejected.
                if (std::isfinite(raw))
                {
                    if (cs.condition)
                        condIdx.push_back(unsigned(j));
                    else
                        s.phase = PH_HIT;
                }
                else
                {
                    // Non-finite field: resume the scan past it.
                    if (cs.sphereTrace)
                    {
                        // Sphere mode: re-sample from the rejected root.
                        s.tPrev = s.hi;
                        s.tCur = s.hi;
                        s.prevF = s.bracketF;
                        s.phase = PH_MARCH;
                    }
                    else
                    {
                        s.prevF = s.bracketF;
                        s.m = s.bracketM + 1;
                        s.phase = (s.m > steps) ? PH_MISS : PH_MARCH;
                    }
                }
            }
        }

        if (!condIdx.empty())
        {
            cvars.resize(condIdx.size() * 6);
            for (size_t j = 0; j < condIdx.size(); ++j)
            {
                const St& s = st[active[condIdx[j]]];
                const Vec3 p = rays[active[condIdx[j]]].at(0.5 * (s.lo + s.hi));
                cvars[j*6+0] = p.x; cvars[j*6+1] = p.y; cvars[j*6+2] = p.z;
                cvars[j*6+3] = 0;   cvars[j*6+4] = 0;   cvars[j*6+5] = cs.timeValue;
            }
            cres.resize(condIdx.size());
            evalBatchRaw(cs.condition, 6, cvars, unsigned(condIdx.size()), &cres[0]);
            for (size_t j = 0; j < condIdx.size(); ++j)
            {
                St& s = st[active[condIdx[j]]];
                const double c = cres[j];
                // Accept per the mask: pass-roots need bit0, fail-roots bit1
                // (the viewer draws both blocks by default).
                const bool pass = std::isfinite(c) && c > 0.5;
                const bool accept = pass ? ((cs.cndAccept & 1u) != 0)
                                         : ((cs.cndAccept & 2u) != 0);
                if (accept)
                    s.phase = PH_HIT;
                else
                {
                    s.prevF = s.bracketF;
                    s.m = s.bracketM + 1;
                    s.phase = (s.m > steps) ? PH_MISS : PH_MARCH;
                }
            }
        }
    }

    for (unsigned i = 0; i < R; ++i)
        if (st[i].phase == PH_HIT)
        {
            Hit h;
            h.found = true;
            h.t = 0.5 * (st[i].lo + st[i].hi);
            h.pos = rays[i].at(h.t);
            hits[i] = h;
        }
    batchImplicitNormals(cs, rays, hits);
}

// Batched Newton march of an unbounded implicit surface (no bound, no
// condition). Mirrors the former traceImplicit Newton path: step by
// |F|/|grad.dir|, bisect bracketed crossings (48 iterations), validate
// roots. The 4-point gradient stencil rides along in the same batch.
static void batchNewtonImplicit(const CompiledSurface& cs,
                                std::vector<Ray>& rays, std::vector<Hit>& hits,
                                int maxSteps, double threshold)
{
    const unsigned R = unsigned(rays.size());
    hits.assign(R, Hit());

    struct St
    {
        double t = 1e-4, prevT = 1e-4;   // tMin / tMax = 1e-4 / 1e6 (no sphere here)
        double tExit = 1e6;              // tightened by the domain box when set
        double f = 0;                    // mapped F at t (kept for the bracket test)
        int steps = 0;                   // completed outer march iterations
        int phase = PH_MARCH;
        double lo = 0, hi = 0, flo = 0;
        int biter = 0;
        double hitT = 0;
    };
    std::vector<St> st(R);
    for (unsigned i = 0; i < R; ++i)
    {
        st[i].t = rays[i].tMin;
        if (cs.hasBox &&
            !clipToBox(rays[i], cs.boxMin, cs.boxMax, st[i].t, 1e6, st[i].t, st[i].tExit))
        {
            st[i].phase = PH_MISS;
        }
        else
        {
            st[i].prevT = st[i].t;
        }
    }

    std::vector<unsigned> active, off;
    std::vector<double> vars, res;
    active.reserve(R); off.reserve(R);

    for (;;)
    {
        active.clear();
        for (unsigned i = 0; i < R; ++i)
            if (st[i].phase == PH_MARCH || st[i].phase == PH_FNOW ||
                st[i].phase == PH_BISECT || st[i].phase == PH_VALIDATE)
                active.push_back(i);
        if (active.empty())
            break;

        // Layout: MARCH rays contribute a 4-point stencil (4 sets of 4
        // values), the other phases a single field value.
        off.resize(active.size());
        unsigned slot = 0;
        vars.clear();
        for (size_t j = 0; j < active.size(); ++j)
        {
            St& s = st[active[j]];
            off[j] = slot;
            const double t = (s.phase == PH_BISECT || s.phase == PH_VALIDATE)
                             ? 0.5 * (s.lo + s.hi) : s.t;
            const Vec3 p = rays[active[j]].at(t);
            const unsigned base = slot * 4;
            if (s.phase == PH_MARCH)
            {
                const double h = 1e-6 * (1.0 + p.length());
                vars.resize(base + 16);
                double* v = &vars[base];
                v[0]=p.x;   v[1]=p.y;   v[2]=p.z;   v[3]=cs.timeValue;
                v[4]=p.x+h; v[5]=p.y;   v[6]=p.z;   v[7]=cs.timeValue;
                v[8]=p.x;   v[9]=p.y+h; v[10]=p.z;  v[11]=cs.timeValue;
                v[12]=p.x;  v[13]=p.y;  v[14]=p.z+h; v[15]=cs.timeValue;
                slot += 4;
            }
            else
            {
                vars.resize(base + 4);
                vars[base+0] = p.x; vars[base+1] = p.y; vars[base+2] = p.z; vars[base+3] = cs.timeValue;
                slot += 1;
            }
        }
        res.assign(slot, 0.0);
        evalBatchRaw(cs.implicitSurf->F, 4, vars, slot, &res[0]);

        for (size_t j = 0; j < active.size(); ++j)
        {
            St& s = st[active[j]];
            if (s.phase == PH_MARCH)
            {
                const double fx = res[off[j]];
                const double f = mappedField(fx);
                s.f = f;
                if (std::fabs(f) < threshold)
                { s.hitT = s.t; s.phase = PH_HIT; continue; }
                const Vec3 p = rays[active[j]].at(s.t);
                const double h = 1e-6 * (1.0 + p.length());
                Vec3 g((res[off[j]+1] - fx) / h, (res[off[j]+2] - fx) / h, (res[off[j]+3] - fx) / h);
                const double denom = std::fabs(g.dot(rays[active[j]].d));
                const double dist = std::fabs(f) / std::max(denom, 1e-9);
                s.t += clampd(dist, 1e-6, 2.0);
                if (s.t > s.tExit) { s.phase = PH_MISS; continue; }
                s.phase = PH_FNOW;
            }
            else if (s.phase == PH_FNOW)
            {
                const double fNow = mappedField(res[off[j]]);
                if ((s.f > 0) != (fNow > 0))
                {
                    s.lo = s.prevT; s.hi = s.t; s.flo = s.f; s.biter = 0;
                    s.phase = PH_BISECT;
                }
                else
                {
                    s.prevT = s.t;
                    // One outer iteration completed; the scalar loop capped
                    // at maxSteps iterations.
                    s.phase = (++s.steps >= maxSteps) ? PH_MISS : PH_MARCH;
                }
            }
            else if (s.phase == PH_BISECT)
            {
                const double fm = mappedField(res[off[j]]);
                const double mid = 0.5 * (s.lo + s.hi);
                if ((s.flo > 0) == (fm > 0)) { s.lo = mid; s.flo = fm; }
                else s.hi = mid;
                ++s.biter;
                if (s.hi - s.lo < 1e-9 || s.biter == 48)
                    s.phase = PH_VALIDATE;
            }
            else // PH_VALIDATE (no condition on this path)
            {
                // Viewer parity: accept bracketed sign-change roots even when
                // the field jumps across them (escape-time / indicator
                // fields); reject only non-finite values.
                if (std::isfinite(res[off[j]]))
                { s.hitT = 0.5 * (s.lo + s.hi); s.phase = PH_HIT; }
                else
                {
                    s.prevT = s.t;
                    s.phase = (++s.steps >= maxSteps) ? PH_MISS : PH_MARCH;
                }
            }
        }
    }

    for (unsigned i = 0; i < R; ++i)
        if (st[i].phase == PH_HIT)
        {
            Hit h;
            h.found = true;
            h.t = st[i].hitT;
            h.pos = rays[i].at(h.t);
            hits[i] = h;
        }
    batchImplicitNormals(cs, rays, hits);
}

// Batched sphere-trace march of parametric surfaces. Mirrors the former
// traceParametric: clip to the surface bounding sphere, sphere-trace against
// the distance-to-surface estimator (coarse grid scan + Gauss-Newton
// refinement), honor the clipping condition. The Gauss-Newton iterations of
// all active rays run in lockstep: the 5-point central-difference stencil of
// each ray (S, u±h, v±h) rides in one batch call per coordinate parser.
//
// An unsigned-distance sphere tracer has a structural failure at folds and
// grazing angles: the ray can step from just in front of a sheet to just
// behind it without ever landing inside the acceptance shell (dist < thr),
// and once behind, the distance grows again, so the ray marches on to tExit
// — a black dropout (SinusPar's ridge; the folds near Lifted_Domain_
// Coloring's rim). Two mechanisms fix this:
//
//  1. Signed-crossing bracketing. At every sample we keep the signed height
//     of the ray above the tangent plane at its nearest point,
//     s = (p - S)·normalize(Su×Sv). A sign flip between consecutive samples
//     while BOTH are close to the surface (within ~8 pixel footprints) means
//     the step crossed the sheet; the crossing is then resolved by batched
//     bisection on t with the (u,v) seed warm-started from the endpoints.
//     This gives a guaranteed surface landing at grazing angles and folds —
//     the same trick batchScanImplicit already uses for its sign changes.
//
//  2. Warm-started refinement. The coarse grid scan (now stride 1 — every
//     sample point) seeds Gauss-Newton; for rays that are close but did not
//     hit, a second Gauss-Newton pass re-runs from the PREVIOUS sample's
//     converged (u,v) and the better result is kept. A ray skimming a fold
//     then keeps tracking the sheet it is on instead of being thrown into a
//     distant local minimum by the grid seed.
// Coverage radius multiplier (in pixels) for the parametric marcher's hit
// acceptance. See the thrI comment in marchParametricFallback.
static constexpr double kCoveragePx = 2.5;

// Sphere-trace marcher over the unsigned distance min |S(u,v) - p|. Runs
// as the fallback of batchTraceParametric below: rays the Newton solver
// already placed (hits[a].found) are skipped, everything else — true
// near-misses kept by the footprint acceptance, pathological poles, CND
// stepping — is handled exactly as before.
static void marchParametricFallback(const CompiledSurface& cs,
                                    std::vector<Ray>& rays, std::vector<Hit>& hits,
                                    int maxSteps, double threshold, double footPerT)
{
    const ParametricSurface& ps = *cs.paramSurf;
    const unsigned R = unsigned(rays.size());

    struct St
    {
        double tEnter = 0, tExit = 0, clipStep = 0;
        double t = 0;
        int steps = 0;
        bool marching = true;
        double bu = 0, bv = 0;   // Gauss-Newton state
        double dist = 0;
        // Signed-crossing bracket state (previous march sample).
        bool havePrev = false;
        double tPrev = 0, sPrev = 0, distPrev = 0;
        double uPrev = 0, vPrev = 0;
    };
    std::vector<St> st(R);
    for (unsigned i = 0; i < R; ++i)
    {
        if (hits[i].found)   // placed by the Newton solver above
            continue;
        // Bounding-sphere clip (same as the scalar marcher).
        const Vec3 oc = rays[i].o - ps.bCenter;
        const double b = oc.dot(rays[i].d);
        const double c = oc.dot(oc) - ps.bRadius * ps.bRadius;
        const double disc = b * b - c;
        if (disc < 0)
            continue;
        const double sq = std::sqrt(disc);
        double t0 = -b - sq, t1 = -b + sq;
        if (t1 < t0) std::swap(t0, t1);
        st[i].tEnter = std::max(rays[i].tMin, t0);
        st[i].tExit = std::min(1e6, t1);
        if (st[i].tEnter >= st[i].tExit)
            continue;
        st[i].clipStep = (st[i].tExit - st[i].tEnter) * 0.005;
        st[i].t = st[i].tEnter;
        st[i].marching = true;
    }

    const double spanUV = std::max(ps.u1 - ps.u0, ps.v1 - ps.v0);
    // Domain-relative stencil: an absolute h straddles sharp poles on small
    // domains and over-smooths curvature on large ones.
    const double h = std::max(1e-7, 1e-6 * spanUV);
    const double maxStep = spanUV * 0.25;
    // Acceptance radius: at least bRadius*1e-3 (Gauss-Newton stalls above an
    // absolute floor on steep geometry), and at least one pixel's footprint
    // at the ray's current distance — sub-pixel slivers otherwise alternate
    // hit/miss per pixel. The hit position snaps to the surface point, so
    // the extra radius only fills coverage gaps.
    const double thrBase = std::max(threshold, ps.bRadius * 1e-3);

    std::vector<unsigned> active, gn, condIdx, brkPos;
    std::vector<double> bu, bv, vars, resX, resY, resZ, cvars, cres;
    std::vector<Vec3> suP(R), svP(R);   // last GN stencil tangents, per ray
    active.reserve(R); gn.reserve(R);
    bu.assign(R, 0); bv.assign(R, 0);

    // --- batched Gauss-Newton over idx (ray indices), seeds/values in the
    // parallel arrays UUs/VVs (updated in place). st[a].t gives the ray point.
    auto runGN = [&](const std::vector<unsigned>& idx,
                     std::vector<double>& UUs, std::vector<double>& VVs, int maxIter)
    {
        std::vector<bool> done(idx.size(), false);
        for (int iter = 0; iter < maxIter; ++iter)
        {
            gn.clear();
            for (size_t j = 0; j < idx.size(); ++j)
                if (!done[j]) gn.push_back(unsigned(j));
            if (gn.empty())
                break;

            vars.resize(gn.size() * 15);
            for (size_t jj = 0; jj < gn.size(); ++jj)
            {
                const double U = UUs[gn[jj]], V = VVs[gn[jj]];
                double* v = &vars[jj * 15];
                v[0]=U;     v[1]=V;     v[2]=cs.timeValue;
                v[3]=U+h;   v[4]=V;     v[5]=cs.timeValue;
                v[6]=U-h;   v[7]=V;     v[8]=cs.timeValue;
                v[9]=U;     v[10]=V+h;  v[11]=cs.timeValue;
                v[12]=U;    v[13]=V-h;  v[14]=cs.timeValue;
            }
            resX.resize(gn.size() * 5); resY.resize(gn.size() * 5); resZ.resize(gn.size() * 5);
            // 5 variable sets per ray (S, u±h, v±h) — the batch count is the
            // number of SETS, not the number of rays.
            evalSurfBatch(ps, 0, vars, unsigned(gn.size()) * 5, &resX[0]);
            evalSurfBatch(ps, 1, vars, unsigned(gn.size()) * 5, &resY[0]);
            evalSurfBatch(ps, 2, vars, unsigned(gn.size()) * 5, &resZ[0]);

            for (size_t jj = 0; jj < gn.size(); ++jj)
            {
                const size_t j = gn[jj];
                const size_t a = idx[j];
                const Vec3 p = rays[a].at(st[a].t);
                const Vec3 S(resX[jj*5], resY[jj*5], resZ[jj*5]);
                const Vec3 r = S - p;
                const Vec3 Su((resX[jj*5+1] - resX[jj*5+2]) * (1.0 / (2 * h)),
                              (resY[jj*5+1] - resY[jj*5+2]) * (1.0 / (2 * h)),
                              (resZ[jj*5+1] - resZ[jj*5+2]) * (1.0 / (2 * h)));
                const Vec3 Sv((resX[jj*5+3] - resX[jj*5+4]) * (1.0 / (2 * h)),
                              (resY[jj*5+3] - resY[jj*5+4]) * (1.0 / (2 * h)),
                              (resZ[jj*5+3] - resZ[jj*5+4]) * (1.0 / (2 * h)));
                suP[a] = Su; svP[a] = Sv;
                const double aa = Su.dot(Su), bb = Su.dot(Sv), cc = Sv.dot(Sv);
                const double drU = Su.dot(r), drV = Sv.dot(r);
                const double det = aa * cc - bb * bb;
                if (std::fabs(det) < 1e-14)
                {
                    // Degenerate Jacobian (surface folds onto itself at
                    // tips/folds): take a steepest-descent step instead of
                    // freezing the ray there — frozen rays miss the surface.
                    const double g = std::sqrt(drU * drU + drV * drV);
                    if (g > 1e-15)
                    {
                        const double L = 0.5 * maxStep / g;
                        UUs[j] = clampd(UUs[j] - drU * L, ps.u0, ps.u1);
                        VVs[j] = clampd(VVs[j] - drV * L, ps.v0, ps.v1);
                    }
                    continue;
                }
                double du = (-drU * cc + bb * drV) / det;
                double dv = (bb * drU - aa * drV) / det;
                du = clampd(du, -maxStep, maxStep);
                dv = clampd(dv, -maxStep, maxStep);
                UUs[j] = clampd(UUs[j] + du, ps.u0, ps.u1);
                VVs[j] = clampd(VVs[j] + dv, ps.v0, ps.v1);
                if (std::fabs(du) + std::fabs(dv) < 1e-10)
                    done[j] = true;
            }
        }
    };

    // Evaluate S at (UUs,VVs) for idx rays at their current st[a].t.
    auto evalAt = [&](const std::vector<unsigned>& idx,
                      const std::vector<double>& UUs, const std::vector<double>& VVs,
                      std::vector<double>& outDist, std::vector<Vec3>& outS)
    {
        vars.resize(idx.size() * 3);
        for (size_t j = 0; j < idx.size(); ++j)
        {
            vars[j*3+0] = UUs[j]; vars[j*3+1] = VVs[j]; vars[j*3+2] = cs.timeValue;
        }
        resX.resize(idx.size()); resY.resize(idx.size()); resZ.resize(idx.size());
        evalSurfBatch(ps, 0, vars, unsigned(idx.size()), &resX[0]);
        evalSurfBatch(ps, 1, vars, unsigned(idx.size()), &resY[0]);
        evalSurfBatch(ps, 2, vars, unsigned(idx.size()), &resZ[0]);
        outDist.resize(idx.size());
        outS.resize(idx.size());
        for (size_t j = 0; j < idx.size(); ++j)
        {
            const Vec3 S(resX[j], resY[j], resZ[j]);
            outS[j] = S;
            outDist[j] = (S - rays[idx[j]].at(st[idx[j]].t)).length();
        }
    };

    // Same, plus the signed height of the ray point above the tangent plane
    // at (UUs,VVs): s = (p - S)·normalize(Su×Sv). A degenerate tangent keeps
    // the previous sign so degeneracy cannot fake a crossing.
    auto evalSigned = [&](const std::vector<unsigned>& idx,
                          const std::vector<double>& UUs, const std::vector<double>& VVs,
                          std::vector<double>& outDist, std::vector<double>& outSgn)
    {
        vars.resize(idx.size() * 15);
        for (size_t j = 0; j < idx.size(); ++j)
        {
            const double U = UUs[j], V = VVs[j];
            double* v = &vars[j * 15];
            v[0]=U;     v[1]=V;     v[2]=cs.timeValue;
            v[3]=U+h;   v[4]=V;     v[5]=cs.timeValue;
            v[6]=U-h;   v[7]=V;     v[8]=cs.timeValue;
            v[9]=U;     v[10]=V+h;  v[11]=cs.timeValue;
            v[12]=U;    v[13]=V-h;  v[14]=cs.timeValue;
        }
        resX.resize(idx.size() * 5); resY.resize(idx.size() * 5); resZ.resize(idx.size() * 5);
        evalSurfBatch(ps, 0, vars, unsigned(idx.size()) * 5, &resX[0]);
        evalSurfBatch(ps, 1, vars, unsigned(idx.size()) * 5, &resY[0]);
        evalSurfBatch(ps, 2, vars, unsigned(idx.size()) * 5, &resZ[0]);
        outDist.resize(idx.size());
        outSgn.resize(idx.size());
        for (size_t j = 0; j < idx.size(); ++j)
        {
            const size_t a = idx[j];
            const Vec3 p = rays[a].at(st[a].t);
            const Vec3 S(resX[j*5], resY[j*5], resZ[j*5]);
            outDist[j] = (S - p).length();
            const Vec3 Su((resX[j*5+1] - resX[j*5+2]) * (1.0 / (2 * h)),
                          (resY[j*5+1] - resY[j*5+2]) * (1.0 / (2 * h)),
                          (resZ[j*5+1] - resZ[j*5+2]) * (1.0 / (2 * h)));
            const Vec3 Sv((resX[j*5+3] - resX[j*5+4]) * (1.0 / (2 * h)),
                          (resY[j*5+3] - resY[j*5+4]) * (1.0 / (2 * h)),
                          (resZ[j*5+3] - resZ[j*5+4]) * (1.0 / (2 * h)));
            const Vec3 n = Su.cross(Sv);
            const double nl2 = n.length();
            outSgn[j] = (std::isfinite(nl2) && nl2 >= 1e-12)
                        ? (p - S).dot(n * (1.0 / nl2))
                        : (st[a].havePrev ? st[a].sPrev : 1.0);
        }
    };

    for (;;)
    {
        active.clear();
        for (unsigned i = 0; i < R; ++i)
            if (st[i].marching)
                active.push_back(i);
        if (active.empty())
            break;

        // --- coarse grid scan for a starting (u,v) per ray (every point) --
        for (size_t j = 0; j < active.size(); ++j)
        {
            const size_t a = active[j];
            const Vec3 p = rays[a].at(st[a].t);
            const int stride = 1;
            double bestD2 = std::numeric_limits<double>::max();
            bu[a] = ps.su[0]; bv[a] = ps.sv[0];
            for (int gi = 0; gi < ps.nu; gi += stride)
                for (int gj = 0; gj < ps.nv; gj += stride)
                {
                    const size_t k = size_t(gi) * ps.nv + gj;
                    const Vec3 d = ps.pts[k] - p;
                    const double d2 = d.dot(d);
                    if (d2 < bestD2) { bestD2 = d2; bu[a] = ps.su[k]; bv[a] = ps.sv[k]; }
                }
        }

        // --- Gauss-Newton pass A (grid seed) -------------------------------
        std::vector<double> uA(active.size()), vA(active.size());
        for (size_t j = 0; j < active.size(); ++j)
        { uA[j] = bu[active[j]]; vA[j] = bv[active[j]]; }
        runGN(active, uA, vA, 20);

        std::vector<double> distA; std::vector<Vec3> SA;
        evalAt(active, uA, vA, distA, SA);
        for (size_t j = 0; j < active.size(); ++j)
        { bu[active[j]] = uA[j]; bv[active[j]] = vA[j]; }

        // NOTE: a warm-start Gauss-Newton pass (re-running the refinement from
        // the previous sample's converged (u,v) for close-but-missed rays) was
        // measured to be redundant once the signed-crossing bracketing exists:
        // it fixed ~0.02% of pixels for +30% render time, because the bracket
        // already catches crossings whose nearest-point tracking jumped sheets.
        // Kept out for speed; the uPrev/vPrev state below still seeds the
        // bisection midpoints.

        // --- per-ray decision ----------------------------------------------
        condIdx.clear(); brkPos.clear();
        struct Brk
        {
            double tA, sA, tB, sB, uA, vA, uB, vB;
            bool failed;
            // Best (closest-approach) midpoint seen during bisection — the
            // coverage check at finalize judges THIS point, not the interval
            // midpoints: on a long bracket the early midpoints are legitimately
            // far from the surface (the crossing sits at one end), so a
            // per-round distance guard would reject real crossings.
            bool hasBest;
            double bestDist, bestT, bestU, bestV;
        };
        std::vector<Brk> brks;
        for (size_t j = 0; j < active.size(); ++j)
        {
            const size_t a = active[j];
            const double dist = distA[j];
            st[a].dist = dist;
            // Coverage radius: the pixel footprint scaled by kCoveragePx.
            // Sub-pixel-thin features (domain-border slivers, near-singular
            // needle tips) otherwise leave rays passing a couple of pixels
            // away rendering black — the jagged chips/notches at borders and
            // singularity extremities. The factor trades a slight silhouette
            // fattening for solid, mesh-like edges.
            const double thrI = std::max(thrBase, kCoveragePx * footPerT * st[a].t);

            // Signed height at the current sample (tangents from the last
            // GN stencil of the adopted pass).
            const Vec3 n = suP[a].cross(svP[a]);
            const double nl2 = n.length();
            double sgn;
            if (std::isfinite(nl2) && nl2 >= 1e-12)
                sgn = (rays[a].at(st[a].t) - SA[j]).dot(n * (1.0 / nl2));
            else
                sgn = st[a].havePrev ? st[a].sPrev : 1.0;

            if (dist < thrI)
            {
                if (cs.condition)
                    condIdx.push_back(unsigned(j));
                else
                {
                    // Snap the hit position to the SURFACE point, not the ray
                    // point: near needle-thin tips the march step can jump
                    // past the surface while still within the acceptance
                    // radius — recording the ray point then places the hit in
                    // empty space.
                    Hit hh;
                    hh.found = true; hh.t = st[a].t; hh.pos = SA[j];
                    hh.u = bu[a]; hh.v = bv[a];
                    hits[a] = hh;
                    st[a].marching = false;
                }
                continue;
            }

            // Crossing bracket: ANY sign flip of the signed tangent-plane
            // height. Distance guards at the trigger are wrong: sphere
            // tracing takes a legitimate huge step across empty space and can
            // land arbitrarily far past a thin sheet (landing distance ~
            // 0.9 * pre-step distance), so neither endpoint is guaranteed
            // close. Sign flips are rare on clean approaches (s keeps one
            // sign), and brackets that are not real crossings are rejected
            // cheaply at finalize by the coverage check.
            // Same-sheet guard: a sign flip only counts as a crossing when
            // nearest(p) stayed on the same local sheet. When the ray moves
            // past one fold (ridge) toward another (corner slope), the grid
            // scan can jump (u,v) across sheets and the tangent-plane height
            // flips sign without the ray having crossed anything — bracketing
            // that fake flip spawns a bogus bisection and the failed-bracket
            // resume then skips past the true surface (contour cracks).
            const double duv = std::hypot(bu[a] - st[a].uPrev,
                                          bv[a] - st[a].vPrev);
            const double cellUV = spanUV / double(std::max(1, std::min(ps.nu, ps.nv) - 1));
            if (st[a].havePrev && st[a].sPrev * sgn <= 0.0 &&
                duv < 2.5 * cellUV)
            {
                Brk bk;
                bk.tA = st[a].tPrev; bk.sA = st[a].sPrev;
                bk.tB = st[a].t;     bk.sB = sgn;
                bk.uA = st[a].uPrev; bk.vA = st[a].vPrev;
                bk.uB = bu[a];       bk.vB = bv[a];
                bk.failed = false;
                bk.hasBest = false;
                bk.bestDist = 0; bk.bestT = 0; bk.bestU = 0; bk.bestV = 0;
                brkPos.push_back(unsigned(j));
                brks.push_back(bk);
                continue;
            }

            // Plain miss: remember the state, step.
            st[a].havePrev = true;
            st[a].tPrev = st[a].t;
            st[a].sPrev = sgn;
            st[a].distPrev = dist;
            st[a].uPrev = bu[a]; st[a].vPrev = bv[a];
            st[a].t += std::max(dist * 0.9, 1e-6);
            if (st[a].t > st[a].tExit)
                st[a].marching = false;
        }

        // --- resolve crossing brackets by batched bisection ----------------
        if (!brkPos.empty())
        {
            std::vector<double> bU(brks.size()), bV(brks.size());
            for (size_t j = 0; j < brks.size(); ++j)
            {
                bU[j] = 0.5 * (brks[j].uA + brks[j].uB);
                bV[j] = 0.5 * (brks[j].vA + brks[j].vB);
            }
            for (int round = 0; round < 12; ++round)
            {
                std::vector<unsigned> liveRays;
                std::vector<double> lU, lV;
                std::vector<size_t> liveJ;
                for (size_t j = 0; j < brks.size(); ++j)
                {
                    if (brks[j].failed)
                        continue;
                    const size_t a = active[brkPos[j]];
                    st[a].t = 0.5 * (brks[j].tA + brks[j].tB);
                    liveJ.push_back(j);
                    liveRays.push_back(unsigned(a));
                    lU.push_back(bU[j]); lV.push_back(bV[j]);
                }
                if (liveRays.empty())
                    break;
                // Snap the seed onto the surface at the midpoint before
                // reading its side, so a coarse (u,v) midpoint cannot drift
                // off a steep sheet.
                runGN(liveRays, lU, lV, 8);
                std::vector<double> mDist, mSgn;
                evalSigned(liveRays, lU, lV, mDist, mSgn);
                for (size_t jj = 0; jj < liveJ.size(); ++jj)
                {
                    const size_t j = liveJ[jj];
                    Brk& bk = brks[j];
                    const double tM = 0.5 * (bk.tA + bk.tB);
                    if (std::isfinite(mDist[jj]) &&
                        (!bk.hasBest || mDist[jj] < bk.bestDist))
                    {
                        bk.hasBest = true;
                        bk.bestDist = mDist[jj];
                        bk.bestT = tM; bk.bestU = lU[jj]; bk.bestV = lV[jj];
                    }
                    if (bk.sA * mSgn[jj] <= 0.0)
                    {
                        bk.tB = tM;
                        bk.sB = mSgn[jj];
                        bk.uB = lU[jj]; bk.vB = lV[jj];
                    }
                    else
                    {
                        bk.tA = tM;
                        bk.sA = mSgn[jj];
                        bk.uA = lU[jj]; bk.vA = lV[jj];
                    }
                }
            }
            // Finalize: record hits (or resume marching on failure).
            for (size_t j = 0; j < brks.size(); ++j)
            {
                const size_t a = active[brkPos[j]];
                // Coverage check at the closest-approach midpoint: accept the
                // bracket as a hit only if the ray came within the pixel's
                // coverage of the surface there.
                if (!brks[j].failed &&
                    (!brks[j].hasBest ||
                     brks[j].bestDist > std::max(3.0 * thrBase,
                                                 4.0 * footPerT * brks[j].bestT)))
                    brks[j].failed = true;
                if (brks[j].failed)
                {
                    // Do NOT teleport to tB: the bracket may have been bogus
                    // (sheet-to-sheet nearest jump) or the midpoint GN left
                    // bestDist unconverged, and tB can sit behind the true
                    // surface — resuming from there skips it (black crack).
                    // Advance conservatively from the last clean sample
                    // instead and restart bracket tracking.
                    st[a].t = st[a].tPrev + std::max(st[a].distPrev * 0.45, 1e-5);
                    st[a].havePrev = false;
                    if (st[a].t > st[a].tExit)
                        st[a].marching = false;
                    continue;
                }
                st[a].t = brks[j].bestT;
                const double uH = brks[j].bestU;
                const double vH = brks[j].bestV;
                std::vector<unsigned> one(1, unsigned(a));
                std::vector<double> oU(1, uH), oV(1, vH);
                std::vector<double> d1; std::vector<Vec3> s1;
                evalAt(one, oU, oV, d1, s1);
                bu[a] = uH; bv[a] = vH;
                if (cs.condition)
                {
                    cvars.resize(6);
                    cvars[0] = rays[a].at(st[a].t).x;
                    cvars[1] = rays[a].at(st[a].t).y;
                    cvars[2] = rays[a].at(st[a].t).z;
                    cvars[3] = uH; cvars[4] = vH; cvars[5] = cs.timeValue;
                    cres.resize(1);
                    evalBatchRaw(cs.condition, 6, cvars, 1, &cres[0]);
                    const double c = cres[0];
                    const bool pass = std::isfinite(c) && c > 0.5;
                    const bool accept = pass ? ((cs.cndAccept & 1u) != 0)
                                             : ((cs.cndAccept & 2u) != 0);
                    if (accept)
                    {
                        Hit hh;
                        hh.found = true; hh.t = st[a].t; hh.pos = s1[0];
                        hh.u = uH; hh.v = vH;
                        hits[a] = hh;
                        st[a].marching = false;
                    }
                    else
                    {
                        st[a].havePrev = false;   // restart bracket tracking
                        st[a].t += std::max(d1[0] + st[a].clipStep, st[a].clipStep);
                        if (st[a].t > st[a].tExit)
                            st[a].marching = false;
                    }
                }
                else
                {
                    Hit hh;
                    hh.found = true; hh.t = st[a].t; hh.pos = s1[0];
                    hh.u = uH; hh.v = vH;
                    hits[a] = hh;
                    st[a].marching = false;
                }
            }
        }

        // --- clipping condition on close hits -------------------------------
        if (!condIdx.empty())
        {
            cvars.resize(condIdx.size() * 6);
            for (size_t j = 0; j < condIdx.size(); ++j)
            {
                const size_t a = active[condIdx[j]];
                cvars[j*6+0] = rays[a].at(st[a].t).x;
                cvars[j*6+1] = rays[a].at(st[a].t).y;
                cvars[j*6+2] = rays[a].at(st[a].t).z;
                cvars[j*6+3] = bu[a]; cvars[j*6+4] = bv[a]; cvars[j*6+5] = cs.timeValue;
            }
            cres.resize(condIdx.size());
            evalBatchRaw(cs.condition, 6, cvars, unsigned(condIdx.size()), &cres[0]);
            for (size_t j = 0; j < condIdx.size(); ++j)
            {
                const size_t a = active[condIdx[j]];
                const double c = cres[j];
                // Accept per the mask (see batchScanImplicit).
                const bool pass = std::isfinite(c) && c > 0.5;
                const bool accept = pass ? ((cs.cndAccept & 1u) != 0)
                                         : ((cs.cndAccept & 2u) != 0);
                if (accept)
                {
                    Hit hh;
                    hh.found = true; hh.t = st[a].t; hh.pos = rays[a].at(st[a].t);
                    hh.u = bu[a]; hh.v = bv[a];
                    hits[a] = hh;
                    st[a].marching = false;
                }
                else
                {
                    // Rejected by the CND mask: step forward and keep looking.
                    st[a].havePrev = false;
                    st[a].t += std::max(st[a].dist + st[a].clipStep, st[a].clipStep);
                    if (st[a].t > st[a].tExit)
                        st[a].marching = false;
                }
            }
        }

        // --- step accounting (the scalar loop capped at maxSteps) -----------
        for (size_t j = 0; j < active.size(); ++j)
        {
            const size_t a = active[j];
            if (st[a].marching && ++st[a].steps >= maxSteps)
                st[a].marching = false;
        }
    }

    // Batched normals: 4-point (u±h, v±h) stencil per hit ray, per parser.
    std::vector<unsigned> hitIdx;
    for (unsigned i = 0; i < R; ++i)
        if (hits[i].found) hitIdx.push_back(i);
    if (!hitIdx.empty())
    {
        std::vector<double> nvars(hitIdx.size() * 12);
        std::vector<double> nx(hitIdx.size() * 4), ny(hitIdx.size() * 4), nz(hitIdx.size() * 4);
        for (size_t j = 0; j < hitIdx.size(); ++j)
        {
            const double u = hits[hitIdx[j]].u, v = hits[hitIdx[j]].v;
            double* vv = &nvars[j * 12];
            vv[0]=u+h;   vv[1]=v;     vv[2]=cs.timeValue;
            vv[3]=u-h;   vv[4]=v;     vv[5]=cs.timeValue;
            vv[6]=u;     vv[7]=v+h;   vv[8]=cs.timeValue;
            vv[9]=u;     vv[10]=v-h;  vv[11]=cs.timeValue;
        }
        // 4 variable sets per ray (u±h, v±h).
        evalSurfBatch(ps, 0, nvars, unsigned(hitIdx.size()) * 4, &nx[0]);
        evalSurfBatch(ps, 1, nvars, unsigned(hitIdx.size()) * 4, &ny[0]);
        evalSurfBatch(ps, 2, nvars, unsigned(hitIdx.size()) * 4, &nz[0]);
        // Sanitize the samples: right at a pole/zero the model formulas can
        // evaluate to +/-inf or NaN (complex division overflow). One
        // non-finite sample would poison the finite-difference normal to
        // NaN — and NaN pixels render black. Map non-finite samples to 0:
        // the difference stays large but finite.
        for (size_t k = 0; k < nx.size(); ++k)
        {
            if (!std::isfinite(nx[k])) nx[k] = 0;
            if (!std::isfinite(ny[k])) ny[k] = 0;
            if (!std::isfinite(nz[k])) nz[k] = 0;
        }
        for (size_t j = 0; j < hitIdx.size(); ++j)
        {
            const Vec3 Su((nx[j*4+0] - nx[j*4+1]) * (1.0 / (2 * h)),
                          (ny[j*4+0] - ny[j*4+1]) * (1.0 / (2 * h)),
                          (nz[j*4+0] - nz[j*4+1]) * (1.0 / (2 * h)));
            const Vec3 Sv((nx[j*4+2] - nx[j*4+3]) * (1.0 / (2 * h)),
                          (ny[j*4+2] - ny[j*4+3]) * (1.0 / (2 * h)),
                          (nz[j*4+2] - nz[j*4+3]) * (1.0 / (2 * h)));
            const Vec3 n = Su.cross(Sv);
            const double nl2 = n.length();
            // NaN slips past a plain "< 1e-12" test — require finiteness.
            hits[hitIdx[j]].normal =
                (std::isfinite(nl2) && nl2 >= 1e-12) ? n.normalized() : Vec3(0, 0, 1);
        }
    }
}
/*****************************************************************************
 **        Grid-quad AABB seeding + batched 3x3 Newton ray/surface solver    **
 **                                                                         **
 ** The sphere-trace marcher above tracks the unsigned distance field       **
 ** min |S(u,v) - p|. On folded or multi-layered surfaces the nearest      **
 ** point jumps between sheets (medial axis / cut locus): the signed        **
 ** tangent-plane height flips sign in empty air, brackets converge to      **
 ** nothing, and a resumed march can step over the true surface — the       **
 ** blocky cutouts and contour cracks seen on SinusPar and                 **
 ** Lifted_Domain_Coloring.                                                **
 **                                                                         **
 ** This solver never computes an unsigned distance. It solves the exact   **
 ** ray/surface equation F(u,v,t) = S(u,v) - (o + t*d) = 0:                **
 **                                                                         **
 **   Stage A  the sample grid's cells become padded AABBs, grouped into    **
 **            a 4x4 block hierarchy; every cell AABB the ray enters is a   **
 **            Newton seed, so no sheet can be tunnelled through.           **
 **   Stage B  batched 3x3 Newton-Raphson on (u, v, t) with the exact       **
 **            Jacobian J = [Su Sv -d], solved in closed form by Cramer's   **
 **            rule; rays parallel to the silhouette (det ~ 0) fall back    **
 **            to a 2D Gauss-Newton projection at fixed t.                  **
 **   Stage C  validation (domain bounds, ray range, residual, CND          **
 **            condition); the closest valid root wins.                     **
 **                                                                         **
 ** Rays Newton cannot place (true near-misses, pathological poles) fall    **
 ** through to the sphere-trace marcher, which keeps the sub-pixel          **
 ** coverage acceptance and the proven edge-case handling.                  **
 *****************************************************************************/

// Padded AABBs of the sample grid's cells, grouped 4x4 into blocks.
struct ParamGridBoxes
{
    std::vector<Vec3> qLo, qHi;   // (qu*qv) padded quad AABBs, row-major (i*qv+j)
    std::vector<Vec3> bLo, bHi;   // block AABBs (bqU*bqV)
    int qu = 0, qv = 0;           // quad counts per axis
    int bqU = 0, bqV = 0;         // block counts per axis
};

static inline void aabbAddPoint(Vec3& lo, Vec3& hi, const Vec3& p)
{
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
        return;                    // poisoned sample (pole): contributes nothing
    lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
    hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
}

static void buildParamGridBoxes(const ParametricSurface& ps, ParamGridBoxes& out)
{
    out.qu = ps.nu - 1;
    out.qv = ps.nv - 1;
    if (out.qu <= 0 || out.qv <= 0)
        return;
    const size_t nv = size_t(ps.nv);
    const size_t nq = size_t(out.qu) * out.qv;
    out.qLo.resize(nq); out.qHi.resize(nq);
    for (int i = 0; i < out.qu; ++i)
        for (int j = 0; j < out.qv; ++j)
        {
            const size_t k = size_t(i) * out.qv + j;
            Vec3 lo(1e300, 1e300, 1e300), hi(-1e300, -1e300, -1e300);
            aabbAddPoint(lo, hi, ps.pts[size_t(i) * nv + j]);
            aabbAddPoint(lo, hi, ps.pts[size_t(i + 1) * nv + j]);
            aabbAddPoint(lo, hi, ps.pts[size_t(i) * nv + j + 1]);
            aabbAddPoint(lo, hi, ps.pts[size_t(i + 1) * nv + j + 1]);
            if (lo.x > hi.x)   // every corner poisoned: degenerate cell
            {
                out.qLo[k] = Vec3(0, 0, 0);
                out.qHi[k] = Vec3(0, 0, 0);
                continue;
            }
            // 15% of the cell diagonal as curvature headroom, so a bump
            // inside the cell cannot poke outside the box.
            const double pad = std::max(0.15 * (hi - lo).length(), 1e-9);
            out.qLo[k] = lo - Vec3(pad, pad, pad);
            out.qHi[k] = hi + Vec3(pad, pad, pad);
        }
    out.bqU = (out.qu + 3) / 4;
    out.bqV = (out.qv + 3) / 4;
    const size_t nb = size_t(out.bqU) * out.bqV;
    out.bLo.resize(nb); out.bHi.resize(nb);
    for (int bi = 0; bi < out.bqU; ++bi)
        for (int bj = 0; bj < out.bqV; ++bj)
        {
            const size_t k = size_t(bi) * out.bqV + bj;
            Vec3 lo(1e300, 1e300, 1e300), hi(-1e300, -1e300, -1e300);
            for (int i = bi * 4; i < std::min(bi * 4 + 4, out.qu); ++i)
                for (int j = bj * 4; j < std::min(bj * 4 + 4, out.qv); ++j)
                {
                    const size_t q = size_t(i) * out.qv + j;
                    aabbAddPoint(lo, hi, out.qLo[q]);
                    aabbAddPoint(lo, hi, out.qHi[q]);
                }
            if (lo.x > hi.x)
            {
                out.bLo[k] = Vec3(0, 0, 0);
                out.bHi[k] = Vec3(0, 0, 0);
                continue;
            }
            const double pad = 1e-9;
            out.bLo[k] = lo - Vec3(pad, pad, pad);
            out.bHi[k] = hi + Vec3(pad, pad, pad);
        }
}

static void batchTraceParametric(const CompiledSurface& cs,
                                 std::vector<Ray>& rays, std::vector<Hit>& hits,
                                 int maxSteps, double threshold, double footPerT)
{
    const ParametricSurface& ps = *cs.paramSurf;
    const unsigned R = unsigned(rays.size());
    hits.assign(R, Hit());

    // --- bounding-sphere clip (same as the marcher's) ----------------------
    std::vector<unsigned> active;
    std::vector<double> tEnt(R, 0), tExi(R, 0);
    for (unsigned i = 0; i < R; ++i)
    {
        const Vec3 oc = rays[i].o - ps.bCenter;
        const double b = oc.dot(rays[i].d);
        const double c = oc.dot(oc) - ps.bRadius * ps.bRadius;
        const double disc = b * b - c;
        if (disc < 0)
            continue;
        const double sq = std::sqrt(disc);
        double t0 = -b - sq, t1 = -b + sq;
        if (t1 < t0) std::swap(t0, t1);
        tEnt[i] = std::max(rays[i].tMin, t0);
        tExi[i] = std::min(1e6, t1);
        if (tEnt[i] < tExi[i])
            active.push_back(i);
    }
    if (active.empty())
        return;

    // --- Stage A: padded grid-quad AABBs + 4x4 block hierarchy -------------
    ParamGridBoxes boxes;
    buildParamGridBoxes(ps, boxes);
    if (boxes.qu <= 0 || boxes.qv <= 0)
        return;   // degenerate grid: the marcher below decides everything

    const double spanUV = std::max(ps.u1 - ps.u0, ps.v1 - ps.v0);
    const double cellU = (ps.u1 - ps.u0) / double(boxes.qu);
    const double cellV = (ps.v1 - ps.v0) / double(boxes.qv);
    const double epsUV = 1e-4 * spanUV;     // boundary tolerance while iterating
    const double maxStep = spanUV * 0.25;
    const double h = std::max(1e-7, 1e-6 * spanUV);   // stencil, as in the marcher

    struct Cand { unsigned a; double u, v, t; };
    std::vector<Cand> cands;
    cands.reserve(active.size() * 2);
    const int maxCands = 64;
    for (size_t j = 0; j < active.size(); ++j)
    {
        const unsigned a = active[j];
        const Ray& ray = rays[a];
        int got = 0;
        for (int bi = 0; bi < boxes.bqU && got < maxCands; ++bi)
            for (int bj = 0; bj < boxes.bqV && got < maxCands; ++bj)
            {
                const size_t bk = size_t(bi) * boxes.bqV + bj;
                double te, tx;
                if (!clipToBox(ray, boxes.bLo[bk], boxes.bHi[bk],
                               tEnt[a], tExi[a], te, tx))
                    continue;
                for (int i = bi * 4; i < std::min(bi * 4 + 4, boxes.qu); ++i)
                    for (int qj = bj * 4; qj < std::min(bj * 4 + 4, boxes.qv); ++qj)
                    {
                        const size_t qk = size_t(i) * boxes.qv + qj;
                        double qe, qx;
                        if (!clipToBox(ray, boxes.qLo[qk], boxes.qHi[qk],
                                       te, tx, qe, qx))
                            continue;
                        Cand c;
                        c.a = a;
                        c.u = ps.u0 + (double(i) + 0.5) * cellU;
                        c.v = ps.v0 + (double(qj) + 0.5) * cellV;
                        c.t = 0.5 * (qe + qx);
                        cands.push_back(c);
                        if (++got >= maxCands)
                            break;
                    }
            }
    }
    if (cands.empty())
        return;   // nothing near any cell: the marcher below decides

    // --- Stage B: batched 3x3 Newton-Raphson on S(u,v) - ray(t) = 0 --------
    const int newtonIters = 12;
    const size_t NC = cands.size();
    std::vector<char> done(NC, 0);
    std::vector<double> cu(NC), cv(NC), ct(NC);
    for (size_t k = 0; k < NC; ++k)
    { cu[k] = cands[k].u; cv[k] = cands[k].v; ct[k] = cands[k].t; }

    std::vector<double> vars(NC * 15);
    std::vector<double> rx(NC * 5), ry(NC * 5), rz(NC * 5);
    for (int iter = 0; iter < newtonIters; ++iter)
    {
        std::vector<size_t> live;
        for (size_t k = 0; k < NC; ++k)
            if (!done[k]) live.push_back(k);
        if (live.empty())
            break;
        for (size_t jj = 0; jj < live.size(); ++jj)
        {
            const double U = cu[live[jj]], V = cv[live[jj]];
            double* v = &vars[jj * 15];
            v[0]=U;     v[1]=V;     v[2]=cs.timeValue;
            v[3]=U+h;   v[4]=V;     v[5]=cs.timeValue;
            v[6]=U-h;   v[7]=V;     v[8]=cs.timeValue;
            v[9]=U;     v[10]=V+h;  v[11]=cs.timeValue;
            v[12]=U;    v[13]=V-h;  v[14]=cs.timeValue;
        }
        // 5 variable sets per candidate (S, u±h, v±h) — the batch count is
        // the number of SETS, not the number of candidates.
        evalSurfBatch(ps, 0, vars, unsigned(live.size()) * 5, &rx[0]);
        evalSurfBatch(ps, 1, vars, unsigned(live.size()) * 5, &ry[0]);
        evalSurfBatch(ps, 2, vars, unsigned(live.size()) * 5, &rz[0]);
        for (size_t jj = 0; jj < live.size(); ++jj)
        {
            const size_t k = live[jj];
            const Ray& ray = rays[cands[k].a];
            const Vec3 S(rx[jj*5], ry[jj*5], rz[jj*5]);
            const Vec3 Su((rx[jj*5+1] - rx[jj*5+2]) * (1.0 / (2 * h)),
                          (ry[jj*5+1] - ry[jj*5+2]) * (1.0 / (2 * h)),
                          (rz[jj*5+1] - rz[jj*5+2]) * (1.0 / (2 * h)));
            const Vec3 Sv((rx[jj*5+3] - rx[jj*5+4]) * (1.0 / (2 * h)),
                          (ry[jj*5+3] - ry[jj*5+4]) * (1.0 / (2 * h)),
                          (rz[jj*5+3] - rz[jj*5+4]) * (1.0 / (2 * h)));
            const Vec3 r = S - ray.at(ct[k]);
            // Poisoned stencil (pole/NaN): drop the candidate — validation
            // below rejects it through the same finiteness test.
            if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z) ||
                !std::isfinite(Su.x) || !std::isfinite(Su.y) || !std::isfinite(Su.z) ||
                !std::isfinite(Sv.x) || !std::isfinite(Sv.y) || !std::isfinite(Sv.z))
            {
                done[k] = 1;
                continue;
            }
            const Vec3 N = Su.cross(Sv);
            const double det = N.dot(ray.d);   // -det(J), J = [Su Sv -d]
            double duS = 0, dvS = 0, dtS = 0;
            if (std::fabs(det) > 1e-14)
            {
                // Cramer's rule for J * [du, dv, dt]^T = -r (no inversion).
                const double invDet = 1.0 / det;
                duS = -ray.d.dot(r.cross(Sv)) * invDet;
                dvS = -ray.d.dot(Su.cross(r)) * invDet;
                dtS =  N.dot(r) * invDet;
            }
            else
            {
                // Silhouette-parallel ray: 2D Gauss-Newton projection at fixed t.
                const double aa = Su.dot(Su), bb = Su.dot(Sv), cc = Sv.dot(Sv);
                const double gDet = aa * cc - bb * bb;
                if (std::fabs(gDet) > 1e-14)
                {
                    const double drU = Su.dot(r), drV = Sv.dot(r);
                    duS = (-drU * cc + bb * drV) / gDet;
                    dvS = (bb * drU - aa * drV) / gDet;
                }
            }
            duS = clampd(duS, -maxStep, maxStep);
            dvS = clampd(dvS, -maxStep, maxStep);
            dtS = clampd(dtS, -4.0 * ps.bRadius, 4.0 * ps.bRadius);
            cu[k] = clampd(cu[k] + duS, ps.u0 - epsUV, ps.u1 + epsUV);
            cv[k] = clampd(cv[k] + dvS, ps.v0 - epsUV, ps.v1 + epsUV);
            ct[k] = clampd(ct[k] + dtS, tEnt[cands[k].a], tExi[cands[k].a]);
            if (std::fabs(duS) + std::fabs(dvS) + std::fabs(dtS) < 1e-10)
                done[k] = 1;
        }
    }

    // --- Stage C: validation; closest valid root wins ----------------------
    std::vector<double> fvars(NC * 3);
    std::vector<double> fx(NC), fy(NC), fz(NC);
    for (size_t k = 0; k < NC; ++k)
    {
        fvars[k*3+0] = clampd(cu[k], ps.u0, ps.u1);
        fvars[k*3+1] = clampd(cv[k], ps.v0, ps.v1);
        fvars[k*3+2] = cs.timeValue;
    }
    evalSurfBatch(ps, 0, fvars, unsigned(NC), &fx[0]);
    evalSurfBatch(ps, 1, fvars, unsigned(NC), &fy[0]);
    evalSurfBatch(ps, 2, fvars, unsigned(NC), &fz[0]);

    // CND condition at the candidates that pass the geometric checks.
    std::vector<char> cndOK(NC, 0);
    if (cs.condition)
    {
        std::vector<size_t> needCnd;
        std::vector<double> cvars(NC * 6);
        for (size_t k = 0; k < NC; ++k)
        {
            const unsigned a = cands[k].a;
            if (cu[k] < ps.u0 - 1e-6 || cu[k] > ps.u1 + 1e-6 ||
                cv[k] < ps.v0 - 1e-6 || cv[k] > ps.v1 + 1e-6)
                continue;
            if (ct[k] < tEnt[a] - 1e-9 || ct[k] > tExi[a] + 1e-9)
                continue;
            const Vec3 S(fx[k], fy[k], fz[k]);
            const double res = (S - rays[a].at(ct[k])).length();
            if (!std::isfinite(res) ||
                res >= std::max(threshold, footPerT * ct[k] * 0.25))
                continue;
            cvars[k*6+0] = S.x;   cvars[k*6+1] = S.y;   cvars[k*6+2] = S.z;
            cvars[k*6+3] = fvars[k*3+0];
            cvars[k*6+4] = fvars[k*3+1];
            cvars[k*6+5] = cs.timeValue;
            needCnd.push_back(k);
        }
        if (!needCnd.empty())
        {
            std::vector<double> csub(needCnd.size() * 6);
            for (size_t j = 0; j < needCnd.size(); ++j)
                for (int m = 0; m < 6; ++m)
                    csub[j*6+m] = cvars[needCnd[j]*6+m];
            std::vector<double> cres(needCnd.size());
            evalBatchRaw(cs.condition, 6, csub, unsigned(needCnd.size()), &cres[0]);
            for (size_t j = 0; j < needCnd.size(); ++j)
            {
                const double c = cres[j];
                const bool pass = std::isfinite(c) && c > 0.5;
                cndOK[needCnd[j]] = pass ? ((cs.cndAccept & 1u) != 0)
                                         : ((cs.cndAccept & 2u) != 0);
            }
        }
    }

    for (size_t k = 0; k < NC; ++k)
    {
        const unsigned a = cands[k].a;
        if (cu[k] < ps.u0 - 1e-6 || cu[k] > ps.u1 + 1e-6 ||
            cv[k] < ps.v0 - 1e-6 || cv[k] > ps.v1 + 1e-6)
            continue;                       // outside the domain: invalid root
        if (ct[k] < tEnt[a] - 1e-9 || ct[k] > tExi[a] + 1e-9)
            continue;                       // outside the ray's valid range
        const Vec3 S(fx[k], fy[k], fz[k]);
        const double res = (S - rays[a].at(ct[k])).length();
        if (!std::isfinite(res) ||
            res >= std::max(threshold, footPerT * ct[k] * 0.25))
            continue;                       // not converged onto the surface
        if (cs.condition && !cndOK[k])
            continue;                       // rejected by the CND mask
        if (!hits[a].found || ct[k] < hits[a].t)
        {
            Hit hh;
            hh.found = true; hh.t = ct[k]; hh.pos = S;
            hh.u = fvars[k*3+0]; hh.v = fvars[k*3+1];
            hits[a] = hh;
        }
    }

    // Everything not placed above (true near-misses kept by the footprint
    // acceptance, pathological poles, CND stepping) goes to the marcher.
    marchParametricFallback(cs, rays, hits, maxSteps, threshold, footPerT);
}

// Origin offset for a sub-ray spawned FROM a hit (shadow, AO probe,
// reflection). The offset must exceed the hit-acceptance shell of the
// surface the ray starts on, otherwise the marcher registers an instant
// hit at the ray's own tMin — the parametric fallback marcher accepts
// anything within max(threshold, bRadius*1e-3) of the surface, which is an
// order of magnitude larger than the generic 1e-4 offset: every shadow ray
// then "hits" the surface it was spawned from (full self-shadowing) and
// reflection rays mirror the very point they left (dark mirrors). Implicit
// surfaces march with a tiny acceptance threshold, so they keep the small
// generic offset.
static double subRayOffset(const Hit& h,
                           const std::vector<std::unique_ptr<CompiledSurface> >& compiled,
                           double hitThreshold)
{
    const double eps = 1e-4 * (1.0 + h.pos.length());
    if (h.surface >= 0 && size_t(h.surface) < compiled.size())
    {
        const CompiledSurface& cs = *compiled[h.surface];
        if (cs.kind == Surface::Parametric && cs.paramSurf)
        {
            const double shell = std::max(hitThreshold,
                                          double(cs.paramSurf->bRadius) * 1e-3);
            return std::max(eps, 3.0 * shell);
        }
    }
    return eps;
}

} // end of the anonymous namespace

/*****************************************************************************
 **                              ray tracer impl                            **
 *****************************************************************************/

class RayTracer::Impl
{
public:
    std::vector<std::pair<std::string, double> > constants;
    std::vector<std::pair<std::string, std::pair<std::string, std::string> > > internalFuncs; // name -> (vars, expr)
    std::vector<std::pair<std::string, std::string> > internalFuncsC; // name -> expr (complex, vars "u,v,t,Z")
    std::vector<PtrFuncDef> ptrFuncs;   // imported built-in functions ("Import" list)
    std::vector<Surface> surfaces;
    Camera camera;
    std::vector<Light> lights;

    // POV-Ray style mirror reflection (see raytracer.h).
    Reflection reflection;

    // Opt-in shadow rays ("RayTrace".Lighting.Shadows, legacy "RTShadows").
    // When enabled every primary hit traces one ray per light toward it; a
    // hit before the light blocks that light's diffuse+specular (ambient is
    // uniform and stays).
    bool shadows = false;

    // Soft shadow radius (world units): 0 = hard point-light shadows; > 0
    // samples a small disk around each light and stores the occluded
    // fraction per light, producing penumbrae.
    double softShadowRadius = 0.0;

    // Thin-lens depth of field: aperture radius (0 = pinhole) and focus
    // distance (<= 0 -> the camera target plane).
    double apertureRadius = 0.0;
    double focusDistance = 0.0;

    // Exponential distance fog on surface hits (density 0 = off).
    Rgba fogColor{0.62, 0.66, 0.72, 1.0};
    double fogDensity = 0.0;

    // Glass tuning: POV interior fade distance/power and inner-glow
    // fraction (setGlassFadeDistance / setGlassFadePower / setGlassGlow).
    double glassFadeDist = 1.5;
    double glassFadePower = 2.0;
    double glassGlow = 0.2;

    // Ambient occlusion (radius 0 = off): hemisphere probe rays within the
    // radius attenuate the ambient term (crevice/contact darkening).
    double aoRadius = 0.0;
    double aoIntensity = 1.0;
    int aoSamples = 8;

    // Optional flat color override (material presets with their own pigment).
    bool hasColorOverride = false;
    Rgba colorOverride{1, 1, 1, 1};

    double gamma = 2.2;
    Rgba background{0.02, 0.02, 0.03, 1.0};

    // Vertical sky gradient: when enabled the miss colour blends from
    // skyBottom (rays along -axis) to skyTop (rays along +axis) instead of
    // the flat background.
    bool skyGradient = false;
    // Procedural cloud amount on the sky gradient (0 = clear, 0..1).
    double skyClouds = 0.0;
    // Tone mapping: 0 none, 1 Reinhard, 2 ACES filmic (pre-gamma).
    int toneMode = 0;
    // Direct dielectric specular on glass (POV finish phong weight).
    double glassSpec = 1.0;
    // Sky sun: an HDR disc at sunDir with a soft feathered edge.
    bool hasSun = false;
    Vec3 sunDir{0, 0, 1};
    Rgba sunColor{1, 1, 1, 1};
    double sunCosEdge = 0.9998, sunCosSoft = 0.9997;
    Rgba skyTop{0.35, 0.55, 0.85, 1.0};
    Rgba skyBottom{0.85, 0.75, 0.60, 1.0};
    // Blend sharpening: the gradient parameter is zoomed about the horizon
    // (t = 0.5): t' = saturate(0.5 + (t - 0.5) * skyPower). A zoom of 4-8
    // keeps POV's thin white horizon band and reaches the top colour just
    // degrees above it — the sky_sphere look. Script key
    // "Background"."GradientPower" (1 = linear, default).
    double skyPower = 1.0;
    double skyAx = 0.0, skyAy = 0.0, skyAz = 1.0;

    // Thin-film iridescence: tints the reflected colour with the oil-slick
    // hue sweep of an interference film (optical path difference
    // 2*n*d*cos(theta_t) evaluated per RGB channel).
    bool iridescence = false;
    double iridAmount = 0.0;
    double iridThickness = 420.0;   // nm
    double iridIor = 1.45;
    int antiAliasing = 1;
    // Rays per Eval4 batch (script key "RTBatch"; see setBatchSize).
    unsigned batch = kDefaultBatch;
    int implicitMaxSteps = 512;
    double implicitThreshold = 1e-6;
    int paramMaxSteps = 160;
    double paramThreshold = 1e-5;
    int gridRes = 48;
    double time = 0.0;
    std::shared_ptr<std::atomic<int> > progressCounter;
    std::shared_ptr<std::atomic<bool> > cancelFlag;
    // Progressive preview sink (caller-owned; see RayTracer::setPreview).
    std::shared_ptr<RayTracer::RTPreview> previewSink;
    unsigned lastThreads = 1;   // worker threads used by the last render()

    Impl() { lights.push_back(Light()); }   // default light so a scene renders out of the box

    QImage render(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return QImage();

        // ---- camera basis --------------------------------------------------
        Vec3 eye(camera.position.x(), camera.position.y(), camera.position.z());
        Vec3 tgt(camera.target.x(), camera.target.y(), camera.target.z());
        Vec3 upv(camera.up.x(), camera.up.y(), camera.up.z());
        Vec3 forward = (tgt - eye).normalized();
        Vec3 right = forward.cross(upv).normalized();
        Vec3 trueUp = right.cross(forward).normalized();
        double halfFov = std::tan(camera.fovDegrees * 0.5 * kPi / 180.0);
        double aspect = double(width) / double(height);
        // World units covered by one pixel per unit of ray distance — used
        // to scale the parametric hit-acceptance radius with distance.
        const double footPerT = 2.0 * halfFov / double(height);

        // ---- camera-relative lights ----------------------------------------
        // Resolve position (point/area) or arrival direction (directional)
        // from the FINAL camera before tracing, so a "CameraOffset" rig
        // keeps its composition from any viewer angle. Recomputed every
        // render — deterministic, no user state mutated permanently beyond
        // the derived fields.
        for (size_t li = 0; li < lights.size(); ++li)
        {
            Light& L = lights[li];
            if (!L.camRelative)
                continue;
            QVector3D fwd(camera.target - camera.position);
            if (fwd.length() < 1e-9) fwd = QVector3D(0, 0, -1);
            fwd.normalize();
            QVector3D right = QVector3D::crossProduct(fwd, camera.up);
            if (right.length() < 1e-9) right = QVector3D(1, 0, 0);
            right.normalize();
            QVector3D up = QVector3D::crossProduct(right, fwd);
            QVector3D o(L.camOffset.x(), L.camOffset.y(), L.camOffset.z());
            const double len = o.length();
            if (len < 1e-9) o = QVector3D(0, 0, 1);
            else o = o * (1.0 / len);
            // w = right*x + up*y - forward*z  (+z = behind the camera)
            const QVector3D w = right * o.x() + up * o.y() - fwd * o.z();
            if (L.directional)
                L.direction = w;
            else
                // Orbit the look-at point at |camOffset| distance, so the
                // attenuation geometry is stable when the camera moves.
                L.position = camera.target + w * float(std::max(len, 1e-6));
        }

        // ---- sub-pixel sample positions ------------------------------------
        int samples = antiAliasing < 1 ? 1 : antiAliasing;
        // Depth of field averages over the pixel's rays: a single ray per
        // pixel with an aperture is pure lens noise (one jittered origin per
        // pixel). Guarantee at least 2x2 when DOF is on.
        if (apertureRadius > 0.0 && samples < 4)
            samples = 4;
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
        // Tone-mapping mode (0 none, 1 Reinhard, 2 ACES filmic). Applied
        // on the linear, AA-averaged colour BEFORE gamma: highlights roll
        // off instead of clipping, which is most of the "photographic"
        // feel — and it lets the sky sun render at HDR radiance.
        const int toneMap = toneMode;
        auto toneMap1 = [](double x)
        {
            return x / (1.0 + x);                    // Reinhard
        };
        auto toneMap2 = [](double x)
        {
            // ACES filmic approximation (Narkowicz).
            return x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14);
        };

        QImage image(width, height, QImage::Format_RGB32);
        // QImage allocates its pixel buffer lazily; force it here so the
        // worker threads' first scanLine() calls cannot race on that
        // allocation (concurrent first access corrupted scanlines, rendering
        // some rows with garbage geometry).
        image.fill(qRgb(0, 0, 0));
        // Progressive preview: start from the black frame so the GUI sees
        // the render build up row by row.
        if (previewSink)
        {
            QMutexLocker lk(&previewSink->mutex);
            previewSink->img = image.copy();
            previewSink->version.store(0);
        }

        // One surface against a batch of rays: the marcher choice mirrors
        // the main loop — fixed-step scan for bounded/conditioned implicit
        // surfaces (Newton steps can jump over thin sheets or sign dips and
        // tunnel rays through the surface), Newton for unbounded ones,
        // sphere-trace for parametric. Also used by the transparency
        // retrace below.
        auto marchSurface = [&](const CompiledSurface& cs, std::vector<Ray>& rr,
                                std::vector<Hit>& hh)
        {
            if (cs.kind == Surface::Implicit && cs.implicitSurf && cs.implicitSurf->F)
            {
                if (cs.condition)
                    batchScanImplicit(cs, rr, hh, 600);
                else if (cs.hasBound)
                {
                    // Target ~0.09 world units per step so thin sheets
                    // cannot hide between samples; small scenes keep the
                    // base cost.
                    int scanSteps = int(2.4 * cs.boundRadius / 0.09);
                    if (scanSteps < 240) scanSteps = 240;
                    if (scanSteps > 2048) scanSteps = 2048;
                    batchScanImplicit(cs, rr, hh, scanSteps);
                }
                else
                    batchNewtonImplicit(cs, rr, hh, implicitMaxSteps, implicitThreshold);
            }
            else if (cs.kind == Surface::Parametric && cs.paramSurf
                     && (cs.paramSurf->fx || cs.paramSurf->fxC))
                batchTraceParametric(cs, rr, hh, paramMaxSteps, paramThreshold, footPerT);
        };

        // ---- trace: threaded rows, batched rays ----------------------------
        // Rows are pulled from a shared counter (ray costs vary wildly);
        // every thread compiles its own scene — MPParser instances
        // carry per-parser scratch state and are not thread-safe — and
        // writes its own scanlines.
        std::atomic<int> nextRow(0);
        std::atomic<int> rowsDone(0);
        std::atomic<bool> aborted(false);

        auto renderRow = [&](int py, const std::vector<std::unique_ptr<CompiledSurface> >& compiled)
        {
            QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(py));
            const int nsamples = int(sub.size()) * int(sub.size());
            const int pxPerTile = std::max(1, int(batch) / nsamples);
            std::vector<Ray> rays;
            std::vector<Hit> best, hits;
            for (int px0 = 0; px0 < width; px0 += pxPerTile)
            {
                const int px1 = std::min(px0 + pxPerTile, width);
                const int nRays = (px1 - px0) * nsamples;
                rays.resize(nRays);
                int r = 0;
                // Thin-lens depth of field: with an aperture radius > 0 each
                // ray starts from a hash-jittered point on the lens disk and
                // aims at the focus point (the camera target plane by
                // default), so everything outside the focal distance blurs.
                const double focusDist = focusDistance > 0.0
                        ? focusDistance
                        : double((camera.target - camera.position).length());
                for (int px = px0; px < px1; ++px)
                    for (int sy = 0; sy < int(sub.size()); ++sy)
                        for (int sx = 0; sx < int(sub.size()); ++sx)
                        {
                            const double sampleX = px + sub[sx];
                            const double sampleY = py + sub[sy];
                            const double nx = (2.0 * sampleX / width - 1.0) * aspect * halfFov;
                            const double ny = (1.0 - 2.0 * sampleY / height) * halfFov;
                            const Vec3 dir0 =
                                (forward + right * nx + trueUp * ny).normalized();
                            if (apertureRadius <= 0.0)
                            {
                                rays[r++] = Ray{eye, dir0};
                                continue;
                            }
                            const Vec3 fp = eye + dir0 * focusDist;
                            // Stratified lens sampling: the pixel's rays tile
                            // the aperture disk (each sample gets its own
                            // stratum, jittered by a per-pixel hash) instead
                            // of i.i.d. draws. I.i.d. hashing clusters the
                            // lens points per pixel at grazing silhouettes —
                            // the sawtooth "comb" fringes that did not average
                            // out even at 36 samples (Mobius_Silk). Tiling the
                            // disk guarantees full coverage and clean edges
                            // at 2x2 and above.
                            const unsigned side2 = unsigned(sub.size());
                            const unsigned nsub = side2 * side2;
                            const unsigned k = unsigned(sy) * side2 + unsigned(sx);
                            const double pseed = rtHash01((unsigned long long)(px) * 131ull
                                                          + (unsigned long long)(py) * 1201ull + 1ull);
                            const double h1 = (double(k) + pseed) / double(nsub);
                            const double h2 = std::fmod(double(k) * 0.6180339887498949
                                                        + pseed * 7.0, 1.0);
                            const double rr = apertureRadius * std::sqrt(h1);
                            const double th = 6.283185307179586 * h2;
                            const Vec3 org = eye + right * (rr * std::cos(th))
                                                + trueUp * (rr * std::sin(th));
                            rays[r++] = Ray{org, (fp - org).normalized()};
                        }
                best.assign(nRays, Hit());
                for (size_t i = 0; i < compiled.size(); ++i)
                {
                    const CompiledSurface& cs = *compiled[i];
                    if (!cs.visible)
                        continue;
                    hits.assign(nRays, Hit());
                    marchSurface(cs, rays, hits);
                    for (int j = 0; j < nRays; ++j)
                        if (hits[j].found && (!best[j].found || hits[j].t < best[j].t))
                        {
                            best[j] = hits[j];
                            best[j].surface = int(i);
                        }
                }

                // ---- Shadow rays (opt-in, "RayTrace".Lighting.Shadows) -----
                // For every primary hit, trace rays toward each light; a
                // surface hit before the light blocks that light's
                // diffuse+specular (ambient stays). Soft shadows (radius > 0)
                // sample a small disk around the light (center + 4 rim
                // points) and store the occluded FRACTION per light, giving
                // penumbrae. Batched per light exactly like the primary
                // trace, so the parser amortization holds.
                // Per-channel occlusion (Vec3): opaque occluders block all
                // channels; GLASS occluders let light through TINTED by their
                // albedo (POV-Ray coloured shadows — the pink shadows under
                // red glass), single-crossing approximation.
                std::vector<std::vector<Vec3> > shadowOcc;
                if (shadows && !lights.empty())
                {
                    shadowOcc.assign(nRays, std::vector<Vec3>());
                    std::vector<int> hidx;
                    hidx.reserve(nRays);
                    for (int j = 0; j < nRays; ++j)
                        if (best[j].found)
                            hidx.push_back(j);
                    if (!hidx.empty())
                    {
                        for (size_t li = 0; li < lights.size() && li < 32; ++li)
                        {
                            // Light sample positions: the point itself, plus
                            // 4 points on a disk of softShadowRadius around it
                            // (perpendicular to the light direction) when soft.
                            std::vector<Vec3> lpts;
                            {
                                const Vec3 Lp = effLightVec(li, best[hidx[0]].pos);
                                lpts.push_back(Lp);
                                if (softShadowRadius > 0.0)
                                {
                                    Vec3 fwd = Lp.normalized();
                                    if (fwd.length() < 0.5)
                                        fwd = Vec3(0, 0, 1);
                                    const Vec3 ax = std::fabs(fwd.z) < 0.9
                                                 ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
                                    const Vec3 uu = fwd.cross(ax).normalized();
                                    const Vec3 vv = fwd.cross(uu).normalized();
                                    for (int k = 1; k <= 4; ++k)
                                    {
                                        const double th = k * 1.5707963267948966;
                                        lpts.push_back(Lp + (uu * std::cos(th)
                                                             + vv * std::sin(th))
                                                        * softShadowRadius);
                                    }
                                }
                            }
                            const size_t NS = lpts.size();
                            std::vector<Ray> sr(hidx.size() * NS);
                            std::vector<double> sdist(hidx.size() * NS);
                            for (size_t k = 0; k < hidx.size(); ++k)
                            {
                                const Hit& h = best[hidx[k]];
                                Vec3 Vv = (eyeVec() - h.pos).normalized();
                                Vec3 Nn = (h.normal.dot(Vv) < 0) ? -h.normal : h.normal;
                                const double eps = subRayOffset(h, compiled, paramThreshold);
                                const Vec3 org = h.pos + Nn * eps;
                                for (size_t s = 0; s < NS; ++s)
                                {
                                    const Vec3 Lv = lpts[s] - h.pos;
                                    const size_t x = k * NS + s;
                                    sdist[x] = Lv.length();
                                    sr[x].o = org;
                                    sr[x].d = Lv * (1.0 / sdist[x]);
                                    sr[x].tMin = 1e-3;
                                }
                            }
                            std::vector<Hit> shb(hidx.size() * NS);
                            for (size_t i = 0; i < compiled.size(); ++i)
                            {
                                const CompiledSurface& cs = *compiled[i];
                                if (!cs.visible)
                                    continue;
                                std::vector<Hit> shh(hidx.size() * NS);
                                marchSurface(cs, sr, shh);
                                for (size_t k = 0; k < sr.size(); ++k)
                                    if (shh[k].found && (!shb[k].found || shh[k].t < shb[k].t))
                                    {
                                        shb[k] = shh[k];
                                        shb[k].surface = int(i);
                                    }
                            }
                            for (size_t k = 0; k < hidx.size(); ++k)
                            {
                                Vec3 occV(0, 0, 0);
                                for (size_t s = 0; s < NS; ++s)
                                {
                                    const size_t x = k * NS + s;
                                    if (shb[x].found && shb[x].t < sdist[x])
                                    {
                                        const CompiledSurface& oc = *compiled[shb[x].surface];
                                        if (oc.glass)
                                        {
                                            // Light through glass: coloured
                                            // transmission with a POV-like
                                            // Beer-Lambert fade over the
                                            // occluder's estimated chord
                                            // (bounding-sphere slice), plus a
                                            // focus boost so light hitting a
                                            // convex ball near its centre
                                            // concentrates just behind it —
                                            // the bright caustic spot inside
                                            // POV-Ray glass shadows.
                                            Rgba alb{0, 0, 0, 1};
                                            shadeHit(shb[x], compiled, &alb);
                                            const double fd = oc.glassFadeDist > 0.0
                                                ? oc.glassFadeDist : glassFadeDist;
                                            const double fp = oc.glassFadePower > 0.0
                                                ? oc.glassFadePower : glassFadePower;
                                            const Vec3 C = oc.boundCenter;
                                            const double R = double(oc.boundRadius);
                                            const Vec3 w = C - shb[x].pos;
                                            const double dperp = w.cross(sr[x].d).length();
                                            const double chord = 2.0 * std::sqrt(
                                                std::max(R * R - dperp * dperp, 0.0));
                                            const double e = std::pow(
                                                chord / std::max(fd, 1e-6),
                                                std::max(fp, 0.1));
                                            const double cosNL = std::fabs(
                                                shb[x].normal.normalized().dot(sr[x].d));
                                            const double focus = 1.0 + 1.2 * std::pow(cosNL, 6.0);
                                            const double a[3] = { alb.r, alb.g, alb.b };
                                            double tint[3];
                                            for (int ch = 0; ch < 3; ++ch)
                                                tint[ch] = std::pow(std::max(a[ch], 0.0), e) * focus;
                                            occV.x += 1.0 - saturate(tint[0]);
                                            occV.y += 1.0 - saturate(tint[1]);
                                            occV.z += 1.0 - saturate(tint[2]);
                                        }
                                        else
                                        {
                                            occV.x += 1.0;
                                            occV.y += 1.0;
                                            occV.z += 1.0;
                                        }
                                    }
                                }
                                const double invNS = 1.0 / double(NS);
                                shadowOcc[hidx[k]].push_back(
                                    Vec3(occV.x * invNS, occV.y * invNS, occV.z * invNS));
                            }
                        }
                    }
                }

                // ---- Ambient occlusion (opt-in, "RayTrace".AmbientOcclusion)
                // For every primary hit, trace a small hemisphere of probe
                // rays around the shading normal; a surface within the AO
                // radius occludes that direction. The occluded fraction
                // attenuates the AMBIENT term only (shadows keep handling
                // the directional terms), darkening crevices and contact
                // areas. Directions are deterministic (cosine-uniform polar,
                // golden-angle azimuth, per-ray hash rotation), so renders
                // stay reproducible.
                std::vector<double> aoScale(nRays, 1.0);
                if (aoRadius > 0.0)
                {
                    std::vector<int> hidx;
                    hidx.reserve(nRays);
                    for (int j = 0; j < nRays; ++j)
                        if (best[j].found)
                            hidx.push_back(j);
                    if (!hidx.empty())
                    {
                        const int NS = aoSamples < 2 ? 2 : (aoSamples > 32 ? 32 : aoSamples);
                        std::vector<Ray> ar(hidx.size() * size_t(NS));
                        for (size_t k = 0; k < hidx.size(); ++k)
                        {
                            const Hit& h = best[hidx[k]];
                            Vec3 Vv = (eyeVec() - h.pos).normalized();
                            Vec3 Nn = (h.normal.dot(Vv) < 0) ? -h.normal : h.normal;
                            const double eps = subRayOffset(h, compiled, paramThreshold);
                            const Vec3 org = h.pos + Nn * eps;
                            const Vec3 ax = std::fabs(Nn.z) < 0.9
                                         ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
                            const Vec3 T = Nn.cross(ax).normalized();
                            const Vec3 B = Nn.cross(T);
                            const double rot = 6.283185307179586
                                * rtHash01((unsigned long long)(hidx[k]) * 2654435761ull
                                           + 17ull);
                            for (int s = 0; s < NS; ++s)
                            {
                                const double fs = (double(s) + 0.5) / double(NS);
                                const double phi = std::acos(1.0 - fs);
                                const double th = 2.399963229728653 * s + rot;
                                const Vec3 dir = Nn * std::cos(phi)
                                    + (T * std::cos(th) + B * std::sin(th)) * std::sin(phi);
                                const size_t x = k * size_t(NS) + size_t(s);
                                ar[x].o = org;
                                ar[x].d = dir;
                                ar[x].tMin = 1e-3;
                            }
                        }
                        std::vector<Hit> ab(ar.size());
                        for (size_t i = 0; i < compiled.size(); ++i)
                        {
                            const CompiledSurface& cs = *compiled[i];
                            if (!cs.visible)
                                continue;
                            std::vector<Hit> ah(ar.size());
                            marchSurface(cs, ar, ah);
                            for (size_t x = 0; x < ar.size(); ++x)
                                if (ah[x].found && (!ab[x].found || ah[x].t < ab[x].t))
                                    ab[x] = ah[x];
                        }
                        for (size_t k = 0; k < hidx.size(); ++k)
                        {
                            int occCount = 0;
                            for (int s = 0; s < NS; ++s)
                            {
                                const size_t x = k * size_t(NS) + size_t(s);
                                if (ab[x].found && ab[x].t < aoRadius)
                                    ++occCount;
                            }
                            const double sc = 1.0 - aoIntensity
                                            * (double(occCount) / double(NS));
                            aoScale[hidx[k]] = sc < 0.0 ? 0.0 : sc;
                        }
                    }
                }

                // Transparency: rays whose first hit is see-through are
                // re-traced behind it (batched, up to 4 hits deep) and the
                // hit chain is composited back-to-front over the background,
                // mirroring the viewer's GL_SRC_ALPHA / GL_ONE_MINUS_SRC_ALPHA
                // blending of translucent fragments. Opaque scenes take the
                // fast path unchanged.
                std::vector<Rgba> shaded(nRays);
                std::vector<int> trIdx;
                for (int j = 0; j < nRays; ++j)
                {
                    shaded[j] = shadeHit(best[j], compiled, nullptr,
                                         shadowOcc.empty() ? nullptr : &shadowOcc[j],
                                         aoScale[j], &rays[j].d);
                    if (best[j].found && saturate(shaded[j].a) < 1.0 - 1e-6)
                        trIdx.push_back(j);
                }
                if (!trIdx.empty())
                {
                    std::vector<double> trNext(trIdx.size(), 0.0);
                    std::vector<std::vector<Hit> > chains(trIdx.size());
                    std::vector<int> active(trIdx.size());
                    for (size_t k = 0; k < trIdx.size(); ++k)
                    {
                        active[k] = int(k);
                        trNext[k] = best[trIdx[k]].t;
                        chains[k].push_back(best[trIdx[k]]);
                    }
                    for (int depth = 0; depth < 3 && !active.empty(); ++depth)
                    {
                        std::vector<Ray> trrays;
                        trrays.reserve(active.size());
                        for (size_t a = 0; a < active.size(); ++a)
                        {
                            const int j = trIdx[active[a]];
                            Ray r = rays[j];
                            // Step strictly past the previous hit so the
                            // scan cannot re-detect the same surface.
                            const double tp = trNext[active[a]];
                            r.tMin = tp + 1e-3 * (1.0 + tp);
                            trrays.push_back(r);
                        }
                        std::vector<Hit> th(trrays.size());
                        for (size_t i = 0; i < compiled.size(); ++i)
                        {
                            const CompiledSurface& cs = *compiled[i];
                            if (!cs.visible)
                                continue;
                            std::vector<Hit> hits2;
                            marchSurface(cs, trrays, hits2);
                            for (size_t k = 0; k < trrays.size(); ++k)
                                if (hits2[k].found && (!th[k].found || hits2[k].t < th[k].t))
                                {
                                    th[k] = hits2[k];
                                    th[k].surface = int(i);
                                }
                        }
                        std::vector<int> nextActive;
                        for (size_t a = 0; a < active.size(); ++a)
                            if (th[a].found)
                            {
                                const int k = active[a];
                                chains[k].push_back(th[a]);
                                trNext[k] = th[a].t;
                                nextActive.push_back(k);
                            }
                        active.swap(nextActive);
                    }
                    for (size_t k = 0; k < trIdx.size(); ++k)
                    {
                        // Composite back-to-front (Porter-Duff "over").
                        const Rgba miss = missColor(rays[trIdx[k]].d);
                        Vec3 col(miss.r, miss.g, miss.b);
                        for (int m = int(chains[k].size()) - 1; m >= 0; --m)
                        {
                            const Rgba c = shadeHit(chains[k][m], compiled, nullptr,
                                                    nullptr, 1.0, &rays[trIdx[k]].d);
                            const double a = saturate(c.a);
                            col.x = c.r * a + (1.0 - a) * col.x;
                            col.y = c.g * a + (1.0 - a) * col.y;
                            col.z = c.b * a + (1.0 - a) * col.z;
                        }
                        shaded[trIdx[k]] = Rgba{col.x, col.y, col.z, 1.0};
                    }
                }

                // ---- Glass transmission (POV-Ray interior{} / "RayTrace"."Glass")
                // Glass surfaces render as refractive glass: a Snell-refracted
                // transmission ray per primary hit, recursively traced through
                // nested crossings with Beer-Lambert absorption tinted by the
                // surface albedo, total internal reflection (mirror) past the
                // critical angle, and non-glass hits shaded normally (the
                // floor seen through the ball). The Fresnel mirror term is
                // added afterwards by the reflection pass, which is
                // special-cased for glass surfaces.
                const int maxGlassDepth = 4;
                // absorb = transmittance so far (RGB), inside = ray is within
                // glass, entryT = t of the current entry crossing (the
                // absorption segment is measured from it).
                std::function<std::vector<Rgba>(std::vector<Ray>&, int,
                                                std::vector<Rgba>&,
                                                std::vector<char>&,
                                                std::vector<double>&)> traceGlass =
                    [&](std::vector<Ray>& gr, int depth,
                        std::vector<Rgba>& absorb, std::vector<char>& inside,
                        std::vector<double>& entryT) -> std::vector<Rgba>
                    {
                        const size_t n = gr.size();
                        std::vector<Hit> best2(n);
                        for (size_t i = 0; i < compiled.size(); ++i)
                        {
                            const CompiledSurface& cs = *compiled[i];
                            if (!cs.visible)
                                continue;
                            std::vector<Hit> hh(n);
                            marchSurface(cs, gr, hh);
                            for (size_t j = 0; j < n; ++j)
                                if (hh[j].found && (!best2[j].found || hh[j].t < best2[j].t))
                                { best2[j] = hh[j]; best2[j].surface = int(i); }
                        }
                        std::vector<Rgba> out(n);
                        std::vector<Ray> sub;
                        std::vector<int> subIdx;
                        std::vector<Rgba> subAbs;
                        std::vector<char> subIn;
                        std::vector<double> subET;
                        for (size_t j = 0; j < n; ++j)
                        {
                            if (!best2[j].found)
                            {
                                const Rgba m = missColor(gr[j].d);
                                out[j] = Rgba{absorb[j].r * m.r, absorb[j].g * m.g,
                                              absorb[j].b * m.b, 1.0};
                                continue;
                            }
                            const Hit& h = best2[j];
                            const CompiledSurface& cs = *compiled[h.surface];
                            if (!cs.glass || depth >= maxGlassDepth)
                            {
                                // Non-glass surface (or the crossing budget is
                                // spent): shade it normally through the
                                // accumulated transmittance.
                                Rgba alb{0, 0, 0, 1};
                                const Rgba s = shadeHit(h, compiled, &alb);
                                out[j] = Rgba{absorb[j].r * s.r, absorb[j].g * s.g,
                                              absorb[j].b * s.b, 1.0};
                                continue;
                            }
                            // Glass crossing: orient N against the incoming ray.
                            Vec3 N = h.normal.normalized();
                            if (gr[j].d.dot(N) > 0)
                                N = -N;
                            const double cosI = saturate(-gr[j].d.dot(N));
                            const double eta = inside[j] ? cs.glassIor
                                                         : (1.0 / cs.glassIor);
                            const double sin2T = eta * eta * (1.0 - cosI * cosI);
                            Rgba alb{0, 0, 0, 1};
                            shadeHit(h, compiled, &alb);   // absorption tint
                            const double eps = subRayOffset(h, compiled, paramThreshold);
                            Ray r2;
                            r2.tMin = 1e-3;
                            if (sin2T > 1.0)
                            {
                                // Total internal reflection: mirror, stay inside.
                                const Vec3 R = gr[j].d - N * (2.0 * gr[j].d.dot(N));
                                r2.o = h.pos + R * eps;
                                r2.d = R;
                            }
                            else
                            {
                                // Snell transmission (vector form):
                                // T = eta*d + N*(eta*cosI - sqrt(1 - sin2T)).
                                // (The incident direction must be scaled by
                                // eta — without it the ray does not bend
                                // according to Snell's law and the refracted
                                // image fails to invert, e.g. the checker
                                // floor appears at the TOP of glass balls
                                // instead of the bottom.)
                                const Vec3 T = (gr[j].d * eta
                                                + N * (eta * cosI - std::sqrt(1.0 - sin2T)))
                                                   .normalized();
                                r2.o = h.pos + T * eps;
                                r2.d = T;
                                // Beer-Lambert absorption over the in-glass
                                // segment (exit crossings only): rich colour
                                // through thick glass, near-clear at a graze.
                                if (inside[j])
                                {
                                    const double seg = std::max(h.t - entryT[j], 0.0);
                                    // POV-Ray interior fade:
                                    //   transmittance = fade_color^((d/fadeDistance)^fadePower)
                                    // with fade_color = the surface albedo.
                                    // Quadratic in distance (power 2): thick
                                    // paths sink deep into the colour while
                                    // grazing thin paths stay bright — the
                                    // signature of POV glass.
                                    const double fd = cs.glassFadeDist > 0.0
                                        ? cs.glassFadeDist : glassFadeDist;
                                    const double fp = cs.glassFadePower > 0.0
                                        ? cs.glassFadePower : glassFadePower;
                                    const double e = std::pow(seg / std::max(fd, 1e-6),
                                                              std::max(fp, 0.1));
                                    absorb[j].r *= std::pow(std::max(alb.r, 0.0), e);
                                    absorb[j].g *= std::pow(std::max(alb.g, 0.0), e);
                                    absorb[j].b *= std::pow(std::max(alb.b, 0.0), e);
                                }
                                subIn.push_back(inside[j] ? char(0) : char(1));
                                subET.push_back(inside[j] ? entryT[j] : h.t);
                                subAbs.push_back(absorb[j]);
                                subIdx.push_back(int(j));
                                sub.push_back(r2);
                                continue;
                            }
                            subIn.push_back(inside[j]);
                            subET.push_back(entryT[j]);
                            subAbs.push_back(absorb[j]);
                            subIdx.push_back(int(j));
                            sub.push_back(r2);
                        }
                        if (!sub.empty())
                        {
                            const std::vector<Rgba> subCols =
                                traceGlass(sub, depth + 1, subAbs, subIn, subET);
                            for (size_t k = 0; k < subIdx.size(); ++k)
                                out[subIdx[k]] = subCols[k];
                        }
                        return out;
                    };
                    {
                        // Primary glass hits: refract INTO the glass and
                        // replace the opaque diffuse shading with the
                        // transmitted colour.
                        std::vector<Ray> gr;
                        std::vector<int> gIdx;
                        std::vector<Rgba> gAbs;
                        std::vector<char> gIn;
                        std::vector<double> gET;
                        for (int j = 0; j < nRays; ++j)
                        {
                            if (!best[j].found)
                                continue;
                            const CompiledSurface& cs = *compiled[best[j].surface];
                            if (!cs.glass)
                                continue;
                            Vec3 N = best[j].normal.normalized();
                            if (rays[j].d.dot(N) > 0)
                                N = -N;
                            const double cosI = saturate(-rays[j].d.dot(N));
                            const double eta = 1.0 / cs.glassIor;
                            const double sin2T = eta * eta * (1.0 - cosI * cosI);
                            Vec3 T;
                            if (sin2T > 1.0)
                                T = (rays[j].d - N * (2.0 * rays[j].d.dot(N))).normalized();
                            else
                                // Vector Snell: T = eta*d + N*(eta*cosI - sqrt(k)).
                                T = (rays[j].d * eta
                                     + N * (eta * cosI - std::sqrt(1.0 - sin2T)))
                                       .normalized();
                            const double eps = subRayOffset(best[j], compiled, paramThreshold);
                            Ray r2;
                            r2.o = best[j].pos + T * eps;
                            r2.d = T;
                            r2.tMin = 1e-3;
                            gr.push_back(r2);
                            gIdx.push_back(j);
                            gAbs.push_back(Rgba{1, 1, 1, 1});
                            gIn.push_back(char(1));
                            // The entry crossing IS this ray's origin: the
                            // absorption segment is measured from t = 0 (using
                            // the camera ray's t here would make the segment
                            // length negative and skip absorption entirely —
                            // the balls would render crystal-clear).
                            gET.push_back(0.0);
                        }
                        if (!gr.empty())
                        {
                            const std::vector<Rgba> cols = traceGlass(gr, 1, gAbs, gIn, gET);
                            for (size_t k = 0; k < gIdx.size(); ++k)
                            {
                                const Rgba& c = cols[k];
                                // Inner glow: real glass scatters a little
                                // light; a fraction of the surface's own
                                // lit shading added to the transmission gives
                                // the luminous look of thick coloured glass
                                // (pure transmission renders stacked balls
                                // nearly black).
                                Rgba alb{0, 0, 0, 1};
                                const Rgba lit = shadeHit(best[gIdx[k]], compiled, &alb);
                                const CompiledSurface& gcs = *compiled[best[gIdx[k]].surface];
                                const double kGlow = gcs.glassGlow > 0.0 ? gcs.glassGlow
                                                                         : glassGlow;
                                shaded[gIdx[k]] = Rgba{c.r + kGlow * lit.r,
                                                       c.g + kGlow * lit.g,
                                                       c.b + kGlow * lit.b, 1.0};
                                // Direct dielectric specular (POV finish
                                // { phong ... }): additive, UNtinted by the
                                // glass colour, and independent of Fresnel
                                // and Beer-Lambert absorption — the crisp
                                // white highlight dot on every ball. (The
                                // glow term above carries only glassGlow of
                                // shadeHit's specular, which is far too
                                // faint to read as a highlight.)
                                if (glassSpec > 0.0 && !lights.empty())
                                {
                                    const Hit& bh = best[gIdx[k]];
                                    Vec3 Nn = bh.normal.normalized();
                                    if (rays[gIdx[k]].d.dot(Nn) > 0)
                                        Nn = -Nn;
                                    const Vec3 Dd = rays[gIdx[k]].d;
                                    double sr = 0, sg = 0, sb = 0;
                                    for (size_t li = 0; li < lights.size(); ++li)
                                    {
                                        const Light& Lg = lights[li];
                                        const Vec3 Lv = effLightVec(li, bh.pos) - bh.pos;
                                        const double ll = std::sqrt(Lv.x * Lv.x
                                                                  + Lv.y * Lv.y
                                                                  + Lv.z * Lv.z);
                                        if (ll < 1e-9) continue;
                                        const Vec3 Lhat = Lv * (1.0 / ll);
                                        // Blinn half vector: H = normalize(L + V),
                                        // V = -ray direction.
                                        const Vec3 Hv = Lhat - Dd;
                                        const double hl = std::sqrt(Hv.x * Hv.x
                                                                  + Hv.y * Hv.y
                                                                  + Hv.z * Hv.z);
                                        if (hl < 1e-9) continue;
                                        const double ndh = Nn.dot(Hv) / hl;
                                        if (ndh <= 0.0) continue;
                                        const double sh = Lg.shininess > 0.0
                                                        ? Lg.shininess : 1.0;
                                        const double sp = std::pow(ndh, sh);
                                        sr += Lg.specular.r * sp;
                                        sg += Lg.specular.g * sp;
                                        sb += Lg.specular.b * sp;
                                    }
                                    Rgba& oc = shaded[gIdx[k]];
                                    oc.r += sr * glassSpec;
                                    oc.g += sg * glassSpec;
                                    oc.b += sb * glassSpec;
                                }
                            }
                        }
                    }

                // ---- Reflection (POV-Ray style mirror) ---------------------
                // Rays whose primary hit is reflective spawn a reflection ray;
                // the reflected colors are traced recursively (batched per
                // depth level) and composited over the primary color.
                // Glass and metal surfaces always get their mirror term,
                // even without a Reflection block in the script.
                bool anyGlass = false, anyMetal = false;
                for (size_t i = 0; i < compiled.size(); ++i)
                    if (compiled[i]->visible &&
                        (compiled[i]->glass || compiled[i]->isMetal))
                    { anyGlass = anyGlass || compiled[i]->glass;
                      anyMetal = anyMetal || compiled[i]->isMetal; }
                if ((reflection.amountMax > 0.0 || reflection.amountMin > 0.0
                     || anyGlass || anyMetal)
                    && reflection.maxDepth >= 1)
                {
                    // Mirror weight for a glass surface: the Schlick Fresnel
                    // term CLAMPED between reflection bounds
                    // (POV finish { reflection { min, max fresnel on } }).
                    // Defaults 0.08..0.25 — pure Schlick would blow grazing
                    // rims out to a full mirror; the clamped look is the
                    // classic POV glass.
                    auto glassWeight = [this](double ior, double cosI) -> double
                    {
                        cosI = saturate(cosI);
                        const double r0 = (ior - 1.0) / (ior + 1.0);
                        const double f0 = r0 * r0;
                        const double x = 1.0 - cosI;
                        const double F = f0 + (1.0 - f0) * x * x * x * x * x;
                        const double rMin = reflection.amountMin > 0.0
                                          ? reflection.amountMin : 0.08;
                        const double rMax = reflection.amountMax > 0.0
                                          ? reflection.amountMax : 0.25;
                        return saturate(rMin + (rMax - rMin) * F);
                    };
                    // Reflectance weight for a given cosine of incidence
                    // (POV-Ray's reflection block: min/max + fresnel/falloff).
                    auto reflectionWeight = [this](double cosI) -> double
                    {
                        cosI = saturate(cosI);
                        const double x = 1.0 - cosI;
                        double w;
                        if (reflection.fresnel)
                        {
                            const double r0 = (reflection.ior - 1.0) / (reflection.ior + 1.0);
                            const double f0 = r0 * r0;
                            w = f0 + (1.0 - f0) * x * x * x * x * x;   // Schlick
                        }
                        else
                            w = (reflection.falloff > 0.0) ? std::pow(x, reflection.falloff) : 1.0;
                        return saturate(reflection.amountMin
                                        + (reflection.amountMax - reflection.amountMin) * w);
                    };
                    // Metal mirror weight: Fresnel-ish clamp (POV metals
                    // reflect 60-95%, no dielectric F0 dip).
                    auto metalWeight = [](double cosI) -> double
                    {
                        const double x = 1.0 - saturate(cosI);
                        return saturate(0.72 + 0.23 * x * x);
                    };
                    // Composite a reflected color over a base color
                    // (metallic tint + iridescence + exponent + linear blend).
                    auto applyReflection = [this](const Rgba& base, Rgba refl,
                                                  double amount, const Rgba& albedo,
                                                  double cosI, bool metal) -> Rgba
                    {
                        if (metal || reflection.metallic)
                        {
                            refl.r *= albedo.r; refl.g *= albedo.g; refl.b *= albedo.b;
                        }
                        if (iridescence && iridAmount > 0.0)
                        {
                            // Thin-film interference: optical path difference
                            // of a film (index n, thickness d in nm) seen at
                            // the reflection angle; the per-channel cosine
                            // phase produces the oil-slick hue sweep.
                            const double ci = saturate(std::fabs(cosI));
                            const double st2 = (1.0 - ci * ci) / (iridIor * iridIor);
                            const double ct = std::sqrt(std::max(0.0, 1.0 - st2));
                            const double opd = 2.0 * iridIor * iridThickness * ct;
                            const double twoPi = 6.283185307179586;
                            refl.r *= 1.0 + iridAmount * std::cos(twoPi * opd / 650.0);
                            refl.g *= 1.0 + iridAmount * std::cos(twoPi * opd / 550.0);
                            refl.b *= 1.0 + iridAmount * std::cos(twoPi * opd / 470.0);
                        }
                        if (reflection.exponent != 1.0)
                        {
                            refl.r = std::pow(saturate(refl.r), reflection.exponent);
                            refl.g = std::pow(saturate(refl.g), reflection.exponent);
                            refl.b = std::pow(saturate(refl.b), reflection.exponent);
                        }
                        return Rgba{ base.r * (1.0 - amount) + refl.r * amount,
                                     base.g * (1.0 - amount) + refl.g * amount,
                                     base.b * (1.0 - amount) + refl.b * amount,
                                     1.0 };
                    };
                    // Reflection ray from a hit: mirror direction about the
                    // normal, origin offset along the ray-facing side so the
                    // scan cannot re-detect the same surface. The offset must
                    // clear the surface's hit-acceptance shell (subRayOffset)
                    // or the mirror reflects the very point it left.
                    auto reflectionRay = [&](const Ray& r, const Hit& h) -> Ray
                    {
                        Vec3 N = h.normal.normalized();
                        if (r.d.dot(N) > 0)
                            N = -N;                      // face the incoming ray
                        const Vec3 R = r.d - N * (2.0 * r.d.dot(N));
                        const double eps = subRayOffset(h, compiled, paramThreshold);
                        Ray r2;
                        r2.o = h.pos + N * eps;
                        r2.d = R;
                        r2.tMin = 1e-3;
                        return r2;
                    };
                    // Recursive batched reflection trace: returns the final
                    // color of each ray (deeper reflections already composited).
                    std::function<std::vector<Rgba>(std::vector<Ray>&, int)> traceReflected =
                        [&](std::vector<Ray>& rr, int depth) -> std::vector<Rgba>
                        {
                            const size_t n = rr.size();
                            std::vector<Hit> best2(n);
                            for (size_t i = 0; i < compiled.size(); ++i)
                            {
                                const CompiledSurface& cs = *compiled[i];
                                if (!cs.visible)
                                    continue;
                                std::vector<Hit> hh(n);
                                marchSurface(cs, rr, hh);
                                for (size_t j = 0; j < n; ++j)
                                    if (hh[j].found && (!best2[j].found || hh[j].t < best2[j].t))
                                    {
                                        best2[j] = hh[j];
                                        best2[j].surface = int(i);
                                    }
                            }
                            std::vector<Rgba> out(n);
                            std::vector<Ray> sub;
                            std::vector<int> subIdx;
                            std::vector<double> subAmt;
                            std::vector<double> subCos;
                            std::vector<Rgba> subAlbedo;
                            for (size_t j = 0; j < n; ++j)
                            {
                                if (!best2[j].found)
                                {
                                    out[j] = missColor(rr[j].d);
                                    continue;
                                }
                                const Hit& h = best2[j];
                                Rgba albedo{0, 0, 0, 1};
                                out[j] = shadeHit(h, compiled, &albedo);
                                if (depth >= reflection.maxDepth)
                                    continue;
                                if (compiled[h.surface]->noReflection)
                                    continue;
                                const double amount = compiled[h.surface]->glass
                                    ? glassWeight(compiled[h.surface]->glassIor,
                                                  std::fabs(rr[j].d.dot(h.normal)))
                                    : (compiled[h.surface]->isMetal
                                        ? metalWeight(std::fabs(rr[j].d.dot(h.normal)))
                                        : reflectionWeight(std::fabs(rr[j].d.dot(h.normal))));
                                if (amount <= 1e-4)
                                    continue;
                                sub.push_back(reflectionRay(rr[j], h));
                                subIdx.push_back(int(j));
                                subAmt.push_back(amount);
                                subCos.push_back(std::fabs(rr[j].d.dot(h.normal)));
                                subAlbedo.push_back(albedo);
                            }
                            if (!sub.empty())
                            {
                                const std::vector<Rgba> subColors = traceReflected(sub, depth + 1);
                                for (size_t k = 0; k < subIdx.size(); ++k)
                                    out[subIdx[k]] = applyReflection(out[subIdx[k]],
                                                 subColors[k], subAmt[k], subAlbedo[k],
                                                 subCos[k], compiled[best2[subIdx[k]].surface]->isMetal);
                            }
                            return out;
                        };

                    std::vector<Ray> reflRays;
                    std::vector<int> reflIdx;
                    std::vector<double> reflAmt;
                    std::vector<double> reflCos;
                    std::vector<Rgba> reflAlbedo;
                    std::vector<char> reflMetal;
                    for (int j = 0; j < nRays; ++j)
                    {
                        if (!best[j].found)
                            continue;
                        if (compiled[best[j].surface]->noReflection)
                            continue;
                        const double amount = compiled[best[j].surface]->glass
                            ? glassWeight(compiled[best[j].surface]->glassIor,
                                          std::fabs(rays[j].d.dot(best[j].normal)))
                            : (compiled[best[j].surface]->isMetal
                                ? metalWeight(std::fabs(rays[j].d.dot(best[j].normal)))
                                : reflectionWeight(std::fabs(rays[j].d.dot(best[j].normal))));
                        if (amount <= 1e-4)
                            continue;
                        reflRays.push_back(reflectionRay(rays[j], best[j]));
                        reflIdx.push_back(j);
                        reflAmt.push_back(amount);
                        reflCos.push_back(std::fabs(rays[j].d.dot(best[j].normal)));
                        Rgba albedo{0, 0, 0, 1};
                        shadeHit(best[j], compiled, &albedo);
                        reflAlbedo.push_back(albedo);
                        reflMetal.push_back(compiled[best[j].surface]->isMetal ? char(1) : char(0));
                    }
                    if (!reflIdx.empty())
                    {
                        const std::vector<Rgba> reflColors = traceReflected(reflRays, 1);
                        for (size_t k = 0; k < reflIdx.size(); ++k)
                        {
                            const int j = reflIdx[k];
                            shaded[j] = applyReflection(shaded[j], reflColors[k],
                                                       reflAmt[k], reflAlbedo[k],
                                                       reflCos[k],
                                                       reflMetal[k] != 0);
                        }
                    }
                }
                // ---- Fog (opt-in, "RayTrace".Atmosphere.Fog) ----------------
                // Exponential distance fog on surface hits: the shaded color
                // blends toward the fog color by 1 - exp(-density * t), giving
                // atmospheric depth. The background/miss color is not fogged.
                if (fogDensity > 0.0)
                {
                    for (int j = 0; j < nRays; ++j)
                    {
                        if (!best[j].found)
                            continue;
                        const double f = saturate(1.0 - std::exp(-fogDensity * best[j].t));
                        shaded[j].r += (fogColor.r - shaded[j].r) * f;
                        shaded[j].g += (fogColor.g - shaded[j].g) * f;
                        shaded[j].b += (fogColor.b - shaded[j].b) * f;
                    }
                }
                for (int px = px0; px < px1; ++px)
                {
                    double ar = 0, ag = 0, ab = 0;
                    int count = 0;
                    for (int s = 0; s < nsamples; ++s)
                    {
                        const Rgba& col = shaded[(px - px0) * nsamples + s];
                        ar += col.r; ag += col.g; ab += col.b;
                        ++count;
                    }
                    if (count > 0) { ar /= count; ag /= count; ab /= count; }
                    // Tone mapping (linear, pre-gamma).
                    if (toneMap == 1)
                    { ar = toneMap1(ar); ag = toneMap1(ag); ab = toneMap1(ab); }
                    else if (toneMap == 2)
                    { ar = toneMap2(ar); ag = toneMap2(ag); ab = toneMap2(ab); }
                    // Gamma correction.
                    ar = std::pow(saturate(ar), invGamma);
                    ag = std::pow(saturate(ag), invGamma);
                    ab = std::pow(saturate(ab), invGamma);
                    line[px] = qRgb(int(ar * 255.0 + 0.5), int(ag * 255.0 + 0.5),
                                    int(ab * 255.0 + 0.5));
                }
            }
        };

        auto worker = [&]()
        {
            try
            {
                std::vector<std::unique_ptr<MPParser> > ownership;
                std::vector<std::pair<std::string, MPParser*> > funcLinks;
                std::vector<double> sharedSlots;
                std::vector<std::unique_ptr<MPParserC> > ownershipC;
                std::vector<std::pair<std::string, MPParserC*> > funcLinksC;
                std::vector<MPParserC::Cplx> sharedSlotsC;
                std::vector<std::unique_ptr<CompiledSurface> > compiled =
                    compileSurfaces(ownership, funcLinks, sharedSlots,
                                    ownershipC, funcLinksC, sharedSlotsC);
                for (;;)
                {
                    const int row = nextRow.fetch_add(1);
                    if (row >= height)
                        break;
                    // Cancellation: abort promptly even inside an expensive row.
                    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
                    {
                        aborted.store(true);
                        break;
                    }
                    renderRow(row, compiled);
                    // Publish the finished scanline to the progressive
                    // preview (GUI polls the version counter).
                    if (previewSink)
                    {
                        QMutexLocker lk(&previewSink->mutex);
                        if (!previewSink->img.isNull())
                            std::memcpy(previewSink->img.scanLine(row),
                                        image.scanLine(row),
                                        std::size_t(width) * 4u);
                        previewSink->version.fetch_add(1);
                    }
                    if (progressCounter)
                        progressCounter->store(int(float(rowsDone.fetch_add(1) + 1) * 100.0f / float(height)));
                }
            }
            catch (...)
            {
                aborted.store(true);
            }
        };

        unsigned nThreads = unsigned(std::thread::hardware_concurrency());
        if (nThreads < 1) nThreads = 1;
        if (nThreads > 32) nThreads = 32;
        if (nThreads > unsigned(height) || width * height < 65536)
            nThreads = 1;
        lastThreads = nThreads;

        std::vector<std::thread> pool;
        for (unsigned t = 1; t < nThreads; ++t)
            pool.push_back(std::thread(worker));
        worker();
        for (size_t t = 0; t < pool.size(); ++t)
            pool[t].join();

        if (aborted.load())
            return QImage();
        return image;
    }

    // Compile the internal-function parsers and the surfaces into a private
    // scene. Every render thread builds its own copy: MPParser
    // instances carry per-parser scratch state and are not thread-safe.
    std::vector<std::unique_ptr<CompiledSurface> > compileSurfaces(
        std::vector<std::unique_ptr<MPParser> >& ownership,
        std::vector<std::pair<std::string, MPParser*> >& funcLinks,
        std::vector<double>& sharedSlots,
        std::vector<std::unique_ptr<MPParserC> >& ownershipC,
        std::vector<std::pair<std::string, MPParserC*> >& funcLinksC,
        std::vector<MPParserC::Cplx>& sharedSlotsC)
    {
        // Model-wide psh()/get() slot storage shared by every parser of this
        // thread (mirrors MathMod's SharedSlots): a function reads slots
        // written by its caller (e.g. InitPrep fills the slots that
        // SphereDE/get() consume). Sized like AllocateStackMemory(batch, 64)
        // private storage (nbvar*batch).
        if (sharedSlots.empty())
            sharedSlots.assign(batch * 64, 0.0);
        for (size_t i = 0; i < internalFuncs.size(); ++i)
        {
            const std::string& name = internalFuncs[i].first;
            const std::string& vars = internalFuncs[i].second.first;
            const std::string& expr = internalFuncs[i].second.second;
            MPParser* p = new MPParser();
            p->AddConstant("pi", kPi);
            for (size_t c = 0; c < constants.size(); ++c)
                p->AddConstant(constants[c].first, constants[c].second);
            // Link previously defined internal functions (definition order).
            for (size_t f = 0; f < funcLinks.size(); ++f)
                p->AddFunction(funcLinks[f].first, *funcLinks[f].second);
            // Imported built-in functions (the model's "Import" list).
            for (size_t f = 0; f < ptrFuncs.size(); ++f)
                p->AddFunction(ptrFuncs[f].name, ptrFuncs[f].fn, ptrFuncs[f].param);
            p->Parse(expr, vars);
            if (p->GetParseErrorType() != mmp::FP_NO_ERROR)
            {
                std::cerr << "[RayTracer] internal function \"" << name << "\" failed: "
                          << p->ErrorMsg() << std::endl;
                delete p;
                continue;
            }
            p->AllocateStackMemory(batch, 64);
            p->SetSharedStackSave(&sharedSlots);
            ownership.push_back(std::unique_ptr<MPParser>(p));
            funcLinks.push_back(std::make_pair(name, p));
        }

        // Complex internal functions (Param3D_C "Funct"): fixed vars
        // "u,v,t,Z", private complex slot storage shared with the complex
        // parsers below.
        if (sharedSlotsC.empty())
            sharedSlotsC.assign(batch * 64, MPParserC::Cplx(0.0, 0.0));
        for (size_t i = 0; i < internalFuncsC.size(); ++i)
        {
            const std::string& name = internalFuncsC[i].first;
            const std::string& expr = internalFuncsC[i].second;
            MPParserC* p = new MPParserC();
            p->AddConstant("pi", kPi);
            for (size_t c = 0; c < constants.size(); ++c)
                p->AddConstant(constants[c].first, constants[c].second);
            for (size_t f = 0; f < funcLinksC.size(); ++f)
                p->AddFunction(funcLinksC[f].first, *funcLinksC[f].second);
            p->Parse(expr, "u,v,t,Z");
            if (p->GetParseErrorType() == mmp::FP_NO_ERROR)
            {
                p->AllocateStackMemory(batch, 64);
                p->SetSharedStackSave(&sharedSlotsC);
                ownershipC.push_back(std::unique_ptr<MPParserC>(p));
                funcLinksC.push_back(std::make_pair(name, p));
            }
            else
            {
                std::cerr << "[RayTracer] complex parse error in \"" << expr
                          << "\": " << p->ErrorMsg() << std::endl;
                delete p;
            }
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
            cs->sphereTrace = s.sphereTrace;
            cs->hasBound = s.hasBound;
            cs->boundRadius = s.boundRadius;
            cs->boundCenter = Vec3(s.boundCenter.x(), s.boundCenter.y(), s.boundCenter.z());
            cs->hasBox = s.hasBox;
            cs->boxMin = Vec3(s.boxMin.x(), s.boxMin.y(), s.boxMin.z());
            cs->boxMax = Vec3(s.boxMax.x(), s.boxMax.y(), s.boxMax.z());
            cs->emissive = s.emissive;
            cs->noReflection = s.noReflection;
            cs->glass = s.glass;
            cs->glassIor = s.glassIor;
            cs->glassFadeDist = s.glassFadeDist;
            cs->glassFadePower = s.glassFadePower;
            cs->glassGlow = s.glassGlow;
            cs->hasTint = s.hasTint;
            cs->tint = s.tint;
            cs->shadingScale = s.shadingScale;
            cs->hasShininess = s.hasShininess;
            cs->shininess = s.shininess;
            cs->isMetal = s.isMetal;
            cs->subsurface = s.subsurface;
            cs->hasBumps = s.hasBumps;
            cs->bumpAmount = s.bumpAmount;
            cs->bumpScale = s.bumpScale;
            cs->ignoreColorOverride = s.ignoreColorOverride;
            cs->cndAccept = s.cndAccept;

            if (s.kind == Surface::Implicit)
            {
                cs->implicitSurf.reset(new ImplicitSurface());
                cs->implicitSurf->F = buildParser(s.implicitExpr, "x,y,z,t", constants, funcLinks, ptrFuncs, batch, &sharedSlots);
                if (!cs->implicitSurf->F)
                    continue;
            }
            else
            {
                cs->paramSurf.reset(new ParametricSurface());
                cs->paramSurf->isComplex = s.complexSurface;
                if (s.complexSurface)
                {
                    cs->paramSurf->fxC = buildParserC(s.fx, "u,v,t,Z", constants, funcLinksC, batch, &sharedSlotsC);
                    cs->paramSurf->fyC = buildParserC(s.fy, "u,v,t,Z", constants, funcLinksC, batch, &sharedSlotsC);
                    cs->paramSurf->fzC = buildParserC(s.fz, "u,v,t,Z", constants, funcLinksC, batch, &sharedSlotsC);
                    if (!cs->paramSurf->fxC || !cs->paramSurf->fyC || !cs->paramSurf->fzC)
                        continue;
                }
                else
                {
                    cs->paramSurf->fx = buildParser(s.fx, "u,v,t", constants, funcLinks, ptrFuncs, batch, &sharedSlots);
                    cs->paramSurf->fy = buildParser(s.fy, "u,v,t", constants, funcLinks, ptrFuncs, batch, &sharedSlots);
                    cs->paramSurf->fz = buildParser(s.fz, "u,v,t", constants, funcLinks, ptrFuncs, batch, &sharedSlots);
                    if (!cs->paramSurf->fx || !cs->paramSurf->fy || !cs->paramSurf->fz)
                        continue;
                }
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
            cs->shading.hasBackColor = s.shading.hasBackColor;
            cs->shading.backColor = s.shading.backColor;
            cs->shading.imageProjection = s.shading.imageProjection;
            cs->shading.flatMode = s.shading.flatMode;
            cs->shading.flatMinX = s.shading.flatMinX;
            cs->shading.flatMaxX = s.shading.flatMaxX;
            cs->shading.flatMinY = s.shading.flatMinY;
            cs->shading.flatMaxY = s.shading.flatMaxY;
            if (s.shading.mode == Shading::Image && !s.shading.image.isNull())
                cs->shading.image = s.shading.image.convertToFormat(QImage::Format_RGB32);
            // Shading parsers may reference cmpId (the component index, as in
            // MathMod's color parsers, e.g. two-tone textures keyed on it):
            // supply it as a constant when the surface's component is known.
            std::vector<std::pair<std::string, double> > shadeConst = constants;
            if (s.colorComponent >= 0)
                shadeConst.push_back(std::make_pair(std::string("cmpId"), double(s.colorComponent)));
            cs->shading.hsv = s.shading.hsv;
            if (s.complexSurface)
            {
                // NOTE: cmpId is NOT in the variable list — the bridge
                // supplies it as a constant (a name present in both the
                // Vars list and the constant table makes mmp reject the
                // parse). Z is therefore index 11.
                const std::string shVarsC =
                    "x,y,z,u,v,i_indx,j_indx,indx,max_i,max_j,t,Z";
                for (size_t c = 0; c < s.shading.texture.size(); ++c)
                {
                    MPParserC* p = buildParserC(s.shading.texture[c], shVarsC,
                                                shadeConst, funcLinksC, batch, &sharedSlotsC);
                    if (p) { ownershipC.push_back(std::unique_ptr<MPParserC>(p)); cs->shading.textureC.push_back(p); }
                }
            }
            else
            {
                for (size_t c = 0; c < s.shading.texture.size(); ++c)
                {
                    MPParser* p = buildParser(s.shading.texture[c], shVars, shadeConst, funcLinks, ptrFuncs, batch, &sharedSlots);
                    if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->shading.texture.push_back(p); }
                }
            }
            if (!s.shading.gradient.empty())
            {
                MPParser* p = buildParser(s.shading.gradient, shVars, shadeConst, funcLinks, ptrFuncs, batch, &sharedSlots);
                if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->shading.gradient = p; }
            }
            for (size_t c = 0; c < s.shading.stops.size(); ++c)
            {
                MPParser* p = buildParser(s.shading.stops[c], shVars, shadeConst, funcLinks, ptrFuncs, batch, &sharedSlots);
                if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->shading.stops.push_back(p); }
            }
            if (!s.shading.noise.empty())
            {
                MPParser* p = buildParser(s.shading.noise, shVars, shadeConst, funcLinks, ptrFuncs, batch, &sharedSlots);
                if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->shading.noise = p; }
            }
            if (!s.condition.empty())
            {
                MPParser* p = buildParser(s.condition, shVars, constants, funcLinks, ptrFuncs, batch, &sharedSlots);
                if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->condition = p; }
            }
            if (!s.bumpExpr.empty())
            {
                // Custom bump function: variables x,y,z,t (scalars only).
                MPParser* p = buildParser(s.bumpExpr, "x,y,z,t", constants,
                                          funcLinks, ptrFuncs, batch, &sharedSlots);
                if (p) { ownership.push_back(std::unique_ptr<MPParser>(p)); cs->bumpParser = p; }
            }
            compiled.push_back(std::move(cs));
        }

        return compiled;
    }

private:
    // Evaluate a domain bound (number or constant expression). "pi" is passed
    // as a variable here (not a constant) so expressions like "2*pi" work
    // without clashing with buildParser's pi constant.
    static double evalNumeric(const std::string& expr,
                              const std::vector<std::pair<std::string, double> >& constants,
                              const std::vector<std::pair<std::string, MPParser*> >& funcs)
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
        MPParser* p = new MPParser();
        for (size_t c = 0; c < constants.size(); ++c)
            if (constants[c].first != "pi")
                p->AddConstant(constants[c].first, constants[c].second);
        for (size_t f = 0; f < funcs.size(); ++f)
            p->AddFunction(funcs[f].first, *funcs[f].second);
        p->Parse(expr, "pi");
        if (p->GetParseErrorType() != mmp::FP_NO_ERROR)
        {
            delete p;
            return 0;
        }
        p->AllocateStackMemory(128, 64);
        double vals[1] = {kPi};
        double v = p->Eval(vals);
        delete p;
        return std::isfinite(v) ? v : 0;
    }

    // Shade the nearest hit: RGB per the viewer's Blinn-Phong model plus
    // the fragment alpha the viewer's shader would produce (light alphas
    // weighted by the surface color alpha) — the caller composites it.
    Rgba shadeHit(const Hit& best,
                  const std::vector<std::unique_ptr<CompiledSurface> >& compiled,
                  Rgba* albedoOut = nullptr,
                  const std::vector<Vec3>* shadow = nullptr,
                  double ambientScale = 1.0,
                  const Vec3* missDir = nullptr)
    {
        if (!best.found)
            return missDir ? missColor(*missDir)
                           : Rgba{background.r, background.g, background.b, 1.0};

        // Two-sided shading: determine facing BEFORE the albedo (Flat mode
        // picks front/back colors like the viewer), then flip the normal
        // toward the viewer for the lighting.
        Vec3 V = (eyeVec() - best.pos).normalized();
        const bool backFacing = best.normal.dot(V) < 0;

        // Albedo from the surface shading.
        const CompiledSurface& cs = *compiled[best.surface];
        Rgba albedo = cs.shading.eval(best.pos.x, best.pos.y, best.pos.z,
                                      best.u, best.v, time, backFacing);
        // Material presets with their own pigment replace the surface color
        // (unless the surface keeps its own — the checker floor).
        if (hasColorOverride && !cs.ignoreColorOverride)
            albedo = colorOverride;
        // Per-surface pigment (Materials[].Pigment / preset) replaces the
        // albedo; finish { ambient/diffuse } scales the lit body (metals
        // keep almost none).
        if (cs.hasTint)
            albedo = cs.tint;
        if (cs.shadingScale != 1.0)
        {
            albedo.r *= cs.shadingScale; albedo.g *= cs.shadingScale;
            albedo.b *= cs.shadingScale;
        }
        if (albedoOut)
            *albedoOut = albedo;
        // Emissive surfaces (the checker floor) ignore the lights.
        if (cs.emissive)
            return Rgba{albedo.r, albedo.g, albedo.b, albedo.a};

        Vec3 N = backFacing ? -best.normal : best.normal;

        // normal { bumps amount scale }: tilt N against the tangent-plane
        // component of the bump function's gradient (central differences).
        // Without a custom expression, a built-in sine turbulence stands in
        // for POV's default bumps pattern.
        if (cs.hasBumps && cs.bumpAmount != 0.0)
        {
            const double bs = cs.bumpScale > 0.0 ? cs.bumpScale : 1.0;
            const double e = 1e-3;
            double vals[4];
            auto bumpAt = [&](double x, double y, double z) -> double
            {
                if (cs.bumpParser)
                {
                    vals[0] = x; vals[1] = y; vals[2] = z; vals[3] = time;
                    const double v = cs.bumpParser->Eval(vals);
                    return std::isfinite(v) ? v : 0.0;
                }
                // Built-in turbulence (POV-style random-looking pattern).
                // High base frequency: POV 'bumps' patterns are fine-grained
                // even at small scales (scale 0.1 still reads as lumps).
                return 0.55 * std::sin(21.7 * x + 13.1 * y)
                     + 0.55 * std::sin(17.3 * y - 25.9 * z + 7.0)
                     + 0.40 * std::sin(31.1 * z + 19.7 * x - 11.0);
            };
            const double px = best.pos.x * bs, py = best.pos.y * bs, pz = best.pos.z * bs;
            const double gx = (bumpAt(px + e, py, pz) - bumpAt(px - e, py, pz)) / (2 * e);
            const double gy = (bumpAt(px, py + e, pz) - bumpAt(px, py - e, pz)) / (2 * e);
            const double gz = (bumpAt(px, py, pz + e) - bumpAt(px, py, pz - e)) / (2 * e);
            const Vec3 g(gx, gy, gz);
            const Vec3 gT = g - N * g.dot(N);          // tangent-plane part
            const double gl = gT.length();
            if (gl > 1e-12)
            {
                // Bounded tilt: more slope -> stronger bump, never flipping N.
                const double k = std::fabs(cs.bumpAmount) * std::min(gl, 4.0) / (gl + 1.0);
                const Vec3 Np = (N - gT * (k / gl)).normalized();
                if (Np.length() > 0.5)
                    N = Np;
            }
        }

        Rgba color{0, 0, 0, 0};
        for (size_t li = 0; li < lights.size(); ++li)
        {
            const Light& L = lights[li];
            // The viewer applies ambient unconditionally (fragColor starts
            // as lightAmbient * color1); only diffuse/specular need N.L.
            // Ambient is uniform environment light — a shadow never blocks
            // it, but ambient occlusion attenuates it (crevice darkening;
            // the RGB only, so the transparency logic is unaffected).
            color.r += L.ambient.r * albedo.r * ambientScale;
            color.g += L.ambient.g * albedo.g * ambientScale;
            color.b += L.ambient.b * albedo.b * ambientScale;
            color.a += L.ambient.a * albedo.a;
            // Shadow: the per-channel occluded fraction for this light (soft
            // shadows average light-disk samples) scales the directional
            // terms per channel — glass occluders tint the shadow instead of
            // blocking it (coloured shadows).
            const Vec3 occV = (shadow && li < shadow->size())
                             ? (*shadow)[li] : Vec3(0, 0, 0);
            if (occV.x >= 1.0 && occV.y >= 1.0 && occV.z >= 1.0)
                continue;
            // Distance attenuation (POV-Ray attenuation{}): point/area
            // lights with attenFactor > 0 fade with distance; directional
            // lights (sun) never attenuate.
            double atten = 1.0;
            if (!L.directional && L.attenFactor > 0.0)
            {
                const Vec3 dl = lightVec(li) - best.pos;
                atten = 1.0 / (1.0 + L.attenFactor * dl.length()
                                  / std::max(L.attenDistance, 1e-9));
            }
            // metallic=1 tints the highlight with the albedo; metallic=0
            // (dielectric — glass/plastic) keeps it white.
            const double sr = L.specularTinted ? albedo.r : 1.0;
            const double sg = L.specularTinted ? albedo.g : 1.0;
            const double sb = L.specularTinted ? albedo.b : 1.0;
            // Point light: one directional sample. Area light (radius > 0):
            // average the directional terms over a disk of L.radius around
            // the light position (broad soft highlights); the shadow term
            // still uses the light centre, so shadows stay as computed.
            const Vec3 Lp = effLightVec(li, best.pos);
            Vec3 offs[5];
            offs[0] = Vec3(0, 0, 0);
            int NS = 1;
            if (L.radius > 0.0)
            {
                Vec3 fwd = Lp - best.pos;
                const double fl = fwd.length();
                if (fl > 1e-12)
                {
                    fwd = fwd * (1.0 / fl);
                    const Vec3 ax = std::fabs(fwd.z) < 0.9 ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
                    const Vec3 uu = fwd.cross(ax).normalized();
                    const Vec3 vv = fwd.cross(uu).normalized();
                    for (int s = 1; s < 5; ++s)
                    {
                        const double th = s * 1.5707963267948966;
                        offs[s] = (uu * std::cos(th) + vv * std::sin(th)) * L.radius;
                    }
                    NS = 5;
                }
            }
            double dR = 0, dG = 0, dB = 0, dA = 0;
            // Subsurface transmit accumulates separately: it must survive
            // the object's OWN shadow — light bleeding through honey/jelly
            // passes through the very volume that casts the shadow.
            double dSR = 0, dSG = 0, dSB = 0;
            int cnt = 0;
            for (int s = 0; s < NS; ++s)
            {
                Vec3 Lv = Lp + offs[s] - best.pos;
                const double ll = Lv.length();
                if (ll < 1e-12)
                    continue;
                Lv = Lv * (1.0 / ll);
                const double ndl = N.dot(Lv);
                // Subsurface translucency (honey/jelly/wax): the diffuse
                // lobe wraps past the terminator, and light on the far
                // side BLEEDS through the body with a squared-albedo
                // tint — the deep amber/red glow of thick translucent
                // material lit from behind.
                double fd = 0.0, ft = 0.0;   // front diffuse / transmit weights
                if (cs.subsurface > 0.0)
                {
                    const double w = cs.subsurface;
                    fd = std::max(ndl, 0.0) / (1.0 + w);
                    ft = w * std::max(-ndl, 0.0) / (1.0 + w);
                }
                else
                {
                    if (ndl <= 0)
                        continue;
                    // POV-Ray brilliance: sharpen the diffuse falloff.
                    fd = (L.brilliance > 0.0) ? std::pow(ndl, L.brilliance) : ndl;
                }
                Vec3 H = (Lv + V).normalized();
                // finish { phong_size }: per-surface specular exponent.
                const double sh = cs.hasShininess ? cs.shininess : L.shininess;
                const double ndh = std::max(N.dot(H), 0.0);
                const double spec = (ndh > 0 && sh > 0) ? std::pow(ndh, sh) : 0.0;
                // Transmitted light takes an extra albedo multiplication
                // (squared albedo): channels the body absorbs least
                // dominate the bleed — amber honey, red jelly.
                const double tr = albedo.r * albedo.r, tg = albedo.g * albedo.g,
                              tb = albedo.b * albedo.b;
                dR += L.diffuse.r * albedo.r * fd + L.specular.r * sr * spec;
                dG += L.diffuse.g * albedo.g * fd + L.specular.g * sg * spec;
                dB += L.diffuse.b * albedo.b * fd + L.specular.b * sb * spec;
                dSR += L.diffuse.r * tr * ft;
                dSG += L.diffuse.g * tg * ft;
                dSB += L.diffuse.b * tb * ft;
                // Alpha mirrors the shader's fragColor.a: light alphas
                // weighted by the surface color alpha (GL then clamps).
                dA += L.diffuse.a * albedo.a * ndl + L.specular.a * albedo.a * spec;
                ++cnt;
            }
            if (cnt > 0)
            {
                const double invA = atten / double(cnt);
                color.r += (1.0 - saturate(occV.x)) * invA * dR;
                color.g += (1.0 - saturate(occV.y)) * invA * dG;
                color.b += (1.0 - saturate(occV.z)) * invA * dB;
                const double occL = 0.3333 * (saturate(occV.x) + saturate(occV.y)
                                              + saturate(occV.z));
                color.a += (1.0 - occL) * invA * dA;
                // Transmitted light: the shadow may dim it (the light path
                // through the body is longer than a straight shot) but
                // never erase it — otherwise a backlit jelly/honey blob
                // renders with a black camera-facing side.
                if (dSR != 0.0 || dSG != 0.0 || dSB != 0.0)
                {
                    const double subOcc = 1.0 - occL * (1.0 - 0.85 * cs.subsurface);
                    color.r += subOcc * invA * dSR;
                    color.g += subOcc * invA * dSG;
                    color.b += subOcc * invA * dSB;
                }
            }
        }
        return color;
    }

    Vec3 eyeVec() const
    {
        return Vec3(camera.position.x(), camera.position.y(), camera.position.z());
    }

    // Miss colour for a ray direction: the flat background, or the sky
    // gradient blend along the gradient axis when enabled.
    Rgba missColor(const Vec3& dir) const
    {
        if (!skyGradient)
            return Rgba{background.r, background.g, background.b, 1.0};
        double len = std::sqrt(skyAx * skyAx + skyAy * skyAy + skyAz * skyAz);
        double ux = skyAx, uy = skyAy, uz = skyAz;
        if (len < 1e-12) { ux = 0.0; uy = 0.0; uz = 1.0; len = 1.0; }
        ux /= len; uy /= len; uz /= len;
        const double tRaw = saturate(0.5 * (1.0 + dir.x * ux + dir.y * uy + dir.z * uz));
        double t = tRaw;
        if (skyPower > 1.0)
            t = saturate(0.5 + (t - 0.5) * skyPower);
        double r = skyBottom.r + (skyTop.r - skyBottom.r) * t;
        double g = skyBottom.g + (skyTop.g - skyBottom.g) * t;
        double b = skyBottom.b + (skyTop.b - skyBottom.b) * t;
        // Procedural clouds ("Background"."Clouds"): fBm value noise in
        // ray-direction space — POV's sky_sphere pigments are turbulence
        // thresholded into cumulus puffs, so the noise is smoothstep-ed at
        // 0.52..0.78 to give fluffy billows instead of streaks, faded
        // toward the horizon and the zenith so the cloud bank sits mid-sky.
        if (skyClouds > 0.0)
        {
            const double dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
            const double dx = dir.x / (dl > 1e-12 ? dl : 1.0);
            const double dy = dir.y / (dl > 1e-12 ? dl : 1.0);
            const double dz = dir.z / (dl > 1e-12 ? dl : 1.0);
            // Elevation above the sky axis: clouds live between horizon
            // (t~0.5) and zenith (t~1).
            // The cloud band uses the RAW elevation parameter — the
            // gradient zoom must not squeeze it away (a zoomed t near 1
            // would collapse 4t(1-t) and erase the puffs).
            const double band = 4.0 * tRaw * (1.0 - tRaw);    // 0..1, peak mid-sky
            // Frequency tuned to the VISIBLE sky: a typical frame spans
            // ~50 degrees (~0.9 direction units), so scale ~3 puts 2-3
            // distinct puffs across a typical view — much lower and the
            // whole sky is one smooth gradient, much higher and the puffs
            // turn to streaks.
            // Offset chosen so a typical front-lit composition sees the
            // cloud bank on one side and clear blue on the other (the
            // reference's asymmetric sky).
            const double f = cloudFbm(dx * 3.0 - 1.7, dy * 3.0 - 3.2, dz * 3.0 + 11.8);
            // smoothstep(0.54, 0.74): a high, narrow threshold keeps the
            // sky between puffs clear and the puffs bright.
            double w = saturate((f - 0.54) / 0.20);
            w = w * w * (3.0 - 2.0 * w);
            const double cl = w * band * skyClouds;
            r += (0.97 - r) * cl;
            g += (0.97 - g) * cl;
            b += (0.99 - b) * cl;
        }
        // Sun disc: blended in after the gradient/clouds; the radiance is
        // intentionally HDR (x8) so tone mapping rolls it off filmically.
        if (hasSun)
        {
            const double dl2 = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
            const double sx = dir.x / (dl2 > 1e-12 ? dl2 : 1.0);
            const double sy = dir.y / (dl2 > 1e-12 ? dl2 : 1.0);
            const double sz = dir.z / (dl2 > 1e-12 ? dl2 : 1.0);
            const double dcos = sx * sunDir.x + sy * sunDir.y + sz * sunDir.z;
            if (dcos > sunCosSoft)
            {
                const double span = sunCosEdge - sunCosSoft;
                const double t = span > 1e-9 ? saturate((dcos - sunCosSoft) / span) : 1.0;
                const double k = 8.0;
                r += (sunColor.r * k - r) * t;
                g += (sunColor.g * k - g) * t;
                b += (sunColor.b * k - b) * t;
            }
        }
        return Rgba{r, g, b, 1.0};
    }
    Vec3 lightVec(size_t i) const
    {
        const Light& L = lights[i];
        return Vec3(L.position.x(), L.position.y(), L.position.z());
    }

    // Effective light position for shading/shadows: point/area lights sit at
    // their position; a directional light is placed far away along its
    // direction from `from`, so area-disk sampling still gives the sun an
    // angular size and shadow rays keep the right direction.
    Vec3 effLightVec(size_t i, const Vec3& from) const
    {
        const Light& L = lights[i];
        if (!L.directional)
            return lightVec(i);
        Vec3 dv(L.direction.x(), L.direction.y(), L.direction.z());
        const double dl = std::sqrt(dv.x * dv.x + dv.y * dv.y + dv.z * dv.z);
        if (dl < 1e-12) dv = Vec3(0, 0, 1);
        else            dv = dv * (1.0 / dl);
        return from + dv * 1e5;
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

void RayTracer::addInternalFunctionC(const std::string& name, const std::string& expr)
{
    d->internalFuncsC.push_back(std::make_pair(name, expr));
}

void RayTracer::addInternalFunctionPtr(const std::string& name,
                                       double (*fn)(const double*),
                                       unsigned paramCount)
{
    PtrFuncDef def;
    def.name = name;
    def.fn = fn;
    def.param = paramCount;
    d->ptrFuncs.push_back(def);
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

void RayTracer::clearLights() { d->lights.clear(); }

Light RayTracer::light() const
{
    return d->lights.empty() ? Light() : d->lights[0];
}

void RayTracer::setColorOverride(const Rgba& color)
{
    d->colorOverride = color;
    d->hasColorOverride = true;
}

void RayTracer::clearColorOverride() { d->hasColorOverride = false; }

void RayTracer::setGamma(double gamma) { d->gamma = gamma; }
void RayTracer::setBackground(const Rgba& color) { d->background = color; }

void RayTracer::setSkyClouds(double amount)
{
    d->skyClouds = amount < 0.0 ? 0.0 : (amount > 1.0 ? 1.0 : amount);
}

void RayTracer::setPreview(std::shared_ptr<RTPreview> sink)
{
    d->previewSink = sink;
}

void RayTracer::setToneMapping(int mode)
{
    d->toneMode = mode < 0 ? 0 : (mode > 2 ? 2 : mode);
}

void RayTracer::setGlassSpec(double s)
{
    d->glassSpec = s < 0.0 ? 0.0 : (s > 4.0 ? 4.0 : s);
}

void RayTracer::setSkyGradientPower(double p)
{
    d->skyPower = p < 1.0 ? 1.0 : (p > 12.0 ? 12.0 : p);
}

void RayTracer::setSun(const QVector3D& dir, const Rgba& color,
                       double angleDegrees, double featherDegrees)
{
    const double l = std::sqrt(double(dir.x() * dir.x() + dir.y() * dir.y()
                                      + dir.z() * dir.z()));
    if (l < 1e-9) return;
    d->sunDir = Vec3(double(dir.x()) / l, double(dir.y()) / l, double(dir.z()) / l);
    d->sunColor = color;
    const double kPiL = 3.14159265358979323846 / 180.0;
    const double a = std::max(0.05, angleDegrees) * kPiL;
    const double f = std::max(0.0, featherDegrees) * kPiL;
    d->sunCosEdge = std::cos(a);
    d->sunCosSoft = std::cos(a + f);
    d->hasSun = true;
}

void RayTracer::setSkyGradient(const Rgba& top, const Rgba& bottom, const QVector3D& axis)
{
    d->skyGradient = true;
    d->skyTop = top;
    d->skyBottom = bottom;
    const double l = std::sqrt(double(axis.x() * axis.x() + axis.y() * axis.y()
                                      + axis.z() * axis.z()));
    if (l > 1e-12) { d->skyAx = axis.x() / l; d->skyAy = axis.y() / l; d->skyAz = axis.z() / l; }
    else           { d->skyAx = 0.0; d->skyAy = 0.0; d->skyAz = 1.0; }
}

void RayTracer::setIridescence(double amount, double thicknessNm, double ior)
{
    d->iridescence = amount > 0.0;
    d->iridAmount = amount < 0.0 ? 0.0 : (amount > 1.0 ? 1.0 : amount);
    d->iridThickness = thicknessNm > 1.0 ? thicknessNm : 420.0;
    d->iridIor = ior > 1.0 ? ior : 1.45;
}

void RayTracer::setGlassFadeDistance(double dist)
{
    d->glassFadeDist = dist > 1e-6 ? dist : 1.5;
}

void RayTracer::setGlassFadePower(double p)
{
    d->glassFadePower = p > 0.1 ? p : 2.0;
}

void RayTracer::setGlassGlow(double k)
{
    d->glassGlow = k < 0.0 ? 0.0 : k;
}

void RayTracer::setLightAreaRadius(double radius)
{
    const double r = radius > 0.0 ? radius : 0.0;
    for (size_t i = 0; i < d->lights.size(); ++i)
        d->lights[i].radius = r;
}
void RayTracer::setAntiAliasing(int samplesPerPixel) { d->antiAliasing = samplesPerPixel; }

void RayTracer::setBatchSize(unsigned n)
{
    d->batch = n < kBatchMin ? kBatchMin : (n > kBatchMax ? kBatchMax : n);
}

unsigned RayTracer::batchSize() const { return d->batch; }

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

void RayTracer::setReflection(const Reflection& reflection)
{
    d->reflection = reflection;
}

Reflection RayTracer::reflection() const
{
    return d->reflection;
}

void RayTracer::setShadows(bool enabled)
{
    d->shadows = enabled;
}

void RayTracer::setSoftShadows(double radius)
{
    d->softShadowRadius = radius > 0.0 ? radius : 0.0;
}

void RayTracer::setDepthOfField(double apertureRadius, double focusDistance)
{
    d->apertureRadius = apertureRadius > 0.0 ? apertureRadius : 0.0;
    d->focusDistance = focusDistance;
}

void RayTracer::setFog(const Rgba& color, double density)
{
    d->fogColor = color;
    d->fogDensity = density > 0.0 ? density : 0.0;
}

void RayTracer::setAmbientOcclusion(double radius, double intensity, int samples)
{
    d->aoRadius = radius > 0.0 ? radius : 0.0;
    d->aoIntensity = intensity < 0.0 ? 0.0 : (intensity > 1.0 ? 1.0 : intensity);
    d->aoSamples = samples < 2 ? 2 : (samples > 32 ? 32 : samples);
}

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

unsigned RayTracer::threadCount() const
{
    return d->lastThreads;
}

} // namespace raytracer