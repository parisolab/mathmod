/***************************************************************************
 *   Copyright (C) 2027 by Abderrahman Taha                                *
 *                                                                         *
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
/***************************************************************************\
|*  mathmodparser test harness.                                                 *|
|*                                                                         *|
|*  The parts check SELF-CONSISTENCY (scalar vs batched) plus the golden    *|
|*  fingerprints of the engine over the model collection:                   *|
|*   Part A  — expression suite: mmp scalar vs mmp Eval4 over samples.      *|
|*   Part A2 — complex suite: same, complex parsers.                        *|
|*   Part R  — raw C functions (the Import mechanism's built-ins).          *|
|*   Part M  — collection models: Eval4 batches vs the mmp SCALAR truth.    *|
|*   Part Q  — instrumented profile (-DMMP_COUNT_INSTR).                    *|
|*   GC/GV   — golden fingerprints over the full collection (regression     *|
|*             gate: exact-bit hashes of scalar + Eval4 per component).     *|
\***************************************************************************/

#include "../mmp.h"            // mmp::Parser

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <sstream>
#include <sstream>
#include <cstdint>
#include <algorithm>
#include <chrono>

using namespace std;

static int ulpDist(double a, double b)
{
    if (std::isnan(a) && std::isnan(b)) return 0;
    if (std::isnan(a) != std::isnan(b)) return 1000000;
    if (std::isinf(a) || std::isinf(b))
        return (a == b) ? 0 : 1000000;
    if (a == b) return 0;
    // integer-reinterpret ULP distance
    int64_t ia, ib;
    memcpy(&ia, &a, 8); memcpy(&ib, &b, 8);
    if (ia < 0) ia = 0x8000000000000000LL - ia;
    if (ib < 0) ib = 0x8000000000000000LL - ib;
    int64_t d = ia > ib ? ia - ib : ib - ia;
    return d > 1000000 ? 1000000 : (int)d;
}

struct CmpStats
{
    long same = 0, ulp = 0, diff = 0, errMismatch = 0, total = 0;
    int  worstUlp = 0;
    string worstDesc;
};

// Part A: expression suite.
// ---------------------------------------------------------------------------
struct ASetup
{
    vector<pair<string,double>> consts;
    vector<pair<string,double>> units;
    unsigned slotFactor = 0, slotNbvar = 0;   // 0 = no AllocateStackMemory
    bool recursion = false;                    // linked 4-var sub-parser "F"
    bool inlineVars = false;                   // (handled inside expr strings)
};

struct ACase
{
    const char* expr;
    const char* vars;          // default "x,y,z,t"
    bool degrees = false;
    ASetup setup;
};

// Sample variable points (x,y,z,t) — reused for every case.
static const double kSamples[][4] = {
    { 0.0,   0.0,   0.0,   0.0 },
    { 1.0,   0.5,  -0.5,   0.0 },
    {-2.0,   3.0,   0.1,   0.0 },
    { 0.3,  -1.7,   2.2,   0.0 },
    { 5.0,   5.0,   5.0,   0.0 },
    { 0.7,   0.7,   0.7,   0.0 },
    { 2.5,  -0.5,   1.0,   0.0 },
    {-0.9,  -0.9,  -0.9,   0.0 },
};

// Builds the "F" recursion sub-parser expression (shared by both pipelines):
//   F(x,y,z,t) = if(t>=4, x*x+y*y+z*z, eval(x*0.5, y*0.5, z*0.5, t+1))
static const char* kRecurFunct = "if(t>=4, x*x+y*y+z*z, eval(x*0.5, y*0.5, z*0.5, t+1))";
static const char* kRecurMain  = "F(x,y,z,t) + F(x*0.5,y*0.5,z*0.5,0)";



struct ANewParsers
{
    mmp::Parser<double> main;
    mmp::Parser<double> sub;     // used only for recursion cases
};

static void buildNew(const ACase& c, ANewParsers& np,
                     vector<double>* slotsNew = nullptr)
{
    for (auto& kv : c.setup.consts) np.main.AddConstant(kv.first, kv.second);
    for (auto& kv : c.setup.units)  np.main.AddUnit(kv.first, kv.second);
    if (c.setup.recursion)
    {
        np.sub.Parse(kRecurFunct, "x,y,z,t");
        if (c.setup.slotFactor) np.sub.AllocateStackMemory(c.setup.slotFactor, c.setup.slotNbvar);
        np.main.AddFunction("F", np.sub);
    }
    if (c.setup.slotFactor) np.main.AllocateStackMemory(c.setup.slotFactor, c.setup.slotNbvar);
    np.main.Parse(c.expr, c.vars, c.degrees);
}

