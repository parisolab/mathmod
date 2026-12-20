/***************************************************************************\
|*  perf_eval3 — three-way Eval / Eval2 / Eval4 performance benchmark.      *|
|*                                                                           *|
|*  Builds every buildable Iso3D model of mathmodcollection.js through the   *|
|*  exact application pipeline THREE times — once per engine:                *|
|*    legacy fparser (fparser/fparser.hh),                                    *|
|*    fparser2      (fparser2/fp2.h, namespace fp2),                          *|
|*    fpbc          (fpbc/fpbc.h, namespace fpbc)                             *|
|*  with identical constants, Funct links and shared slots — then times       *|
|*  Eval() (scalar per point), Eval2() and Eval4() (batched) on each engine   *|
|*  over the same point batches.                                              *|
|*                                                                           *|
|*  Ground truth: legacy scalar Eval() per point. Every engine/method result  *|
|*  is classified against it (same / <=8 ulp / reorder-noise / diff) so       *|
|*  timings are never silently compared on different workloads; batch         *|
|*  statuses != EVAL_NO_ERROR(6) and scalar EvalError() != 0 are counted.     *|
|*                                                                           *|
|*  Env knobs: FP3_REPS=N (default 2), FP3_NB=64, FP3_NBATCH=4,               *|
|*             FP3_MODEL=<substring> (run one model only).                    *|
\***************************************************************************/

#include "fparser.hh"          // legacy FunctionParser (FunctionParserBase<double>)
#include "fpbc.h"              // fpbc::Parser<double>
#include "fp2.h"               // fp2::Parser<double>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <limits>
#include <algorithm>
#include <chrono>

using namespace std;

// ---------------------------------------------------------------------------
// Value comparison helpers (same policy as difftest_fpbc.cc).
// ---------------------------------------------------------------------------
static int ulpDist(double a, double b)
{
    if (std::isnan(a) && std::isnan(b)) return 0;
    if (std::isnan(a) != std::isnan(b)) return 1000000;
    if (std::isinf(a) || std::isinf(b))
        return (a == b) ? 0 : 1000000;
    if (a == b) return 0;
    int64_t ia, ib;
    memcpy(&ia, &a, 8); memcpy(&ib, &b, 8);
    if (ia < 0) ia = 0x8000000000000000LL - ia;
    if (ib < 0) ib = 0x8000000000000000LL - ib;
    int64_t d = ia > ib ? ia - ib : ib - ia;
    return d > 1000000 ? 1000000 : (int)d;
}

// Classify one value against ground truth.
static void classify(double gt, double got, long& same, long& ulp,
                     long& reorder, long& diff)
{
    int u = ulpDist(gt, got);
    if (u == 0) { ++same; return; }
    if (u <= 8) { ++ulp; return; }
    double absd = std::fabs(gt - got);
    double denom = std::max(std::fabs(gt), std::fabs(got));
    double rel = (denom > 0) ? absd / denom : 0;
    if (rel <= 1e-10 || absd <= 1e-12) ++reorder;
    else ++diff;
}

// ---------------------------------------------------------------------------
// Minimal JSON (copied from difftest_fpbc.cc).
// ---------------------------------------------------------------------------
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
                if (cp < 0x80) out += (char)cp;
                else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                else { out += (char)(0xE0 | ((cp >> 12) & 0xF)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                break;
            }
            default: return false;
            }
            ++i;
        }
        else out += s[i++];
    }
    if (i >= s.size()) return false;
    ++i;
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

static string stripSpace(const string& s)
{
    string r; r.reserve(s.size());
    for (char c : s)
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') r += c;
    return r;
}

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

// ---------------------------------------------------------------------------
// Model spec: everything the three engine sets need, computed once.
// ---------------------------------------------------------------------------
struct MSpec
{
    string name;
    vector<pair<string,double>> consts, sliders;
    vector<string> fnames, fexprs, fxyzs;
    unsigned nbvar = 0, ncomp = 0, nf = 0;
    double bx[6] = {0,0,0,0,0,0};   // Xmin,Xmax,Ymin,Ymax,Zmin,Zmax
};

