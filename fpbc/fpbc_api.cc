/***************************************************************************\
|*  fpbc — compatibility facade: the Parser<T> class over the flat         *|
|*  bytecode program. Mirrors the legacy FunctionParserBase<T> API subset   *|
|*  MathMod uses (same names, error values and semantics as fparser2's      *|
|*  facade), but there is no AST: Parse compiles once into a flat program   *|
|*  that both execution engines run.                                        *|
\***************************************************************************/

#include "fpbc_internal.h"
#include "fpbc_ops.h"

#include <cstring>
#include <set>

namespace fpbc {

// ---------------------------------------------------------------------------
// (kParseErrorMessage and kBuiltinTable are defined in fpbc_compile.cc.)
// ---------------------------------------------------------------------------
// Copy semantics. The facade is copy-on-write shared like the legacy Data
// refcount; a deep copy duplicates all name tables and program state (the
// bytecode program itself — no arena, no AST).
// ---------------------------------------------------------------------------
template<typename T>
static void fbCopyData(const ParserData<T>& s, ParserData<T>& t)
{
    t.parseErrorType = s.parseErrorType;
    t.evalErrorType  = s.evalErrorType;
    t.useDegrees     = s.useDegrees;
    t.errorLocation  = s.errorLocation;
    t.src            = s.src;
    t.varNames       = s.varNames;
    t.constants      = s.constants;
    t.units          = s.units;
    t.rawFuncs       = s.rawFuncs;
    t.subFuncs       = s.subFuncs;
    t.inlineVarNames = s.inlineVarNames;
    t.program        = s.program;
    t.varCount       = s.varCount;
    t.ownSlots       = s.ownSlots;
    t.sharedSlots    = s.sharedSlots;
}

// Legacy CheckRecursiveLinking: does `from` transitively link to `target`?
template<typename T>
static bool fbLinksBack(const ParserData<T>* from,
                        const ParserData<T>* target,
                        std::set<const ParserData<T>* >& seen)
{
    for (auto& s : from->subFuncs)
    {
        if (s.data == target) return true;
        if (seen.insert(s.data).second
            && fbLinksBack(s.data, target, seen))
            return true;
    }
    return false;
}

// Legacy ParseVariables: comma-separated identifier list. Rejects builtin
// names and any clash with the existing name tables (var redefinition and
// type changes fail, legacy addNewNameData).
template<typename T>
static bool fbParseVariables(ParserData<T>& d, const std::string& vars)
{
    d.varNames.clear();
    {
        unsigned nCommas = 0;
        for (const char* q = vars.c_str(); *q; ++q)
            if (*q == ',') ++nCommas;
        d.varNames.reserve(nCommas + 1);
    }
    const char* beginPtr = vars.c_str();
    const char* finalPtr = beginPtr + vars.size();
    while (beginPtr < finalPtr)
    {
        fbSkipSpace(beginPtr);
        std::string name;
        const unsigned nameLength = fbReadIdent(beginPtr, name);
        if (nameLength == 0
            || builtinIndexOf<T>(name.c_str(), nameLength) != BUILTIN_AMOUNT)
            return false;
        const char* endPtr = beginPtr + nameLength;
        fbSkipSpace(endPtr);
        if (endPtr != finalPtr && *endPtr != ',') return false;
        if (d.findVar(name) >= 0 || d.findConst(name) != nullptr
            || d.findUnit(name) != nullptr || d.findRawFunc(name) >= 0
            || d.findSubFunc(name) >= 0)
            return false;
        d.varNames.push_back(name);
        beginPtr = endPtr + 1;   // skip the comma
    }
    d.varCount = (unsigned)d.varNames.size();
    return true;
}

// ---------------------------------------------------------------------------
// Parser<T> facade.
// ---------------------------------------------------------------------------
template<typename T> Parser<T>::Parser()
    : m(new ParserData<T>())
{
}

template<typename T>
Parser<T>::Parser(const Parser<T>& other)
    : m(other.m)          // copy-on-write share, like the legacy Data refcount
{
}

template<typename T>
Parser<T>& Parser<T>::operator=(const Parser<T>& other)
{
    if (this != &other)
    {
        std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
        fbCopyData(*other.m, *nd);
        m = nd;
    }
    return *this;
}

template<typename T> Parser<T>::~Parser() = default;

template<typename T>
void Parser<T>::detach()
{
    if (m && m.use_count() > 1)
    {
        std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
        fbCopyData(*m, *nd);
        m = nd;
    }
}

template<typename T>
void Parser<T>::ForceDeepCopy()
{
    std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
    fbCopyData(*m, *nd);
    m = nd;
}

template<typename T>
int Parser<T>::Parse(const char* function, const std::string& vars,
                     bool useDegrees)
{
    detach();
    bool varsOk;
    FPBC_PROF_TAP(0, varsOk = fbParseVariables(*m, vars));
    if (!varsOk)
    {
        m->parseErrorType = INVALID_VARS;
        return (int)std::strlen(function);
    }

    // Legacy ParseFunction:
    m->useDegrees = useDegrees;
    m->parseErrorType = FP_NO_ERROR;
    m->inlineVarNames.clear();
    m->src.assign(function, std::strlen(function));

    bool ok;
    FPBC_PROF_TAP(1, ok = fpbcCompile(*m));   // nested tap: compile inside Parse
    if (!ok)
        return (int)(m->errorLocation - function);
    return -1;   // legacy success code
}

template<typename T>
int Parser<T>::Parse(const std::string& function, const std::string& vars,
                     bool useDegrees)
{
    return Parse(function.c_str(), vars, useDegrees);
}

template<typename T>
T Parser<T>::Eval(const T* vars)
{
    if (m->parseErrorType != FP_NO_ERROR) return T(0);
    return fpbcScalarEval(*m, vars);
}

template<typename T>
std::complex<double> Parser<T>::EvalC(const std::complex<double>* vars)
{
    if (m->parseErrorType != FP_NO_ERROR) return std::complex<double>(0.0);
    if constexpr (FbIsComplex<T>::value)
    {
        return Eval(vars);
    }
    else
    {
        // The legacy EvalC re-ran a real parser's bytecode over a complex
        // stack; MathMod only calls EvalC on complex parsers. Best effort
        // for real parsers: evaluate over the real parts.
        std::vector<T> rv(m->varCount);
        for (unsigned i = 0; i < m->varCount; ++i)
            rv[i] = T(vars[i].real());
        return (double)fpbcScalarEval(*m, rv.data());
    }
}

template<typename T>
void Parser<T>::AllocateStackMemory(unsigned nbStack, int nbvar)
{
    // Legacy: mStackSave.resize(nbvar * nbStack).
    m->ownSlots.resize((size_t)nbStack * (size_t)(nbvar < 0 ? 0 : nbvar));
}

template<typename T>
void Parser<T>::SetSharedStackSave(std::vector<T>* slots)
{
    m->sharedSlots = slots;    // legacy: no copy-on-write here either
}

// AddConstant/AddUnit with an existing name REPLACE the entry in place and
// recompile (the bytecode bakes values at compile time, whereas the legacy
// engine read constants through pointers — recompiling preserves that).
template<typename T>
bool Parser<T>::AddConstant(const std::string& name, T value)
{
    if (!fbNameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;                       // var clash
    if (m->findUnit(name) || m->findRawFunc(name) >= 0
        || m->findSubFunc(name) >= 0) return false;                // type clash
    const T* existing = m->findConst(name);
    if (existing)
    {
        *const_cast<T*>(existing) = value;
        fpbcRecompile(*m);
        return true;
    }
    m->constants.push_back(std::make_pair(name, value));
    if (m->parseErrorType == FP_NO_ERROR) fpbcRecompile(*m);
    return true;
}

template<typename T>
bool Parser<T>::AddUnit(const std::string& name, T value)
{
    if (!fbNameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findRawFunc(name) >= 0
        || m->findSubFunc(name) >= 0) return false;
    const T* existing = m->findUnit(name);
    if (existing)
    {
        *const_cast<T*>(existing) = value;
        fpbcRecompile(*m);
        return true;
    }
    m->units.push_back(std::make_pair(name, value));
    if (m->parseErrorType == FP_NO_ERROR) fpbcRecompile(*m);
    return true;
}

// Raw C-function registration: the fn pointer is read at RUNTIME by
// OP_RAWCALL, so replacing an entry needs no recompile.
template<typename T>
bool Parser<T>::AddFunction(const std::string& name, FunctionPtr fn,
                            unsigned params)
{
    if (!fbNameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findUnit(name)
        || m->findSubFunc(name) >= 0) return false;
    int ri = m->findRawFunc(name);
    RawEntry e; e.name = name; e.params = params; e.fn = (const void*)fn;
    if (ri >= 0) { m->rawFuncs[ri] = e; return true; }
    m->rawFuncs.push_back(e);
    if (m->parseErrorType == FP_NO_ERROR) fpbcRecompile(*m);
    return true;
}

template<typename T>
bool Parser<T>::AddFunction(const std::string& name, Parser<T>& subParser)
{
    if (!fbNameIsIdent(name)) return false;
    if (subParser.m == m) return false;                 // direct self-link
    std::set<const ParserData<T>* > seen;
    if (fbLinksBack(subParser.m.get(), m.get(), seen)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findUnit(name)
        || m->findRawFunc(name) >= 0) return false;
    typename ParserData<T>::SubEntry e;
    e.name = name;
    e.params = subParser.m->varCount;    // captured at add time (legacy)
    e.data = subParser.m.get();
    int si = m->findSubFunc(name);
    if (si >= 0) { m->subFuncs[si] = e; return true; }
    m->subFuncs.push_back(e);
    if (m->parseErrorType == FP_NO_ERROR) fpbcRecompile(*m);
    return true;
}

template<typename T>
const char* Parser<T>::ErrorMsg() const
{
    return kParseErrorMessage[m->parseErrorType];
}

template<typename T>
ParseErrorType Parser<T>::GetParseErrorType() const
{
    return (ParseErrorType)m->parseErrorType;
}

template<typename T>
int Parser<T>::EvalError() const
{
    return m->evalErrorType;
}

template<typename T>
T Parser<T>::epsilon()
{
    if constexpr (FbIsComplex<T>::value) return (T)ops::epsilonC();
    else                                  return ops::epsilonD();
}

template<typename T>
void Parser<T>::setEpsilon(T value)
{
    if constexpr (FbIsComplex<T>::value) ops::epsilonC() = value;
    else                                  ops::epsilonD() = (double)value;
}

template<typename T>
unsigned Parser<T>::variablesAmount() const
{
    return m->varCount;
}

// ---- Batched evaluation ----------------------------------------------------

template<typename T>
T Parser<T>::Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride, unsigned slotStride,
                   unsigned slotOffset)
{
    (void)position;   // legacy SP entry point; -1 in all app usage
    // Persistent per-thread arena: chunks stay allocated and cache-warm
    // across calls (reset() reuses them).
    thread_local Arena<T> tlsArena;
    tlsArena.reset();
    return fpbcRunVM(*m, Vars, Nbvar, results, NbStack, vStride,
                     slotStride, slotOffset, false, nullptr,
                     nullptr, 0, tlsArena);
}

template<typename T>
T Parser<T>::Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride, unsigned slotStride,
                   unsigned slotOffset)
{
    (void)position;
    thread_local Arena<T> tlsArena;
    tlsArena.reset();
    return fpbcRunVM(*m, Vars, Nbvar, results, NbStack, vStride,
                     slotStride, slotOffset, true, nullptr,
                     nullptr, 0, tlsArena);
}

template<typename T>
T Parser<T>::Eval2Run(const T* Vars, unsigned NbVar, T* results, unsigned NbStack,
                      int SP, unsigned vStride, unsigned slotStride,
                      unsigned slotOffset, bool divergence, const int* colMap)
{
    (void)SP;
    std::vector<int> cm;
    const std::vector<int>* pcm = nullptr;
    if (colMap) { cm.assign(colMap, colMap + NbStack); pcm = &cm; }
    thread_local Arena<T> tlsArena;
    tlsArena.reset();
    return fpbcRunVM(*m, Vars, NbVar, results, NbStack, vStride,
                     slotStride, slotOffset, divergence, pcm,
                     nullptr, 0, tlsArena);
}

// ---------------------------------------------------------------------------
// Explicit instantiations.
// ---------------------------------------------------------------------------
template class Parser<double>;
template class Parser<std::complex<double> >;

} // namespace fpbc