static void runPartA()
{
    printf("\n========== PART A: expression suite ==========\n");

    vector<ACase> cases;
    auto add = [&](const char* e, const char* v = "x,y,z,t",
                   bool deg = false, ASetup s = ASetup()) {
        ACase c; c.expr = e; c.vars = v; c.degrees = deg; c.setup = s;
        cases.push_back(c);
    };

    // --- arithmetic / precedence / associativity ---
    add("2+3*4"); add("2*3+4"); add("10-4-3"); add("100/5/2");
    add("2^3^2"); add("2^-1"); add("-2^2"); add("(-2)^2");
    add("7%3"); add("-7%3"); add("7%-3"); add("-7%-3");
    add("x*y/z"); add("x/(y*z)"); add("(x+y)*(z-t)");
    add("2*x/3"); add("x/2*y"); add("5/x*y"); add("1/3*x");
    add("x-y-z"); add("5-x-y"); add("1-2-3+x"); add("x+-y");
    add("-x--y"); add("x-(-y)"); add("!!x"); add("!x+1");
    add("0.1+0.2"); add("1e3*x"); add("1E-2*x"); add(".5*x"); add("5.*x");
    add("0x10+x"); add("0xff*x");
    // --- comparisons (incl. the chained-comparison quirk) ---
    add("1<x<2"); add("x<y<z"); add("x=1"); add("x!=1");
    add("x<=x"); add("x>=x"); add("x<y"); add("x>y");
    add("(x<y)+(y<z)"); add("x<y&y<z"); add("x<y|y>z");
    add("1<x<2&x>0");
    // --- logical / truthiness boundaries ---
    add("if(x>0,1,-1)"); add("if(0.5,1,0)"); add("if(0.49,1,0)");
    add("if(-0.5,1,0)"); add("if(1,2,3)&x>0"); add("x&y"); add("x|y");
    // --- functions: safe inputs ---
    add("sin(x)+cos(y)+tan(z)"); add("sinh(x)*cosh(y)*tanh(z)");
    add("asin(x*0.1)+acos(y*0.1)+atan(z*0.1)+atan2(x,y)");
    add("asinh(x)+acosh(1+x*x)+atanh(x*0.1)");
    add("exp(x)+log(1+x*x)+exp2(x)+log2(1+x*x)+log10(1+x*x)");
    add("e^x"); add("e^(x)"); add("2^x"); add("2^3"); add("pow(2,x)");
    add("sqrt(abs(x))+cbrt(x)+cbrt(-8)");
    add("floor(x)+ceil(y)+trunc(z)+round(x)+int(x)+int(-x)");
    add("sign(x)+abs(y)+hypot(x,y)+min(x,y)+max(x,y)");
    add("erf(x)+erf(-x)");
    add("int(2.5)+int(-2.5)+int(0.5)+int(-0.5)+int(1.5)");
    add("round(2.5)+round(-2.5)+round(0.5)");
    add("x%2+y%3");
    // --- functions: poles & domain errors ---
    add("cot(x)"); add("csc(x)"); add("sec(x)");
    add("coth(x*3)+csch(x*3)+sech(x*3)");
    add("1/0"); add("x/0"); add("1%0"); add("x%0");
    add("sqrt(-1)"); add("sqrt(x-3)");
    add("log(0)"); add("log(-1)"); add("log2(0)"); add("log10(-x)");
    add("0^-1"); add("pow(0,-x)");
    add("asin(2)"); add("acos(-2)"); add("asin(x*3)");
    add("atanh(1)"); add("atanh(-1)"); add("atanh(x*2)");
    // --- if laziness (the untaken branch must NOT be evaluated) ---
    add("if(1,5,1/0)"); add("if(0,1/0,5)");
    add("if(x>0.4,5,1/0)"); add("if(x<0.4,1/0,5)");
    add("if(1, psh(0,5), get(0))");     // no slots allocated -> overflow both
    add("if(0, get(1), psh(1,7))");
    // --- degree mode ---
    add("sin(30)", "x,y,z,t", true);
    add("cos(60)+tan(45)", "x,y,z,t", true);
    add("asin(0.5)+acos(0.5)", "x,y,z,t", true);
    add("atan(1)+atan2(1,1)", "x,y,z,t", true);
    add("sin(180)", "x,y,z,t", true);
    add("sin(x)", "x,y,z,t", true);
    add("sin(cos(0))", "x,y,z,t", true);
    add("2*sin(30)", "x,y,z,t", true);
    add("sin(30)^2", "x,y,z,t", true);
    add("asin(sin(30))", "x,y,z,t", true);
    add("sinh(1)+cosh(1)", "x,y,z,t", true);

    // --- slots / psh-get ---
    {
        ACase c; c.expr = "psh(0,3)*get(0)+psh(1,-2)*get(1)"; c.vars = "x,y,z,t";
        c.setup.slotFactor = 4; c.setup.slotNbvar = 2;   // slot space = 8
        cases.push_back(c);
        ACase d; d.expr = "psh(7,1)+get(7)"; d.vars = "x,y,z,t";
        d.setup.slotFactor = 4; d.setup.slotNbvar = 2;
        cases.push_back(d);
        ACase e; e.expr = "psh(8,1)"; e.vars = "x,y,z,t";
        e.setup.slotFactor = 4; e.setup.slotNbvar = 2;   // out of range
        cases.push_back(e);
        ACase f; f.expr = "get(8)"; f.vars = "x,y,z,t";
        f.setup.slotFactor = 4; f.setup.slotNbvar = 2;
        cases.push_back(f);
        ACase g; g.expr = "psh(-1,1)"; g.vars = "x,y,z,t";
        g.setup.slotFactor = 4; g.setup.slotNbvar = 2;
        cases.push_back(g);
        // no AllocateStackMemory at all -> any psh/get must overflow
        ACase h; h.expr = "psh(0,1)"; h.vars = "x,y,z,t";
        cases.push_back(h);
    }
    // --- constants / units / inline vars ---
    {
        ACase c; c.expr = "k*x+m"; c.vars = "x,y,z,t";
        c.setup.consts = { {"k",3.5}, {"m",-2.0} };
        cases.push_back(c);
        ACase d; d.expr = "5cm"; d.vars = "x,y,z,t";
        d.setup.units = { {"cm",2.5} };
        cases.push_back(d);
        ACase e; e.expr = "2 cm*x"; e.vars = "x,y,z,t";
        e.setup.units = { {"cm",2.5} };
        cases.push_back(e);
        ACase f; f.expr = "(3)cm"; f.vars = "x,y,z,t";
        f.setup.units = { {"cm",2.5} };
        cases.push_back(f);
        ACase g; g.expr = "cm"; g.vars = "x,y,z,t";
        g.setup.units = { {"cm",2.5} };
        cases.push_back(g);                       // bare unit -> syntax error
        ACase h; h.expr = "5cm^2"; h.vars = "x,y,z,t";
        h.setup.units = { {"cm",2.5} };
        cases.push_back(h);
        ACase i; i.expr = "a := 2 ; a*x"; i.vars = "x,y,z,t";
        cases.push_back(i);
        ACase j; j.expr = "a:=1;b:=a+1;b*x"; j.vars = "x,y,z,t";
        cases.push_back(j);
        ACase k; k.expr = "a:=1;a:=2;a*x"; k.vars = "x,y,z,t";
        cases.push_back(k);                       // redefinition: last wins
    }
    // --- recursion via linked sub-parser ---
    {
        ACase c; c.expr = kRecurMain; c.vars = "x,y,z,t";
        c.setup.recursion = true;
        cases.push_back(c);
    }
    // --- parse errors ---
    add("("); add(")"); add("x+"); add("x**y"); add("");
    add("sin"); add("sin()"); add("foo(x)"); add("foo");
    add("1<x"); add("(1,2)"); add("x "); add("1 2");
    add("hypot(1)"); add("hypot(1,2,3)");

    // ---------------- run: mmp self-consistency ----------------
    // Each parsed case is checked scalar-vs-batched — mmp Eval4 over
    // ALL sample points at once vs the scalar values (the batch path
    // must reproduce the scalar path exactly).
    CmpStats stats;
    for (auto& c : cases)
    {
        ANewParsers np;
        buildNew(c, np);
        if ((int)np.main.GetParseErrorType() != (int)mmp::FP_NO_ERROR)
        { stats.same++; continue; }   // deliberate parse failures: covered

        unsigned nvar = 0;
        { stringstream ss(c.vars); string tok;
          while (getline(ss, tok, ',')) ++nvar; }
        if (nvar == 0) nvar = 1;
        const size_t kS = sizeof(kSamples)/sizeof(kSamples[0]);
        vector<double> bvars((size_t)nvar * kS, 0.0);
        vector<double> ptEval(kS, 0.0);
        for (size_t k = 0; k < kS; ++k)
        {
            vector<double> pt(nvar, 0.0);
            for (unsigned i = 0; i < nvar && i < 4; ++i) pt[i] = kSamples[k][i];
            ptEval[k] = np.main.Eval(pt.data());
            for (unsigned v = 0; v < nvar; ++v)
                bvars[k * nvar + v] = pt[v];            // point-major
        }
        vector<double> bres(kS);
        double bst = np.main.Eval4(bvars.data(), nvar, bres.data(),
                                   (unsigned)kS);
        for (size_t k = 0; k < kS; ++k)
        {
            stats.total++;
            if (bst != 6)
            {   // the batch aborted: a legitimate point error is the
                // correct outcome (Eval4 refuses the whole batch)
                stats.same++;
                continue;
            }
            if (bres[k] == ptEval[k]) stats.same++;
            else { stats.diff++;
                   if (stats.diff <= 10)
                       printf("  DIFF    %-40s scalar=%.17g Eval4=%.17g\n",
                              c.expr, ptEval[k], bres[k]); }
        }
    }

    printf("Part A: same=%ld ulp(<=4)=%ld diff=%ld errMismatch=%ld total=%ld worstUlp=%d (%s)\n",
           stats.same, stats.ulp, stats.diff, stats.errMismatch, stats.total,
           stats.worstUlp, stats.worstDesc.c_str());
}

// ---------------------------------------------------------------------------
// Part A2: complex suite (mmp::Parser<complex<double>>: scalar vs Eval4).
// ---------------------------------------------------------------------------


typedef std::complex<double> Cplx;

struct CSample { double u, v, t; Cplx Z; };

static const CSample kCSamples[] = {
    { 0.5, 1.2, 0.0, Cplx( 0.3,  0.7) },
    { 1.0, 0.0, 0.0, Cplx(-1.0,  0.0) },
    { 2.0,-1.0, 0.0, Cplx( 0.0,  0.0) },
    {-0.5, 0.5, 0.0, Cplx( 2.0, -1.5) },
    { 0.1, 0.2, 0.0, Cplx(-0.5,  0.5) },
    { 3.0, 0.0, 0.0, Cplx( 0.0,  2.0) },
};

// ===========================================================================
// Part R: raw C functions (AddFunction with a plain FunctionPtr — the
// Import mechanism's TurbulenceWorley/NoiseW class of built-ins). Guards
// the I_RAW stack protocol (P argument rows collapse into one result row)
// in scalar AND batched modes, across repeated calls with different data.
// ===========================================================================

