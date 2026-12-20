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
 *   51 Franklin Street, Fifth Floor,Boston, MA 02110-1301 USA             *
 ***************************************************************************/
// fpbc vs mathmodparser (mmp) performance head-to-head.
//
// Same workloads, same call protocol, same point data for both engines:
//   R-Kuen      real, simple trig/rational        (u,v,t)
//   R-MandelEsc real, recursive eval(), if()     (x,y,z,t)  — batched too
//   R-Indra     real, recursive + psh/get slots  (x,y,z,t)  — scalar only
//   C-LiftedDC  complex, tanh/log/abs height     (u,v,t,Z)  — EvalC
//   C-MandelZ   complex, recursive eval() orbit  (u,v,t,Z)  — EvalC
//
// Build (from repo root):
//   clang++ -std=c++17 -O2 -Ifpbc -Imathmodparser \
//       fpbc/tests/bench_fpbc_mmp.cc fpbc/fpbc_compile.cc fpbc/fpbc_vm.cc \
//       fpbc/fpbc_api.cc mathmodparser/mmp_parse.cc mathmodparser/mmp_vm.cc \
//       -o /tmp/bench_fpbc_mmp

#include "fpbc.h"
#include "mmp.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using clk = std::chrono::steady_clock;

static double msSince(clk::time_point a)
{
    return std::chrono::duration<double, std::milli>(clk::now() - a).count();
}

// ---------------------------------------------------------------------------
// Real workload driver (works for mmp::Parser<double> and fpbc::Parser<double>)
// ---------------------------------------------------------------------------
template<class P>
static void benchReal(const char* label, const std::string& expr,
                      const std::string& vars, unsigned nv,
                      const std::vector<double>& pts,   // nv per point
                      bool withSlots, unsigned nbStack,
                      int scalarN, int batchN)
{
    // ---- parse (best of 10) ----
    double bestParse = 1e30;
    for (int r = 0; r < 10; ++r)
    {
        P p;
        auto t0 = clk::now();
        int rc = p.Parse(expr, vars);
        double dt = msSince(t0);
        if (rc >= 0) { printf("%s: PARSE ERROR rc=%d %s\n", label, rc, p.ErrorMsg()); return; }
        if (withSlots) p.AllocateStackMemory(13, (int)nv);
        if (dt < bestParse) bestParse = dt;
    }

    P parser;
    parser.Parse(expr, vars);
    if (withSlots) parser.AllocateStackMemory(13, (int)nv);

    // ---- scalar Eval ----
    std::vector<double> out(scalarN);
    double bestScalar = 1e30;
    double sum = 0.0;
    for (int r = 0; r < 3; ++r)
    {
        auto t0 = clk::now();
        sum = 0.0;
        for (int i = 0; i < scalarN; ++i)
        {
            double v = parser.Eval(&pts[size_t(i) * nv]);
            if (std::isfinite(v)) sum += v;
            out[size_t(i)] = v;
        }
        double dt = msSince(t0);
        if (dt < bestScalar) bestScalar = dt;
    }

    printf("%-12s %-4s parse %8.1f us | scalar %8.2f ms (%7.1f ns/pt) | sum %.6f\n",
           label, "mmp/fpbc", bestParse * 1000.0, bestScalar,
           bestScalar * 1e6 / scalarN, sum);

    // ---- batched Eval2 / Eval4 ----
    if (batchN > 0)
    {
        std::vector<double> res(batchN);
        for (int mode = 0; mode < 2; ++mode)
        {
            double best = 1e30;
            double bsum = 0.0;
            double status = 6.0;
            for (int r = 0; r < 3; ++r)
            {
                auto t0 = clk::now();
                bsum = 0.0;
                for (int off = 0; off < batchN; off += 4096)
                {
                    int n = std::min(4096, batchN - off);
                    status = mode == 0
                        ? parser.Eval2(&pts[size_t(off) * nv], nv, &res[0], nbStack)
                        : parser.Eval4(&pts[size_t(off) * nv], nv, &res[0], nbStack);
                    for (int i = 0; i < n; ++i)
                        if (std::isfinite(res[i])) bsum += res[i];
                }
                double dt = msSince(t0);
                if (dt < best) best = dt;
            }
            printf("%-12s %-4s %s     %8.2f ms (%7.1f ns/pt) | sum %.6f status %.0f\n",
                   label, mode == 0 ? "Eval2" : "Eval4", "", best,
                   best * 1e6 / batchN, bsum, status);
        }
    }
}

// ---------------------------------------------------------------------------
// Complex workload driver (EvalC)
// ---------------------------------------------------------------------------
template<class P>
static void benchComplex(const char* label, const std::string& expr,
                         const std::string& vars,
                         const std::vector<double>& pts, int n)
{
    typedef std::complex<double> C;
    P parser;
    int rc = parser.Parse(expr, vars);
    if (rc >= 0) { printf("%s: PARSE ERROR rc=%d %s\n", label, rc, parser.ErrorMsg()); return; }

    double best = 1e30;
    C sum(0, 0);
    for (int r = 0; r < 3; ++r)
    {
        auto t0 = clk::now();
        sum = C(0, 0);
        for (int i = 0; i < n; ++i)
        {
            C cv[4] = { C(pts[size_t(i)*4], 0), C(pts[size_t(i)*4+1], 0),
                        C(pts[size_t(i)*4+2], 0), C(pts[size_t(i)*4], pts[size_t(i)*4+1]) };
            C v = parser.Eval(cv);
            if (std::isfinite(v.real()) && std::isfinite(v.imag())) sum += v;
        }
        double dt = msSince(t0);
        if (dt < best) best = dt;
    }
    printf("%-12s %-4s EvalC  %8.2f ms (%7.1f ns/pt) | sum (%.4f, %.4f)\n",
           label, "", best, best * 1e6 / n, sum.real(), sum.imag());
}

