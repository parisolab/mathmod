#ifndef FP2_BRIDGE_H
#define FP2_BRIDGE_H

// ---------------------------------------------------------------------------
// Engine switch between the legacy fparser and the fparser2 core.
//
// Opt-in per script: a model JSON object may carry the boolean key "FP2"
//   { "Iso3D":   { ..., "FP2": true } }
//   { "Param3D": { ..., "FP2": true } }
// When set, every parser constructed for that script runs on fparser2
// instead of the legacy fparser, so the same script can be rendered and
// compared under both engines.
//
// The flag is set where the script JSON is ingested (drawingoptions) and
// where the ray-tracer scene is built (raytracerbridge). Parsers resolve
// their engine LAZILY, at first use (Parse/AddConstant/...), so the
// construction order relative to JSON ingestion does not matter.
//
// MPParser / MPParserC mirror the subset of the legacy FunctionParser /
// FunctionParser_cd API that MathMod uses, with identical signatures and
// return types (including the legacy enums), so existing call sites are
// unaffected apart from the declared type.
// ---------------------------------------------------------------------------

#include "../fparser/fparser.hh"
#include "fp2.h"

#include <complex>
#include <string>
#include <vector>

namespace fp2switch
{
    // Global per-script engine selection. Written on the main thread while
    // ingesting a script; read ( lazily ) by parsers. Default: legacy.
    inline bool& enabled() { static bool v = false; return v; }
    inline void setEnabled(bool on) { enabled() = on; }
    inline bool isEnabled() { return enabled(); }
}

// ---------------------------------------------------------------------------
// Real (double) parser switch.
// ---------------------------------------------------------------------------
class MPParser
{
public:
    MPParser()
        : mResolved(false), mLegacy(nullptr), mF2(nullptr) {}

    MPParser(const MPParser& o)
        : mResolved(false), mLegacy(nullptr), mF2(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParser& operator=(const MPParser& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mLegacy = nullptr; mF2 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParser() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mFp2() ? mF2->Parse(function, vars, useDegrees)
                               : mLegacy->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mFp2() ? mF2->Parse(function, vars, useDegrees)
                               : mLegacy->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mFp2() ? mF2->AddConstant(name, value)
                               : mLegacy->AddConstant(name, value); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mFp2() ? mF2->AddUnit(name, value)
                               : mLegacy->AddUnit(name, value); }

    bool AddFunction(const std::string& name,
                     FunctionParser::FunctionPtr fn, unsigned paramsAmount)
    { resolve(); return mFp2() ? mF2->AddFunction(name, fn, paramsAmount)
                               : mLegacy->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParser& sub)
    {
        resolve(); sub.resolve();
        if (mFp2() != sub.mFp2()) return false;   // no cross-engine linking
        return mFp2() ? mF2->AddFunction(name, *sub.mF2)
                      : mLegacy->AddFunction(name, *sub.mLegacy);
    }

    double Eval(const double* vars)
    { resolve(); return mFp2() ? mF2->Eval(vars) : mLegacy->Eval(vars); }

    double Eval2(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mFp2() ? mF2->Eval2(Vars, Nbvar, results, NbStack,
                                            position, vStride, slotStride, slotOffset)
                               : mLegacy->Eval2(Vars, Nbvar, results, NbStack,
                                                position, vStride, slotStride, slotOffset); }

    double Eval4(const double* Vars, unsigned Nbvar, double* results,
                 unsigned NbStack, int position = -1, unsigned vStride = 1,
                 unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mFp2() ? mF2->Eval4(Vars, Nbvar, results, NbStack,
                                            position, vStride, slotStride, slotOffset)
                               : mLegacy->Eval4(Vars, Nbvar, results, NbStack,
                                                position, vStride, slotStride, slotOffset); }

    void AllocateStackMemory(unsigned nbStack, int nbvar = 0)
    { resolve();
      if (mFp2()) mF2->AllocateStackMemory(nbStack, nbvar);
      else        mLegacy->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<double>* slotStore)
    { resolve();
      if (mFp2()) mF2->SetSharedStackSave(slotStore);
      else        mLegacy->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mFp2() ? mF2->EvalError() : mLegacy->EvalError(); }

    // Legacy enum type preserved (values identical in both engines).
    FunctionParser::ParseErrorType GetParseErrorType() const
    { resolve();
      return static_cast<FunctionParser::ParseErrorType>(
                 mFp2() ? mF2->GetParseErrorType() : mLegacy->GetParseErrorType()); }

    const char* ErrorMsg() const
    { resolve(); return mFp2() ? mF2->ErrorMsg() : mLegacy->ErrorMsg(); }

private:
    bool mFp2() const { return mIsFp2; }

    void resolve() const
    {
        if (!mResolved)
        {
            mIsFp2 = fp2switch::isEnabled();
            if (mIsFp2) mF2   = new fp2::Parser<double>();
            else        mLegacy = new FunctionParser();
            mResolved = true;
        }
    }

    void release()
    {
        delete mLegacy; mLegacy = nullptr;
        delete mF2;     mF2 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParser& o) const
    {
        if (mIsFp2) mF2 = new fp2::Parser<double>(*o.mF2);
        else        mLegacy = new FunctionParser(*o.mLegacy);
    }

    mutable bool mResolved;
    mutable bool mIsFp2 = false;
    mutable FunctionParser* mLegacy;
    mutable fp2::Parser<double>* mF2;
};

// ---------------------------------------------------------------------------
// Complex parser switch (legacy FunctionParser_cd counterpart).
// ---------------------------------------------------------------------------
class MPParserC
{
public:
    typedef std::complex<double> Cplx;

