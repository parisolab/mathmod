/***************************************************************************\
|* Function Parser for C++ v4.5.2                                          *|
|*-------------------------------------------------------------------------*|
|* Copyright: Juha Nieminen, Joel Yliluoma                                 *|
|*                                                                         *|
|* This library is distributed under the terms of the                      *|
|* GNU Lesser General Public License version 3.                            *|
|* (See lgpl.txt and gpl.txt for the license text.)                        *|
\***************************************************************************/

#ifndef ONCE_FPARSER_H_
#define ONCE_FPARSER_H_

#include <string>
#include <vector>
#include <complex>
#ifdef FUNCTIONPARSER_SUPPORT_DEBUGGING
#include <iostream>
#endif

#ifdef _MSC_VER
// Visual Studio's warning about missing definitions for the explicit
// FunctionParserBase instantiations is irrelevant here.
#pragma warning(disable : 4661)
#endif

namespace FPoptimizer_CodeTree { template<typename Value_t> class CodeTree; }

template<typename Value_t>
class FunctionParserBase
{
 public:
    enum ParseErrorType
    {
        SYNTAX_ERROR=0, MISM_PARENTH, MISSING_PARENTH, EMPTY_PARENTH,
        EXPECT_OPERATOR, OUT_OF_MEMORY, UNEXPECTED_ERROR, INVALID_VARS,
        ILL_PARAMS_AMOUNT, PREMATURE_EOS, EXPECT_PARENTH_FUNC,
        UNKNOWN_IDENTIFIER,
        NO_FUNCTION_PARSED_YET,
        FP_NO_ERROR
    };
    // Any modification to this enum must be translated to the same enum in commun.h
    enum EvalErrorType
    {
        EVAL_ERROR=0,
        DIVISION_BY_ZERO,
        COTAN_FUNCT_ERROR,
        EXP_FUNCT_ERROR,
        ARC_TRIGONOMETRIC_FUNCT_ERROR,
        IF_FUNCT_ERROR,
        EVAL_NO_ERROR,
        VAR_OVERFLOW
    };

    typedef Value_t value_type;


    int Parse(const char* Function, const std::string& Vars,
              bool useDegrees = false);
    int Parse(const std::string& Function, const std::string& Vars,
              bool useDegrees = false);

    void setDelimiterChar(char);

    static Value_t epsilon();
    static void setEpsilon(Value_t);

    const char* ErrorMsg() const;
    ParseErrorType GetParseErrorType() const;