// ---------------------------------------------------------------------------
static std::vector<double> makePoints(int n, unsigned nv,
                                      std::mt19937& rng,
                                      const std::vector<std::pair<double,double>>& ranges,
                                      double tValue)
{
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    std::vector<double> pts(size_t(n) * nv);
    for (int i = 0; i < n; ++i)
        for (unsigned v = 0; v < nv; ++v)
        {
            double u = dist(rng);
            double lo = ranges[v].first, hi = ranges[v].second;
            pts[size_t(i) * nv + v] = v == 3 ? tValue : lo + (hi - lo) * u;
        }
    return pts;
}

int main()
{
    std::mt19937 rng(12345);

    // ---- R-Kuen ----
    {
        std::string e = "log(tan(1/2*v))+(2*cos(v))/(1+u^2*sin(v)^2)";
        std::vector<double> pts = makePoints(1000000, 3, rng,
            { {0.0, 6.2831853}, {0.01, 3.1315926}, {0, 0} }, 0.0);
        benchReal<mmp::Parser<double> > ("R-Kuen", e, "u,v,t", 3, pts, false, 1, 1000000, 1000000);
        benchReal<fpbc::Parser<double> >("R-Kuen", e, "u,v,t", 3, pts, false, 1, 1000000, 1000000);
    }

    // ---- R-MandelEsc (recursive eval, no slots) ----
    {
        std::string e =
            "if(floor(t) + 1 >= 16, 0, "
            "if((z*z - (4*(t - floor(t)) - 2)*(4*(t - floor(t)) - 2) + x)"
            "*(z*z - (4*(t - floor(t)) - 2)*(4*(t - floor(t)) - 2) + x) "
            "+ (2*z*(4*(t - floor(t)) - 2) + y)*(2*z*(4*(t - floor(t)) - 2) + y) > 4, "
            "floor(t) + 1, "
            "eval(x, y, z*z - (4*(t - floor(t)) - 2)*(4*(t - floor(t)) - 2) + x, "
            "floor(t) + 1 + (2*z*(4*(t - floor(t)) - 2) + y + 2)/4)))";
        std::vector<double> pts = makePoints(1000000, 4, rng,
            { {-2.1, 1.1}, {-1.3, 1.3}, {0.0, 0.15}, {0, 0} }, 0.0);
        benchReal<mmp::Parser<double> > ("R-MandEsc", e, "x,y,z,t", 4, pts, false, 64, 300000, 1000000);
        benchReal<fpbc::Parser<double> >("R-MandEsc", e, "x,y,z,t", 4, pts, false, 64, 300000, 1000000);
    }

    // ---- R-Indra SphereDE (recursive + slots, scalar only) ----
    {
        std::string e =
            "if((abs(y - 0.965) > 0.965) + (t >= 60) + (get(8) < 0.0029 * get(6)), "
            "min((0.965 - abs(y - 0.965)) * get(8), 0.0005 * get(8)), "
            "psh(5, x + y * 0.0207253886) * "
            "psh(6, get(5) - 2.0 * floor((get(5) + 1.0) * 0.5)) * "
            "psh(7, y >= (0.965 + 0.34933 * sin(3.14159265 * get(6)))) * "
            "psh(5, get(6) - y * 0.0207253886 + get(7) * 0.04) * "
            "psh(12, y - get(7) * 1.93) * "
            "psh(4, get(5)^2 + get(12)^2 + z^2 + 0.000001) * "
            "psh(8, get(8) * get(4)) * "
            "psh(6, 1.0 / get(4)) * "
            "eval(get(5) * get(6) - (1.0 - get(7)) * 0.04, "
            "-get(12) * get(6) + (1.0 - get(7)) * 1.93, z * get(6), t + 1))";
        std::vector<double> pts = makePoints(30000, 4, rng,
            { {-2.6, 0.9}, {-1.3, 1.0}, {-0.45, 0.45}, {0, 0} }, 0.0);
        benchReal<mmp::Parser<double> > ("R-Indra", e, "x,y,z,t", 4, pts, true, 64, 30000, 0);
        benchReal<fpbc::Parser<double> >("R-Indra", e, "x,y,z,t", 4, pts, true, 64, 30000, 0);
    }

    // ---- C-LiftedDC (complex height) ----
    {
        std::string F = "((Z^2-1)*(Z-2-1i)^2)/(Z*Z+2+3*1i)";
        std::string e = "1.5*tanh(0.7*log(abs(" + F + ")+1e-12))";
        std::vector<double> pts = makePoints(200000, 4, rng,
            { {-3, 3}, {-3, 3}, {0, 0}, {0, 0} }, 0.0);
        benchComplex<mmp::Parser<std::complex<double> > >("C-LiftedDC", e, "u,v,t,Z", pts, 200000);
        benchComplex<fpbc::Parser<std::complex<double> > >("C-LiftedDC", e, "u,v,t,Z", pts, 200000);
    }

    // ---- C-MandelZ (complex recursive orbit) ----
    {
        std::string e =
            "abs(if((t>=24)+(abs(Z)>100), Z, eval(u, v, t+1, Z*Z+(u+1i*v))))";
        std::vector<double> pts = makePoints(200000, 4, rng,
            { {-2.3, 0.9}, {-1.6, 1.6}, {0, 0}, {0, 0} }, 0.0);
        benchComplex<mmp::Parser<std::complex<double> > >("C-MandelZ", e, "u,v,t,Z", pts, 200000);
        benchComplex<fpbc::Parser<std::complex<double> > >("C-MandelZ", e, "u,v,t,Z", pts, 200000);
    }

    return 0;
}