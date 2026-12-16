/***************************************************************************\
|*  fparser2 differential test harness.                                    *|
|*                                                                         *|
|*  Compares the NEW clean library (fp2) against the LEGACY MathMod        *|
|*  fparser, operation for operation:                                      *|
|*   Part A — systematic expression suite (grammar, operators, every       *|
|*            builtin, domain errors, slots, recursion, units, constants,  *|
|*            inline variables, degree mode, complex mode).                *|
|*   Part B — every Iso3D model of mathmodcollection.js, parsed through    *|
|*            the same pipeline the application uses (8-var main parser,   *|
|*            4-var Funct sub-parsers, shared slots, OpIndex constant) and *|
|*            evaluated over a grid inside the model box.                  *|
|*                                                                         *|
|*  Comparison levels: bit-identical / ULP distance / different / error-   *|
|*  code mismatch / parse mismatch.                                        *|
\***************************************************************************/

#include "fparser.hh"          // legacy FunctionParser (FunctionParserBase<double>)
#include "fp2.h"               // new fp2::Parser
#include "fp2_internal.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <algorithm>
#include <chrono>

using namespace std;

// ---------------------------------------------------------------------------
// Value comparison helpers.
// ---------------------------------------------------------------------------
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

// ---------------------------------------------------------------------------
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

static void buildLegacy(const ACase& c, FunctionParser& p,
                        vector<double>* slotsOld = nullptr)
{
    for (auto& kv : c.setup.consts) p.AddConstant(kv.first, kv.second);
    for (auto& kv : c.setup.units)  p.AddUnit(kv.first, kv.second);
    if (c.setup.recursion)
    {
        static FunctionParser f;   // one static per run is fine (sequential)
        f.Parse(kRecurFunct, "x,y,z,t");
        if (c.setup.slotFactor) f.AllocateStackMemory(c.setup.slotFactor, c.setup.slotNbvar);
        p.AddFunction("F", f);
    }
    if (c.setup.slotFactor) p.AllocateStackMemory(c.setup.slotFactor, c.setup.slotNbvar);
    p.Parse(c.expr, c.vars, c.degrees);
}

struct ANewParsers
{
    fp2::Parser<double> main;
    fp2::Parser<double> sub;     // used only for recursion cases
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
    // --- comparisons (incl. the legacy chained-comparison quirk) ---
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

    // ---------------- run ----------------
    CmpStats stats;
    vector<string> parseMismatch;
    for (auto& c : cases)
    {
        FunctionParser oldP;
        ANewParsers np;
        buildLegacy(c, oldP);
        buildNew(c, np);

        // parse results (error type + message; buildLegacy/buildNew parsed)
        int peOld = (int)oldP.GetParseErrorType();
        int peNew = (int)np.main.GetParseErrorType();
        if (peOld != peNew || std::string(oldP.ErrorMsg()) != std::string(np.main.ErrorMsg()))
        {
            parseMismatch.push_back(string(c.expr) + "  [old:" + oldP.ErrorMsg()
                + " new:" + np.main.ErrorMsg() + "]");
            continue;
        }
        if (peOld != (int)fp2::FP_NO_ERROR)
        {
            stats.same++;    // identical parse failure — covered
            continue;
        }

        // evaluate
        for (auto& s : kSamples)
        {
            vector<double> vv;
            {   // split vars string
                stringstream ss(c.vars); string tok;
                while (getline(ss, tok, ',')) vv.push_back(0.0);
            }
            unsigned nvar = (unsigned)vv.size();
            vector<double> pt(nvar);
            for (unsigned i = 0; i < nvar && i < 4; ++i) pt[i] = s[i];
            if (nvar > 4) for (unsigned i = 4; i < nvar; ++i) pt[i] = 0.0;

            double vo = oldP.Eval(pt.data());
            int eo = oldP.EvalError();
            double vn = np.main.Eval(pt.data());
            int en = np.main.EvalError();

            stats.total++;
            if (eo != en) { stats.errMismatch++;
                char buf[256]; snprintf(buf, sizeof(buf), "%s @pt", c.expr);
                if (stats.errMismatch <= 8)
                    printf("  ERRDIFF %-40s old=%d new=%d (val %g vs %g)\n",
                           buf, eo, en, vo, vn);
                continue; }
            if (eo != 0) { stats.same++; continue; }   // both errored: code equal
            int u = ulpDist(vo, vn);
            if (u == 0) stats.same++;
            else if (u <= 4) { stats.ulp++;
                if (u > stats.worstUlp) { stats.worstUlp = u; stats.worstDesc = c.expr; } }
            else { stats.diff++;
                if (stats.diff <= 10)
                    printf("  DIFF    %-40s old=%.17g new=%.17g (ulp=%d)\n",
                           c.expr, vo, vn, u); }
        }
    }

    printf("Part A: same=%ld ulp(<=4)=%ld diff=%ld errMismatch=%ld total=%ld worstUlp=%d (%s)\n",
           stats.same, stats.ulp, stats.diff, stats.errMismatch, stats.total,
           stats.worstUlp, stats.worstDesc.c_str());
    if (!parseMismatch.empty())
    {
        printf("PARSE MISMATCHES (%d):\n", (int)parseMismatch.size());
        for (auto& s : parseMismatch) printf("  %s\n", s.c_str());
    }
}

// ---------------------------------------------------------------------------
// Part A2: complex suite (legacy ComplexParser vs fp2::Parser<complex<double>>).
// ---------------------------------------------------------------------------

typedef FunctionParser_cd LegacyC;   // legacy complex parser alias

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

    CmpStats stats;
    vector<string> parseMismatch;
    for (auto e : exprs)
    {
        LegacyC oldP; fp2::Parser<Cplx> newP;
        int rcO = oldP.Parse(e, vars);
        int rcN = newP.Parse(e, vars);
        int peO = (int)oldP.GetParseErrorType();
        int peN = (int)newP.GetParseErrorType();
        if (peO != peN || std::string(oldP.ErrorMsg()) != std::string(newP.ErrorMsg()))
        { parseMismatch.push_back(string(e) + "  [old:" + oldP.ErrorMsg()
              + " new:" + newP.ErrorMsg() + "]"); continue; }
        if (peO != (int)fp2::FP_NO_ERROR) { stats.same++; continue; }
        (void)rcO; (void)rcN;

        for (auto& s : kCSamples)
        {
            Cplx vv[4] = { Cplx(s.u), Cplx(s.v), Cplx(s.t), s.Z };
            Cplx vo = oldP.Eval(vv);
            int eo = oldP.EvalError();
            Cplx vn = newP.Eval(vv);
            int en = newP.EvalError();
            stats.total++;
            if (eo != en) { stats.errMismatch++;
                if (stats.errMismatch <= 8)
                    printf("  ERRDIFF %-28s old=%d(%g,%g) new=%d(%g,%g)\n", e,
                           eo, vo.real(), vo.imag(), en, vn.real(), vn.imag());
                continue; }
            if (eo != 0) { stats.same++; continue; }
            // bit-compare each component; ULP on the worst
            int u1 = ulpDist(vo.real(), vn.real());
            int u2 = ulpDist(vo.imag(), vn.imag());
            int u = u1 > u2 ? u1 : u2;
            if (u == 0) stats.same++;
            else if (u <= 4) { stats.ulp++;
                if (u > stats.worstUlp) { stats.worstUlp = u; stats.worstDesc = e; } }
            else { stats.diff++;
                if (stats.diff <= 10)
                    printf("  DIFF    %-28s old=(%.17g,%.17g) new=(%.17g,%.17g) (%d ulp)\n",
                           e, vo.real(), vo.imag(), vn.real(), vn.imag(), u); }
        }
    }

    printf("Part A2: same=%ld ulp(<=4)=%ld diff=%ld errMismatch=%ld total=%ld "
           "worstUlp=%d (%s)\n",
           stats.same, stats.ulp, stats.diff, stats.errMismatch, stats.total,
           stats.worstUlp, stats.worstDesc.c_str());
    if (!parseMismatch.empty())
    {
        printf("PARSE MISMATCHES (%d):\n", (int)parseMismatch.size());
        for (auto& s : parseMismatch) printf("  %s\n", s.c_str());
    }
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

struct BModelStats
{
    long points = 0, same = 0, ulp = 0, reorder = 0, diff = 0, errMismatch = 0;
    int worstUlp = 0;
    double worstRel = 0;
};

