/***************************************************************************\
|*  fpbc — a from-scratch bytecode / VM compiler for the MathMod dialect   *|
|*  of fparser.                                                             *|
|*                                                                          *|
|*  Architecture (single pass, no AST):                                     *|
|*                                                                          *|
|*     source ──lexer──▶ recursive-descent compiler ──▶ flat bytecode       *|
|*                                                       program             *|
|*     bytecode ──▶ scalar VM   (Eval / EvalC)                              *|
|*            ──▶ column-stack batch VM (Eval2 / Eval4)                     *|
|*                                                                          *|
|*  The compiler emits the instruction stream directly while parsing: every *|
|*  grammar rule leaves exactly one value on the virtual operand stack, so  *|
|*  parse and code generation are one pass with zero intermediate nodes.    *|
|*  Literal-exponent powers expand at COMPILE time into the legacy          *|
|*  DUP/SQR/MUL(+INV) chain or an exp(n*log(x)) tail; degree-mode angle     *|
|*  conversions, unit suffixes and e^x / 2^x folding are all baked in.      *|
|*                                                                          *|
|*  Compatibility: the grammar, numeric semantics, error codes/messages and *|
|*  legacy quirks (chained comparisons, psh() == 1, fp_truth |x|>=0.5,     *|
|*  epsilon-tolerant comparisons, custom pow/int/cbrt/..., slot rules)      *|
|*  mirror the legacy FunctionParserBase exactly; the facade below covers   *|
|*  the API subset MathMod uses (same names/values as fparser2's facade).   *|
\***************************************************************************/

#ifndef FPBC_H
#define FPBC_H

#include <string>
#include <vector>
#include <complex>
#include <cstdint>
#include <memory>

namespace fpbc {

// ---------------------------------------------------------------------------
// Error enums — identical names and values to the legacy fparser enums.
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
    DIVISION_BY_ZERO,               // 1: x/0, x%0, cot/csc/sec/coth/sech/csch poles
    COTAN_FUNCT_ERROR,              // 2: sqrt of a negative real (legacy name)
    EXP_FUNCT_ERROR,                // 3: log domain, 0^(negative), pow tail
    ARC_TRIGONOMETRIC_FUNCT_ERROR,  // 4: asin/acos/atanh domain
    IF_FUNCT_ERROR,                 // 5: batch if() divergence (Eval2)
    EVAL_NO_ERROR,                  // 6
    VAR_OVERFLOW                    // 7: psh()/get() slot index out of range
};

// Exact legacy error message table.
extern const char* const kParseErrorMessage[];

// ---------------------------------------------------------------------------
// Built-in function table (order mirrors the legacy Functions[] array).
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
                          // in degree mode)
    BF_ANGLE_OUT = 0x04,  // result is an angle (radians -> degrees)
    BF_COMPLEX_ONLY = 0x10 // registered only for complex value types; for
                           // real parsers the name falls back to a plain
                           // identifier (legacy behaviour)
};

extern const BuiltinDef kBuiltinTable[];

// Index of a builtin name for value type T, or BUILTIN_AMOUNT if absent.
template<typename T> unsigned builtinIndexOf(const char* name, unsigned len);

// ---------------------------------------------------------------------------
// Compatibility facade — mirrors the subset of FunctionParserBase<T> that
// MathMod uses: Parse / Eval / EvalC / AllocateStackMemory /
// SetSharedStackSave / AddConstant / AddUnit / AddFunction (raw pointer or
// linked parser) / ErrorMsg / GetParseErrorType / EvalError / epsilon /
// setEpsilon / copy semantics, plus the batched Eval2/Eval4 engines.
// ---------------------------------------------------------------------------
template<typename T> struct ParserData;   // defined in fpbc_internal.h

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
    std::complex<double> EvalC(const std::complex<double>* vars);

    // psh()/get() slot storage (legacy layout rules):
    //  - AllocateStackMemory(nbStack, nbvar) sizes private storage to
    //    nbvar*nbStack elements.
    //  - SetSharedStackSave(points the slots at an external vector shared
    //    with other parsers of the same model); 0 returns to private.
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

    // ---- Batched evaluation (Eval2/Eval4 compatibility) -------------------
    // Status protocol: success returns T(6) and leaves EvalError()==6;
    // errors return the legacy code value (0 generic, 1 div/mod/pole,
    // 2 sqrt, 3 log/pow, 4 asin/acos/atanh, 5 if-divergence [Eval2],
    // 7 slot overflow). Top-level Vars are point-major (Vars[e*Nbvar+v],
    // vStride=1); sub-parser calls use column-major with vStride=NbStack.
    T Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);
    // Divergence-tolerant batch evaluation: non-uniform if() columns are
    // dispatched as one vectorized sub-run resuming at the else branch.
    T Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
            int position = -1, unsigned vStride = 1,
            unsigned slotStride = 0, unsigned slotOffset = 0);
    // Internal engine behind Eval2/Eval4 (colMap: null = identity). Not
    // part of the stable API.
    T Eval2Run(const T* Vars, unsigned NbVar, T* results, unsigned NbStack,
               int SP, unsigned vStride, unsigned slotStride,
               unsigned slotOffset, bool divergence,
               const int* colMap = nullptr);

private:
    std::shared_ptr<ParserData<T> > m;
    void detach();
};

typedef Parser<double>                RealParser;
typedef Parser<std::complex<double> >  ComplexParser;

} // namespace fpbc

#endif // FPBC_H