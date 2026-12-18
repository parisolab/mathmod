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
|*  mathmodparser — a clean bytecode/VM rewrite of the MathMod fparser core.    *|
|*                                                                         *|
|*  Design goals:                                                          *|
|*   1. Full language compatibility with the MathMod expression dialect    *|
|*      (same grammar, same numeric semantics, same error codes/messages,  *|
|*      including its quirks: fp_truth = |x| >= 0.5, epsilon-tolerant      *|
|*      comparisons, custom pow/int/cbrt/asinh/..., the chained            *|
|*      comparison structure, psh() returning 1.0, ...).                   *|
|*   2. ONE program, ONE executor. Parse compiles directly to a flat       *|
|*      bytecode stream (no AST layer); the SAME virtual machine evaluates  *|
|*      scalars (a batch of one column) and batches. There is no second    *|
|*      evaluation path that can drift apart.                              *|
|*   3. Batch divergence without peel machinery: when a batched if() is    *|
|*      not uniform across columns, the columns are PARTITIONED into the    *|
|*      two branch groups; each group runs its branch to the end of the     *|
|*      enclosing program scope as one vectorized sub-batch and the results *|
|*      are merged back per column. One concept replaces resume/snapshot/   *|
|*      guard machinery entirely.                                           *|
|*   4. The compatibility facade (mmp::Parser) mirrors exactly the          *|
|*      expression-parser API subset that MathMod uses, behind the MPParser *|
|*      bridge.                                                             *|
\***************************************************************************/

#ifndef MMP_H
#define MMP_H

#include <string>
#include <vector>
#include <complex>
#include <cstdint>
#include <memory>

namespace mmp {

#ifdef MMP_COUNT_INSTR
// Instrumented builds only: executed-instruction counter for profiling.
void mmpInstrCountReset();
unsigned long long mmpInstrCount();
#endif

// ---------------------------------------------------------------------------
// Error enums — fixed names and numeric values (part of the stable protocol)
// (the application translates ParseErrorType 1:1 in pariso/commun.h).
// ---------------------------------------------------------------------------
enum ParseErrorType
{
    SYNTAX_ERROR=0, MISM_PARENTH, MISSING_PARENTH, EMPTY_PARENTH,
    EXPECT_OPERATOR, OUT_OF_MEMORY, UNEXPECTED_ERROR, INVALID_VARS,
    ILL_PARAMS_AMOUNT, PREMATURE_EOS, EXPECT_PARENTH_FUNC,
    UNKNOWN_IDENTIFIER,
    NO_FUNCTION_PARSED_YET,
    FP_NO_ERROR
};

enum EvalErrorType
{
    EVAL_ERROR=0,
    DIVISION_BY_ZERO,          // 1: x/0, x%0, reciprocal/pole functions
    COTAN_FUNCT_ERROR,         // 2: sqrt of a negative real (stable enum value)
    EXP_FUNCT_ERROR,           // 3: log domain, 0^(negative)
    ARC_TRIGONOMETRIC_FUNCT_ERROR, // 4: asin/acos/atanh domain
    IF_FUNCT_ERROR,            // 5: divergent if() in the aborting mode
    EVAL_NO_ERROR,             // 6
    VAR_OVERFLOW               // 7: psh()/get() slot index out of range
};

// Error message table (ErrorMsg()).
extern const char* const kParseErrorMessage[];

// ---------------------------------------------------------------------------
// Compatibility facade.
//
// Mirrors the subset of FunctionParserBase<T> that MathMod uses:
//   Parse / Eval / EvalC / AllocateStackMemory / SetSharedStackSave /
//   AddConstant / AddUnit / AddFunction (raw pointer or linked parser) /
//   ErrorMsg / GetParseErrorType / EvalError / epsilon / setEpsilon /
//   copy semantics / Eval2 / Eval4 batched evaluation.
// ---------------------------------------------------------------------------
template<typename T> struct ParserData;   // defined in mmp_internal.h

template<typename T>
class Parser
{
public:
    typedef T value_type;

    Parser();
    Parser(const Parser& other);
    Parser& operator=(const Parser& other);
    ~Parser();

    int Parse(const char* function, const std::string& vars,
              bool useDegrees = false);
    int Parse(const std::string& function, const std::string& vars,
              bool useDegrees = false);

    T Eval(const T* vars);
    // Complex evaluation. For complex parsers this is Eval(). MathMod only
    // calls EvalC on complex parsers; for real parsers the evaluation runs
    // over the real parts (best effort).
    std::complex<double> EvalC(const std::complex<double>* vars);

    // psh()/get() slot storage. Layout rules:
    //  - AllocateStackMemory(nbStack, nbvar) sizes the private storage to
    //    nbvar*nbStack elements.
    //  - SetSharedStackSave(points the slots at an external vector shared
    //    with other parsers of the same model); 0/unused = private.
    void AllocateStackMemory(unsigned nbStack, int nbvar = 0);
    void SetSharedStackSave(std::vector<T>* slots);

    bool AddConstant(const std::string& name, T value);
    bool AddUnit(const std::string& name, T value);
    typedef T (*FunctionPtr)(const T*);
    bool AddFunction(const std::string& name, FunctionPtr fn, unsigned params);
    bool AddFunction(const std::string& name, Parser& subParser);

    const char* ErrorMsg() const;
    ParseErrorType GetParseErrorType() const;
    int EvalError() const;

    static T epsilon();
    static void setEpsilon(T value);

    void ForceDeepCopy();

    // Number of variables of a successfully parsed function (the eval()
    // arity is this).
    unsigned variablesAmount() const;

    // ---- batched evaluation (Eval2/Eval4) ---------------------------------
    // Batch status protocol: success returns T(6) and leaves EvalError()==6;
    // EvalError()/status otherwise carries the error code
    // (0 generic, 1 div/mod/reciprocal, 2 sqrt, 3 log/pow, 4 asin/
    // acos/atanh, 5 if-divergence [Eval2 only], 7 slot overflow).
    // Vars layout: vStride==1 → point-major (Vars[e*Nbvar + v]);
    // vStride>1 → column-major (Vars[v*vStride + e]).
    // slotStride/slotOffset: layout of the psh()/get() slots inside the
    // (possibly shared) slot storage; 0 = own layout (slot*NbStack+element).
    T Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);
    // Divergence-tolerant batch evaluation: a non-uniform if() partitions
    // the columns into the two branch groups (each group runs its branch
    // vectorized to the end of the enclosing scope); results merge per
    // column. Same signature and status protocol as Eval2, except that a
    // divergent if() no longer aborts the batch (status 5 never occurs).
    T Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);

private:
    std::shared_ptr<ParserData<T> > m;

    void detach();
};

// Convenient aliases matching the class-name roles used by the app.
typedef Parser<double>                  RealParser;
typedef Parser<std::complex<double> >   ComplexParser;

} // namespace mmp

#endif // MMP_H