    Value_t Eval(const Value_t* Vars);
    std::complex<double> EvalC(const std::complex<double>* );
    void AllocateStackMemory( unsigned int, int nbvar=0);
    // Point the psh()/get() slots of this parser at a storage vector
    // shared with other parsers (typically the linked parsers of one
    // model), so that a function can read slots written by its caller.
    // The vector must be sized like AllocateStackMemory sizes the
    // private storage: nbvar*NbStack elements (slot stride NbStack in
    // batch Eval2). Pass 0 to go back to the private per-parser slots.
    void SetSharedStackSave(std::vector<Value_t>* slots);
    // vStride: stride of Vars for the variable index. Top-level callers use
    // point-major Vars (Vars[e*Nbvar + v]) and the default vStride=1;
    // cPCall sub-parser calls use Vars[v*NbStack + e] with vStride=NbStack.
    // slotStride/slotOffset: layout of the psh()/get() slots inside
    // StackSave. 0 (default) = own layout (slot*NbStack+element); a sub-run
    // of a tiled batch passes its parent's stride and base so that all
    // parsers of the call chain index shared slots consistently.
    Value_t Eval2(const Value_t* Vars, unsigned Nbvar, Value_t* results, unsigned, int position=-1, unsigned vStride=1, unsigned slotStride=0, unsigned slotOffset=0);
    // Divergence-tolerant batch evaluation (same signature as Eval2).
    // Unlike Eval2, a non-uniform if() no longer aborts the whole batch
    // (IF_FUNCT_ERROR -> scalar fallback): the elements taking the false
    // branch are peeled to scalar evaluation (each exactly once, whole-
    // function restart, with the batch's shared-slot state saved and
    // restored around them so the sequential psh()/get() semantics are
    // preserved), and the batch continues vectorized down the true branch.
    // Their scalar results override the batch write-back at the end.
    //
    // Intended for distance-estimator style fields with an early-terminate
    // branch (most samples terminate cheaply and stay vectorized, while the
    // minority of deep recursive samples peel to scalar).
    //
    // Performance caveat (measured on Indra): fields whose RECURSIVE branch
    // dominates (most samples recurse deeply — e.g. Indra recurses for
    // 62-63 of 64 batch elements) gain nothing: peeling them to single-element
    // runs costs about the scalar fallback plus bookkeeping, so such renders
    // are slightly SLOWER with this mode on. Leave the opt-in off for those;
    // the win case is a terminate-majority field where the cheap samples
    // outnumber the recursive ones.
    //
    // Limitations (documented, verified on Indra/Mandelbulb):
    // - the true branch must not raise evaluation errors on the inert data
    //   of the peeled columns (pure-arithmetic terminate branches are fine);
    // - a slot written by a peeled evaluation and later read by another
    //   parser after the call returns keeps the batch-state value, not the
    //   peeled-run value (DE-style models don't rely on this).
    Value_t Eval3(const Value_t* Vars, unsigned Nbvar, Value_t* results, unsigned, int position=-1, unsigned vStride=1, unsigned slotStride=0, unsigned slotOffset=0);
    // True recursion vectorization (same signature as Eval2). Built on the
    // Eval3 structure (the batch continues down the terminate branch; the
    // recursive columns are parked), but the recursive group runs as ONE
    // vectorized sub-batch instead of per-element scalar runs. A sub-batch
    // carries a composed colMap so its psh()/get() touch the parent's exact
    // shared-slot entries; its own divergent if() dispatches a further
    // sub-batch, so every recursion level stays vectorized over the still-
    // recursing subset. This is the only mode that can beat the scalar cost
    // on recursion-dominant fields (e.g. Indra, where 62-63 of 64 elements
    // recurse); Eval3 cannot help there. Opt-in per script via the ray
    // tracer (Iso3D["RTEval4"]).
    //
    // Limitations: same true-branch inert-data and post-call slot-visibility
    // caveats as Eval3; a function with a long pre-if() prefix re-executes
    // that prefix at every recursion level (fine for DE-style bodies whose
    // if() comes first).
    Value_t Eval4(const Value_t* Vars, unsigned Nbvar, Value_t* results, unsigned, int position=-1, unsigned vStride=1, unsigned slotStride=0, unsigned slotOffset=0);
    // Internal engine behind Eval2/Eval3/Eval4. colMap (null = identity):
    // when non-null the run is a single-tile segment sub-batch whose
    // psh()/get() slot column is colMap[Nbval] (absolute, parent-relative);
    // segmentMode enables the vectorized recursive-group dispatch at cIf.
    // Not part of the stable API.
    Value_t Eval2Run(const Value_t* Vars, unsigned NbVar, Value_t* results, unsigned NbStack, int SP, unsigned vStride, unsigned slotStride, unsigned slotOffset, bool divergence, const int* colMap = nullptr, bool segmentMode = false);
    int EvalError() const;

    bool AddConstant(const std::string& name, Value_t value);
    bool AddUnit(const std::string& name, Value_t value);

    typedef Value_t (*FunctionPtr)(const Value_t*);

    bool AddFunction(const std::string& name,
                     FunctionPtr, unsigned paramsAmount);
    bool AddFunction(const std::string& name, FunctionParserBase&);

    class FunctionWrapper;

    template<typename DerivedWrapper>
    bool AddFunctionWrapper(const std::string& name, const DerivedWrapper&,
                            unsigned paramsAmount);

    FunctionWrapper* GetFunctionWrapper(const std::string& name);

    bool RemoveIdentifier(const std::string& name);

    void Optimize();


    int ParseAndDeduceVariables(const std::string& function,
                                int* amountOfVariablesFound = nullptr,
                                bool useDegrees = false);
    int ParseAndDeduceVariables(const std::string& function,
                                std::string& resultVarString,
                                int* amountOfVariablesFound = nullptr,
                                bool useDegrees = false);
    int ParseAndDeduceVariables(const std::string& function,
                                std::vector<std::string>& resultVars,
                                bool useDegrees = false);


    FunctionParserBase();
    ~FunctionParserBase();