static void runPartB(const string& path)
{
    printf("\n========== PART B: collection models ==========\n");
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

    const char* kMainVars = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
    const char* kFctVars  = "x,y,z,t";
    // App-provided constant (pariso/commun.h): pi = 314159265/1e8 — a
    // truncated approximation, added to EVERY parser by the app.
    const double kAppPi = 314159265.0 / 100000000.0;

    long nIso = 0, nSkipImport = 0, nSkipOther = 0, nLegacyFail = 0,
         nBoxBad = 0, nOK = 0, nUlp = 0, nReorder = 0, nDiff = 0, nErr = 0,
         nParseDiff = 0;

    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV& m = models->arr[mi];
        const JV* iso = m.find("Iso3D");
        if (!iso) { ++nSkipOther; continue; }
        ++nIso;
        string name = jstr(iso->find("Name") ? jarrItem(iso->find("Name"), 0) : nullptr);

        if (iso->find("Import")) { ++nSkipImport; continue; }
        if (m.find("Operations")) { ++nSkipOther; continue; }

        const JV* fxyzArr = iso->find("Fxyz");
        const JV* cndArr  = iso->find("Cnd");
        if (!fxyzArr) { ++nSkipOther; continue; }
        unsigned ncomp = (unsigned)fxyzArr->arr.size();
        if (ncomp == 0) { ++nSkipOther; continue; }

        // --- constants + sliders: full replica of the app pipeline, including
        // the loader's per-model appends (drawingoptions.cpp): OpIndex =
        // (model value or 0) + 1 (model OpIndex entries are removed),
        // epsilon=1/100000 when the result is 1, "CutWidth<n> = 60" const,
        // and a CutWidth<n>=60 slider. Const values go through one
        // persistent temp parser on var "u" (= animation time; fixed at 0). ---
        vector<pair<string,double>> consts;
        vector<pair<string,double>> sliders;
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

            // appended const entries (the app joins 'CutWidth1 = 60' then
            // strips spaces -> 'CutWidth1=60'; write it pre-stripped)
            string appends = "OpIndex=" + std::to_string(opIdx);
            if (opIdx == 1) appends += ";epsilon=1/100000";
            appends += ";CutWidth" + std::to_string(opIdx) + "=60";
            vector<string> acn, ace;
            splitFunct(appends, acn, ace);

            FunctionParser cparser;
            cparser.AddConstant("pi", kAppPi);   // app initparser(): pi first
            bool ok = true;
            for (size_t k = 0; k < mcn.size() && ok; ++k)
            {
                if (cparser.Parse(mce[k], "u") >= 0) { ok = false; break; }
                double v[1] = {0.0};
                double val = cparser.Eval(v);
                consts.push_back({mcn[k], val});
                cparser.AddConstant(mcn[k], val);
            }
            for (size_t k = 0; ok && k < acn.size(); ++k)
            {
                if (cparser.Parse(ace[k], "u") >= 0) { ok = false; break; }
                double v[1] = {0.0};
                double val = cparser.Eval(v);
                consts.push_back({acn[k], val});
                cparser.AddConstant(acn[k], val);
            }
            if (!ok) { ++nLegacyFail; continue; }

            // sliders: model sliders + the appended CutWidth slider.
            // Position values may be JSON strings ("4") or numbers — parse both.
            const JV* sl = m.find("Sliders");
            const JV* sn = sl ? sl->find("Name") : nullptr;
            const JV* sp = sl ? sl->find("Position") : nullptr;
            if (sn && sp && sn->type == JV::ARR && sp->type == JV::ARR)
                for (size_t k = 0; k < sn->arr.size() && k < sp->arr.size(); ++k)
                {
                    double pos = sp->arr[k].num;
                    if (sp->arr[k].type == JV::STR)
                        pos = strtod(jstr(&sp->arr[k]).c_str(), nullptr);
                    sliders.push_back({jstr(&sn->arr[k]), pos});
                }
            sliders.push_back({"CutWidth" + std::to_string(opIdx), 60.0});
        }

        // --- Funct sub-parsers + per-component Fxyz (space-stripped, as
        // the app loader does) ---
        vector<string> fnames, fexprs;
        splitFunct(stripSpace(joinSemi(iso->find("Funct"))), fnames, fexprs);
        unsigned nf = (unsigned)fnames.size();
        vector<string> fxyzs(ncomp);
        for (unsigned c = 0; c < ncomp; ++c)
            fxyzs[c] = stripSpace(jstr(jarrItem(fxyzArr, c)));

        // Vect -> nbvariables (may be a JSON string, e.g. ["13"] — the app
        // loader stringifies then strtod's; mirror that)
        unsigned nbvar = 0;
        {
            const JV* vect = iso->find("Vect");
            const JV* v0 = jarrItem(vect, 0);
            if (v0) nbvar = v0->type == JV::STR
                ? (unsigned)strtod(jstr(v0).c_str(), nullptr)
                : (unsigned)v0->num;
        }
        const unsigned kStackFactor = 64;

        // old & new parser sets
        vector<FunctionParser> oldFct(nf);
        vector<fp2::Parser<double> > newFct(nf);
        vector<FunctionParser> oldMain(ncomp);
        vector<fp2::Parser<double> > newMain(ncomp);

        // build old set (failWhy records the exact legacy failure)
        bool buildOK = true;
        string failWhy = "?";
        for (unsigned k = 0; k < nf && buildOK; ++k)
        {
            oldFct[k].AddConstant("pi", kAppPi);
            for (auto& kv : consts) oldFct[k].AddConstant(kv.first, kv.second);
            for (auto& kv : sliders) oldFct[k].AddConstant(kv.first, kv.second);
            for (unsigned j = 0; j < k && buildOK; ++j)
                if (fexprs[k].find(fnames[j]) != string::npos)
                {
                    buildOK = oldFct[k].AddFunction(fnames[j], oldFct[j]);
                    if (!buildOK) failWhy = "funct[" + fnames[k] + "] link clash: " + fnames[j];
                }
            if (buildOK && oldFct[k].Parse(fexprs[k], kFctVars) >= 0)
            { buildOK = false; failWhy = "funct[" + fnames[k] + "]=" + fexprs[k] + ": " + oldFct[k].ErrorMsg(); }
            if (buildOK) oldFct[k].AllocateStackMemory(kStackFactor, (int)nbvar);
        }
        for (unsigned cIdx = 0; cIdx < ncomp && buildOK; ++cIdx)
        {
            oldMain[cIdx].AddConstant("pi", kAppPi);
            oldMain[cIdx].AddConstant("ThreadId", 0.0);   // app: main-only constant
            for (auto& kv : consts) oldMain[cIdx].AddConstant(kv.first, kv.second);
            for (auto& kv : sliders) oldMain[cIdx].AddConstant(kv.first, kv.second);
            for (unsigned j = 0; j < nf && buildOK; ++j)
            {
                if (fxyzs[cIdx].find(fnames[j]) != string::npos)
                {
                    buildOK = oldMain[cIdx].AddFunction(fnames[j], oldFct[j]);
                    if (!buildOK) failWhy = "main link clash: " + fnames[j];
                }
            }
            if (buildOK && oldMain[cIdx].Parse(fxyzs[cIdx].c_str(), kMainVars) >= 0)
            { buildOK = false; failWhy = "main=" + fxyzs[cIdx] + ": " + oldMain[cIdx].ErrorMsg(); }
            if (buildOK) oldMain[cIdx].AllocateStackMemory(kStackFactor, (int)nbvar);
        }

        // build new set
        bool newOK = true;
        for (unsigned k = 0; k < nf && newOK; ++k)
        {
            newFct[k].AddConstant("pi", kAppPi);
            for (auto& kv : consts) newFct[k].AddConstant(kv.first, kv.second);
            for (auto& kv : sliders) newFct[k].AddConstant(kv.first, kv.second);
            for (unsigned j = 0; j < k && newOK; ++j)
                if (fexprs[k].find(fnames[j]) != string::npos)
                    newOK = newFct[k].AddFunction(fnames[j], newFct[j]);
            if (newOK && newFct[k].Parse(fexprs[k], kFctVars) >= 0) newOK = false;
            if (newOK) newFct[k].AllocateStackMemory(kStackFactor, (int)nbvar);
        }
        for (unsigned cIdx = 0; cIdx < ncomp && newOK; ++cIdx)
        {
            newMain[cIdx].AddConstant("pi", kAppPi);
            newMain[cIdx].AddConstant("ThreadId", 0.0);
            for (auto& kv : consts) newMain[cIdx].AddConstant(kv.first, kv.second);
            for (auto& kv : sliders) newMain[cIdx].AddConstant(kv.first, kv.second);
            for (unsigned j = 0; j < nf && newOK; ++j)
            {
                if (fxyzs[cIdx].find(fnames[j]) != string::npos)
                    newOK = newMain[cIdx].AddFunction(fnames[j], newFct[j]);
            }
            if (newOK && newMain[cIdx].Parse(fxyzs[cIdx].c_str(), kMainVars) >= 0) newOK = false;
            if (newOK) newMain[cIdx].AllocateStackMemory(kStackFactor, (int)nbvar);
        }

        if (!buildOK)
        {
            // Legacy failed to build: report the reason once, skip.
            ++nLegacyFail;
            if (nLegacyFail <= 20)
                printf("  LEGACY-BUILD-FAIL %-28s: %s\n", name.c_str(), failWhy.c_str());
            continue;
        }
        if (!newOK)
        {
            ++nParseDiff;
            printf("  PARSE-DIFF %-28s: old OK, new: %s\n", name.c_str(),
                   newMain[0].ErrorMsg());
            continue;
        }

        // debug dump (FP2_DEBUG_MODEL env)
        if (const char* dbg = getenv("FP2_DEBUG_MODEL"))
            if (name == dbg)
            {
                printf("[DBG] %s nbvar=%u ncomp=%u\n", name.c_str(), nbvar, ncomp);
                for (auto& kv : consts) printf("[DBG] const %s = %.17g\n", kv.first.c_str(), kv.second);
                for (auto& kv : sliders) printf("[DBG] slider %s = %.17g\n", kv.first.c_str(), kv.second);
                for (unsigned k = 0; k < nf; ++k)
                    printf("[DBG] funct[%u] %s = %s\n", k, fnames[k].c_str(), fexprs[k].c_str());
                for (unsigned c = 0; c < ncomp; ++c)
                    printf("[DBG] fxyz[%u] = %s\n", c, fxyzs[c].c_str());
            }

        // shared slots (one vector per pipeline, app-style)
        vector<double> slotsO((size_t)nbvar * kStackFactor, 0.0);
        vector<double> slotsN((size_t)nbvar * kStackFactor, 0.0);
        for (unsigned k = 0; k < nf; ++k)
        { oldFct[k].SetSharedStackSave(&slotsO); newFct[k].SetSharedStackSave(&slotsN); }
        for (unsigned cIdx = 0; cIdx < ncomp; ++cIdx)
        { oldMain[cIdx].SetSharedStackSave(&slotsO); newMain[cIdx].SetSharedStackSave(&slotsN); }

        // --- box (legacy temp parser, x=y=z=t=0) ---
        double bx[6];
        bool boxOK = true;
        {
            const char* keys[6] = { "Xmin","Xmax","Ymin","Ymax","Zmin","Zmax" };
            for (int b = 0; b < 6; ++b)
            {
                const JV* e0 = jarrItem(iso->find(keys[b]), 0);
                string ex = stripSpace(jstr(e0));
                FunctionParser bp;
                bp.AddConstant("pi", kAppPi);   // app: box parsers get pi
                if (bp.Parse(ex.c_str(), "x,y,z,t") >= 0) { boxOK = false; break; }
                double v[4] = {0,0,0,0};
                bx[b] = bp.Eval(v);
            }
        }
        if (!boxOK || !(bx[0] < bx[1]) || !(bx[2] < bx[3]) || !(bx[4] < bx[5])
            || !std::isfinite(bx[0]+bx[1]+bx[2]+bx[3]+bx[4]+bx[5]))
        { ++nBoxBad; continue; }

        // --- sample & compare ---
        BModelStats st;
        const int NS = 13;
        double dx = (bx[1]-bx[0])/(NS-1), dy = (bx[3]-bx[2])/(NS-1), dz = (bx[5]-bx[4])/(NS-1);
        for (unsigned ci = 0; ci < ncomp; ++ci)
        {
            for (int ix = 0; ix < NS; ++ix)
            for (int iy = 0; iy < NS; ++iy)
            for (int iz = 0; iz < NS; ++iz)
            {
                double pt[8] = { bx[0]+ix*dx, bx[2]+iy*dy, bx[4]+iz*dz,
                                 0,0,0,0,0 };
                std::fill(slotsO.begin(), slotsO.end(), 0.0);
                std::fill(slotsN.begin(), slotsN.end(), 0.0);
                double vo = oldMain[ci].Eval(pt);
                int eo = oldMain[ci].EvalError();
                double vn = newMain[ci].Eval(pt);
                int en = newMain[ci].EvalError();
                st.points++;
                if (eo != en) { st.errMismatch++;
                    if (st.errMismatch <= 3)
                        printf("  ERRDIFF %-24s pt(%g,%g,%g) old=%d(%g) new=%d(%g)\n",
                               name.c_str(), pt[0], pt[1], pt[2], eo, vo, en, vn);
                    continue; }
                if (eo != 0) { st.same++; continue; }
                int u = ulpDist(vo, vn);
                if (u == 0) st.same++;
                else if (u <= 8) { st.ulp++; if (u > st.worstUlp) st.worstUlp = u; }
                else
                {
                    // >8 ulp: classify by ABSOLUTE/RELATIVE difference. Legacy
                    // applies parse-time algebraic transforms (immediate
                    // accumulation, powi expansion) that reorder FP ops;
                    // ill-conditioned expressions (degree-8 polynomials,
                    // finite differences) amplify that to ~1e-11 relative.
                    // Verified against exact rational arithmetic (Oloid):
                    // old and new are BOTH within a few 1e-15 of the exact
                    // value at every such point -> noise, not semantics.
                    double absd = std::fabs(vo - vn);
                    double denom = std::max(std::fabs(vo), std::fabs(vn));
                    double rel = (denom > 0) ? absd / denom : 0;
                    if (rel <= 1e-10 || absd <= 1e-12)
                    { st.reorder++;
                      double r2 = std::max(rel, absd);
                      if (r2 > st.worstRel) st.worstRel = r2; }
                    else
                    { st.diff++;
                        if (st.diff <= 3)
                            printf("  DIFF %-24s pt(%.17g,%.17g,%.17g) old=%.17g new=%.17g "
                                   "(%d ulp, rel %.3g)\n",
                                   name.c_str(), pt[0], pt[1], pt[2], vo, vn, u, rel); }
                }
            }
        }

        if (st.errMismatch) { ++nErr;
            printf("  MODEL-ERRDIFF %-26s %ld/%ld points\n", name.c_str(),
                   st.errMismatch, st.points); }
        else if (st.diff) { ++nDiff;
            printf("  MODEL-DIFF    %-26s %ld/%ld pts differ (worst rel %.3g)\n",
                   name.c_str(), st.diff, st.points, st.worstRel); }
        else if (st.reorder) { ++nReorder;
            printf("  MODEL-REORDER %-26s %ld/%ld pts, worst rel %.3g\n",
                   name.c_str(), st.reorder, st.points, st.worstRel); }
        else if (st.ulp) { ++nUlp;
            printf("  MODEL-ULP     %-26s %ld/%ld pts, worst %d ulp\n", name.c_str(),
                   st.ulp, st.points, st.worstUlp); }
        else { ++nOK; }
    }

    printf("\nPart B summary: iso=%ld ok=%ld ulp=%ld reorder=%ld diff=%ld "
           "errdiff=%ld parsediff=%ld legacyFail=%ld skipImport=%ld "
           "skipOther=%ld boxBad=%ld\n",
           nIso, nOK, nUlp, nReorder, nDiff, nErr, nParseDiff, nLegacyFail,
           nSkipImport, nSkipOther, nBoxBad);
}

// ---------------------------------------------------------------------------
// Part C: batched Eval2/Eval4 differential tests.
// ---------------------------------------------------------------------------

struct BCmp
{
    long same = 0, statusDiff = 0, errDiff = 0, valDiff = 0;
};

// Compare one batch call: status, EvalError, per-element bits.
static void cmpBatch(BCmp& st, const char* tag, double so, int eo,
                     const double* ro, double sn, int en, const double* rn,
                     unsigned n)
{
    bool okStatus = (so == sn);
    bool okErr    = (eo == en);
    bool okVals   = true;
    if (okStatus)
        for (unsigned k = 0; k < n; ++k)
            if (ulpDist(ro[k], rn[k]) != 0) { okVals = false; break; }
    if (okStatus && okErr && okVals) { st.same++; return; }
    if (!okStatus) { st.statusDiff++;
        printf("  C-STATUS %-30s old=%g new=%g\n", tag, so, sn); return; }
    if (!okErr) { st.errDiff++;
        printf("  C-ERRDIFF %-30s old=%d new=%d\n", tag, eo, en); return; }
    // <=4 ulp = the documented reorder-noise class (Part A policy)
    int worst = 0; unsigned wk = 0;
    for (unsigned k = 0; k < n; ++k)
    {
        int u = ulpDist(ro[k], rn[k]);
        if (u > worst) { worst = u; wk = k; }
    }
    if (worst <= 4) { st.same++; return; }
    st.valDiff++;
    printf("  C-VALDIFF %-29s [%u] old=%.17g new=%.17g (%d ulp)\n",
           tag, wk, ro[wk], rn[wk], worst);
}