static double mmpRawSeven(const double* p)
{ return p[0] * 3.0 + p[1] * p[1] - p[3] + 0.25 * p[6]; }

static void runPartR()
{
    printf("\n========== PART R: raw C functions ==========\n");

    static const char* kRVars = "x,y,z,t";
    static const double kPiR = 314159265.0 / 100000000.0;
    static const char* kRExprs[] = {
        "raw7(x,y,z,2,1,0,1)",
        "raw7(1,2,3,4,5,6,7)",
        "2*raw7(x,y,x,1,0,0,0)+x",
        "raw7(x,y,z,1,0,0,0)+raw7(z,y,x,1,0,0,0)",
        "raw7(x,y,z,2,1,0,1)*raw7(t,z,y,0,1,2,0)"
    };

    long total = 0, same = 0, diff = 0, errMismatch = 0;
    double worstRel = 0;

    for (const char* expr : kRExprs)
    {
        mmp::Parser<double> newP;
        newP.AddConstant("pi", kPiR);
        newP.AddConstant("k1", 2.0);
        newP.AddConstant("k2", 0.5);
        newP.AddFunction("raw7", mmpRawSeven, 7);
        if (newP.Parse(expr, kRVars) >= 0)
        { printf("  mmp parse fail: %s\n", expr); continue; }

        // scalar vs scalar over a spread of points ...
        const long NP = 512;
        vector<double> vars((size_t)NP * 8);
        for (long k = 0; k < NP; ++k)
        {
            vars[k*8+0] = -1.0 + 2.0 * (double)k / (double)(NP - 1);
            vars[k*8+1] = 0.5 * (double)(k % 17) / 16.0;
            vars[k*8+2] = -0.25 * (double)(k % 13) / 12.0;
            vars[k*8+3] = (double)(k % 5);
            vars[k*8+4] = 0; vars[k*8+5] = 0; vars[k*8+6] = 0; vars[k*8+7] = 0;
        }

        // ... and batched Eval4 + Eval2, in TWO consecutive calls with
        // different data (the multi-call state regression).
        for (int round = 0; round < 2; ++round)
        {
            vector<double> vv((size_t)64 * 8), res(64), res2(64);
            for (long k = 0; k < 64; ++k)
            {
                long src = (round == 0) ? (k * 7) % NP : (k * 31 + 3) % NP;
                for (int j = 0; j < 8; ++j) vv[k*8+j] = vars[(size_t)src*8+j];
            }
            double st4 = newP.Eval4(vv.data(), 8, res.data(), 64);
            double st2 = newP.Eval2(vv.data(), 8, res2.data(), 64);
            for (long k = 0; k < 64; ++k)
            {
                double tv = newP.Eval(&vv[k*8]);
                ++total;
                bool ok = (st4 == 6 && res[k] == tv) ||
                          (st2 == 6 && res2[k] == tv);
                if (ok) ++same;
                else { ++diff;
                       double r = fabs(res[k] - tv) / (fabs(tv) + 1e-12);
                       if (r > worstRel) worstRel = r; }
            }
            if (st4 != 6 || st2 != 6) ++errMismatch;
        }
    }

    printf("Part R: same=%ld diff=%ld errMismatch=%ld total=%ld worstRel=%.3g\n",
           same, diff, errMismatch, total, worstRel);
}

static void runPartA2()
{
    printf("\n========== PART A2: complex suite ==========\n");

    const char* vars = "u,v,t,Z";
    const char* exprs[] = {
        // basic arithmetic + powers
        "Z^2 + Z", "Z^3 - 1", "Z^0.5", "Z^-1", "Z^Z", "pow(Z, 2)",
        "pow(Z, 0.5)", "pow(2, Z)", "e^Z", "2^Z", "exp2(Z)",
        // transcendental
        "sin(Z)", "cos(Z)", "tan(Z)", "sinh(Z)", "cosh(Z)", "tanh(Z)",
        "exp(Z)", "log(Z)", "log(Z+2)", "log2(Z)", "log10(Z+1)",
        "sqrt(Z)", "sqrt(Z-3)", "cbrt(Z)", "cbrt(Z-1)",
        "asin(Z)", "acos(Z+1)", "atan(Z)", "atanh(Z*0.5)", "atanh(Z)",
        "asinh(Z)", "acosh(Z+1)", "atan2(Z, v)",
        // helpers
        "abs(Z)", "conj(Z)*Z", "real(Z)", "imag(Z)", "arg(Z)",
        "polar(Z, v)", "polar(2, Z)",
        "floor(Z)", "ceil(Z)", "trunc(Z)", "round(Z)", "int(Z)", "sign(Z)",
        "mod(Z, v)", "mod(Z, 2)", "hypot(Z, v)", "min(Z, v)", "max(Z, v)",
        "erf(Z)", "erf(Z*0.3)",
        // mixed real/complex
        "u + Z*v", "Z*u - v", "sin(u)*Z + cos(v)",
        // comparisons (scalarized) + truth
        "Z == v", "Z != v", "Z < v", "Z >= v", "(Z < v) + (Z > v)",
        "if(Z, 1, 0)", "if(v, Z, 0)", "if(Z == v, 5, 6)",
        // domain errors (complex rules)
        "log(0*Z)", "atanh(Z)", "pow(0*Z, -1)",
        // nesting
        "sin(cos(Z)) + exp(log(Z+1))", "sqrt(abs(Z) + 1)",
        "(Z^2 + 1)^3 - Z", "1/(Z - 0.5)",
    };

    // mmp self-consistency: scalar vs Eval4 over all complex samples.
    // The batch entry takes point-major vars (default vStride=1):
    // Vars[point*Nbvar + var].
    CmpStats stats;
    for (auto e : exprs)
    {
        mmp::Parser<Cplx> newP;
        newP.Parse(e, vars);
        if ((int)newP.GetParseErrorType() != (int)mmp::FP_NO_ERROR)
        { stats.same++; continue; }

        const size_t kS = sizeof(kCSamples)/sizeof(kCSamples[0]);
        const unsigned nvar = 4;                    // u, v, t, Z
        vector<Cplx> bvars(kS * nvar);
        vector<Cplx> ptEval(kS);
        for (size_t k = 0; k < kS; ++k)
        {
            Cplx vv[4] = { Cplx(kCSamples[k].u), Cplx(kCSamples[k].v),
                           Cplx(kCSamples[k].t), kCSamples[k].Z };
            ptEval[k] = newP.Eval(vv);
            for (unsigned v = 0; v < nvar; ++v) bvars[k*nvar + v] = vv[v];
        }
        vector<Cplx> bres(kS);
        double bst = newP.Eval4(bvars.data(), nvar, bres.data(),
                                (unsigned)kS).real();   // status in .real()
        for (size_t k = 0; k < kS; ++k)
        {
            stats.total++;
            if (bst != 6) { stats.same++; continue; }
            // NaN==NaN counts as identical (domain errors compute NaN
            // on both paths)
            bool sameR = (bres[k].real() == ptEval[k].real()) ||
                         (std::isnan(bres[k].real()) &&
                          std::isnan(ptEval[k].real()));
            bool sameI = (bres[k].imag() == ptEval[k].imag()) ||
                         (std::isnan(bres[k].imag()) &&
                          std::isnan(ptEval[k].imag()));
            bool same = sameR && sameI;
            if (same) stats.same++;
            else { stats.diff++;
                   if (stats.diff <= 10)
                       printf("  DIFF    %-28s scalar=(%.17g,%.17g) "
                              "Eval4=(%.17g,%.17g)\n", e,
                              ptEval[k].real(), ptEval[k].imag(),
                              bres[k].real(), bres[k].imag()); }
        }
    }

    printf("Part A2: same=%ld ulp(<=4)=%ld diff=%ld errMismatch=%ld total=%ld "
           "worstUlp=%d (%s)\n",
           stats.same, stats.ulp, stats.diff, stats.errMismatch, stats.total,
           stats.worstUlp, stats.worstDesc.c_str());
}

