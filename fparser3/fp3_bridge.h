#ifndef FP3_BRIDGE_H
#define FP3_BRIDGE_H

// ---------------------------------------------------------------------------
// Engine switch between the legacy fparser and the fparser3 core.
//
// fparser3 is the DEFAULT engine (all mathmod calculations — viewer and
// ray tracer — run on it). Per-script opt-out: a model JSON object may
// carry the boolean key "LEGACY": true to run that script on the legacy
// fparser instead (A/B comparison). The batch-mode key "Eval2": true
// selects Eval2() over the default Eval4() at the batched call sites.
//
// The keys are read where the script JSON is ingested (drawingoptions)
// and where the ray-tracer scene is built (raytracerbridge). Parsers
// resolve their engine LAZILY, at first use (Parse/AddConstant/...), so
// the construction order relative to JSON ingestion does not matter.
//
// MPParser / MPParserC mirror the subset of the legacy FunctionParser /
// FunctionParser_cd API that MathMod uses, with identical signatures and
// return types (including the legacy enums), so existing call sites are
// unaffected apart from the declared type.
// ---------------------------------------------------------------------------

#include "../fparser/fparser.hh"
#include "fp3.h"

#include <complex>
#include <string>
#include <vector>

namespace fp3switch
{
    // Engine codes for the global per-script selection. Written on the
    // main thread while ingesting a script; read ( lazily ) by parsers.
    // Default: fparser3; "LEGACY": true opts a script back to the
    // legacy fparser (A/B comparison).
    enum EngineCode { ENG_LEGACY = 0, ENG_FP3 = 1 };

    inline constexpr int defaultEngine() { return (int)ENG_FP3; }

    inline int& engineCode() { static int v = defaultEngine(); return v; }
    inline void setEngine(int code) { engineCode() = code; }
    inline int engine() { return engineCode(); }

    // Per-script batch mode: which evaluator the batched call sites use —
    // Eval4 (divergence-tolerant, default) or Eval2 (legacy abort-on-
    // divergence semantics with the caller's scalar fallback). Applies to
    // whichever engine is active (legacy and fp3 both implement both).
    enum BatchMode { BATCH_EVAL4 = 0, BATCH_EVAL2 = 1 };

    inline constexpr int defaultBatchMode() { return (int)BATCH_EVAL4; }

    inline int& batchModeCode() { static int v = defaultBatchMode(); return v; }
    inline void setBatchMode(int mode) { batchModeCode() = mode; }
    inline int batchMode() { return batchModeCode(); }
    inline bool useEval2() { return batchModeCode() == (int)BATCH_EVAL2; }
}

// ---------------------------------------------------------------------------
// Real (double) parser switch.
// ---------------------------------------------------------------------------
class MPParser
{
public:
    MPParser()
        : mResolved(false), mLegacy(nullptr), mF3(nullptr) {}

    MPParser(const MPParser& o)
        : mResolved(false), mLegacy(nullptr), mF3(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParser& operator=(const MPParser& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mLegacy = nullptr; mF3 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParser() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mIsFp3 ? mF3->Parse(function, vars, useDegrees) : mLegacy->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mIsFp3 ? mF3->Parse(function, vars, useDegrees) : mLegacy->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mIsFp3 ? mF3->AddConstant(name, value) : mLegacy->AddConstant(name, value); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mIsFp3 ? mF3->AddUnit(name, value) : mLegacy->AddUnit(name, value); }

    bool AddFunction(const std::string& name,
                     FunctionParser::FunctionPtr fn, unsigned paramsAmount)
    { resolve(); return mIsFp3 ? mF3->AddFunction(name, fn, paramsAmount) : mLegacy->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParser& sub)
    {
        resolve(); sub.resolve();
        if (engineOf() != sub.engineOf()) return false;  // no cross-engine linking
        return mIsFp3 ? mF3->AddFunction(name, *sub.mF3)
                      : mLegacy->AddFunction(name, *sub.mLegacy);
    }

    double Eval(const double* vars)
    { resolve(); return mIsFp3 ? mF3->Eval(vars) : mLegacy->Eval(vars); }

    double Eval2(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mIsFp3 ? mF3->Eval2(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset) : mLegacy->Eval2(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset); }

    double Eval4(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mIsFp3 ? mF3->Eval4(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset) : mLegacy->Eval4(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset); }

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
    { resolve();
      if (mIsFp3) mF3->AllocateStackMemory(nbStack, nbvar);
      else mLegacy->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<double>* slotStore)
    { resolve();
      if (mIsFp3) mF3->SetSharedStackSave(slotStore);
      else mLegacy->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mIsFp3 ? mF3->EvalError() : mLegacy->EvalError(); }

    // Legacy enum type preserved (values identical in both engines).
    FunctionParser::ParseErrorType GetParseErrorType() const
    { resolve();
      return static_cast<FunctionParser::ParseErrorType>(
                 mIsFp3 ? (int)mF3->GetParseErrorType()
                        : (int)mLegacy->GetParseErrorType()); }

    const char* ErrorMsg() const
    { resolve(); return mIsFp3 ? mF3->ErrorMsg() : mLegacy->ErrorMsg(); }

private:
    int engineOf() const
    { return mIsFp3 ? (int)fp3switch::ENG_FP3 : (int)fp3switch::ENG_LEGACY; }

    void resolve() const
    {
        if (!mResolved)
        {
            const int eng = fp3switch::engine();
            mIsFp3 = (eng == fp3switch::ENG_FP3);
            if (mIsFp3)      mF3     = new fp3::Parser<double>();
            else             mLegacy = new FunctionParser();
            mResolved = true;
        }
    }

    void release()
    {
        delete mLegacy; mLegacy = nullptr;
        delete mF3;     mF3 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParser& o) const
    {
        if (mIsFp3)      mF3     = new fp3::Parser<double>(*o.mF3);
        else             mLegacy = new FunctionParser(*o.mLegacy);
    }

    mutable bool mResolved;
    mutable bool mIsFp3 = false;
    mutable FunctionParser* mLegacy;
    mutable fp3::Parser<double>* mF3;
};

// ---------------------------------------------------------------------------
// Complex parser switch (legacy FunctionParser_cd counterpart).
// ---------------------------------------------------------------------------
class MPParserC
{
public:
    typedef std::complex<double> Cplx;