static void runPartC()
{
    printf("\n========== PART C: batched Eval2/Eval4 ==========\n");

    // --- C1: expression batches -------------------------------------------
    struct CCase { const char* expr; bool slots; bool recursion; };
    const CCase cases[] = {
        { "sin(x)+cos(y)+z*t", false, false },
        { "x*x+y*y-z*z",       false, false },
        { "2^x+e^x+x^3",       false, false },
        { "x^-2*y^3",          false, false },
        { "0^-1",              false, false },   // chain+reciprocal, err path
        { "1/x",               false, false },   // div-by-zero column
        { "sqrt(x)",           false, false },   // negative column
        { "log(x)",            false, false },
        { "asin(x*3)",         false, false },
        { "atanh(x)",          false, false },
        { "cot(x)",            false, false },   // pole column
        { "if(x>0,5,1/0)",     false, false },   // uniform-false columns ->
                                                  // divergence (Eval2: 5)
        { "if(1,5,1/0)",       false, false },   // lazy: no error
        { "1<x<2",             false, false },
        { "psh(0,x)*get(0)",  true,  false },
        { "psh(1,7)+get(0)+get(1)", true, false },
        { "F(x,y,z,t)+1",      false, true  },   // recursion, uniform depth
    };

    // 64 sample points (app batch size), point-major.
    const unsigned NB = 64;
    const char* vars4 = "x,y,z,t";
    vector<double> pts(NB * 4);
    for (unsigned e = 0; e < NB; ++e)
    {
        pts[e*4+0] = -2.0 + 4.0 * (double)(e % 8) / 7.0;    // x
        pts[e*4+1] = -1.5 + 3.0 * (double)((e/8) % 8) / 7.0; // y
        pts[e*4+2] =  0.5 * (double)((e/64) % 5);            // z
        pts[e*4+3] = (double)(e % 7);                        // t (depth mix)
    }

    BCmp st2, st4;
    for (auto& c : cases)
    {
        // legacy pair
        FunctionParser oldF, oldM;
        fp2::Parser<double> newF, newM;
        if (c.recursion)
        {
            oldF.Parse("if(t>=4, x*x+y*y+z*z, eval(x*0.5,y*0.5,z*0.5,t+1))", vars4);
            newF.Parse("if(t>=4, x*x+y*y+z*z, eval(x*0.5,y*0.5,z*0.5,t+1))", vars4);
            oldM.AddFunction("F", oldF); newM.AddFunction("F", newF);
        }
        oldM.Parse(c.expr, vars4); newM.Parse(c.expr, vars4);
        // The app sizes every parser's batch buffer before Eval2/Eval4
        // (raytracer: AllocateStackMemory(64, 64)); without it the batch
        // operand stacks are unsized (out-of-bounds).
        if (c.slots)
        {
            oldM.AllocateStackMemory(NB, 2); newM.AllocateStackMemory(NB, 2);
        }
        else
        {
            oldM.AllocateStackMemory(NB, 4); newM.AllocateStackMemory(NB, 4);
        }
        if (c.recursion) { oldF.AllocateStackMemory(NB, 4); newF.AllocateStackMemory(NB, 4); }

        vector<double> ro(NB), rn(NB);
        // Eval2
        {   double so = oldM.Eval2(pts.data(), 4, ro.data(), NB);
            int eo = oldM.EvalError();
            double sn = newM.Eval2(pts.data(), 4, rn.data(), NB);
            int en = newM.EvalError();
            cmpBatch(st2, c.expr, so, eo, ro.data(), sn, en, rn.data(), NB);
        }
        // Eval4
        {   fill(ro.begin(), ro.end(), 0.0);
            fill(rn.begin(), rn.end(), 0.0);
            double so = oldM.Eval4(pts.data(), 4, ro.data(), NB);
            int eo = oldM.EvalError();
            double sn = newM.Eval4(pts.data(), 4, rn.data(), NB);
            int en = newM.EvalError();
            cmpBatch(st4, c.expr, so, eo, ro.data(), sn, en, rn.data(), NB);
        }
    }

    // --- C2: recursion with divergent depths (the Eval4 peel path) --------
    {
        const char* fexpr = "if(t>=6, x*x+y*y+z*z, eval(x*0.5,y*0.5,z*0.5,t+1))";
        FunctionParser oldF, oldM; fp2::Parser<double> newF, newM;
        oldF.Parse(fexpr, vars4); newF.Parse(fexpr, vars4);
        oldM.AddFunction("F", oldF); newM.AddFunction("F", newF);
        oldM.Parse("F(x,y,z,t)*2+1", vars4); newM.Parse("F(x,y,z,t)*2+1", vars4);
        oldF.AllocateStackMemory(NB, 4); newF.AllocateStackMemory(NB, 4);
        oldM.AllocateStackMemory(NB, 4); newM.AllocateStackMemory(NB, 4);
        // t varies 0..6 across points -> mixed terminate depths -> divergence
        vector<double> pts2(NB * 4);
        for (unsigned e = 0; e < NB; ++e)
        {
            pts2[e*4+0] = 0.5 + 0.01*(double)e;
            pts2[e*4+1] = -0.3;
            pts2[e*4+2] = 0.2;
            pts2[e*4+3] = (double)(e % 7);   // 0..6
        }
        vector<double> ro(NB), rn(NB);
        double so = oldM.Eval2(pts2.data(), 4, ro.data(), NB);
        int eo = oldM.EvalError();
        double sn = newM.Eval2(pts2.data(), 4, rn.data(), NB);
        int en = newM.EvalError();
        cmpBatch(st2, "recur-divergent/Eval2", so, eo, ro.data(), sn, en, rn.data(), NB);
        fill(ro.begin(), ro.end(), 0.0); fill(rn.begin(), rn.end(), 0.0);
        so = oldM.Eval4(pts2.data(), 4, ro.data(), NB);
        eo = oldM.EvalError();
        sn = newM.Eval4(pts2.data(), 4, rn.data(), NB);
        en = newM.EvalError();
        cmpBatch(st4, "recur-divergent/Eval4", so, eo, ro.data(), sn, en, rn.data(), NB);
    }

    // --- C3: recursion + shared slots across linked parsers ---------------
    {
        // sub writes a slot via psh, main reads it via get — the classic
        // DE chaining pattern; slots shared across the parser pair.
        const char* subExpr =
            "if(t>=5, 1, psh(0, eval(x*0.5,y,z,t)) + get(0)*0 + 1)";
        // (simpler deterministic slot pattern: write t-depth, read back)
        const char* subExpr2 = "if(t>=5, t, psh(0,t+1)+eval(x*0.5,y,z,t+1)*0+0)";
        FunctionParser oldS, oldM; fp2::Parser<double> newS, newM;
        oldS.Parse(subExpr2, vars4); newS.Parse(subExpr2, vars4);
        oldM.AddFunction("G", oldS); newM.AddFunction("G", newS);
        oldM.Parse("G(x,y,z,t)", vars4); newM.Parse("G(x,y,z,t)", vars4);
        oldS.AllocateStackMemory(NB, 4); newS.AllocateStackMemory(NB, 4);
        oldM.AllocateStackMemory(NB, 4); newM.AllocateStackMemory(NB, 4);
        vector<double> slotsO((size_t)4 * NB, 0.0), slotsN((size_t)4 * NB, 0.0);
        oldS.SetSharedStackSave(&slotsO); newS.SetSharedStackSave(&slotsN);
        oldM.SetSharedStackSave(&slotsO); newM.SetSharedStackSave(&slotsN);
        vector<double> ro(NB), rn(NB);
        // Eval4: recursion columns peel; slot columns must stay aligned
        double so = oldM.Eval4(pts.data(), 4, ro.data(), NB);
        int eo = oldM.EvalError();
        double sn = newM.Eval4(pts.data(), 4, rn.data(), NB);
        int en = newM.EvalError();
        cmpBatch(st4, "recur+slots/Eval4", so, eo, ro.data(), sn, en, rn.data(), NB);
    }

    printf("Part C: Eval2 same=%ld statusDiff=%ld errDiff=%ld valDiff=%ld | "
           "Eval4 same=%ld statusDiff=%ld errDiff=%ld valDiff=%ld\n",
           st2.same, st2.statusDiff, st2.errDiff, st2.valDiff,
           st4.same, st4.statusDiff, st4.errDiff, st4.valDiff);
    printf("NOTE: Eval4 C-STATUS lines (old=5, new=6): legacy's divergence\n"
           "  handling is structure-dependent — these simple top-level\n"
           "  probes return IF_FUNCT_ERROR=5 (app scalar fallback), while\n"
           "  fp2's Eval4 implements the documented peel. On real DE\n"
           "  structure (Indra, mode I) legacy Eval4 succeeds and fp2's\n"
           "  peeled values are bit-identical to scalar. Eval2 matches\n"
           "  exactly everywhere (statuses included).\n");
}

// ---------------------------------------------------------------------------
// Indra stress test (mode "I"): the recursion-dominant Kleinian DE model
// through the exact app pipeline, on BOTH engines:
//   1) dense scalar grid (25^3 per component) — bit/ulp comparison + timing
//   2) batched Eval2 (ray-tracer style 64-point batches) — status protocol
//      and, on uniform batches, bit-identical values
//   3) Eval4 — legacy returns IF_FUNCT_ERROR (scalar fallback in the app);
//      fp2 peels vectorized. Equivalence checked: fp2 Eval4 values must
//      match the legacy SCALAR values bit-for-bit on the same points.
//      Includes a timing comparison of the two paths.
// ---------------------------------------------------------------------------

struct IndraStats
{
    long points = 0, same = 0, ulp = 0, reorder = 0, diff = 0, errMismatch = 0;
    int worstUlp = 0;
    double worstRel = 0;
};

// Part-B classification of one scalar comparison.
static void indraClassify(IndraStats& st, double vo, int eo, double vn, int en,
                          const char* tag, double px, double py, double pz)
{
    st.points++;
    if (eo != en) { st.errMismatch++;
        if (st.errMismatch <= 3)
            printf("  ERRDIFF %s pt(%g,%g,%g) old=%d(%g) new=%d(%g)\n",
                   tag, px, py, pz, eo, vo, en, vn);
        return; }
    if (eo != 0) { st.same++; return; }
    int u = ulpDist(vo, vn);
    if (u == 0) { st.same++; return; }
    if (u <= 8) { st.ulp++; if (u > st.worstUlp) st.worstUlp = u; return; }
    double absd = std::fabs(vo - vn);
    double denom = std::max(std::fabs(vo), std::fabs(vn));
    double rel = (denom > 0) ? absd / denom : 0;
    if (rel <= 1e-10 || absd <= 1e-12)
    { st.reorder++; double r2 = std::max(rel, absd);
      if (r2 > st.worstRel) st.worstRel = r2; }
    else { st.diff++;
        if (st.diff <= 3)
            printf("  DIFF %s pt(%.17g,%.17g,%.17g) old=%.17g new=%.17g (%d ulp, rel %.3g)\n",
                   tag, px, py, pz, vo, vn, u, rel); }
}

