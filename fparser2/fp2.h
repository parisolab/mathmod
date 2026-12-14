/***************************************************************************\
|*  fparser2 — a clean-room rewrite of the MathMod fparser core.           *|
|*                                                                         *|
|*  Design goals:                                                          *|
|*   1. Full language compatibility with the MathMod dialect of fparser    *|
|*      (same grammar, same numeric semantics, same error codes/messages,  *|
|*      including the legacy quirks: fp_truth = |x| >= 0.5, epsilon-       *|
|*      tolerant comparisons, custom pow/int/cbrt/asinh/..., the chained   *|
|*      comparison structure, psh() returning 1.0, ...).                   *|
|*   2. An extensible core: parse -> immutable AST -> pluggable evaluator  *|
|*      policies. New syntax = parser rule + node kind; new function =     *|
|*      table entry; new evaluation strategy (scalar / tiled batch /       *|
|*      vectorized recursion dispatch / SIMD / threaded) = a policy over    *|
|*      the same AST, with explicit context objects (variables, slots,     *|
|*      recursion host, error sink) instead of state woven into one VM     *|
|*      loop.                                                              *|
|*   3. A compatibility facade (fp2::Parser) mirroring the subset of the    *|
|*      legacy FunctionParserBase API that MathMod uses, so the application *|
|*      can migrate incrementally.                                         *|
|*                                                                         *|
|*  Phase 1 (this increment): scalar Parse/Eval/EvalC, slots, shared slot  *|
|*  storage, linked sub-parsers, raw C functions, constants, units,        *|
|*  inline variables, degree mode, full error compatibility.               *|
|*  Phase 2 (next): batched evaluation (Eval2/Eval4-compatible) as an      *|
|*  additional evaluator policy over the same AST.                         *|
\***************************************************************************/

#ifndef FP2_H
#define FP2_H

#include <string>
#include <vector>
#include <complex>
#include <cstdint>
#include <memory>

namespace fp2 {

// ---------------------------------------------------------------------------
// Error enums — identical names and values to the legacy fparser enums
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
    DIVISION_BY_ZERO,          // 1: x/0, x%0, cot/csc/sec/coth/sech/csch poles
    COTAN_FUNCT_ERROR,         // 2: (legacy name) sqrt of a negative real
    EXP_FUNCT_ERROR,           // 3: log domain, 0^(negative)
    ARC_TRIGONOMETRIC_FUNCT_ERROR, // 4: asin/acos/atanh domain
    IF_FUNCT_ERROR,            // 5: (batch mode) divergent if()
    EVAL_NO_ERROR,             // 6
    VAR_OVERFLOW               // 7: psh()/get() slot index out of range
};

// Exact legacy error message table (ErrorMsg()).
extern const char* const kParseErrorMessage[];

// ---------------------------------------------------------------------------
// Built-in function table.
// ---------------------------------------------------------------------------
enum BuiltinId : uint16_t
{
    B_ABS, B_ACOS, B_ACOSH, B_ARG, B_ASIN, B_ASINH, B_ATAN, B_ATAN2,
    B_ATANH, B_CBRT, B_CEIL, B_CONJ, B_COS, B_COSH, B_COT, B_CSC,
    B_EXP, B_EXP2, B_FLOOR, B_GET, B_HYPOT, B_IF, B_IMAG, B_INT,
    B_LOG, B_LOG10, B_LOG2, B_MAX, B_MIN, B_POLAR, B_POW, B_PSH,
    B_REAL, B_SEC, B_SIN, B_SINH, B_SQRT, B_TAN, B_TANH, B_TRUNC,
    B_COTH, B_CSCH, B_ERF, B_ROUND, B_SECH, B_SIGN, B_EVAL,
    BUILTIN_AMOUNT
};

struct BuiltinDef
{
    const char* name;
    uint8_t     params;   // 0 = special (if/eval: arity resolved elsewhere)
    uint8_t     flags;    // bit masks below
};

enum BuiltinFlags
{
    BF_ANGLE_IN  = 0x02,  // last argument is an angle (degrees -> radians
                          // when the parser runs in degree mode)
    BF_ANGLE_OUT = 0x04,  // result is an angle (radians -> degrees in
                          // degree mode)
    BF_COMPLEX_ONLY = 0x10 // only registered for complex Value_t (for real
                           // parsers the name falls back to a plain
                           // identifier, exactly like the legacy library)
};

// The table is defined in fp2_parse.cc (order mirrors the legacy
// FUNCTIONPARSERTYPES::Functions[] array).
extern const BuiltinDef kBuiltins[];

// Index of a builtin name for value type T, or BUILTIN_AMOUNT if absent.
// Complex-only entries are hidden for real value types (legacy behaviour:
// the name then falls back to being a plain identifier).
template<typename T> unsigned builtinIndexOf(const char* name, unsigned len);