    // Copy constructor and assignment operator (implemented using the
    // copy-on-write technique for efficiency):
    FunctionParserBase(const FunctionParserBase&);
    FunctionParserBase& operator=(const FunctionParserBase&);


    void ForceDeepCopy();



#ifdef FUNCTIONPARSER_SUPPORT_DEBUGGING
    // For debugging purposes only.
    // Performs no sanity checks or anything. If the values are wrong, the
    // library will crash. Do not use unless you know what you are doing.
    void InjectRawByteCode(const unsigned* bytecode, unsigned bytecodeAmount,
                           const Value_t* immed, unsigned immedAmount,
                           unsigned stackSize);

    void PrintByteCode(std::ostream& dest, bool showExpression = true) const;
#endif



//========================================================================
 protected:
//========================================================================
    // A derived class can implement its own evaluation logic by using
    // the parser data (found in fptypes.hh).
    struct Data;
    Data* getParserData();


//========================================================================
 public:
//========================================================================

    friend class FPoptimizer_CodeTree::CodeTree<Value_t>;

// Private data:
// ------------
    Data* mData;
    unsigned mStackPtr;


// Private methods:
// ---------------
    void CopyOnWrite();
    void CopyOnWrite2();
    bool CheckRecursiveLinking(const FunctionParserBase*) const;
    bool NameExists(const char*, unsigned);
    bool ParseVariables(const std::string&);
    int ParseFunction(const char*, bool);
    const char* SetErrorType(ParseErrorType, const char*);

    void AddFunctionOpcode(unsigned);
    void AddImmedOpcode(Value_t v);
    void incStackPtr();
    void CompilePowi(long);
    bool TryCompilePowi(Value_t);

    const char* CompileIf(const char*);
    const char* CompileFunctionParams(const char*, unsigned);
    const char* CompileElement(const char*);
    const char* CompilePossibleUnit(const char*);
    const char* CompilePow(const char*);
    const char* CompileUnaryMinus(const char*);
    const char* CompileMult(const char*);
    const char* CompileAddition(const char*);
    const char* CompileComparison(const char*);
    const char* CompileAnd(const char*);
    const char* CompileExpression(const char*);
    inline const char* CompileFunction(const char*, unsigned);
    inline const char* CompileParenthesis(const char*);
    inline const char* CompileLiteral(const char*);
    template<bool SetFlag>
    inline void PushOpcodeParam(unsigned);
    template<bool SetFlag>
    inline void PutOpcodeParamAt(unsigned, unsigned offset);
    const char* Compile(const char*);

    bool addFunctionWrapperPtr(const std::string&, FunctionWrapper*, unsigned);
    static void incFuncWrapperRefCount(FunctionWrapper*);
    static unsigned decFuncWrapperRefCount(FunctionWrapper*);

protected:
    // Parsing utility functions
    static std::pair<const char*, Value_t> ParseLiteral(const char*);
    static unsigned ParseIdentifier(const char*);
};

class FunctionParser: public FunctionParserBase<double> {};
class FunctionParser_f: public FunctionParserBase<float> {};
class FunctionParser_ld: public FunctionParserBase<long double> {};
class FunctionParser_li: public FunctionParserBase<long> {};

#include <complex>
class FunctionParser_cd: public FunctionParserBase<std::complex<double> > {};
class FunctionParser_cf: public FunctionParserBase<std::complex<float> > {};
class FunctionParser_cld: public FunctionParserBase<std::complex<long double> > {};



template<typename Value_t>
class FunctionParserBase<Value_t>::FunctionWrapper
{
    unsigned mReferenceCount;
    friend class FunctionParserBase<Value_t>;

 public:
    FunctionWrapper(): mReferenceCount(1) {}
    FunctionWrapper(const FunctionWrapper&): mReferenceCount(1) {}
    virtual ~FunctionWrapper() {}
    FunctionWrapper& operator=(const FunctionWrapper&) { return *this; }

    virtual Value_t callFunction(const Value_t*) = 0;
};

template<typename Value_t>
template<typename DerivedWrapper>
bool FunctionParserBase<Value_t>::AddFunctionWrapper
(const std::string& name, const DerivedWrapper& wrapper, unsigned paramsAmount)
{
    return addFunctionWrapperPtr
        (name, new DerivedWrapper(wrapper), paramsAmount);
}

extern template class FunctionParserBase<double>; // explicit instantiation declaration

#endif