// ===========================================================================
// Part D: Eval4 peel semantics — continuation-after-recursion cases.
// Regression coverage for the state-fork peel (resume-at-else) and the
// frame-scoped peel bookkeeping: functions whose else branch continues AFTER
// the recursive eval() call (e.g. eval(...)+1) must produce the same values
// as scalar evaluation, including long pre-if() prefixes (stack rows live at
// peel time) and multi-level divergent cascades.
// ===========================================================================
static void runPeelD()
{
    printf("\n========== PART D: Eval4 peel continuation semantics ==========\n");
    struct DCase { const char* name; const char* fexpr; };
    const DCase cases[] = {
        { "no-plus",   "if(t>=6, x*y+z, eval(x*0.5,y*0.5,z*0.5,t+1))" },
        { "plus1",     "if(t>=6, x*y+z, eval(x*0.5,y*0.5,z*0.5,t+1)+1)" },
        { "mul2",      "if(t>=6, x*y+z, eval(x*0.5,y*0.5,z*0.5,t+1)*2)" },
        { "in-arg",    "if(t>=6, x*y+z, eval(x*0.5,y*0.5,z*0.5,t+1+0))" },
        { "two-level", "if(t>=2, 1, eval(x*0.5,y*0.5,z*0.5,t+1)+1)" },
        { "long-pfx",  "(x*y*0.111 + z*0.222 + sqrt(x*x+y*y+z*z+1)*1.618)"
                       " + if(t>=6 | (x*x+y*y > 2.5), x*y+z,"
                       "   eval(x*0.5,y*0.5,z*0.5,t+1) + psh(3,x)*get(3)"
                       "   + sin(x+y+z) + pow(abs(x)+0.3,2))" },
    };
    const unsigned NB = 64;
    int totalBad = 0;
    for (const DCase& c : cases)
    {
        fp2::Parser<double> f, m;
        if (f.Parse(c.fexpr, "x,y,z,t") >= 0)
        { printf("  %s: parse FAILED (%s)\n", c.name, f.ErrorMsg());
          totalBad++; continue; }
        m.AddFunction("F", f);
        m.Parse("F(x,y,z,t)*2+1", "x,y,z,t");
        f.AllocateStackMemory(NB, 4);
        m.AllocateStackMemory(NB, 4);
        double pts[NB*4], sv[4], res[NB];
        int mism = 0, n4 = 0;
        for (unsigned b = 0; b < 20; ++b)
        {
            for (unsigned e = 0; e < NB; ++e)
            {
                unsigned h = e + b*2654435761u;
                pts[e*4+0] = -2.0 + 4.0*((h>>0)&1023)/1023.0;
                pts[e*4+1] = -1.0 + 2.0*((h>>10)&1023)/1023.0;
                pts[e*4+2] = -0.5 + 1.0*((h>>20)&1023)/1023.0;
                pts[e*4+3] = (double)(e % 7);
            }
            double s4 = m.Eval4(pts, 4, res, NB);
            if (s4 != 6) { mism++; continue; }
            ++n4;
            for (unsigned e = 0; e < NB; ++e)
            {
                sv[0]=pts[e*4]; sv[1]=pts[e*4+1]; sv[2]=pts[e*4+2]; sv[3]=pts[e*4+3];
                double sc = m.Eval(sv);
                if (sc != res[e] &&
                    std::fabs(sc-res[e]) > 1e-12*(std::fabs(sc)+1))
                { if (mism < 3)
                      printf("  %s batch%u pt%u: scalar=%.17g eval4=%.17g\n",
                             c.name, b, e, sc, res[e]);
                  mism++; }
            }
        }
        printf("  %-10s Eval4-vs-scalar over %d batches: mism=%d -> %s\n",
               c.name, n4, mism, mism == 0 ? "PASS" : "FAIL");
        totalBad += mism;
    }
    printf("PART D verdict: %s\n", totalBad == 0 ? "ALL PASS" : "FAILURES");
}