    MPParserC()
        : mResolved(false), mLegacy(nullptr), mF3(nullptr) {}

    MPParserC(const MPParserC& o)
        : mResolved(false), mLegacy(nullptr), mF3(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParserC& operator=(const MPParserC& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mLegacy = nullptr; mF3 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParserC() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mIsFp3 ? mF3->Parse(function, vars, useDegrees) : mLegacy->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mIsFp3 ? mF3->Parse(function, vars, useDegrees) : mLegacy->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mIsFp3 ? mF3->AddConstant(name, Cplx(value)) : mLegacy->AddConstant(name, Cplx(value)); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mIsFp3 ? mF3->AddUnit(name, Cplx(value)) : mLegacy->AddUnit(name, Cplx(value)); }

    bool AddFunction(const std::string& name,
                     FunctionParser_cd::FunctionPtr fn, unsigned paramsAmount)
    { resolve(); return mIsFp3 ? mF3->AddFunction(name, fn, paramsAmount) : mLegacy->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParserC& sub)
    {
        resolve(); sub.resolve();
        if (engineOf() != sub.engineOf()) return false;  // no cross-engine linking
        return mIsFp3 ? mF3->AddFunction(name, *sub.mF3)
                      : mLegacy->AddFunction(name, *sub.mLegacy);
    }

    Cplx Eval(const Cplx* vars)
    { resolve(); return mIsFp3 ? mF3->Eval(vars) : mLegacy->Eval(vars); }

    Cplx EvalC(const Cplx* vars)
    { resolve(); return mIsFp3 ? mF3->EvalC(vars) : mLegacy->EvalC(vars); }

    Cplx Eval2(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mIsFp3 ? mF3->Eval2(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset) : mLegacy->Eval2(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset); }

    Cplx Eval4(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mIsFp3 ? mF3->Eval4(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset) : mLegacy->Eval4(Vars, Nbvar, results, NbStack, position, vStride, slotStride, slotOffset); }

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
    { resolve();
      if (mIsFp3) mF3->AllocateStackMemory(nbStack, nbvar);
      else mLegacy->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<Cplx>* slotStore)
    { resolve();
      if (mIsFp3) mF3->SetSharedStackSave(slotStore);
      else mLegacy->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mIsFp3 ? mF3->EvalError() : mLegacy->EvalError(); }

    FunctionParser::ParseErrorType GetParseErrorType() const
    { resolve();
      return static_cast<FunctionParser::ParseErrorType>(
                 mIsFp3 ? (int)mF3->GetParseErrorType()
                        : (int)mLegacy->GetParseErrorType()); }

    const char* ErrorMsg() const
    { resolve(); return mIsFp3 ? mF3->ErrorMsg() : mLegacy->ErrorMsg(); }

private:
    int engineOf() const
    { return mIsFp3 ? (int)fp3switch::ENG_FP3 : (int)fp3switch::ENG_LEGACY; }

    void resolve() const
    {
        if (!mResolved)
        {
            const int eng = fp3switch::engine();
            mIsFp3 = (eng == fp3switch::ENG_FP3);
            if (mIsFp3)      mF3     = new fp3::Parser<Cplx>();
            else             mLegacy = new FunctionParser_cd();
            mResolved = true;
        }
    }

    void release()
    {
        delete mLegacy; mLegacy = nullptr;
        delete mF3;     mF3 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParserC& o) const
    {
        if (mIsFp3)      mF3     = new fp3::Parser<Cplx>(*o.mF3);
        else             mLegacy = new FunctionParser_cd(*o.mLegacy);
    }

    mutable bool mResolved;
    mutable bool mIsFp3 = false;
    mutable FunctionParser_cd* mLegacy;
    mutable fp3::Parser<Cplx>* mF3;
};

#endif // FP3_BRIDGE_H