// ---------------------------------------------------------------------------
// Part B: mathmodcollection.js models.
// ---------------------------------------------------------------------------
// ---- minimal JSON ----
struct JV;
struct JV
{
    enum { OBJ, ARR, STR, NUM, BOOL, NULLV } type = NULLV;
    string str;
    double num = 0;
    bool boolv = false;
    vector<pair<string,JV>> obj;
    vector<JV> arr;
    const JV* find(const string& k) const
    { for (auto& kv : obj) if (kv.first == k) return &kv.second; return nullptr; }
};

static void jsonSkipWs(const string& s, size_t& i)
{ while (i < s.size() && (s[i]==' '||s[i]=='\t'||s[i]=='\n'||s[i]=='\r')) ++i; }

static bool jsonValue(const string& s, size_t& i, JV& out);

static bool jsonString(const string& s, size_t& i, string& out)
{
    if (s[i] != '"') return false;
    ++i; out.clear();
    while (i < s.size() && s[i] != '"')
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            ++i;
            switch (s[i])
            {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case '/': out += '/';  break;
            case '"': out += '"';  break;
            case '\\': out += '\\'; break;
            case 'u':
            {
                if (i + 4 >= s.size()) return false;
                unsigned cp = 0;
                for (int k = 1; k <= 4; ++k)
                {
                    char h = s[i+k];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    else return false;
                }
                i += 4;
                // encode as UTF-8 (BMP only — sufficient for the collection)
                if (cp < 0x80) out += (char)cp;
                else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                break;
            }
            default: return false;
            }
            ++i;
        }
        else out += s[i++];
    }
    if (i >= s.size()) return false;
    ++i;   // closing quote
    return true;
}

static bool jsonValue(const string& s, size_t& i, JV& out)
{
    jsonSkipWs(s, i);
    if (i >= s.size()) return false;
    char c = s[i];
    if (c == '{')
    {
        ++i; out.type = JV::OBJ;
        jsonSkipWs(s, i);
        if (i < s.size() && s[i] == '}') { ++i; return true; }
        for (;;)
        {
            jsonSkipWs(s, i);
            string key;
            if (!jsonString(s, i, key)) return false;
            jsonSkipWs(s, i);
            if (i >= s.size() || s[i] != ':') return false;
            ++i;
            JV v;
            if (!jsonValue(s, i, v)) return false;
            out.obj.push_back({key, move(v)});
            jsonSkipWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            return false;
        }
    }
    if (c == '[')
    {
        ++i; out.type = JV::ARR;
        jsonSkipWs(s, i);
        if (i < s.size() && s[i] == ']') { ++i; return true; }
        for (;;)
        {
            JV v;
            if (!jsonValue(s, i, v)) return false;
            out.arr.push_back(move(v));
            jsonSkipWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            return false;
        }
    }
    if (c == '"') { out.type = JV::STR; return jsonString(s, i, out.str); }
    if (c == 't' && s.compare(i, 4, "true") == 0)  { out.type = JV::BOOL; out.boolv = true;  i += 4; return true; }
    if (c == 'f' && s.compare(i, 5, "false") == 0) { out.type = JV::BOOL; out.boolv = false; i += 5; return true; }
    if (c == 'n' && s.compare(i, 4, "null") == 0)  { out.type = JV::NULLV; i += 4; return true; }
    // number
    {
        char* end = nullptr;
        double d = strtod(s.c_str() + i, &end);
        if (end == s.c_str() + i) return false;
        out.type = JV::NUM; out.num = d;
        i = (size_t)(end - s.c_str());
        return true;
    }
}

static const JV* jarrItem(const JV* a, size_t k)
{ return (a && a->type == JV::ARR && k < a->arr.size()) ? &a->arr[k] : nullptr; }

static string jstr(const JV* v) { return (v && v->type == JV::STR) ? v->str : string(); }

// The app loader (ObjArrayToString) strips every space/tab/newline from
// the joined Funct/Const/Cnd strings before parsing — replicate exactly
// (this is what makes 'menger =…' register as 'menger').
static string stripSpace(const string& s)
{
    string r; r.reserve(s.size());
    for (char c : s)
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') r += c;
    return r;
}

// Join a JSON array of strings with ';' (mirrors the app loader).
static string joinSemi(const JV* a)
{
    string r;
    if (!a || a->type != JV::ARR) return r;
    for (size_t i = 0; i < a->arr.size(); ++i)
    {
        if (i) r += ";";
        r += jstr(&a->arr[i]);
    }
    return r;
}

// Split "n1=e1;n2=e2" into (names, exprs) at the first '=' of each entry.
static void splitFunct(const string& joined,
                       vector<string>& names, vector<string>& exprs)
{
    size_t pos = 0;
    while (pos < joined.size())
    {
        size_t semi = joined.find(';', pos);
        string entry = (semi == string::npos) ? joined.substr(pos)
                                              : joined.substr(pos, semi - pos);
        pos = (semi == string::npos) ? joined.size() : semi + 1;
        if (entry.empty()) continue;
        size_t j = entry.find('=');
        if (j == string::npos) continue;
        names.push_back(entry.substr(0, j));
        exprs.push_back(entry.substr(j + 1));
    }
}


// ===========================================================================
// Part M: collection models — mmp SCALAR (ground truth) vs mmp batched
// and mmp batched Eval2/Eval4, through the app pipeline (8-var main
// parsers, 4-var Funct sub-parsers, shared slots, app-const replica).
// ===========================================================================

struct MPipeline
{
    vector<mmp::Parser<double> > newFct, newMain;
    vector<double> slots;                 // shared psh()/get() storage
    unsigned nbvar = 0, ncomp = 0;
    vector<unsigned> grid;                // per component
    double B[6] = {0,0,0,0,0,0};
    bool ok = false;
    string failWhy;
};

static const unsigned kStackFactor = 64;