static void runIndra(const string& path)
{
    printf("\n========== INDRA: dual-engine stress test ==========\n");
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root; size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR) { printf("no MathModels\n"); return; }

    const JV* iso = nullptr;
    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV* cand = models->arr[mi].find("Iso3D");
        if (!cand) continue;
        const JV* nm = cand->find("Name");
        if (nm && jstr(jarrItem(nm, 0)) == "Indra") { iso = cand; break; }
    }
    if (!iso) { printf("Indra not found in collection\n"); return; }

    const char* kMainVars = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
    const char* kFctVars  = "x,y,z,t";
    const double kAppPi = 314159265.0 / 100000000.0;
    const unsigned kStackFactor = 64;

    // --- constants + sliders (exact Part B replica) ---
    vector<pair<string,double>> consts, sliders;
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
        FunctionParser cparser;
        cparser.AddConstant("pi", kAppPi);
        bool ok = true;
        for (size_t k = 0; k < mcn.size() && ok; ++k)
        {
            if (cparser.Parse(mce[k], "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back({mcn[k], val});
            cparser.AddConstant(mcn[k], val);
        }
        for (size_t k = 0; ok && k < acn.size(); ++k)
        {
            if (cparser.Parse(ace[k], "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back({acn[k], val});
            cparser.AddConstant(acn[k], val);
        }
        if (!ok) { printf("const pipeline failed\n"); return; }
        const JV* sl = nullptr;
        // Sliders live on the model object, not the Iso3D object.
        for (size_t mi = 0; mi < models->arr.size(); ++mi)
            if (models->arr[mi].find("Iso3D") == iso) { sl = &models->arr[mi]; break; }
        const JV* sn = sl ? sl->find("Sliders.Name") : nullptr;
        (void)sn;
        if (sl)
        {
            const JV* slObj = sl->find("Sliders");
            const JV* snA = slObj ? slObj->find("Name") : nullptr;
            const JV* spA = slObj ? slObj->find("Position") : nullptr;
            if (snA && spA && snA->type == JV::ARR && spA->type == JV::ARR)
                for (size_t k = 0; k < snA->arr.size() && k < spA->arr.size(); ++k)
                {
                    double pos = spA->arr[k].num;
                    if (spA->arr[k].type == JV::STR)
                        pos = strtod(jstr(&spA->arr[k]).c_str(), nullptr);
                    sliders.push_back({jstr(&snA->arr[k]), pos});
                }
        }
        sliders.push_back({"CutWidth" + std::to_string(opIdx), 60.0});
    }

    // --- Funct sub-parsers + per-component Fxyz ---
    vector<string> fnames, fexprs;
    splitFunct(stripSpace(joinSemi(iso->find("Funct"))), fnames, fexprs);
    const unsigned nf = (unsigned)fnames.size();
    const JV* fxyzArr = iso->find("Fxyz");
    if (!fxyzArr) { printf("no Fxyz\n"); return; }
    const unsigned ncomp = (unsigned)fxyzArr->arr.size();
    vector<string> fxyzs(ncomp);
    for (unsigned c = 0; c < ncomp; ++c)
        fxyzs[c] = stripSpace(jstr(jarrItem(fxyzArr, c)));
    unsigned nbvar = 0;
    {
        const JV* v0 = jarrItem(iso->find("Vect"), 0);
        if (v0) nbvar = v0->type == JV::STR
            ? (unsigned)strtod(jstr(v0).c_str(), nullptr)
            : (unsigned)v0->num;
    }

    vector<FunctionParser> oldFct(nf), oldMain(ncomp);
    vector<fp2::Parser<double> > newFct(nf), newMain(ncomp);
    for (unsigned k = 0; k < nf; ++k)
    {
        oldFct[k].AddConstant("pi", kAppPi);
        newFct[k].AddConstant("pi", kAppPi);
        for (auto& kv : consts) { oldFct[k].AddConstant(kv.first, kv.second);
                                  newFct[k].AddConstant(kv.first, kv.second); }
        for (auto& kv : sliders) { oldFct[k].AddConstant(kv.first, kv.second);
                                   newFct[k].AddConstant(kv.first, kv.second); }
        for (unsigned j = 0; j < k; ++j)
            if (fexprs[k].find(fnames[j]) != string::npos)
            { oldFct[k].AddFunction(fnames[j], oldFct[j]);
              newFct[k].AddFunction(fnames[j], newFct[j]); }
        oldFct[k].Parse(fexprs[k], kFctVars);
        newFct[k].Parse(fexprs[k], kFctVars);
        oldFct[k].AllocateStackMemory(kStackFactor, (int)nbvar);
        newFct[k].AllocateStackMemory(kStackFactor, (int)nbvar);
    }
    for (unsigned c = 0; c < ncomp; ++c)
    {
        oldMain[c].AddConstant("pi", kAppPi);
        newMain[c].AddConstant("pi", kAppPi);
        oldMain[c].AddConstant("ThreadId", 0.0);
        newMain[c].AddConstant("ThreadId", 0.0);
        for (auto& kv : consts) { oldMain[c].AddConstant(kv.first, kv.second);
                                  newMain[c].AddConstant(kv.first, kv.second); }
        for (auto& kv : sliders) { oldMain[c].AddConstant(kv.first, kv.second);
                                   newMain[c].AddConstant(kv.first, kv.second); }
        for (unsigned j = 0; j < nf; ++j)
            if (fxyzs[c].find(fnames[j]) != string::npos)
            { oldMain[c].AddFunction(fnames[j], oldFct[j]);
              newMain[c].AddFunction(fnames[j], newFct[j]); }
        oldMain[c].Parse(fxyzs[c].c_str(), kMainVars);
        newMain[c].Parse(fxyzs[c].c_str(), kMainVars);
        oldMain[c].AllocateStackMemory(kStackFactor, (int)nbvar);
        newMain[c].AllocateStackMemory(kStackFactor, (int)nbvar);
    }
    printf("built: nbvar=%u ncomp=%u nf=%u (%s / %s)\n",
           nbvar, ncomp, nf, oldMain[0].ErrorMsg(), newMain[0].ErrorMsg());

    // shared slots, app-style (one vector per pipeline)
    vector<double> slotsO((size_t)nbvar * kStackFactor, 0.0);
    vector<double> slotsN((size_t)nbvar * kStackFactor, 0.0);
    for (unsigned k = 0; k < nf; ++k)
    { oldFct[k].SetSharedStackSave(&slotsO); newFct[k].SetSharedStackSave(&slotsN); }
    for (unsigned c = 0; c < ncomp; ++c)
    { oldMain[c].SetSharedStackSave(&slotsO); newMain[c].SetSharedStackSave(&slotsN); }

    // box (legacy temp parser at origin)
    double bx[6];
    {
        const char* keys[6] = { "Xmin","Xmax","Ymin","Ymax","Zmin","Zmax" };
        for (int b = 0; b < 6; ++b)
        {
            string ex = stripSpace(jstr(jarrItem(iso->find(keys[b]), 0)));
            FunctionParser bp;
            bp.AddConstant("pi", kAppPi);
            bp.Parse(ex.c_str(), "x,y,z,t");
            double v[4] = {0,0,0,0};
            bx[b] = bp.Eval(v);
        }
    }
    printf("box: X[%.3g,%.3g] Y[%.3g,%.3g] Z[%.3g,%.3g]\n",
           bx[0], bx[1], bx[2], bx[3], bx[4], bx[5]);

    const bool benchOnly = getenv("FP2_BENCH_ONLY") != nullptr;
    // --- 1) dense scalar grid -------------------------------------------
    const int NS = 25;
    IndraStats sO, sN;
    auto t0 = std::chrono::steady_clock::now();
    for (unsigned c = 0; c < ncomp && !benchOnly; ++c)
    {
        double dx = (bx[1]-bx[0])/(NS-1), dy = (bx[3]-bx[2])/(NS-1),
               dz = (bx[5]-bx[4])/(NS-1);
        for (int ix = 0; ix < NS; ++ix)
        for (int iy = 0; iy < NS; ++iy)
        for (int iz = 0; iz < NS; ++iz)
        {
            double pt[8] = { bx[0]+ix*dx, bx[2]+iy*dy, bx[4]+iz*dz,
                             0,0,0,0,0 };
            std::fill(slotsO.begin(), slotsO.end(), 0.0);
            double vo = oldMain[c].Eval(pt);
            int eo = oldMain[c].EvalError();
            std::fill(slotsN.begin(), slotsN.end(), 0.0);
            double vn = newMain[c].Eval(pt);
            int en = newMain[c].EvalError();
            indraClassify(sN, vo, eo, vn, en, "scalar", pt[0], pt[1], pt[2]);
            (void)sO; (void)vo; (void)eo;
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    double scalarMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    printf("scalar  (%ld pts, both engines): same=%ld ulp=%ld reorder=%ld "
           "diff=%ld errMismatch=%ld worstUlp=%d worstRel=%.3g  [%.0f ms both]",
           sN.points, sN.same, sN.ulp, sN.reorder, sN.diff, sN.errMismatch,
           sN.worstUlp, sN.worstRel, scalarMs);
    printf("  -> %s\n",
           (sN.diff == 0 && sN.errMismatch == 0) ? "MATCH" : "MISMATCH!");

    // --- 2) batched Eval2 (ray-tracer style) ------------------------------
    const unsigned NB = 64, NBATCH = 128;
    long e2same = 0, e2div5 = 0, e2other = 0, e2statusDiff = 0, e2valDiff = 0;
    double msLegacyE2 = 0, msFp2E2 = 0;
    {
        vector<double> vars((size_t)NB * 8);
        vector<double> ro(NB), rn(NB);
        for (unsigned b = 0; b < NBATCH; ++b)
        for (unsigned c = 0; c < ncomp; ++c)
        {
            // varied points inside the box, t=0 (as the ray tracer feeds)
            for (unsigned e = 0; e < NB; ++e)
            {
                unsigned h = e + b * 2654435761u;
                vars[e*8+0] = bx[0] + (bx[1]-bx[0]) * double((h >> 0) & 1023) / 1023.0;
                vars[e*8+1] = bx[2] + (bx[3]-bx[2]) * double((h >> 10) & 1023) / 1023.0;
                vars[e*8+2] = bx[4] + (bx[5]-bx[4]) * double((h >> 20) & 1023) / 1023.0;
                vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
                vars[e*8+6] = 0; vars[e*8+7] = 0;
            }
            std::fill(slotsO.begin(), slotsO.end(), 0.0);
            auto a0 = std::chrono::steady_clock::now();
            double so = oldMain[c].Eval2(vars.data(), 8, ro.data(), NB);
            auto a1 = std::chrono::steady_clock::now();
            std::fill(slotsN.begin(), slotsN.end(), 0.0);
            auto b0 = std::chrono::steady_clock::now();
            double sn = newMain[c].Eval2(vars.data(), 8, rn.data(), NB);
            auto b1 = std::chrono::steady_clock::now();
            msLegacyE2 += std::chrono::duration<double, std::milli>(a1 - a0).count();
            msFp2E2   += std::chrono::duration<double, std::milli>(b1 - b0).count();
            if (so != sn) { e2statusDiff++;
                if (e2statusDiff <= 3)
                    printf("  EVAL2-STATUS comp%u batch%u old=%g new=%g\n",
                           c, b, so, sn); continue; }
            if (so == 5) { e2div5++; continue; }   // divergence: both engines
            if (so != 6) { e2other++; continue; }
            bool okv = true;
            for (unsigned e = 0; e < NB; ++e)
                if (ulpDist(ro[e], rn[e]) > 4) { okv = false; break; }
            if (okv) e2same++;
            else { e2valDiff++;
                if (e2valDiff <= 3)
                    printf("  EVAL2-VAL comp%u batch%u\n", c, b); }
        }
    }
    printf("Eval2   (%ld batches x %u pts): uniform-same=%ld div5=%ld "
           "otherStatus=%ld statusDiff=%ld valDiff=%ld  -> %s\n",
           (long)NBATCH * (long)ncomp, NB, e2same, e2div5, e2other,
           e2statusDiff, e2valDiff,
           (e2statusDiff == 0 && e2valDiff == 0) ? "MATCH" : "MISMATCH!");
    printf("        timing: legacyEval2=%.0f ms  fp2Eval2=%.0f ms\n",
           msLegacyE2, msFp2E2);

    // --- 2b) sustained Eval2 timing loop (profiling; FP2_E2_REPS=N) --------
    if (const char* repsEnv = getenv("FP2_E2_REPS"))
    {
        const int reps = atoi(repsEnv);
        vector<double> vars((size_t)NB * 8);
        vector<double> ro(NB), rn(NB);
        for (unsigned e = 0; e < NB; ++e)
        {
            unsigned h = e * 2654435761u + 12345u;
            vars[e*8+0] = bx[0] + (bx[1]-bx[0]) * double((h >> 0) & 1023) / 1023.0;
            vars[e*8+1] = bx[2] + (bx[3]-bx[2]) * double((h >> 10) & 1023) / 1023.0;
            vars[e*8+2] = bx[4] + (bx[5]-bx[4]) * double((h >> 20) & 1023) / 1023.0;
            vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
            vars[e*8+6] = 0; vars[e*8+7] = 0;
        }
        double tO = 0, tN = 0;
        for (int r = 0; r < reps; ++r)
        for (unsigned b = 0; b < NBATCH; ++b)
        for (unsigned c = 0; c < ncomp; ++c)
        {
            {
                auto a0 = std::chrono::steady_clock::now();
                std::fill(slotsO.begin(), slotsO.end(), 0.0);
                oldMain[c].Eval2(vars.data(), 8, ro.data(), NB);
                auto a1 = std::chrono::steady_clock::now();
                tO += std::chrono::duration<double, std::milli>(a1 - a0).count();
            }
            {
                auto a0 = std::chrono::steady_clock::now();
                std::fill(slotsN.begin(), slotsN.end(), 0.0);
                newMain[c].Eval2(vars.data(), 8, rn.data(), NB);
                auto a1 = std::chrono::steady_clock::now();
                tN += std::chrono::duration<double, std::milli>(a1 - a0).count();
            }
        }
        printf("E2bench reps=%d (%d batches): legacy=%.0f ms  fp2=%.0f ms\n",
               reps, reps * (int)NBATCH * (int)ncomp, tO, tN);
    }

    // --- 3) Eval4: legacy vs scalar vs fp2 peel + per-path timing ----------
    long e4legacy5 = 0, e4legacy6 = 0, e4legacyOther = 0;
    IndraStats s4, s4legacy;
    double msLegacyE4 = 0, msLegacyScalar = 0, msFp2E4 = 0;
    {
        vector<double> vars((size_t)NB * 8);
        vector<double> le4(NB), res(NB);
        for (unsigned b = 0; b < NBATCH && !benchOnly; ++b)
        for (unsigned c = 0; c < ncomp; ++c)
        {
            for (unsigned e = 0; e < NB; ++e)
            {
                unsigned h = e + b * 2654435761u;
                vars[e*8+0] = bx[0] + (bx[1]-bx[0]) * double((h >> 0) & 1023) / 1023.0;
                vars[e*8+1] = bx[2] + (bx[3]-bx[2]) * double((h >> 10) & 1023) / 1023.0;
                vars[e*8+2] = bx[4] + (bx[5]-bx[4]) * double((h >> 20) & 1023) / 1023.0;
                vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
                vars[e*8+6] = 0; vars[e*8+7] = 0;
            }
            // (a) legacy Eval4
            auto a0 = std::chrono::steady_clock::now();
            std::fill(slotsO.begin(), slotsO.end(), 0.0);
            double so = oldMain[c].Eval4(vars.data(), 8, le4.data(), NB);
            auto a1 = std::chrono::steady_clock::now();
            msLegacyE4 += std::chrono::duration<double, std::milli>(a1 - a0).count();
            if (so == 5) e4legacy5++;
            else if (so == 6) e4legacy6++;
            else { e4legacyOther++;
                   if (e4legacyOther <= 3)
                       printf("  EVAL4-legacy-status comp%u batch%u: %g\n", c, b, so); }
            // (b) legacy scalar (the app's fallback; ground truth)
            auto b0 = std::chrono::steady_clock::now();
            vector<double> scalarRes(NB);
            for (unsigned e = 0; e < NB; ++e)
            {
                std::fill(slotsO.begin(), slotsO.end(), 0.0);
                scalarRes[e] = oldMain[c].Eval(vars.data() + (size_t)e * 8);
            }
            auto b1 = std::chrono::steady_clock::now();
            msLegacyScalar += std::chrono::duration<double, std::milli>(b1 - b0).count();
            // legacy Eval4 values vs scalar (when it succeeded)
            if (so == 6)
                for (unsigned e = 0; e < NB; ++e)
                    indraClassify(s4legacy, scalarRes[e], 0, le4[e], 0,
                                  "e4legacy", vars[e*8], vars[e*8+1], vars[e*8+2]);
            // (c) fp2 Eval4 (peel path)
            auto c0 = std::chrono::steady_clock::now();
            std::fill(slotsN.begin(), slotsN.end(), 0.0);
            double sn = newMain[c].Eval4(vars.data(), 8, res.data(), NB);
            auto c1 = std::chrono::steady_clock::now();
            msFp2E4 += std::chrono::duration<double, std::milli>(c1 - c0).count();
            if (sn != 6)
            {
                printf("  EVAL4-fp2-status comp%u batch%u: %g\n", c, b, sn);
                s4.errMismatch += NB; s4.points += NB;
                continue;
            }
            for (unsigned e = 0; e < NB; ++e)
                indraClassify(s4, scalarRes[e], 0, res[e], 0,
                              "e4fp2", vars[e*8], vars[e*8+1], vars[e*8+2]);
        }
    }
    printf("Eval4   statuses: legacy 5=%ld 6=%ld other=%ld | fp2 peel\n",
           e4legacy5, e4legacy6, e4legacyOther);
    printf("        legacy Eval4 vs scalar: %ld pts same=%ld ulp=%ld reorder=%ld "
           "diff=%ld errMismatch=%ld  -> %s\n",
           s4legacy.points, s4legacy.same, s4legacy.ulp, s4legacy.reorder,
           s4legacy.diff, s4legacy.errMismatch,
           (s4legacy.diff == 0 && s4legacy.errMismatch == 0) ? "MATCH" : "MISMATCH!");
    printf("        fp2 Eval4 vs scalar:    %ld pts same=%ld ulp=%ld reorder=%ld "
           "diff=%ld errMismatch=%ld worstUlp=%d  -> %s\n",
           s4.points, s4.same, s4.ulp, s4.reorder, s4.diff, s4.errMismatch,
           s4.worstUlp,
           (s4.diff == 0 && s4.errMismatch == 0) ? "MATCH" : "MISMATCH!");
    printf("        timing (%ld batches x %u pts x %u comp): legacyEval4=%.0f ms  "
           "legacyScalar=%.0f ms  fp2Eval4=%.0f ms\n",
           (long)NBATCH, NB, ncomp, msLegacyE4, msLegacyScalar, msFp2E4);

    bool allOK = sN.diff == 0 && sN.errMismatch == 0
              && e2statusDiff == 0 && e2valDiff == 0
              && s4.diff == 0 && s4.errMismatch == 0
              && s4legacy.diff == 0 && s4legacy.errMismatch == 0;
    printf("INDRA verdict: %s\n", allOK ? "ALL MATCH" : "DIFFERENCES FOUND");
}

// ===========================================================================
// Mode "P": fp2 scalar Eval() vs batched Eval2() performance comparison on
// collection Iso3D scripts (fp2 engines only; the legacy parser is not used).
//
// Grid: the script's own per-component "Grid" values (GridVal steps per
// axis -> GridVal^3 points per component, the app's Iso3D evaluation model).
// "BrokenJar" keeps its script-defined grid (450/360/450/360) by explicit
// request. Indra's collection grid (840/680 -> ~907M points) is not
// feasible single-threaded, so it defaults to a 180-per-axis cap. Options:
//   FP2_PERF_SCALE=N     reduce each axis to max(2, GridVal/N) steps
//   FP2_PERF_MAXGRID=N   cap every axis at N (applies to all models)
//   FP2_PERF_MODEL=X     run only the model named X (default: all requested)
// ===========================================================================

struct PerfPipeline
{
    vector<fp2::Parser<double> > fct, mainP;
    vector<double> slots;
    vector<double> bx;        // per-component box: bx[c*6 + {Xmin,Xmax,Ymin,Ymax,Zmin,Zmax}]
    unsigned nbvar = 0, ncomp = 0, nf = 0;
    vector<unsigned> grid;    // per-component GridVal
    vector<std::pair<std::string,double> > consts;   // resolved consts+sliders
    vector<std::string> fnames;                      // Funct names (parse order)
};

// Build the fp2 pipeline exactly like the app (consts + sliders + Funct
// sub-parsers + per-component Fxyz). Returns false on failure.
static bool buildIsoFp2(const JV* iso, const JV* models, PerfPipeline& P)
{
    const char* kMainVars = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
    const char* kFctVars  = "x,y,z,t";
    const double kAppPi = 314159265.0 / 100000000.0;
    const unsigned kStackFactor = 64;

    // --- constants + sliders (same pipeline as runIndra) ---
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
        FunctionParser cparser;
        cparser.AddConstant("pi", kAppPi);
        bool ok = true;
        for (size_t k = 0; k < mcn.size() && ok; ++k)
        {
            if (cparser.Parse(mce[k].c_str(), "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back({mcn[k], val});
            cparser.AddConstant(mcn[k], val);
        }
        for (size_t k = 0; ok && k < acn.size(); ++k)
        {
            if (cparser.Parse(ace[k].c_str(), "u") >= 0) { ok = false; break; }
            double v[1] = {0.0};
            double val = cparser.Eval(v);
            consts.push_back({acn[k], val});
            cparser.AddConstant(acn[k], val);
        }
        if (!ok) { printf("const pipeline failed\n"); return false; }
        const JV* sl = nullptr;
        for (size_t mi = 0; mi < models->arr.size(); ++mi)
            if (models->arr[mi].find("Iso3D") == iso) { sl = &models->arr[mi]; break; }
        if (sl)
        {
            const JV* slObj = sl->find("Sliders");
            const JV* snA = slObj ? slObj->find("Name") : nullptr;
            const JV* spA = slObj ? slObj->find("Position") : nullptr;
            if (snA && spA && snA->type == JV::ARR && spA->type == JV::ARR)
                for (size_t k = 0; k < snA->arr.size() && k < spA->arr.size(); ++k)
                {
                    double pos = spA->arr[k].num;
                    if (spA->arr[k].type == JV::STR)
                        pos = strtod(jstr(&spA->arr[k]).c_str(), nullptr);
                    sliders.push_back({jstr(&snA->arr[k]), pos});
                }
        }
        sliders.push_back({"CutWidth" + std::to_string(opIdx), 60.0});
        for (auto& kv : consts) P.consts.push_back(kv);
        for (auto& kv : sliders) P.consts.push_back(kv);
    }

    // --- Funct sub-parsers + per-component Fxyz ---
    vector<string> fnames, fexprs;
    splitFunct(stripSpace(joinSemi(iso->find("Funct"))), fnames, fexprs);
    P.nf = (unsigned)fnames.size();
    P.fnames = fnames;
    const JV* fxyzArr = iso->find("Fxyz");
    if (!fxyzArr) { printf("no Fxyz\n"); return false; }
    P.ncomp = (unsigned)fxyzArr->arr.size();
    vector<string> fxyzs(P.ncomp);
    for (unsigned c = 0; c < P.ncomp; ++c)
        fxyzs[c] = stripSpace(jstr(jarrItem(fxyzArr, c)));
    {
        const JV* v0 = jarrItem(iso->find("Vect"), 0);
        if (v0) P.nbvar = v0->type == JV::STR
            ? (unsigned)strtod(jstr(v0).c_str(), nullptr)
            : (unsigned)v0->num;
    }
    // per-component grid (script-defined)
    P.grid.assign(P.ncomp, 32);
    const JV* gA = iso->find("Grid");
    if (gA)
        for (unsigned c = 0; c < P.ncomp; ++c)
        {
            const JV* g = jarrItem(gA, c);
            if (g) P.grid[c] = (unsigned)(g->type == JV::STR
                ? strtod(jstr(g).c_str(), nullptr) : g->num);
        }

    P.fct.resize(P.nf);
    P.mainP.resize(P.ncomp);
    for (unsigned k = 0; k < P.nf; ++k)
    {
        P.fct[k].AddConstant("pi", kAppPi);
        for (auto& kv : consts) P.fct[k].AddConstant(kv.first, kv.second);
        for (auto& kv : sliders) P.fct[k].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < k; ++j)
            if (fexprs[k].find(fnames[j]) != string::npos)
                P.fct[k].AddFunction(fnames[j], P.fct[j]);
        P.fct[k].Parse(fexprs[k].c_str(), kFctVars);
        P.fct[k].AllocateStackMemory(kStackFactor, (int)P.nbvar);
    }
    for (unsigned c = 0; c < P.ncomp; ++c)
    {
        P.mainP[c].AddConstant("pi", kAppPi);
        P.mainP[c].AddConstant("ThreadId", 0.0);
        for (auto& kv : consts) P.mainP[c].AddConstant(kv.first, kv.second);
        for (auto& kv : sliders) P.mainP[c].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < P.nf; ++j)
            if (fxyzs[c].find(fnames[j]) != string::npos)
                P.mainP[c].AddFunction(fnames[j], P.fct[j]);
        P.mainP[c].Parse(fxyzs[c].c_str(), kMainVars);
        P.mainP[c].AllocateStackMemory(kStackFactor, (int)P.nbvar);
    }

    // app-style shared slots
    P.slots.assign((size_t)P.nbvar * kStackFactor, 0.0);
    for (unsigned k = 0; k < P.nf; ++k)
        P.fct[k].SetSharedStackSave(&P.slots);
    for (unsigned c = 0; c < P.ncomp; ++c)
        P.mainP[c].SetSharedStackSave(&P.slots);

    // per-component box (temp parser at origin; ranges are per-component
    // arrays in the script)
    {
        P.bx.assign((size_t)P.ncomp * 6, 0.0);
        const char* keys[6] = { "Xmin","Xmax","Ymin","Ymax","Zmin","Zmax" };
        for (unsigned c = 0; c < P.ncomp; ++c)
            for (int b = 0; b < 6; ++b)
            {
                string ex = stripSpace(jstr(jarrItem(iso->find(keys[b]), c)));
                FunctionParser bp;
                bp.AddConstant("pi", kAppPi);
                bp.Parse(ex.c_str(), "x,y,z,t");
                double v[4] = {0,0,0,0};
                P.bx[(size_t)c*6 + b] = bp.Eval(v);
            }
    }
    return true;
}

static void perfModel(const JV* iso, const JV* models, const char* name)
{
    PerfPipeline P;
    printf("\n----- %s -----\n", name);
    if (!buildIsoFp2(iso, models, P)) return;
    printf("built: nbvar=%u ncomp=%u nf=%u err='%s'\n",
           P.nbvar, P.ncomp, P.nf, P.mainP[0].ErrorMsg());

    unsigned scale = 1;
    if (const char* s = getenv("FP2_PERF_SCALE")) scale = (unsigned)atoi(s);
    if (scale < 1) scale = 1;
    unsigned cap = 0;
    if (const char* mg = getenv("FP2_PERF_MAXGRID")) cap = (unsigned)atoi(mg);
    // Default cap: Indra's script grid (840/680) is infeasible as a test;
    // BrokenJar keeps its script-defined grid by request.
    if (cap == 0 && string(name) != "BrokenJar") cap = 180;

    const unsigned NB = 64;
    vector<double> vars((size_t)NB * 8);
    vector<double> res(NB);
    double totalPts = 0, totalScalar = 0, totalBatch = 0, totalBatch4 = 0;
    double chkS = 0, chkB = 0;
    long nOK2 = 0, nDiv2 = 0, nOK4 = 0, nDiv4 = 0;

    for (unsigned c = 0; c < P.ncomp; ++c)
    {
        const double* B = &P.bx[(size_t)c * 6];
        unsigned N = P.grid[c] / scale;
        if (cap && N > cap) N = cap;
        if (N < 2) N = 2;
        const double pts64 = pow((double)N, 3);
        const long total = (long)pts64;
        const double dx = (B[1]-B[0]) / (double)(N-1);
        const double dy = (B[3]-B[2]) / (double)(N-1);
        const double dz = (B[5]-B[4]) / (double)(N-1);
        printf("  comp %u: grid %u^3 = %ld pts (script grid %u%s)  "
               "X[%.3g,%.3g] Y[%.3g,%.3g] Z[%.3g,%.3g]\n",
               c, N, total, P.grid[c], cap && P.grid[c] > cap ? " capped" : "",
               B[0], B[1], B[2], B[3], B[4], B[5]);
        fflush(stdout);

        // --- fp2 scalar Eval() ---
        auto s0 = std::chrono::steady_clock::now();
        double chk = 0;
        {
            double v[8] = {0,0,0,0,0,0,0,0};
            for (long k = 0; k < total; ++k)
            {
                long ij = k % (long)N, jk = (k / (long)N) % (long)N;
                long ik = k / ((long)N * (long)N);
                v[0] = B[0] + dx * (double)ij;
                v[1] = B[2] + dy * (double)jk;
                v[2] = B[4] + dz * (double)ik;
                chk += P.mainP[c].Eval(v);
            }
        }
        auto s1 = std::chrono::steady_clock::now();
        double msS = std::chrono::duration<double, std::milli>(s1 - s0).count();
        chkS += chk;

        // --- fp2 batched Eval2() (64-point batches, app-style) ---
        auto b0 = std::chrono::steady_clock::now();
        double chkb = 0;
        long nOK = 0, nDiv = 0, nOther = 0;   // status histogram
        for (long base = 0; base < total; base += NB)
        {
            unsigned nb = (unsigned)((total - base < (long)NB) ? total - base : (long)NB);
            for (unsigned e = 0; e < nb; ++e)
            {
                long k = base + e;
                long ij = k % (long)N, jk = (k / (long)N) % (long)N;
                long ik = k / ((long)N * (long)N);
                vars[e*8+0] = B[0] + dx * (double)ij;
                vars[e*8+1] = B[2] + dy * (double)jk;
                vars[e*8+2] = B[4] + dz * (double)ik;
                vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
                vars[e*8+6] = 0; vars[e*8+7] = 0;
            }
            std::fill(P.slots.begin(), P.slots.end(), 0.0);
            double st = P.mainP[c].Eval2(vars.data(), 8, res.data(), nb);
            if (st == 6) ++nOK;
            else if (st == 5) ++nDiv;        // if()-divergence: app falls back
            else { ++nOther; if (nOther <= 3)
                   printf("    [Eval2 status %g at batch %ld]\n", st, base); }
            for (unsigned e = 0; e < nb; ++e) chkb += res[e];
        }
        auto b1 = std::chrono::steady_clock::now();
        double msB = std::chrono::duration<double, std::milli>(b1 - b0).count();
        chkB += chkb;
        printf("    Eval2 batches: ok=%ld div5=%ld other=%ld\n", nOK, nDiv, nOther);

        // --- fp2 batched Eval4() (divergence-tolerant peel) ---
        auto f0 = std::chrono::steady_clock::now();
        double chkb4 = 0;
        long fOK = 0, fDiv = 0, fOther = 0;
        for (long base = 0; base < total; base += NB)
        {
            unsigned nb = (unsigned)((total - base < (long)NB) ? total - base : (long)NB);
            for (unsigned e = 0; e < nb; ++e)
            {
                long k = base + e;
                long ij = k % (long)N, jk = (k / (long)N) % (long)N;
                long ik = k / ((long)N * (long)N);
                vars[e*8+0] = B[0] + dx * (double)ij;
                vars[e*8+1] = B[2] + dy * (double)jk;
                vars[e*8+2] = B[4] + dz * (double)ik;
                vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
                vars[e*8+6] = 0; vars[e*8+7] = 0;
            }
            std::fill(P.slots.begin(), P.slots.end(), 0.0);
            double st = P.mainP[c].Eval4(vars.data(), 8, res.data(), nb);
            if (st == 6) ++fOK;
            else if (st == 5) ++fDiv;
            else { ++fOther; if (fOther <= 3)
                   printf("    [Eval4 status %g at batch %ld]\n", st, base); }
            for (unsigned e = 0; e < nb; ++e) chkb4 += res[e];
        }
        auto f1 = std::chrono::steady_clock::now();
        double msF = std::chrono::duration<double, std::milli>(f1 - f0).count();
        printf("    Eval4 batches: ok=%ld div5=%ld other=%ld\n", fOK, fDiv, fOther);
        double delta = chkb4 - chk;
        double rel = (chk != 0) ? delta / (chk < 0 ? -chk : chk) * 100.0 : 0;
        printf("    Eval4 checksum vs scalar: delta=%.6g (%.4g%% of scalar)\n",
               delta, rel);

        printf("    Eval()  %8.1f ms  (%8.1f ns/pt)\n", msS, msS * 1e6 / (double)total);
        printf("    Eval2() %8.1f ms  (%8.1f ns/pt)   speedup x%.2f\n",
               msB, msB * 1e6 / (double)total, msS / (msB > 0 ? msB : 1e-9));
        printf("    Eval4() %8.1f ms  (%8.1f ns/pt)   vs Eval x%.2f  vs Eval2 x%.2f\n",
               msF, msF * 1e6 / (double)total,
               msS / (msF > 0 ? msF : 1e-9), msB / (msF > 0 ? msF : 1e-9));
        fflush(stdout);
        totalPts += (double)total;
        totalScalar += msS;
        totalBatch += msB;
        totalBatch4 += msF;
        nDiv2 += nDiv; nOK2 += nOK;
        nDiv4 += fDiv; nOK4 += fOK;
    }

    printf("  TOTAL %s: %.2fM pts  Eval=%.1f ms (%.1f ns/pt)  Eval2=%.1f ms "
           "(%.1f ns/pt) x%.2f  Eval4=%.1f ms (%.1f ns/pt) x%.2f (vs Eval2 "
           "x%.2f)\n",
           name, totalPts / 1e6, totalScalar, totalScalar * 1e6 / totalPts,
           totalBatch, totalBatch * 1e6 / totalPts,
           totalScalar / (totalBatch > 0 ? totalBatch : 1e-9),
           totalBatch4, totalBatch4 * 1e6 / totalPts,
           totalScalar / (totalBatch4 > 0 ? totalBatch4 : 1e-9),
           totalBatch / (totalBatch4 > 0 ? totalBatch4 : 1e-9));
    printf("  batch stats: Eval2 ok=%ld div5=%ld (%.1f%% aborted) | Eval4 "
           "ok=%ld div5=%ld (%.1f%% aborted)\n",
           nOK2, nDiv2, 100.0 * (double)nDiv2 / (double)(nOK2 + nDiv2 + 1),
           nOK4, nDiv4, 100.0 * (double)nDiv4 / (double)(nOK4 + nDiv4 + 1));
    printf("  checksums (informational; diverged batches carry stale "
           "values): scalar=%.6g batch=%.6g\n", chkS, chkB);
}

// ===========================================================================
// Mode "M": per-model batched-vs-scalar check (FP2_DEBUG_MODEL=Name).
// Builds the app pipeline (buildIsoFp2), samples a coarse grid per component
// and compares fp2 scalar Eval() against Eval2/Eval4 at several batch sizes
// (64 = ray-tracer style, larger = multi-tile Iso3D worker style). This is
// the regression probe for batched-engine changes on real scripts.
// ===========================================================================
static void runModelCheck(const string& path, const string& name)
{
    printf("\n========== MODEL CHECK: %s ==========\n", name.c_str());
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();
    JV root; size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ) { printf("parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR) { printf("no MathModels\n"); return; }
    const JV* iso = nullptr;
    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV* cand = models->arr[mi].find("Iso3D");
        if (!cand) continue;
        const JV* nm = cand->find("Name");
        if (nm && jstr(jarrItem(nm, 0)) == name) { iso = cand; break; }
    }
    if (!iso) { printf("%s not found\n", name.c_str()); return; }

    PerfPipeline P;
    if (!buildIsoFp2(iso, models, P)) return;
    printf("built: nbvar=%u ncomp=%u nf=%u err='%s'\n",
           P.nbvar, P.ncomp, P.nf, P.mainP[0].ErrorMsg());

    const unsigned NS = 24;                 // samples per axis (coarse)
    const unsigned batchSizes[] = { 64, 512, 4096 };
    for (unsigned c = 0; c < P.ncomp; ++c)
    {
        const double* B = &P.bx[(size_t)c * 6];
        vector<double> truth((size_t)NS*NS*NS);
        {
            double v[8] = {0,0,0,0,0,0,0,0};
            size_t k = 0;
            for (unsigned ik = 0; ik < NS; ++ik)
            for (unsigned jk = 0; jk < NS; ++jk)
            for (unsigned ij = 0; ij < NS; ++ij, ++k)
            {
                v[0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                v[1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                v[2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                truth[k] = P.mainP[c].Eval(v);
            }
        }
        printf("comp %u: %u pts\n", c, (unsigned)truth.size());

        // --- MODE-N PROBE: tree-walk vs VM(nb=1) bisection over MAXD ---
        {
            const char* kMV = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
            for (unsigned maxd = 1; maxd <= 7; ++maxd)
            {
                fp2::Parser<double> v;
                for (auto& kv : P.consts)
                    if (kv.first != "MAXD") v.AddConstant(kv.first, kv.second);
                v.AddConstant("MAXD", (double)maxd);
                for (unsigned fk = 0; fk < P.nf; ++fk)
                    v.AddFunction(P.fnames[fk], P.fct[fk]);
                if (v.Parse("SOLVE(x,y,z,0)", kMV) >= 0)
                { printf("  NPROBE parse fail: %s\n", v.ErrorMsg()); break; }
                v.AllocateStackMemory(64, (int)P.nbvar);
                v.SetSharedStackSave(&P.slots);
                long bad = 0; bool shown = false;
                long slotBad = 0; unsigned firstSlotK = 0; size_t firstSlotIdx = 0;
                double twV = 0, vmV = 0;
                double pv2[8], pr2[1];
                for (unsigned k = 0; k < truth.size(); ++k)
                {
                    unsigned ik = k / ((long)NS*(long)NS);
                    unsigned jk = (k / (long)NS) % (long)NS;
                    unsigned ij = k % (long)NS;
                    pv2[0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                    pv2[1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                    pv2[2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                    for (unsigned q = 3; q < 8; ++q) pv2[q] = 0;
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double sc = v.Eval(pv2);            // tree-walk
                    vector<double> slotsTw = P.slots;
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double s4 = v.Eval4(pv2, 8, pr2, 1); // VM, single column
                    if (s4 != 6 || !(pr2[0] == sc))
                    {
                        if (!shown) { shown = true;
                            printf("  NPROBE maxd=%u first bad k=%u scalar=%.6g vm=%.6g st=%g\n",
                                   maxd, k, sc, pr2[0], s4); }
                        ++bad;
                    }
                    else if (slotsTw.size() == P.slots.size())
                    {
                        for (size_t q = 0; q < P.slots.size(); ++q)
                            if (slotsTw[q] != P.slots[q]) {
                                if (slotBad == 0) { firstSlotIdx = q; firstSlotK = k;
                                    twV = slotsTw[q]; vmV = P.slots[q]; }
                                ++slotBad;
                                break; }
                    }
                }
                printf("  NPROBE maxd=%u: bad=%ld/%zu slotBad=%ld", maxd, bad, truth.size(), slotBad);
                if (slotBad > 0)
                    printf(" firstSlotDiff k=%u idx=%zu tw=%.6g vm=%.6g", firstSlotK, firstSlotIdx, twV, vmV);
                printf("\n");
            }
        }

        // --- PARTPROBE: bisect the composite at nb=1 (tree-walk vs VM) ---
        {
            const char* kMV = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
            const char* IFX2 =
                "if(if(get(7)>0.6,get(6)<0.5,"
                "if(get(7)>=RMIN,get(6)<=0.15+0.56*(1-exp(-2.5*"
                "(get(4)*get(4)+get(5)*get(5)))),0)),"
                "sqrt((x-get(4))*(x-get(4))+(y-get(5))*(y-get(5))"
                "+(z-get(6))*(z-get(6)))-get(7),0.5)";
            struct Part { const char* tag; string expr; };
            vector<Part> parts;
            parts.push_back({"solve",        "SOLVE(x,y,z,0)"});
            parts.push_back({"solve*maxc",   "SOLVE(x,y,z,0)*max(sqrt(x*x+y*y+z*z)-(R-0.01),0.5)"});
            parts.push_back({"solve*max(if)","SOLVE(x,y,z,0)*max(sqrt(x*x+y*y+z*z)-(R-0.01),"
                                 + string(IFX2) + ")"});
            for (const Part& Pt : parts)
            {
                fp2::Parser<double> v;
                for (auto& kv : P.consts) v.AddConstant(kv.first, kv.second);
                for (unsigned fk = 0; fk < P.nf; ++fk)
                    v.AddFunction(P.fnames[fk], P.fct[fk]);
                if (v.Parse(Pt.expr.c_str(), kMV) >= 0)
                { printf("  PARTPROBE %s: parse fail\n", Pt.tag); continue; }
                v.AllocateStackMemory(64, (int)P.nbvar);
                v.SetSharedStackSave(&P.slots);
                long bad = 0; bool shown = false;
                double pv2[8], pr2[1];
                for (unsigned k = 0; k < truth.size(); ++k)
                {
                    unsigned ik = k / ((long)NS*(long)NS);
                    unsigned jk = (k / (long)NS) % (long)NS;
                    unsigned ij = k % (long)NS;
                    pv2[0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                    pv2[1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                    pv2[2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                    for (unsigned q = 3; q < 8; ++q) pv2[q] = 0;
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double sc = v.Eval(pv2);
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double s4 = v.Eval4(pv2, 8, pr2, 1);
                    if (s4 != 6 || !(pr2[0] == sc))
                    {
                        if (!shown) { shown = true;
                            printf("  PARTPROBE %s first bad k=%u tw=%.6g vm=%.6g st=%g\n",
                                   Pt.tag, k, sc, pr2[0], s4); }
                        ++bad;
                    }
                }
                printf("  PARTPROBE %s: bad=%ld/%zu\n", Pt.tag, bad, truth.size());
            }
        }

        // --- CROSSPROBE: P.mainP vs fresh parser, both engines ---
        {
            const char* kMV = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
            fp2::Parser<double> v;
            for (auto& kv : P.consts) v.AddConstant(kv.first, kv.second);
            for (unsigned fk = 0; fk < P.nf; ++fk)
                v.AddFunction(P.fnames[fk], P.fct[fk]);
            const char* expr =
                "SOLVE(x,y,z,0)*max(sqrt(x*x+y*y+z*z)-(R-0.01),"
                "if(if(get(7)>0.6,get(6)<0.5,"
                "if(get(7)>=RMIN,get(6)<=0.15+0.56*(1-exp(-2.5*"
                "(get(4)*get(4)+get(5)*get(5)))),0)),"
                "sqrt((x-get(4))*(x-get(4))+(y-get(5))*(y-get(5))"
                "+(z-get(6))*(z-get(6)))-get(7),0.5))";
            if (v.Parse(expr, kMV) >= 0) { printf("  CROSSPROBE parse fail\n"); }
            else {
                v.AllocateStackMemory(64, (int)P.nbvar);
                v.SetSharedStackSave(&P.slots);
                long dTw = 0, dVm = 0; bool shownTw = false, shownVm = false;
                double pv2[8], prM[1] = {0}, prF[1] = {0};
                for (unsigned k = 0; k < truth.size(); ++k)
                {
                    unsigned ik = k / ((long)NS*(long)NS);
                    unsigned jk = (k / (long)NS) % (long)NS;
                    unsigned ij = k % (long)NS;
                    pv2[0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                    pv2[1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                    pv2[2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                    for (unsigned q = 3; q < 8; ++q) pv2[q] = 0;
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double a = P.mainP[c].Eval(pv2);
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double b = v.Eval(pv2);
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double sm = P.mainP[c].Eval4(pv2, 8, prM, 1); prM[0] = (sm == 6) ? prM[0] : 1e99;
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double sf = v.Eval4(pv2, 8, prF, 1);          prF[0] = (sf == 6) ? prF[0] : 1e99;
                    if (!(a == b)) { if (!shownTw) { shownTw = true;
                        printf("  CROSSPROBE k=%u mainTw=%.6g freshTw=%.6g\n", k, a, b); } ++dTw; }
                    if (!(prM[0] == prF[0])) { if (!shownVm) { shownVm = true;
                        printf("  CROSSPROBE k=%u mainVm=%.6g(st=%g) freshVm=%.6g(st=%g)\n",
                               k, prM[0], sm, prF[0], sf); } ++dVm; }
                }
                printf("  CROSSPROBE: twDiff=%ld vmDiff=%ld / %zu\n", dTw, dVm, truth.size());
            }
        }

        // --- SINGLE-TILE PROBE: composite Eval4 at nb=28 (one tile) ---
        {
            const unsigned bs2 = 28;
            vector<double> vars2((size_t)bs2*8), res2(bs2);
            long bad = 0;
            for (long base = 0; base < (long)truth.size(); base += bs2)
            {
                unsigned nb = (unsigned)std::min((long)bs2, (long)truth.size() - base);
                for (unsigned e = 0; e < nb; ++e)
                {
                    long k = base + e;
                    unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                    unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                    unsigned ij = (unsigned)(k % (long)NS);
                    vars2[e*8+0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                    vars2[e*8+1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                    vars2[e*8+2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                    vars2[e*8+3]=0; vars2[e*8+4]=0; vars2[e*8+5]=0;
                    vars2[e*8+6]=0; vars2[e*8+7]=0;
                }
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                double s4 = P.mainP[c].Eval4(vars2.data(), 8, res2.data(), nb);
                if (s4 == 6)
                    for (unsigned e = 0; e < nb; ++e)
                        if (res2[e] != truth[base+e] &&
                            fabs(res2[e]-truth[base+e]) > 1e-12*(fabs(truth[base+e])+1))
                            ++bad;
            }
            printf("  SINGLE-TILE PROBE nb=28: bad=%ld/%zu\n", bad, truth.size());
        }

        // --- PROBE: composite Eval4 with tiny batches vs scalar ---
        {
            vector<double> pv(16), pr(2);
            long tinyBad = 0;
            for (unsigned k = 0; k < truth.size(); ++k)
            {
                unsigned ik = k / ((long)NS*(long)NS);
                unsigned jk = (k / (long)NS) % (long)NS;
                unsigned ij = k % (long)NS;
                pv[0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                pv[1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                pv[2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                for (unsigned q = 3; q < 8; ++q) pv[q] = 0;
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                { double fresh = P.mainP[c].Eval(pv.data());
                  if (!(fresh == truth[k])) {
                      static long tb = 0;
                      if (tb < 4) printf("  TRUTHPROBE k=%u truth=%.6g freshScalar=%.6g\n",
                                         k, truth[k], fresh);
                      ++tb; } }
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                double s1 = P.mainP[c].Eval4(pv.data(), 8, pr.data(), 1);
                double s2 = 6; bool b2 = false; bool has2 = (k + 1 < truth.size());
                if (has2) {
                    unsigned k2 = k+1;
                    unsigned ik2 = k2/((long)NS*(long)NS), jk2=(k2/(long)NS)%(long)NS, ij2=k2%(long)NS;
                    for (unsigned q = 3; q < 8; ++q) pv[8+q] = 0;
                    pv[8]  = B[0] + (B[1]-B[0])*(double)ij2/(double)(NS-1);
                    pv[9]  = B[2] + (B[3]-B[2])*(double)jk2/(double)(NS-1);
                    pv[10] = B[4] + (B[5]-B[4])*(double)ik2/(double)(NS-1);
                    s2 = P.mainP[c].Eval4(pv.data(), 8, pr.data(), 2);
                }
                bool b1 = (s1 != 6) || !(pr[0] == truth[k]);
                if (has2) b2 = (s2 != 6) || !(pr[1] == truth[k+1]);
                if (b1 || b2) {
                    if (tinyBad < 6) {
                        printf("  TINYPROBE k=%u st1=%g e4_1=%.6g truth=%.6g",
                               k, s1, pr[0], truth[k]);
                        if (has2)
                            printf(" | st2=%d e4_2=%.6g truth2=%.6g", (int)s2, pr[1], truth[k+1]);
                        printf("\n");
                    }
                    ++tinyBad;
                }
            }
            printf("  TINYPROBE total mismatched (nb=1/2): %ld / %zu\n", tinyBad, truth.size());
        }

        // --- per-sub-function bisection: scalar vs Eval4 at batch 64 ---
        // Uses the SAME grid-raster batches as the main-level test, with the
        // sub's t variable forced to 0 (the app calls SOLVE(x,y,z,0)).
        {
            const unsigned nb = 64;
            vector<double> fvars(nb*4), fres(nb);
            long totalBad = 0;
            for (unsigned fk = 0; fk < P.nf; ++fk)
            {
                long bad = 0, okb = 0, divb = 0, othb = 0;
                long total = (long)truth.size();
                for (long base = 0; base < total && okb + divb + othb < 16;
                     base += nb)
                {
                    unsigned nbv = (unsigned)std::min((long)nb, total - base);
                    for (unsigned e = 0; e < nbv; ++e)
                    {
                        long k = base + e;
                        unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                        unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                        unsigned ij = (unsigned)(k % (long)NS);
                        fvars[e*4+0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                        fvars[e*4+1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                        fvars[e*4+2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                        fvars[e*4+3] = 0;
                    }
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double s4 = P.fct[fk].Eval4(fvars.data(), 4, fres.data(), nbv);
                    if (s4 == 5) { ++divb; continue; }
                    if (s4 != 6) { ++othb;
                        if (othb <= 2)
                            printf("  fun %u: Eval4 status %g\n", fk, s4);
                        continue; }
                    ++okb;
                    for (unsigned e = 0; e < nbv; ++e)
                    {
                        double sv[4] = { fvars[e*4], fvars[e*4+1], fvars[e*4+2], 0 };
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        double sc = P.fct[fk].Eval(sv);
                        if (fres[e] != sc &&
                            fabs(fres[e]-sc) > 1e-12*(fabs(sc)+1)) ++bad;
                    }
                }
                printf("  fun %u: Eval4-vs-scalar bad=%ld (ok=%ld div=%ld oth=%ld)\n",
                       fk, bad, okb, divb, othb);
                totalBad += bad;
            }
            printf("  sub-fun bisection: total bad=%ld\n", totalBad);
        }

        // --- main-expression variant bisection (AGSB regression probe) ---
        if (name == "Apollonian_Glass_Smooth_Buffer")
        {
            const char* IFX =
                "if(if(get(7)>0.6,get(6)<0.5,"
                "if(get(7)>=RMIN,get(6)<=0.15+0.56*(1-exp(-2.5*"
                "(get(4)*get(4)+get(5)*get(5)))),0)),"
                "sqrt((x-get(4))*(x-get(4))+(y-get(5))*(y-get(5))"
                "+(z-get(6))*(z-get(6)))-get(7),0.5)";
            struct Var { const char* tag; string expr; };
            vector<Var> vars;
            vars.push_back({"solve-only", "SOLVE(x,y,z,0)"});
            vars.push_back({"if-only",    string(IFX)});
            vars.push_back({"max(if)",    string("max(sqrt(x*x+y*y+z*z)-(R-0.01),")
                                  + IFX + ")"});
            const char* kMV = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
            const unsigned nb = 64;
            long total = (long)truth.size();
            for (const Var& V : vars)
            {
                fp2::Parser<double> v;
                for (auto& kv : P.consts) v.AddConstant(kv.first, kv.second);
                for (unsigned fk = 0; fk < P.nf; ++fk)
                    v.AddFunction(P.fnames[fk], P.fct[fk]);
                if (v.Parse(V.expr.c_str(), kMV) >= 0)
                { printf("  variant %s: parse failed (%s)\n",
                          V.tag, v.ErrorMsg()); continue; }
                v.AllocateStackMemory(64, (int)P.nbvar);
                v.SetSharedStackSave(&P.slots);
                vector<double> vv((size_t)nb*8), vres(nb);
                long bad = 0, okb = 0, divb = 0, othb = 0;
                for (long base = 0; base < total && okb+divb+othb < 16;
                     base += nb)
                {
                    unsigned nbv = (unsigned)std::min((long)nb, total - base);
                    for (unsigned e = 0; e < nbv; ++e)
                    {
                        long k = base + e;
                        unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                        unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                        unsigned ij = (unsigned)(k % (long)NS);
                        vv[e*8+0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                        vv[e*8+1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                        vv[e*8+2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                        vv[e*8+3] = 0; vv[e*8+4] = 0; vv[e*8+5] = 0;
                        vv[e*8+6] = 0; vv[e*8+7] = 0;
                    }
                    std::fill(P.slots.begin(), P.slots.end(), 0.0);
                    double s4 = v.Eval4(vv.data(), 8, vres.data(), nbv);
                    if (s4 == 5) { ++divb; continue; }
                    if (s4 != 6) { ++othb;
                        if (othb <= 2)
                            printf("  variant %s: Eval4 status %g\n", V.tag, s4);
                        continue; }
                    ++okb;
                    for (unsigned e = 0; e < nbv; ++e)
                    {
                        double sv[8] = { vv[e*8], vv[e*8+1], vv[e*8+2], 0,0,0,0,0 };
                        std::fill(P.slots.begin(), P.slots.end(), 0.0);
                        double sc = v.Eval(sv);
                        if (vres[e] != sc &&
                            fabs(vres[e]-sc) > 1e-12*(fabs(sc)+1)) ++bad;
                    }
                }
                printf("  variant %-11s: Eval4-vs-scalar bad=%ld "
                       "(ok=%ld div=%ld oth=%ld)\n",
                       V.tag, bad, okb, divb, othb);
            }
        }

        for (unsigned bs : batchSizes)
        {
            long total = (long)truth.size();
            vector<double> vars(bs*8), res(bs);
            long bad2 = 0, bad4 = 0;
            long st2ok = 0, st2div = 0, st2oth = 0, st4ok = 0, st4div = 0, st4oth = 0;
            double first2 = 0, first4 = 0;
            bool shown2 = false, shown4 = false;
            for (long base = 0; base < total; base += bs)
            {
                unsigned nb = (unsigned)std::min((long)bs, total - base);
                for (unsigned e = 0; e < nb; ++e)
                {
                    long k = base + e;
                    unsigned ik = (unsigned)(k / ((long)NS*(long)NS));
                    unsigned jk = (unsigned)((k / (long)NS) % (long)NS);
                    unsigned ij = (unsigned)(k % (long)NS);
                    vars[e*8+0] = B[0] + (B[1]-B[0])*(double)ij/(double)(NS-1);
                    vars[e*8+1] = B[2] + (B[3]-B[2])*(double)jk/(double)(NS-1);
                    vars[e*8+2] = B[4] + (B[5]-B[4])*(double)ik/(double)(NS-1);
                    vars[e*8+3] = 0; vars[e*8+4] = 0; vars[e*8+5] = 0;
                    vars[e*8+6] = 0; vars[e*8+7] = 0;
                }
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                double s2 = P.mainP[c].Eval2(vars.data(), 8, res.data(), nb);
                if (s2 == 6)      st2ok++;
                else if (s2 == 5) st2div++;
                else              st2oth++;
                if (s2 == 6)
                    for (unsigned e = 0; e < nb; ++e)
                        if (res[e] != truth[base+e] &&
                            fabs(res[e]-truth[base+e]) > 1e-12*(fabs(truth[base+e])+1))
                        { bad2++; if (!shown2) { shown2 = true;
                              first2 = res[e]-truth[base+e]; } }
                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                double s4 = P.mainP[c].Eval4(vars.data(), 8, res.data(), nb);
                if (s4 == 6)      st4ok++;
                else if (s4 == 5) st4div++;
                else              st4oth++;
                if (s4 == 6)
                    for (unsigned e = 0; e < nb; ++e)
                        if (res[e] != truth[base+e] &&
                            fabs(res[e]-truth[base+e]) > 1e-12*(fabs(truth[base+e])+1))
                        { bad4++;
                          { static long th[3] = {0,0,0};
                            th[(e < 28) ? 0 : (e < 56) ? 1 : 2]++;
                            if (th[0] + th[1] + th[2] == bad4)
                                printf("  TILEHIST bad tile0=%ld tile1=%ld tile2=%ld\n", th[0], th[1], th[2]); }
                          if (!shown4) { shown4 = true;
                              first4 = res[e]-truth[base+e];
                              printf("  DIAG k=%ld xyz=(%.4g,%.4g,%.4g) truth=%.6g E4=%.6g\n",
                                     (long)(base+e), vars[e*8], vars[e*8+1], vars[e*8+2], truth[base+e], res[e]);
                              { const unsigned S = nb;   // slotStride defaults to NbStack
                                printf("  E4 slots (col):");
                                for (unsigned q = 0; q < 9; ++q)
                                    printf(" %.5g", P.slots[(size_t)q*S + e]);
                                printf("\n"); }
                              { double sv[8] = {vars[e*8], vars[e*8+1], vars[e*8+2], 0,0,0,0,0};
                                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                                double sc = P.mainP[c].Eval(sv);
                                printf("  scalar=%.6g slots:", sc);
                                for (unsigned q = 0; q < 9; ++q) printf(" %.5g", P.slots[q]);
                                printf("\n");
                                double pr1[1] = {0};
                                std::fill(P.slots.begin(), P.slots.end(), 0.0);
                                double s1 = P.mainP[c].Eval4(sv, 8, pr1, 1);
                                printf("  NB1PROBE: st=%g nb1=%.6g (truth=%.6g)\n", s1, pr1[0], truth[base+e]);
                                for (unsigned q = 0; q < 9; ++q) printf(" %.5g", P.slots[q]);
                                printf("\n"); fflush(stdout); }
                              std::fill(P.slots.begin(), P.slots.end(), 0.0); } }
            }
            printf("  batch %4u: Eval2 valDiff=%ld (ok=%ld div=%ld oth=%ld)"
                   "  Eval4 valDiff=%ld (ok=%ld div=%ld oth=%ld)"
                   "  (first diff: E2 %g, E4 %g)\n",
                   bs, bad2, st2ok, st2div, st2oth, bad4, st4ok, st4div, st4oth,
                   first2, first4);
        }
    }
}

static void runPerfcmp(const string& path)
{
    printf("\n========== PERF: fp2 Eval() vs Eval2() ==========\n");
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root; size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR) { printf("no MathModels\n"); return; }

    const char* only = getenv("FP2_PERF_MODEL");
    const char* wanted[2] = { "Indra", "BrokenJar" };
    for (int w = 0; w < 2; ++w)
    {
        if (only && string(only) != wanted[w]) continue;
        const JV* iso = nullptr;
        for (size_t mi = 0; mi < models->arr.size(); ++mi)
        {
            const JV* cand = models->arr[mi].find("Iso3D");
            if (!cand) continue;
            const JV* nm = cand->find("Name");
            if (nm && jstr(jarrItem(nm, 0)) == wanted[w]) { iso = cand; break; }
        }
        if (!iso) { printf("%s not found in collection\n", wanted[w]); continue; }
        perfModel(iso, models, wanted[w]);
    }
}

int main(int argc, char** argv)
{
    string collection = "/Users/abderrahmantaha/Documents/GitHub/mathmodAI/mathmodcollection.js";
    string mode = "AB";
    if (argc > 1)
    {
        string a = argv[1];
        if (a == "A" || a == "B" || a == "C" || a == "I" || a == "P" || a == "M" || a == "N") { mode = a; }
        else                                              { collection = a; }
    }
    if (mode == "A" || mode == "AB") { runPartA(); runPartA2(); }
    if (mode == "B" || mode == "AB") runPartB(collection);
    if (mode == "C" || mode == "AB") { runPartC(); runPeelD(); }
    if (mode == "I") runIndra(collection);
    if (mode == "P") runPerfcmp(collection);
    if (mode == "N")
    {
        const char* mn = getenv("FP2_DEBUG_MODEL");
        runModelCheck(collection, mn ? mn : "Apollonian_Glass_Smooth_Buffer");
        return 0;
    }
    if (mode == "M")
    {
        const char* mn = getenv("FP2_DEBUG_MODEL");
        runModelCheck(collection, mn ? mn : "Apollonian_Glass_Smooth_Buffer");
    }
    return 0;
}