    MPParserC()
        : mResolved(false), mLegacy(nullptr), mF2(nullptr) {}

    MPParserC(const MPParserC& o)
        : mResolved(false), mLegacy(nullptr), mF2(nullptr)
    {
        if (o.mResolved) { resolve(); copyFrom(o); }
    }

    MPParserC& operator=(const MPParserC& o)
    {
        if (this != &o)
        {
            release();
            mResolved = false; mLegacy = nullptr; mF2 = nullptr;
            if (o.mResolved) { resolve(); copyFrom(o); }
        }
        return *this;
    }

    ~MPParserC() { release(); }

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mFp2() ? mF2->Parse(function, vars, useDegrees)
                               : mLegacy->Parse(function, vars, useDegrees); }

    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false)
    { resolve(); return mFp2() ? mF2->Parse(function, vars, useDegrees)
                               : mLegacy->Parse(function, vars, useDegrees); }

    bool AddConstant(const std::string& name, double value)
    { resolve(); return mFp2() ? mF2->AddConstant(name, Cplx(value))
                               : mLegacy->AddConstant(name, Cplx(value)); }

    bool AddUnit(const std::string& name, double value)
    { resolve(); return mFp2() ? mF2->AddUnit(name, Cplx(value))
                               : mLegacy->AddUnit(name, Cplx(value)); }

    bool AddFunction(const std::string& name,
                     FunctionParser_cd::FunctionPtr fn, unsigned paramsAmount)
    { resolve(); return mFp2() ? mF2->AddFunction(name, fn, paramsAmount)
                               : mLegacy->AddFunction(name, fn, paramsAmount); }

    bool AddFunction(const std::string& name, MPParserC& sub)
    {
        resolve(); sub.resolve();
        if (mFp2() != sub.mFp2()) return false;   // no cross-engine linking
        return mFp2() ? mF2->AddFunction(name, *sub.mF2)
                      : mLegacy->AddFunction(name, *sub.mLegacy);
    }

    Cplx Eval(const Cplx* vars)
    { resolve(); return mFp2() ? mF2->Eval(vars) : mLegacy->Eval(vars); }

    Cplx EvalC(const Cplx* vars)
    { resolve(); return mFp2() ? mF2->EvalC(vars) : mLegacy->EvalC(vars); }

    Cplx Eval2(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mFp2() ? mF2->Eval2(Vars, Nbvar, results, NbStack,
                                            position, vStride, slotStride, slotOffset)
                               : mLegacy->Eval2(Vars, Nbvar, results, NbStack,
                                                position, vStride, slotStride, slotOffset); }

    Cplx Eval4(const Cplx* Vars, unsigned Nbvar, Cplx* results,
               unsigned NbStack, int position = -1, unsigned vStride = 1,
               unsigned slotStride = 0, unsigned slotOffset = 0)
    { resolve(); return mFp2() ? mF2->Eval4(Vars, Nbvar, results, NbStack,
                                            position, vStride, slotStride, slotOffset)
                               : mLegacy->Eval4(Vars, Nbvar, results, NbStack,
                                                position, vStride, slotStride, slotOffset); }

    void AllocateStackMemory(unsigned nbStack, int nbvar = 0)
    { resolve();
      if (mFp2()) mF2->AllocateStackMemory(nbStack, nbvar);
      else        mLegacy->AllocateStackMemory(nbStack, nbvar); }

    void SetSharedStackSave(std::vector<Cplx>* slotStore)
    { resolve();
      if (mFp2()) mF2->SetSharedStackSave(slotStore);
      else        mLegacy->SetSharedStackSave(slotStore); }

    int EvalError() const
    { resolve(); return mFp2() ? mF2->EvalError() : mLegacy->EvalError(); }

    FunctionParser::ParseErrorType GetParseErrorType() const
    { resolve();
      return static_cast<FunctionParser::ParseErrorType>(
                 mFp2() ? mF2->GetParseErrorType() : mLegacy->GetParseErrorType()); }

    const char* ErrorMsg() const
    { resolve(); return mFp2() ? mF2->ErrorMsg() : mLegacy->ErrorMsg(); }

private:
    bool mFp2() const { return mIsFp2; }

    void resolve() const
    {
        if (!mResolved)
        {
            mIsFp2 = fp2switch::isEnabled();
            if (mIsFp2) mF2   = new fp2::Parser<Cplx>();
            else        mLegacy = new FunctionParser_cd();
            mResolved = true;
        }
    }

    void release()
    {
        delete mLegacy; mLegacy = nullptr;
        delete mF2;     mF2 = nullptr;
        mResolved = false;
    }

    void copyFrom(const MPParserC& o) const
    {
        if (mIsFp2) mF2 = new fp2::Parser<Cplx>(*o.mF2);
        else        mLegacy = new FunctionParser_cd(*o.mLegacy);
    }

    mutable bool mResolved;
    mutable bool mIsFp2 = false;
    mutable FunctionParser_cd* mLegacy;
    mutable fp2::Parser<Cplx>* mF2;
};

#endif // FP2_BRIDGE_H