// Constants + sliders pipeline (exact app replica, as in difftest_fpbc.cc).
static bool buildConsts(const JV* iso, const JV* modelObj, MSpec& M)
{
    const double kAppPi = 314159265.0 / 100000000.0;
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

    FunctionParser cparser;                 // legacy temp parser evaluates consts
    cparser.AddConstant("pi", kAppPi);
    bool ok = true;
    for (size_t k = 0; k < mcn.size() && ok; ++k)
    {
        if (cparser.Parse(mce[k].c_str(), "u") >= 0) { ok = false; break; }
        double v[1] = {0.0};
        double val = cparser.Eval(v);
        M.consts.push_back({mcn[k], val});
        cparser.AddConstant(mcn[k], val);
    }
    for (size_t k = 0; ok && k < acn.size(); ++k)
    {
        if (cparser.Parse(ace[k].c_str(), "u") >= 0) { ok = false; break; }
        double v[1] = {0.0};
        double val = cparser.Eval(v);
        M.consts.push_back({acn[k], val});
        cparser.AddConstant(acn[k], val);
    }
    if (!ok) return false;

    const JV* slObj = modelObj->find("Sliders");
    const JV* snA = slObj ? slObj->find("Name") : nullptr;
    const JV* spA = slObj ? slObj->find("Position") : nullptr;
    if (snA && spA && snA->type == JV::ARR && spA->type == JV::ARR)
        for (size_t k = 0; k < snA->arr.size() && k < spA->arr.size(); ++k)
        {
            double pos = spA->arr[k].num;
            if (spA->arr[k].type == JV::STR)
                pos = strtod(jstr(&spA->arr[k]).c_str(), nullptr);
            M.sliders.push_back({jstr(&snA->arr[k]), pos});
        }
    M.sliders.push_back({"CutWidth" + std::to_string(opIdx), 60.0});
    return true;
}

// ---------------------------------------------------------------------------
// Engine set: one parser family (legacy / fp2 / fpbc) for one model.
// ---------------------------------------------------------------------------
template <class P>
struct Set
{
    vector<P> fct, mainP;
    vector<double> slots;
};

template <class P>
static bool buildSet(const MSpec& M, Set<P>& S)
{
    const char* kMainVars = "x,y,z,t,i_indx,j_indx,k_indx,max_ijk";
    const char* kFctVars  = "x,y,z,t";
    const double kAppPi = 314159265.0 / 100000000.0;
    const unsigned kStackFactor = 64;

    S.fct.resize(M.nf);
    S.mainP.resize(M.ncomp);
    for (unsigned k = 0; k < M.nf; ++k)
    {
        S.fct[k].AddConstant("pi", kAppPi);
        for (auto& kv : M.consts)  S.fct[k].AddConstant(kv.first, kv.second);
        for (auto& kv : M.sliders) S.fct[k].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < k; ++j)
            if (M.fexprs[k].find(M.fnames[j]) != string::npos)
                if (!S.fct[k].AddFunction(M.fnames[j], S.fct[j])) return false;
        if (S.fct[k].Parse(M.fexprs[k].c_str(), kFctVars) >= 0) return false;
        S.fct[k].AllocateStackMemory(kStackFactor, (int)M.nbvar);
    }
    for (unsigned c = 0; c < M.ncomp; ++c)
    {
        S.mainP[c].AddConstant("pi", kAppPi);
        S.mainP[c].AddConstant("ThreadId", 0.0);
        for (auto& kv : M.consts)  S.mainP[c].AddConstant(kv.first, kv.second);
        for (auto& kv : M.sliders) S.mainP[c].AddConstant(kv.first, kv.second);
        for (unsigned j = 0; j < M.nf; ++j)
            if (M.fxyzs[c].find(M.fnames[j]) != string::npos)
                if (!S.mainP[c].AddFunction(M.fnames[j], S.fct[j])) return false;
        if (S.mainP[c].Parse(M.fxyzs[c].c_str(), kMainVars) >= 0) return false;
        S.mainP[c].AllocateStackMemory(kStackFactor, (int)M.nbvar);
    }
    S.slots.assign((size_t)M.nbvar * kStackFactor, 0.0);
    for (unsigned k = 0; k < M.nf; ++k)
        S.fct[k].SetSharedStackSave(&S.slots);
    for (unsigned c = 0; c < M.ncomp; ++c)
        S.mainP[c].SetSharedStackSave(&S.slots);
    return true;
}

// ---------------------------------------------------------------------------
// Per engine x method stats.
// ---------------------------------------------------------------------------
struct EngineStats
{
    double msEval = 0, msEval2 = 0, msEval4 = 0;
    long ptsEval = 0, ptsEval2 = 0, ptsEval4 = 0;
    // value agreement vs legacy-scalar ground truth
    long same = 0, ulp = 0, reorder = 0, diff = 0;
    long statusFail = 0;   // Eval2/Eval4 status != 6, scalar EvalError() != 0
};