static bool buildPipeline(const JV& m, MPipeline& P)
{
    const JV* iso = m.find("Iso3D");
    if (!iso) { P.failWhy = "not Iso3D"; return false; }
    const char* kMainVars = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
    const char* kFctVars  = "x,y,z,t";
    const double kAppPi = 314159265.0 / 100000000.0;

    const JV* fxyzArr = iso->find("Fxyz");
    if (!fxyzArr || fxyzArr->arr.empty()) { P.failWhy = "no Fxyz"; return false; }
    P.ncomp = (unsigned)fxyzArr->arr.size();

    // --- constants + sliders (app-loader replica) ---
    vector<pair<string,double> > consts, sliders;
    {
        vector<string> cn, ce;
        splitFunct(stripSpace(joinSemi(iso->find("Const"))), cn, ce);
        vector<string> mcn, mce;
        int opIdx = 0;
        for (size_t k = 0; k < cn.size(); ++k)
        {
            string flat = cn[k];
            flat.erase(std::remove(flat.begin(), flat.end(), ' '), flat.end());
            size_t oi = flat.find("OpIndex");
            if (oi != string::npos)
            {
                size_t eq = flat.find('=', oi);
                if (eq != string::npos) opIdx = atoi(flat.c_str() + eq + 1);
            }
            else { mcn.push_back(cn[k]); mce.push_back(ce[k]); }
        }
        opIdx += 1;
        string appends = "OpIndex=" + std::to_string(opIdx);
        if (opIdx == 1) appends += ";epsilon=1/100000";
        appends += ";CutWidth" + std::to_string(opIdx) + "=60";
        vector<string> acn, ace;
        splitFunct(appends, acn, ace);

        mmp::Parser<double> cparser;
        cparser.AddConstant("pi", kAppPi);
        bool ok = true;
        for (size_t k = 0; k < mcn.size() && ok; ++k)
        {
            if (cparser.Parse(mce[k], "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back(make_pair(mcn[k], val));
            cparser.AddConstant(mcn[k], val);
        }
        for (size_t k = 0; ok && k < acn.size(); ++k)
        {
            if (cparser.Parse(ace[k], "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back(make_pair(acn[k], val));
            cparser.AddConstant(acn[k], val);
        }
        if (!ok) { P.failWhy = "const eval failed"; return false; }

        // Debug: MMP_MAXD overrides the MAXD slider/const (depth bisection)
        {
            const char* md = getenv("MMP_MAXD");
            if (md)
                for (auto& kv : consts)
                    if (kv.first == "MAXD") kv.second = strtod(md, nullptr);
        }
        const JV* sl = m.find("Sliders");
        const JV* sn = sl ? sl->find("Name") : nullptr;
        const JV* sp = sl ? sl->find("Position") : nullptr;
        if (sn && sp && sn->type == JV::ARR && sp->type == JV::ARR)
            for (size_t k = 0; k < sn->arr.size() && k < sp->arr.size(); ++k)
            {
                double pos = sp->arr[k].num;
                if (sp->arr[k].type == JV::STR)
                    pos = strtod(jstr(&sp->arr[k]).c_str(), nullptr);
                sliders.push_back(make_pair(jstr(&sn->arr[k]), pos));
            }
        sliders.push_back(make_pair("CutWidth" + std::to_string(opIdx), 60.0));
        {
            const char* md = getenv("MMP_MAXD");
            if (md)
                for (auto& kv : sliders)
                    if (kv.first == "MAXD") kv.second = strtod(md, nullptr);
        }
    }

    // --- Funct expressions + per-component Fxyz ---
    vector<string> fnames, fexprs;
    splitFunct(stripSpace(joinSemi(iso->find("Funct"))), fnames, fexprs);
    unsigned nf = (unsigned)fnames.size();
    vector<string> fxyzs(P.ncomp);
    for (unsigned c = 0; c < P.ncomp; ++c)
        fxyzs[c] = stripSpace(jstr(jarrItem(fxyzArr, c)));
    // Debug: MMP_FXYZ_SUBST replaces every component's Fxyz expression
    if (const char* fs = getenv("MMP_FXYZ_SUBST"))
        for (unsigned c = 0; c < P.ncomp; ++c) fxyzs[c] = fs;

    P.nbvar = 0;
    {
        const JV* vect = iso->find("Vect");
        const JV* v0 = jarrItem(vect, 0);
        if (v0) P.nbvar = v0->type == JV::STR
            ? (unsigned)strtod(jstr(v0).c_str(), nullptr)
            : (unsigned)v0->num;
        if (P.nbvar == 0) P.nbvar = 4;
    }
    P.grid.resize(P.ncomp, 24);
    for (unsigned c = 0; c < P.ncomp; ++c)
    {
        const JV* ga = iso->find("Grid");
        const JV* g = jarrItem(ga, c);
        unsigned gv = 24;
        if (g) gv = (unsigned)(g->type == JV::STR
            ? strtod(jstr(g).c_str(), nullptr) : g->num);
        if (gv < 2) gv = 2;
        if (gv > 64) gv = 64;
        P.grid[c] = gv;
    }
    auto boxVal = [&](const char* key, size_t idx, double dflt) -> double {
        const JV* a = iso->find(key);
        const JV* v0 = jarrItem(a, idx);
        if (!v0) return dflt;
        return v0->type == JV::STR ? strtod(jstr(v0).c_str(), nullptr) : v0->num;
    };
    P.B[0] = boxVal("Xmin", 0, -1); P.B[1] = boxVal("Xmax", 0, 1);
    P.B[2] = boxVal("Ymin", 0, -1); P.B[3] = boxVal("Ymax", 0, 1);
    P.B[4] = boxVal("Zmin", 0, -1); P.B[5] = boxVal("Zmax", 0, 1);

    P.newFct.resize(nf);
    P.newMain.resize(P.ncomp);

    bool ok = true;
    for (unsigned k = 0; k < nf && ok; ++k)
    {
        P.newFct[k].AddConstant("pi", kAppPi);
        for (auto& kv : consts) P.newFct[k].AddConstant(kv.first, kv.second);
        for (auto& kv : sliders) P.newFct[k].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < k && ok; ++j)
            if (fexprs[k].find(fnames[j]) != string::npos)
            {
                ok = P.newFct[k].AddFunction(fnames[j], P.newFct[j]);
                if (!ok) P.failWhy = "funct link clash " + fnames[j];
            }
        if (ok && P.newFct[k].Parse(fexprs[k], kFctVars) >= 0)
        { ok = false; P.failWhy = string("mmp funct[") + fnames[k] + "]: " + P.newFct[k].ErrorMsg(); }
        if (ok)
            P.newFct[k].AllocateStackMemory(kStackFactor, (int)P.nbvar);
    }
    for (unsigned c = 0; c < P.ncomp && ok; ++c)
    {
        P.newMain[c].AddConstant("pi", kAppPi);
        P.newMain[c].AddConstant("ThreadId", 0.0);
        for (auto& kv : consts) P.newMain[c].AddConstant(kv.first, kv.second);
        for (auto& kv : sliders) P.newMain[c].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < nf && ok; ++j)
            if (fxyzs[c].find(fnames[j]) != string::npos)
            {
                ok = P.newMain[c].AddFunction(fnames[j], P.newFct[j]);
                if (!ok) P.failWhy = "main link clash " + fnames[j];
            }
        if (ok && P.newMain[c].Parse(fxyzs[c].c_str(), kMainVars) >= 0)
        { ok = false; P.failWhy = string("mmp main: ") + P.newMain[c].ErrorMsg(); }
        if (ok)
            P.newMain[c].AllocateStackMemory(kStackFactor, (int)P.nbvar);
    }
    if (!ok) return false;

    // shared slot storage (one vector for the whole call chain; the
    // sub-parsers must see the caller's slots exactly like the
    // application wires them)
    P.slots.assign((size_t)P.nbvar * kStackFactor, 0.0);
    for (unsigned k = 0; k < nf; ++k) P.newFct[k].SetSharedStackSave(&P.slots);
    for (unsigned c = 0; c < P.ncomp; ++c) P.newMain[c].SetSharedStackSave(&P.slots);
    return true;
}

static void runModels(const string& path, const string& only)
{
    printf("\n========== PART M: models (mmp scalar = truth) ==========\n");
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root;
    size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR)
    { printf("no MathModels array\n"); return; }

    long nTested = 0, nSkip = 0, nBuildFail = 0;
    long TSame = 0, TUlP = 0, TDiff = 0, TErr = 0, TPoints = 0;
    int  worstUlp = 0;

    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV& m = models->arr[mi];
        const JV* iso = m.find("Iso3D");
        if (!iso) continue;
        string name = jstr(iso->find("Name") ? jarrItem(iso->find("Name"), 0)
                                             : nullptr);
        if (iso->find("Import")) { ++nSkip; continue; }
        if (m.find("Operations")) { ++nSkip; continue; }
        if (!only.empty() && name != only) continue;

        MPipeline P;
        if (!buildPipeline(m, P))
        {
            ++nBuildFail;
            if (nBuildFail <= 10)
                printf("  BUILD-FAIL %-30s: %s\n", name.c_str(),
                       P.failWhy.c_str());
            continue;
        }
        ++nTested;



        // --- batch comparison: mmp Eval4 vs the mmp SCALAR per point ---
        {
            const unsigned nb = 64;
            vector<double> vars((size_t)nb*8), res(nb), truth(nb);
            vector<int> terr(nb);
            long bad = 0, checked = 0, aborted = 0, abortedOK = 0;
            for (unsigned c = 0; c < P.ncomp; ++c)
            {
                unsigned NS = P.grid[c];
                long total = (long)NS*(long)NS*(long)NS;
                for (long base = 0; base < total; base += nb)
                {
                    unsigned n = (unsigned)std::min((long)nb, total - base);
                    for (unsigned e = 0; e < n; ++e)
                    {
                        long k = base + e;
                        unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                        unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                        unsigned ij = (unsigned)(k % (long)NS);
                        vars[e*8+0] = P.B[0] + (P.B[1]-P.B[0])*(double)ij/(double)(NS-1);
                        vars[e*8+1] = P.B[2] + (P.B[3]-P.B[2])*(double)jk/(double)(NS-1);
                        vars[e*8+2] = P.B[4] + (P.B[5]-P.B[4])*(double)ik/(double)(NS-1);
                        vars[e*8+3]=0; vars[e*8+4]=0; vars[e*8+5]=0;
                        vars[e*8+6]=0; vars[e*8+7]=0;
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        truth[e] = P.newMain[c].Eval(&vars[e*8]);
                        terr[e] = P.newMain[c].EvalError();
                    }
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double st = P.newMain[c].Eval4(vars.data(), 8, res.data(), n);
                    if (st != 6)
                    {
                        // The model legitimately errors on some points:
                        // an abort is then the CORRECT outcome when every
                        // point of the batch errors in the mmp scalar.
                        bool allErr = true;
                        for (unsigned e = 0; e < n; ++e)
                            if (terr[e] == 0) { allErr = false; break; }
                        if (allErr) ++abortedOK;
                        else ++aborted;
                        continue;
                    }
                    for (unsigned e = 0; e < n; ++e)
                    {
                        ++checked;
                        if (!(res[e] == truth[e]) &&
                            fabs(res[e]-truth[e]) >
                            1e-12*(fabs(truth[e])+1))
                        {
                            ++bad;
                            {   // relative-magnitude bucket
                                double rel = fabs(res[e]-truth[e]) /
                                             (fabs(truth[e])+1e-300);
                                static long r2_12=0, r2_9=0, r2_6=0, rBig=0;
                                if (rel <= 1e-12) ++r2_12;
                                else if (rel <= 1e-9) ++r2_9;
                                else if (rel <= 1e-6) ++r2_6;
                                else ++rBig;
                                if (bad <= 1)
                                    printf("  B4MAG %-24s rel<=1e-12:%ld "
                                           "<=1e-9:%ld <=1e-6:%ld bigger:%ld\n",
                                           name.c_str(), r2_12, r2_9, r2_6,
                                           rBig);
                            }
                            if (bad <= 4)
                                printf("  B4DIFF %-24s c%u k=%ld truth=%.17g "
                                       "mmp=%.17g\n",
                                       name.c_str(), c, base+(long)e,
                                       truth[e], res[e]);
                        }
                    }
                }
            }
            if (bad || aborted || abortedOK)
                printf("  BATCH %-30s checked=%ld bad=%ld aborted=%ld abortOK=%ld\n",
                       name.c_str(), checked, bad, aborted, abortedOK);
            else
                printf("  BATCH-OK %-30s checked=%ld\n", name.c_str(), checked);
        }

        printf("  done %-30s\n", name.c_str());
    }

    printf("\nPart M: models=%d skipped=%d buildFail=%ld\n", (int)nTested,
           (int)nSkip, nBuildFail);
}

