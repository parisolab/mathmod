#ifndef FP3_BRIDGE_H
#define FP3_BRIDGE_H

// ---------------------------------------------------------------------------
// MathMod parser wrapper over the fparser3 core (fp3.h).
//
// fparser3 is THE engine: all mathmod calculations — viewer and ray
// tracer — run on it. The batch-mode key "Eval2": true selects Eval2()
// over the default Eval4() at the batched call sites (read where
// scripts are ingested and where the ray-tracer scene is built).
//
// MPParser / MPParserC mirror the parser API subset that MathMod uses,
// with identical signatures and return types, as thin wrappers around
// fp3::Parser<double> / fp3::Parser<std::complex<double>>. Parsers
// resolve LAZILY, at first use (Parse/AddConstant/...), so the
// construction order relative to JSON ingestion does not matter.
// ---------------------------------------------------------------------------

#include "fp3.h"

#include <complex>
#include <string>
#include <vector>

namespace fp3switch
{
    // Per-script batch mode: which evaluator the batched call sites use —
    // Eval4 (divergence-tolerant, default) or Eval2 (abort-on-divergence
    // semantics with the caller's scalar fallback).
    enum BatchMode { BATCH_EVAL4 = 0, BATCH_EVAL2 = 1 };

    inline constexpr int defaultBatchMode() { return (int)BATCH_EVAL4; }

    inline int& batchModeCode() { static int v = defaultBatchMode(); return v; }
    inline void setBatchMode(int mode) { batchModeCode() = mode; }
    inline int batchMode() { return batchModeCode(); }
    inline bool useEval2() { return batchModeCode() == (int)BATCH_EVAL2; }
}

// ---------------------------------------------------------------------------
// Real (double) parser wrapper.
// ---------------------------------------------------------------------------
class MPParser
{
public:
    typedef fp3::Parser<double>::FunctionPtr FunctionPtr;

    MPParser()
        : mResolved(false), mF3(nullptr) {}

    MPParser(const MPParser& o)
        : mResolved(false), mF3(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParser& operator=(const MPParser& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mF3 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParser() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mF3->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mF3->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mF3->AddConstant(name, value); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mF3->AddUnit(name, value); }

    bool AddFunction(const std::string& name, FunctionPtr fn,
                     unsigned paramsAmount)
    { resolve(); return mF3->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParser& sub)
    { resolve(); sub.resolve(); return mF3->AddFunction(name, *sub.mF3); }

    double Eval(const double* vars)
    { resolve(); return mF3->Eval(vars); }

    double Eval2(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mF3->Eval2(Vars, Nbvar, results, NbStack, position,
                                   vStride, slotStride, slotOffset); }

    double Eval4(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mF3->Eval4(Vars, Nbvar, results, NbStack, position,
                                   vStride, slotStride, slotOffset); }

    // Batched evaluation honoring the per-script batch mode
    // ("Eval2": true -> Eval2; default Eval4). The status protocol is
    // identical in both modes (6 success; 5 divergence / IF_FUNCT_ERROR;
    // 7 overflow; domain codes), so callers' fallbacks work unchanged.
    double EvalBatch(const double* Vars, unsigned Nbvar, double* results,
                     unsigned NbStack, int position = -1, unsigned vStride = 1,
                     unsigned slotStride = 0, unsigned slotOffset = 0)
    { return fp3switch::useEval2()
               ? Eval2(Vars, Nbvar, results, NbStack, position, vStride,
                       slotStride, slotOffset)
               : Eval4(Vars, Nbvar, results, NbStack, position, vStride,
                       slotStride, slotOffset); }

    void AllocateStackMemory(unsigned nbStack, int nbvar = 0)
    { resolve(); mF3->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<double>* slotStore)
    { resolve(); mF3->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mF3->EvalError(); }

    fp3::ParseErrorType GetParseErrorType() const
    { resolve(); return mF3->GetParseErrorType(); }

    const char* ErrorMsg() const
    { resolve(); return mF3->ErrorMsg(); }

private:
    void resolve() const
    {
        if (!mResolved)
        {
            mF3 = new fp3::Parser<double>();
            mResolved = true;
        }
    }

    void release()
    {
        delete mF3; mF3 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParser& o) const
    {
        mF3 = new fp3::Parser<double>(*o.mF3);
    }

    mutable bool mResolved;
    mutable fp3::Parser<double>* mF3;
};

// ---------------------------------------------------------------------------
// Complex parser wrapper.
// ---------------------------------------------------------------------------
class MPParserC
{
public:
    typedef std::complex<double> Cplx;
    typedef fp3::Parser<Cplx>::FunctionPtr FunctionPtr;

    MPParserC()
        : mResolved(false), mF3(nullptr) {}

    MPParserC(const MPParserC& o)
        : mResolved(false), mF3(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParserC& operator=(const MPParserC& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mF3 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParserC() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mF3->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mF3->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mF3->AddConstant(name, Cplx(value)); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mF3->AddUnit(name, Cplx(value)); }

    bool AddFunction(const std::string& name, FunctionPtr fn,
                     unsigned paramsAmount)
    { resolve(); return mF3->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParserC& sub)
    { resolve(); sub.resolve(); return mF3->AddFunction(name, *sub.mF3); }

    Cplx Eval(const Cplx* vars)
    { resolve(); return mF3->Eval(vars); }

    Cplx EvalC(const Cplx* vars)
    { resolve(); return mF3->EvalC(vars); }

    Cplx Eval2(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mF3->Eval2(Vars, Nbvar, results, NbStack, position,
                                   vStride, slotStride, slotOffset); }

    Cplx Eval4(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mF3->Eval4(Vars, Nbvar, results, NbStack, position,
                                   vStride, slotStride, slotOffset); }

    // Batched evaluation honoring the per-script batch mode
    // ("Eval2": true -> Eval2; default Eval4).
    Cplx EvalBatch(const Cplx* Vars, unsigned Nbvar, Cplx* results,
                   unsigned NbStack, int position = -1, unsigned vStride = 1,
                   unsigned slotStride = 0, unsigned slotOffset = 0)
    { return fp3switch::useEval2()
               ? Eval2(Vars, Nbvar, results, NbStack, position, vStride,
                       slotStride, slotOffset)
               : Eval4(Vars, Nbvar, results, NbStack, position, vStride,
                       slotStride, slotOffset); }

    void AllocateStackMemory(unsigned nbStack, int nbvar = 0)
    { resolve(); mF3->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<Cplx>* slotStore)
    { resolve(); mF3->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mF3->EvalError(); }

    fp3::ParseErrorType GetParseErrorType() const
    { resolve(); return mF3->GetParseErrorType(); }

    const char* ErrorMsg() const
    { resolve(); return mF3->ErrorMsg(); }

private:
    void resolve() const
    {
        if (!mResolved)
        {
            mF3 = new fp3::Parser<Cplx>();
            mResolved = true;
        }
    }

    void release()
    {
        delete mF3; mF3 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParserC& o) const
    {
        mF3 = new fp3::Parser<Cplx>(*o.mF3);
    }

    mutable bool mResolved;
    mutable fp3::Parser<Cplx>* mF3;
};

#endif // FP3_BRIDGE_H