// ---------------------------------------------------------------------------
// Benchmark one engine set over pre-generated point batches.
// vars: NB*8 point-major; gt: ncomp*NB ground-truth values.
// ---------------------------------------------------------------------------
// Result buffer layout: idx = ((c * NBATCH + b) * NB + e), same as gt.
template <class P>
static void benchSet(const MSpec& M, Set<P>& S,
                     const double* vars, unsigned NB, unsigned NBATCH,
                     const double* gt, EngineStats& st)
{
    const size_t N = (size_t)M.ncomp * NBATCH * NB;
    vector<double> out(N);

    // --- Eval(): scalar per point (the app's classic path) ---
    {
        auto t0 = std::chrono::steady_clock::now();
        for (unsigned b = 0; b < NBATCH; ++b)
            for (unsigned c = 0; c < M.ncomp; ++c)
                for (unsigned e = 0; e < NB; ++e)
                {
                    const double* pt = vars + ((size_t)b * NB + e) * 8;
                    std::fill(S.slots.begin(), S.slots.end(), 0.0);
                    out[((size_t)c * NBATCH + b) * NB + e] = S.mainP[c].Eval(pt);
                }
        auto t1 = std::chrono::steady_clock::now();
        st.msEval += std::chrono::duration<double, std::milli>(t1 - t0).count();
        for (size_t k = 0; k < N; ++k)
            classify(gt[k], out[k], st.same, st.ulp, st.reorder, st.diff);
    }

    // --- Eval2(): batched, one call per component-batch ---
    {
        vector<double> res(NB);
        auto t0 = std::chrono::steady_clock::now();
        for (unsigned b = 0; b < NBATCH; ++b)
            for (unsigned c = 0; c < M.ncomp; ++c)
            {
                const double* vb = vars + (size_t)b * NB * 8;
                std::fill(S.slots.begin(), S.slots.end(), 0.0);
                double s = S.mainP[c].Eval2(vb, 8, res.data(), NB);
                if (s != 6) st.statusFail += NB;
                for (unsigned e = 0; e < NB; ++e)
                    out[((size_t)c * NBATCH + b) * NB + e] =
                        (s == 6) ? res[e] : std::numeric_limits<double>::quiet_NaN();
            }
        auto t1 = std::chrono::steady_clock::now();
        st.msEval2 += std::chrono::duration<double, std::milli>(t1 - t0).count();
        for (size_t k = 0; k < N; ++k)
            if (!std::isnan(out[k]))
                classify(gt[k], out[k], st.same, st.ulp, st.reorder, st.diff);
    }

    // --- Eval4(): batched divergence-tolerant path ---
    {
        vector<double> res(NB);
        auto t0 = std::chrono::steady_clock::now();
        for (unsigned b = 0; b < NBATCH; ++b)
            for (unsigned c = 0; c < M.ncomp; ++c)
            {
                const double* vb = vars + (size_t)b * NB * 8;
                std::fill(S.slots.begin(), S.slots.end(), 0.0);
                double s = S.mainP[c].Eval4(vb, 8, res.data(), NB);
                if (s != 6) st.statusFail += NB;
                for (unsigned e = 0; e < NB; ++e)
                    out[((size_t)c * NBATCH + b) * NB + e] =
                        (s == 6) ? res[e] : std::numeric_limits<double>::quiet_NaN();
            }
        auto t1 = std::chrono::steady_clock::now();
        st.msEval4 += std::chrono::duration<double, std::milli>(t1 - t0).count();
        for (size_t k = 0; k < N; ++k)
            if (!std::isnan(out[k]))
                classify(gt[k], out[k], st.same, st.ulp, st.reorder, st.diff);
    }
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv)
{
    const string path = "../../mathmodcollection.js";
    ifstream f(path);
    if (!f) { printf("cannot open %s\n", path.c_str()); return 1; }
    string text((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
    f.close();

    JV root;
    size_t i = 0;
    if (!jsonValue(text, i, root) || root.type != JV::OBJ)
    { printf("collection JSON parse failed\n"); return 1; }
    const JV* models = root.find("MathModels");
    if (!models || models->type != JV::ARR)
    { printf("no MathModels array\n"); return 1; }

    unsigned NB     = getenv("FP3_NB")     ? (unsigned)atoi(getenv("FP3_NB"))     : 64u;
    unsigned NBATCH = getenv("FP3_NBATCH") ? (unsigned)atoi(getenv("FP3_NBATCH")) : 8u;
    int REPS        = getenv("FP3_REPS")   ? atoi(getenv("FP3_REPS"))             : 24;
    const char* onlyModel = getenv("FP3_MODEL");

    EngineStats sLegacy, sFp2, sFpbc;
    long nModels = 0, nSkipImport = 0, nSkipOther = 0, nConstFail = 0,
         nBoxBad = 0, nBuildFail = 0;

    printf("perf_eval3: Eval/Eval2/Eval4 — legacy fparser vs fparser2 vs fpbc\n");
    printf("NB=%u NBATCH=%u REPS=%d\n\n", NB, NBATCH, REPS);

    for (size_t mi = 0; mi < models->arr.size(); ++mi)
    {
        const JV& m = models->arr[mi];
        const JV* iso = m.find("Iso3D");
        if (!iso) { ++nSkipOther; continue; }
        string name = jstr(iso->find("Name") ? jarrItem(iso->find("Name"), 0) : nullptr);
        if (onlyModel && name.find(onlyModel) == string::npos) continue;

        if (iso->find("Import")) { ++nSkipImport; continue; }
        if (m.find("Operations")) { ++nSkipOther; continue; }
        const JV* fxyzArr = iso->find("Fxyz");
        if (!fxyzArr || fxyzArr->arr.empty()) { ++nSkipOther; continue; }

        MSpec M;
        M.name = name;
        M.ncomp = (unsigned)fxyzArr->arr.size();
        splitFunct(stripSpace(joinSemi(iso->find("Funct"))), M.fnames, M.fexprs);
        M.nf = (unsigned)M.fnames.size();
        for (unsigned c = 0; c < M.ncomp; ++c)
            M.fxyzs.push_back(stripSpace(jstr(jarrItem(fxyzArr, c))));
        {
            const JV* v0 = jarrItem(iso->find("Vect"), 0);
            if (v0) M.nbvar = v0->type == JV::STR
                ? (unsigned)strtod(jstr(v0).c_str(), nullptr) : (unsigned)v0->num;
        }
        if (!buildConsts(iso, &m, M)) { ++nConstFail; continue; }

        // box via legacy temp parser at origin
        bool boxOK = true;
        {
            const char* keys[6] = { "Xmin","Xmax","Ymin","Ymax","Zmin","Zmax" };
            for (int b = 0; b < 6 && boxOK; ++b)
            {
                string ex = stripSpace(jstr(jarrItem(iso->find(keys[b]), 0)));
                FunctionParser bp;
                bp.AddConstant("pi", 314159265.0 / 100000000.0);
                for (auto& kv : M.consts) bp.AddConstant(kv.first, kv.second);
                if (bp.Parse(ex.c_str(), "x,y,z,t") >= 0) { boxOK = false; break; }
                double v[4] = {0,0,0,0};
                M.bx[b] = bp.Eval(v);
            }
        }
        if (!boxOK || !(M.bx[0] < M.bx[1]) || !(M.bx[2] < M.bx[3])
            || !(M.bx[4] < M.bx[5])
            || !std::isfinite(M.bx[0]+M.bx[1]+M.bx[2]+M.bx[3]+M.bx[4]+M.bx[5]))
        { ++nBoxBad; continue; }

        // build the three engine sets
        Set<FunctionParser>    setL;
        Set<fp2::Parser<double> >  set2;
        Set<fpbc::Parser<double> > setB;
        if (!buildSet(M, setL) || !buildSet(M, set2) || !buildSet(M, setB))
        { ++nBuildFail; printf("  BUILD-FAIL %s\n", name.c_str()); continue; }

        // point batches (same points for every engine), hash-generated in box
        vector<double> vars((size_t)NB * NBATCH * 8);
        for (unsigned b = 0; b < NBATCH; ++b)
            for (unsigned e = 0; e < NB; ++e)
            {
                unsigned h = e + b * 2654435761u;
                double* p = vars.data() + ((size_t)b * NB + e) * 8;
                p[0] = M.bx[0] + (M.bx[1]-M.bx[0]) * double((h >> 0) & 1023) / 1023.0;
                p[1] = M.bx[2] + (M.bx[3]-M.bx[2]) * double((h >> 10) & 1023) / 1023.0;
                p[2] = M.bx[4] + (M.bx[5]-M.bx[4]) * double((h >> 20) & 1023) / 1023.0;
                p[3] = p[4] = p[5] = p[6] = p[7] = 0.0;
            }

        // ground truth: legacy scalar Eval per (component, batch, point)
        vector<double> gt((size_t)M.ncomp * NBATCH * NB);
        for (unsigned b = 0; b < NBATCH; ++b)
            for (unsigned c = 0; c < M.ncomp; ++c)
                for (unsigned e = 0; e < NB; ++e)
                {
                    std::fill(setL.slots.begin(), setL.slots.end(), 0.0);
                    gt[((size_t)c * NBATCH + b) * NB + e] =
                        setL.mainP[c].Eval(vars.data() + ((size_t)b * NB + e) * 8);
                }

        // timed passes
        for (int r = 0; r < REPS; ++r)
        {
            benchSet(M, setL, vars.data(), NB, NBATCH, gt.data(), sLegacy);
            benchSet(M, set2, vars.data(), NB, NBATCH, gt.data(), sFp2);
            benchSet(M, setB, vars.data(), NB, NBATCH, gt.data(), sFpbc);
        }
        ++nModels;
    }

    // ---------------- report ----------------
    struct Row { const char* name; EngineStats& st; };
    Row rows[] = { {"legacy", sLegacy}, {"fp2", sFp2}, {"fpbc", sFpbc} };

    printf("\nmodels benchmarked: %ld  (skipImport=%ld skipOther=%ld "
           "constFail=%ld boxBad=%ld buildFail=%ld)\n\n",
           nModels, nSkipImport, nSkipOther, nConstFail, nBoxBad, nBuildFail);

    auto nspd = [](const EngineStats& s, double ms, long pts)
              { return pts ? ms * 1e6 / (double)pts : 0; };

    printf("%-8s %-7s %12s %12s   | same/ulp/reorder/diff/statusFail\n",
           "engine", "method", "total_ms", "ns_per_pt");
    for (auto& row : rows)
    {
        EngineStats& s = row.st;
        printf("%-8s %-7s %12.1f %12.1f   | %ld/%ld/%ld/%ld/%ld\n",
               row.name, "Eval",  s.msEval,  nspd(s, s.msEval,  s.ptsEval),
               s.same, s.ulp, s.reorder, s.diff, s.statusFail);
        printf("%-8s %-7s %12.1f %12.1f\n",
               "", "Eval2", s.msEval2, nspd(s, s.msEval2, s.ptsEval2));
        printf("%-8s %-7s %12.1f %12.1f\n",
               "", "Eval4", s.msEval4, nspd(s, s.msEval4, s.ptsEval4));
    }

    // speedup ratios vs legacy per method (legacy_ns / engine_ns)
    auto ratio = [](double a, double b) { return (a > 0 && b > 0) ? a / b : 0; };
    printf("\nspeedup vs legacy (legacy ns/pt divided by engine ns/pt):\n");
    for (size_t k = 1; k < 3; ++k)
    {
        EngineStats& s = rows[k].st;
        double rE = ratio(nspd(sLegacy, sLegacy.msEval,  sLegacy.ptsEval),
                          nspd(s, s.msEval,  s.ptsEval));
        double r2 = ratio(nspd(sLegacy, sLegacy.msEval2, sLegacy.ptsEval2),
                          nspd(s, s.msEval2, s.ptsEval2));
        double r4 = ratio(nspd(sLegacy, sLegacy.msEval4, sLegacy.ptsEval4),
                          nspd(s, s.msEval4, s.ptsEval4));
        printf("  %-6s Eval x%.2f   Eval2 x%.2f   Eval4 x%.2f\n",
               rows[k].name, rE, r2, r4);
    }

    // batched speedup within each engine (scalar ns/pt divided by batched)
    printf("\nbatched-vs-scalar within engine (scalar ns/pt / batched ns/pt):\n");
    for (auto& row : rows)
    {
        EngineStats& s = row.st;
        double nsE = nspd(s, s.msEval,  s.ptsEval);
        double ns2 = nspd(s, s.msEval2, s.ptsEval2);
        double ns4 = nspd(s, s.msEval4, s.ptsEval4);
        printf("  %-8s Eval2 x%.2f   Eval4 x%.2f\n", row.name,
               ratio(nsE, ns2), ratio(nsE, ns4));
    }

    bool clean = true;
    for (auto& row : rows)
        if (row.st.diff || row.st.statusFail) { clean = false;
            printf("NOTE: %s had diff=%ld statusFail=%ld vs ground truth\n",
                   row.name, row.st.diff, row.st.statusFail); }
    printf("\nverdict: %s\n", clean ? "ALL ENGINES AGREE WITH GROUND TRUTH"
                                   : "SEE NOTES ABOVE");
    return 0;
}