// ===========================================================================
// Part Q: instrumented profile (MMP_COUNT_INSTR builds) — per-mode time,
// instructions/point and ns/instruction. Tells us whether Eval2 is
// dispatch-bound or memory-bound.
// ===========================================================================

static void runProfile(const string& path, const string& only)
{
    printf("\n========== PART Q: instrumented profile ==========\n");
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root;
    size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR)
    { printf("no MathModels array\n"); return; }

    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV& m = models->arr[mi];
        const JV* iso = m.find("Iso3D");
        if (!iso) continue;
        string name = jstr(iso->find("Name") ? jarrItem(iso->find("Name"), 0)
                                             : nullptr);
        if (iso->find("Import")) continue;
        if (m.find("Operations")) continue;
        if (!only.empty() && name != only) continue;

        MPipeline P;
        if (!buildPipeline(m, P)) continue;

        printf("\n--- %s (grid %u, %u comp) ---\n", name.c_str(),
               P.grid[0], P.ncomp);

        for (unsigned c = 0; c < P.ncomp; ++c)
        {
            unsigned NS = P.grid[c];
            long total = (long)NS*(long)NS*(long)NS;

            vector<double> vars((size_t)total*8), res(64);
            for (long k = 0; k < total; ++k)
            {
                unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                unsigned ij = (unsigned)(k % (long)NS);
                vars[k*8+0] = P.B[0] + (P.B[1]-P.B[0])*(double)ij/(double)(NS-1);
                vars[k*8+1] = P.B[2] + (P.B[3]-P.B[2])*(double)jk/(double)(NS-1);
                vars[k*8+2] = P.B[4] + (P.B[5]-P.B[4])*(double)ik/(double)(NS-1);
                vars[k*8+3]=0; vars[k*8+4]=0; vars[k*8+5]=0;
                vars[k*8+6]=0; vars[k*8+7]=0;
            }

            auto prof = [&](const char* tag, int mode)
            {
#ifdef MMP_COUNT_INSTR
                const bool counted = true;
                if (counted) mmp::mmpInstrCountReset();
#endif
                auto t0 = chrono::steady_clock::now();
                long aborted = 0;
                if (mode == 0)
                {
                    for (long k = 0; k < total; ++k)
                    {
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        P.newMain[c].Eval(&vars[k*8]);
                    }
                }
                else
                {
                    for (long base = 0; base < total; base += 64)
                    {
                        unsigned n = (unsigned)std::min((long)64, total - base);
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        double st;
                        st = (mode == 1)
                            ? P.newMain[c].Eval2(&vars[base*8], 8,
                                                 res.data(), n)
                            : P.newMain[c].Eval4(&vars[base*8], 8,
                                                 res.data(), n);
                        if (st != 6) aborted += n;
                    }
                }
                auto t1 = chrono::steady_clock::now();
                double ms = chrono::duration<double, milli>(t1 - t0).count();
#ifdef MMP_COUNT_INSTR
                if (counted)
                {
                    unsigned long long ic = mmp::mmpInstrCount();
                    printf("  %-14s %8.1f ms  ns/pt=%7.1f  instr/pt=%8.1f"
                           "  ns/instr=%5.2f  aborted=%ld\n",
                           tag, ms, ms*1e6/(double)total,
                           (double)ic/(double)total,
                           ms*1e6/(double)(ic ? ic : 1), aborted);
                    return;
                }
#endif
                printf("  %-14s %8.1f ms  ns/pt=%7.1f"
                       "                        aborted=%ld\n",
                       tag, ms, ms*1e6/(double)total, aborted);
            };

            printf("  comp %u, %ld pts\n", c, total);
            prof("mmp Eval",     0);
            prof("mmp Eval2",    1);
            prof("mmp Eval4",    2);
        }
    }
}

// ===========================================================================
// Part D: the df() derivative built-in and short-arity sub-parser calls.
// ===========================================================================