// ---------------------------------------------------------------------------
// AST.
//
// The parser produces an immutable tree of Node values kept in a per-parse
// arena. Node kinds cover the whole dialect; the evaluator is a pure
// function of (node, context).
// ---------------------------------------------------------------------------
enum NodeKind : uint8_t
{
    NK_LIT,        // lit
    NK_VAR,        // aux = variable index
    NK_CONST,      // lit (constant folded at parse time)
    NK_INLINE,     // aux = inline-variable index (value captured by NK_LET)
    NK_NEG,        // k0
    NK_NOT,        // k0
    NK_BIN,        // aux = BinOp, k0/k1
    NK_FUNC,       // aux = BuiltinId, kids = arguments
    NK_IF,         // k0 = cond, k1 = then, k2 = else (lazy)
    NK_PSH,        // k0 = slot index expr, k1 = value expr; returns 1.0
    NK_GET,        // k0 = slot index expr
    NK_EVAL,       // kids = arguments; recursive call (recursion host)
    NK_RAWCALL,    // aux = raw C function index, kids = arguments
    NK_SUBCALL,    // aux = linked sub-parser index, kids = arguments
    NK_LET         // k0 = value expr, k1 = body; binds inline variable
};

enum BinOp : uint8_t
{
    BO_ADD, BO_SUB, BO_MUL, BO_DIV, BO_MOD, BO_POW,
    BO_EQ, BO_NE, BO_LT, BO_LE, BO_GT, BO_GE,
    BO_AND, BO_OR
};

// ---------------------------------------------------------------------------
// Compatibility facade.
//
// Mirrors the subset of FunctionParserBase<T> that MathMod uses:
//   Parse / Eval / EvalC / AllocateStackMemory / SetSharedStackSave /
//   AddConstant / AddUnit / AddFunction (raw pointer or linked parser) /
//   ErrorMsg / GetParseErrorType / EvalError / epsilon / setEpsilon /
//   copy semantics.
// Batch evaluation (Eval2/Eval4) arrives in phase 2 as an evaluator policy.
// ---------------------------------------------------------------------------
template<typename T> struct ParserData;   // defined in fp2_internal.h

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
    // Complex evaluation. For complex parsers this is Eval(); for real
    // parsers the legacy EvalC re-ran the expression over a complex stack —
    // phase 1 supports the complex-parser usage that MathMod relies on.
    std::complex<double> EvalC(const std::complex<double>* vars);

    // psh()/get() slot storage. Legacy layout rules:
    //  - AllocateStackMemory(nbStack, nbvar) sizes the private storage to
    //    nbvar*nbStack elements.
    //  - SetSharedStackSave(points the slots at an external vector shared
    //    with other parsers of the same model (the application shares one
    //    vector across all parsers of a model); 0 returns to private.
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

    // Number of variables of a successfully parsed function (legacy
    // mVariablesAmount; the eval() arity is this).
    unsigned variablesAmount() const;

    // ---- Phase 2: batched evaluation (Eval2/Eval4 compatibility) ----------
    // Batch status protocol (legacy-verified): success returns T(6)
    // (EVAL_NO_ERROR) and leaves EvalError()==6; errors return the legacy
    // code (0 generic, 1 div/mod/cInv/pole, 2 sqrt, 3 log/pow, 4 asin/acos/
    // atanh, 5 if-divergence, 7 slot overflow). Vars at top level are
    // point-major (Vars[e*Nbvar + v], vStride=1); sub-parser calls use
    // column-major with vStride=NbStack. slotStride/slotOffset describe the
    // psh()/get() slot layout inside the (possibly shared) slot storage;
    // 0 = own layout (slot*NbStack+element).
    T Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);
    // Divergence-tolerant batch evaluation: a non-uniform if() no longer
    // aborts the batch; the still-recursing (false-branch) columns run as
    // one vectorized sub-batch carrying the composed slot-column map, and
    // their results override the write-back. Same limitations as the legacy
    // Eval4 (see fparser.hh).
    T Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);
    // Internal engine behind Eval2/Eval4 (colMap: null = identity; when
    // non-null the run is a single-tile segment sub-batch). Not part of
    // the stable API.
    T Eval2Run(const T* Vars, unsigned NbVar, T* results, unsigned NbStack,
               int SP, unsigned vStride, unsigned slotStride,
               unsigned slotOffset, bool divergence,
               const int* colMap = nullptr);

private:
    std::shared_ptr<ParserData<T> > m;

    void detach();
};

// Convenient aliases matching the legacy class names' roles.
typedef Parser<double>                  RealParser;
typedef Parser<std::complex<double> >   ComplexParser;

} // namespace fp2

#endif // FP2_H