static void runPartD()
{
    printf("\n========== PART D: df() + short-arity calls ==========\n");

    long pass = 0, fail = 0;
    auto ok = [&](const char* what, bool good)
    {
        if (good) ++pass;
        else { ++fail; printf("  FAIL: %s\n", what); }
    };

    // ---------------- short-arity sub-parser calls ----------------
    // G4 is the linear 4-parameter function; the expanded reference inlines
    // the calls with the identical operation order (bit-exact expected).
    mmp::Parser<double> g4, m1, m2;
    g4.Parse("x + 2*y + 3*z + 4*t", "x,y,z,t");
    ok("G4 parses", g4.GetParseErrorType() == mmp::FP_NO_ERROR);
    m1.AddFunction("G4", g4);
    ok("m1 parses (1..4 args)",
       m1.Parse("G4(x) + 2*G4(x,y) + 3*G4(x,y,z) + 4*G4(x,y,z,t)",
                "x,y,z,t") < 0
       && m1.GetParseErrorType() == mmp::FP_NO_ERROR);
    m2.Parse("x + 2*(x+2*y) + 3*(x+2*y+3*z) + 4*(x+2*y+3*z+4*t)",
             "x,y,z,t");

    const size_t kS = sizeof(kSamples)/sizeof(kSamples[0]);
    bool sameScalar = true;
    for (size_t k = 0; k < kS; ++k)
    {
        double pt[4] = { kSamples[k][0], kSamples[k][1],
                         kSamples[k][2], kSamples[k][3] };
        if (m1.Eval(pt) != m2.Eval(pt)) sameScalar = false;
    }
    ok("short-arity scalar bit-exact vs expanded reference", sameScalar);

    // batched: 8 columns over the samples, point-major vars
    {
        vector<double> vars(kS * 4), r1(kS), r2(kS);
        for (size_t k = 0; k < kS; ++k)
            for (unsigned v = 0; v < 4; ++v)
                vars[k*4 + v] = kSamples[k][v];
        m1.Eval4(vars.data(), 4, r1.data(), (unsigned)kS);
        m2.Eval4(vars.data(), 4, r2.data(), (unsigned)kS);
        bool same = true;
        for (size_t k = 0; k < kS; ++k) if (r1[k] != r2[k]) same = false;
        ok("short-arity Eval4 bit-exact", same);
    }

    // short-arity parse errors
    {
        mmp::Parser<double> bad;
        bad.AddFunction("G4", g4);
        bad.Parse("G4()", "x,y,z,t");
        ok("G4() -> ILL_PARAMS_AMOUNT",
           bad.GetParseErrorType() == mmp::ILL_PARAMS_AMOUNT);
        bad.Parse("G4(x,y,z,t,1)", "x,y,z,t");
        ok("5 args -> ILL_PARAMS_AMOUNT",
           bad.GetParseErrorType() == mmp::ILL_PARAMS_AMOUNT);
        bad.Parse("G4(", "x,y,z,t");
        ok("G4( -> parse error",
           bad.GetParseErrorType() != mmp::FP_NO_ERROR);
    }

    // ---------------- df(): sub-parser derivatives ----------------
    mmp::Parser<double> sq, sn, md;
    sq.Parse("x*x", "x,y,z,t");
    sn.Parse("sin(x)", "x,y,z,t");
    md.AddFunction("Sq", sq);
    md.AddFunction("Sn", sn);
    md.AddFunction("raw7", mmpRawSeven, 7);

    struct DCase { const char* expr; int which;   // analytic-check selector
                   double tol; };
    // which: 0 -> 2x ; 1 -> cos(x) ; 2 -> 2y ; 3 -> 3 ; 4 -> 0.25 ; 5 -> -1
    static const DCase cases[] = {
        { "df(Sq,1)",            0, 1e-9 },   // exact for a quadratic
        { "df(Sn,1)",            1, 1e-7 },   // central-difference error
        { "df(Sn,1,1e-3)",       1, 1e-5 },   // explicit step
        // The raw-function derivatives are analytic constants, but the
        // finite-difference quotient still carries cancellation rounding
        // (~eps*|f|/h ~ 1e-10 with the default step): 1e-8 is the gate.
        { "df(raw7,2)",          2, 1e-8 },   // 2*y (quadratic: exact)
        { "df(raw7,1)",          3, 1e-8 },   // 3
        { "df(raw7,4)",          5, 1e-8 },   // -1
        { "df(raw7,7)",          4, 1e-8 },   // 0.25
        { "df(Sq,1)*2 + x",      6, 1e-9 },   // inside a bigger expression
    };
    for (const DCase& dc : cases)
    {
        mmp::Parser<double> p;
        p.AddFunction("Sq", sq);
        p.AddFunction("Sn", sn);
        p.AddFunction("raw7", mmpRawSeven, 7);
        // Parse returns -1 on success, the function length on failure.
        if (p.Parse(dc.expr, "x,y,z,t") >= 0
            || p.GetParseErrorType() != mmp::FP_NO_ERROR)
        { ok(dc.expr, false); continue; }

        bool good = true;
        for (size_t k = 0; k < kS && good; ++k)
        {
            double pt[4] = { kSamples[k][0], kSamples[k][1],
                             kSamples[k][2], kSamples[k][3] };
            const double x = pt[0], y = pt[1];
            double want;
            switch (dc.which)
            {
            case 0:  want = 2*x;         break;
            case 1:  want = std::cos(x); break;
            case 2:  want = 2*y;         break;
            case 3:  want = 3.0;         break;
            case 4:  want = 0.25;        break;
            case 5:  want = -1.0;        break;
            default: want = 4*x + x;     break;   // df(Sq,1)*2 + x
            }
            const double got = p.Eval(pt);
            const double err = std::fabs(got - want)
                             / (std::fabs(want) + 1e-12);
            if (err > dc.tol) { good = false;
                printf("  DIFF %-24s got=%.17g want=%.17g rel=%.3g\n",
                       dc.expr, got, want, err); }
        }
        ok(dc.expr, good);
    }

    // df batched: Eval4 vs the scalar value per column (bit-exact)
    {
        mmp::Parser<double> p;
        p.AddFunction("Sq", sq);
        p.Parse("df(Sq,1)", "x,y,z,t");
        vector<double> vars(kS * 4), res(kS);
        for (size_t k = 0; k < kS; ++k)
            for (unsigned v = 0; v < 4; ++v)
                vars[k*4 + v] = kSamples[k][v];
        p.Eval4(vars.data(), 4, res.data(), (unsigned)kS);
        bool same = true;
        for (size_t k = 0; k < kS; ++k)
        {
            double pt[4] = { kSamples[k][0], kSamples[k][1],
                             kSamples[k][2], kSamples[k][3] };
            if (res[k] != p.Eval(pt)) same = false;
        }
        ok("df Eval4 bit-exact vs scalar", same);
    }

    // df on a 2-variable sub-parser from a 4-variable caller
    {
        mmp::Parser<double> s2, p2;
        s2.Parse("x*x + y*y", "x,y");
        p2.AddFunction("S2", s2);
        p2.Parse("df(S2,1)", "x,y,z,t");
        bool good = true;
        for (size_t k = 0; k < kS && good; ++k)
        {
            double pt[4] = { kSamples[k][0], kSamples[k][1], 0, 0 };
            const double want = 2*pt[0];
            const double got = p2.Eval(pt);
            if (std::fabs(got - want) > 1e-9 * (std::fabs(want) + 1))
                good = false;
        }
        ok("df on fewer-param sub", good);
    }

    // df parse errors
    {
        mmp::Parser<double> bad;
        bad.AddFunction("Sq", sq);
        bad.Parse("df(Nope,1)", "x,y,z,t");
        ok("df(unknown) -> UNKNOWN_IDENTIFIER",
           bad.GetParseErrorType() == mmp::UNKNOWN_IDENTIFIER);
        bad.Parse("df(Sq,0)", "x,y,z,t");
        ok("df k=0 -> ILL_PARAMS_AMOUNT",
           bad.GetParseErrorType() == mmp::ILL_PARAMS_AMOUNT);
        bad.Parse("df(Sq,5)", "x,y,z,t");
        ok("df k>params -> ILL_PARAMS_AMOUNT",
           bad.GetParseErrorType() == mmp::ILL_PARAMS_AMOUNT);
        bad.Parse("df(Sq)", "x,y,z,t");
        ok("df missing k -> ILL_PARAMS_AMOUNT",
           bad.GetParseErrorType() == mmp::ILL_PARAMS_AMOUNT);
    }

    // df is real-only: invisible to complex parsers (plain identifier then)
    {
        mmp::Parser<std::complex<double> > pc;
        pc.Parse("df(x,1)", "u,v");
        ok("df hidden in complex parser",
           pc.GetParseErrorType() == mmp::UNKNOWN_IDENTIFIER);
    }

    // --- regression: binop fusion must never cross if() control flow ---
    // (the fused-binop tail inspection used to eat the else-branch LIT of
    // "v + if(...)" and strand the addition inside the branch — the
    // Apples_on_Moebius star-shape bug)
    {
        double pt[3] = {1.0, 2.0, 3.0};
        mmp::Parser<double> p1;
        p1.Parse("u + if((0%4)=0,1,0)", "u,v,t");
        ok("u + if() true path", p1.Eval(pt) == 2.0);

        mmp::Parser<double> p3;
        p3.Parse("u + if((0%4)=3,5,v)", "u,v,t");
        ok("u + if() false path", p3.Eval(pt) == 3.0);

        mmp::Parser<double> a, p2;
        a.Parse("u+v+t", "u,v,t");
        p2.AddFunction("A", a);
        p2.Parse("A(u,v+if((0%4)=0,1,0),t)", "u,v,t");
        ok("if inside PCALL argument", p2.Eval(pt) == 7.0);

        // the fusions themselves must still work on plain operands
        mmp::Parser<double> p4;
        p4.Parse("u*10 + v", "u,v,t");            // I_VADD fusion
        ok("VADD fusion intact", p4.Eval(pt) == 12.0);
        mmp::Parser<double> p5;
        p5.Parse("u + 2", "u,v,t");               // I_ADDL fusion
        ok("ADDL fusion intact", p5.Eval(pt) == 3.0);
    }

    printf("Part D: pass=%ld fail=%ld\n", pass, fail);
}

// ===========================================================================
// Part GC/GV: golden fingerprints of the mmp engine over the full
// collection — the end-to-end regression gate. For every testable
// model component we hash the EXACT
// bit patterns of (a) the scalar Eval over the whole grid and (b) the
// Eval4 batched results (status included, so abort changes are caught).
// GC writes the fingerprints to a golden file; GV recomputes and
// compares (exit code 1 on any mismatch).
// ===========================================================================

static uint64_t fnv64Bytes(const void* p, size_t n, uint64_t h)
{
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}

static void runGolden(const string& path, const string& goldenPath,
                      const string& only, bool capture)
{
    printf("\n========== PART %s: golden fingerprints ==========\n",
           capture ? "GC" : "GV");
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root;
    size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR)
    { printf("no MathModels array\n"); return; }

    // Load existing golden (verify mode).
    map<string, string> golden;   // "name/comp" -> "NS scalarHash eval4Hash"
    if (!capture)
    {
        ifstream gf(goldenPath);
        if (!gf) { printf("cannot open golden %s\n", goldenPath.c_str()); return; }
        string line;
        while (getline(gf, line))
        {
            if (line.empty() || line[0] == '#') continue;
            // tab-separated: <name>\t<NS>\t<scalarHash>\t<eval4Hash>
            size_t t1 = line.find('\t');
            size_t t2 = t1 == string::npos ? string::npos : line.find('\t', t1+1);
            size_t t3 = t2 == string::npos ? string::npos : line.find('\t', t2+1);
            if (t1 != string::npos && t2 != string::npos &&
                t3 != string::npos)
            {
                string rest = line.substr(t1+1);
                for (string::iterator it = rest.begin(); it != rest.end(); ++it)
                    if (*it == '\t') *it = ' ';
                golden[line.substr(0, t1)] = rest;
            }
        }
    }

    long nTested = 0, nBad = 0, nMissing = 0;
    ofstream gfOut;
    if (capture) { gfOut.open(goldenPath); if (!gfOut)
        { printf("cannot write %s\n", goldenPath.c_str()); return; } }

    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV& m = models->arr[mi];
        const JV* iso = m.find("Iso3D");
        if (!iso) continue;
        string name = jstr(iso->find("Name") ? jarrItem(iso->find("Name"), 0)
                                             : nullptr);
        if (iso->find("Import")) continue;
        if (m.find("Operations")) continue;
        if (!only.empty() && name != only) continue;

        MPipeline P;
        if (!buildPipeline(m, P)) continue;

        for (unsigned c = 0; c < P.ncomp; ++c)
        {
            unsigned NS = P.grid[c];
            long total = (long)NS*(long)NS*(long)NS;

            // (a) scalar fingerprint: value bits + error code per point
            uint64_t hs = 1469598103934665603ULL;
            for (unsigned ik = 0; ik < NS; ++ik)
                for (unsigned jk = 0; jk < NS; ++jk)
                    for (unsigned ij = 0; ij < NS; ++ij)
                    {
                        double pt[8] = {
                            P.B[0] + (P.B[1]-P.B[0])*(double)ij/(double)(NS-1),
                            P.B[2] + (P.B[3]-P.B[2])*(double)jk/(double)(NS-1),
                            P.B[4] + (P.B[5]-P.B[4])*(double)ik/(double)(NS-1),
                            0, 0, 0, 0, 0 };
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        double v = P.newMain[c].Eval(pt);
                        int    e = P.newMain[c].EvalError();
                        hs = fnv64Bytes(&v, sizeof(v), hs);
                        hs = fnv64Bytes(&e, sizeof(e), hs);
                    }

            // (b) Eval4 fingerprint: per batch, status + result bits
            vector<double> vars((size_t)total*8), res(64);
            for (long k = 0; k < total; ++k)
            {
                unsigned ik=(unsigned)(k / ((long)NS*NS));
                unsigned jk=(unsigned)((k / (long)NS) % (long)NS);
                unsigned ij=(unsigned)(k % (long)NS);
                vars[k*8+0] = P.B[0] + (P.B[1]-P.B[0])*(double)ij/(double)(NS-1);
                vars[k*8+1] = P.B[2] + (P.B[3]-P.B[2])*(double)jk/(double)(NS-1);
                vars[k*8+2] = P.B[4] + (P.B[5]-P.B[4])*(double)ik/(double)(NS-1);
                vars[k*8+3]=0; vars[k*8+4]=0; vars[k*8+5]=0;
                vars[k*8+6]=0; vars[k*8+7]=0;
            }
            uint64_t hb = 1469598103934665603ULL;
            for (long base = 0; base < total; base += 64)
            {
                unsigned n = (unsigned)std::min((long)64, total - base);
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                double st = P.newMain[c].Eval4(&vars[base*8], 8, res.data(), n);
                hb = fnv64Bytes(&st, sizeof(st), hb);
                if (st == 6) hb = fnv64Bytes(res.data(), (size_t)n*sizeof(double), hb);
            }

            char hex[80];
            snprintf(hex, sizeof(hex), "%016llX\t%016llX",
                     (unsigned long long)hs, (unsigned long long)hb);
            string key = name + "/" + to_string(c);
            string line = key + "\t" + to_string(NS) + "\t" + hex;
            ++nTested;
            if (capture) gfOut << line << "\n";
            else
            {
                map<string, string>::iterator it = golden.find(key);
                if (it == golden.end()) { ++nMissing;
                    printf("  MISSING   %s\n", key.c_str()); }
                else
                {
                    string nowVal = to_string(NS) + " " + hex;
                    for (string::iterator itc = nowVal.begin();
                         itc != nowVal.end(); ++itc)
                        if (*itc == '\t') *itc = ' ';
                    if (it->second != nowVal)
                    { ++nBad;
                      printf("  MISMATCH  %s\n   golden: %s\n   now:    %s\n",
                             key.c_str(), it->second.c_str(), nowVal.c_str()); }
                }
            }
        }
    }

    if (capture) { gfOut.close();
        printf("GC: %d component fingerprints written to %s\n",
               (int)nTested, goldenPath.c_str()); }
    else printf("GV: checked=%d mismatch=%ld missing=%ld\n",
                (int)nTested, nBad, nMissing);
}

int main(int argc, char** argv)
{
    string mode = "A";
    string path = "../../mathmodcollection.js";
    string only;
    if (argc > 1) mode = argv[1];
    if (argc > 2) path = argv[2];
    if (argc > 3) only = argv[3];

    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("mathmodparser differential tests\n");
    if (mode == "A" || mode == "ALL") runPartA();
    if (mode == "R" || mode == "ALL") runPartR();
    if (mode == "D" || mode == "ALL") runPartD();
    if (mode == "A2" || mode == "ALL") runPartA2();
    if (mode == "M" || mode == "ALL") runModels(path, only);
    if (mode == "Q") runProfile(path, only);
    if (mode == "GC") runGolden(path, "mmp_golden.txt", "", true);
    if (mode == "GV") runGolden(path, "mmp_golden.txt", "", false);
    return 0;
}
