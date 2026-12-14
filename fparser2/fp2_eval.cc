/***************************************************************************\
|*  fparser2 — evaluator (scalar tree-walk) + compatibility facade.        *|
|*                                                                         *|
|*  The evaluator is a pure function of (AST node, context). The context   *|
|*  carries everything the legacy VM wove into its single loop: variables, *|
|*  psh()/get() slots (own or shared), the error sink, inline variables,   *|
|*  and the call targets for eval() recursion / raw C functions / linked   *|
|*  sub-parsers. Batched evaluation (Eval2/Eval4 compatibility) plugs in   *|
|*  as an additional policy over the same AST in phase 2.                  *|
|*                                                                         *|
|*  Error semantics mirror the legacy scalar VM exactly:                   *|
|*   - an error aborts the whole evaluation;                               *|
|*   - the abort value is 0, except VAR_OVERFLOW which returns 7;          *|
|*   - eval() recursion errors and sub-parser errors abort with 0;         *|
|*   - evalErrorType is 0 after a successful Eval, the code otherwise.     *|
\***************************************************************************/

#include "fp2_internal.h"
#include "fp2_ops.h"

#include <cstring>
#include <deque>
#include <unordered_map>
#include <set>

namespace fp2 {

// ---------------------------------------------------------------------------
// Legacy parse-error message table (ErrorMsg()).
// ---------------------------------------------------------------------------
const char* const kParseErrorMessage[] =
{
    "Syntax error",                             // 0  SYNTAX_ERROR
    "Mismatched parenthesis",                   // 1  MISM_PARENTH
    "Missing ')'",                              // 2  MISSING_PARENTH
    "Empty parentheses",                        // 3  EMPTY_PARENTH
    "Syntax error: Operator expected",          // 4  EXPECT_OPERATOR
    "Not enough memory",                        // 5  OUT_OF_MEMORY
    "An unexpected error occurred. Please make a full bug report "
    "to the author",                            // 6  UNEXPECTED_ERROR
    "Syntax error in parameter 'Vars' given to "
    "FunctionParser::Parse()",                  // 7  INVALID_VARS
    "Illegal number of parameters to function", // 8  ILL_PARAMS_AMOUNT
    "Syntax error: Premature end of string",    // 9  PREMATURE_EOS
    "Syntax error: Expecting ( after function", // 10 EXPECT_PARENTH_FUNC
    "Syntax error: Unknown identifier",         // 11 UNKNOWN_IDENTIFIER
    "(No function has been parsed yet)",        // 12 NO_FUNCTION_PARSED_YET
    ""                                          // 13 FP_NO_ERROR
};

namespace ops {
// Legacy Epsilon<T>::value: global per type, settable via setEpsilon.
// Defaults (fpaux.hh Epsilon specializations): double 1e-12;
// complex<double> 1e-12 (as Cplx(1e-12, 0)).
double& epsilonD() { static double v = 1e-12; return v; }
Cplx&   epsilonC() { static Cplx v(1e-12, 0.0); return v; }
} // namespace ops

// ---------------------------------------------------------------------------
// Type-dispatched operations (double / complex<double>), mirroring the
// legacy fp_* dispatch (FP_ProbablyHasFastLibcComplex is true for double
// under __GNUC__, so the std:: complex paths are the legacy ones).
// ---------------------------------------------------------------------------
template<typename T> struct Fp2IsComplex : std::false_type {};
template<typename T> struct Fp2IsComplex<std::complex<T> > : std::true_type {};

template<typename T> T f2_abs (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_abs(x); else return ops::r_abs(x); }
template<typename T> T f2_sqrt(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_sqrt(x); else return ops::r_sqrt(x); }
template<typename T> T f2_sin (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_sin(x); else return ops::r_sin(x); }
template<typename T> T f2_cos (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_cos(x); else return ops::r_cos(x); }
template<typename T> T f2_tan (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_tan(x); else return ops::r_tan(x); }
template<typename T> T f2_asin(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_asin(x); else return ops::r_asin(x); }
template<typename T> T f2_acos(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_acos(x); else return ops::r_acos(x); }
template<typename T> T f2_atan(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_atan(x); else return ops::r_atan(x); }
template<typename T> T f2_sinh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_sinh(x); else return ops::r_sinh(x); }
template<typename T> T f2_cosh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_cosh(x); else return ops::r_cosh(x); }
template<typename T> T f2_tanh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_tanh(x); else return ops::r_tanh(x); }
template<typename T> T f2_exp (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_exp(x); else return ops::r_exp(x); }
template<typename T> T f2_log (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_log(x); else return ops::r_log(x); }
template<typename T> T f2_floor(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_floor(x); else return ops::r_floor(x); }
template<typename T> T f2_ceil (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_ceil(x); else return ops::r_ceil(x); }
template<typename T> T f2_trunc(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_trunc(x); else return ops::r_trunc(x); }
template<typename T> T f2_round(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_round(x); else return ops::r_round(x); }
template<typename T> T f2_int  (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_int(x); else return ops::r_int(x); }
template<typename T> T f2_sign (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_sign(x); else return ops::r_sign(x); }
template<typename T> T f2_erf  (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_erf(x); else return ops::r_erf(x); }
template<typename T> T f2_cbrt (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_cbrt(x); else return ops::r_cbrt(x); }
template<typename T> T f2_asinh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_asinh(x); else return ops::r_asinh(x); }
template<typename T> T f2_acosh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_acosh(x); else return ops::r_acosh(x); }
template<typename T> T f2_atanh(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_atanh(x); else return ops::r_atanh(x); }
template<typename T> T f2_arg  (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_arg(x); else return ops::r_arg(x); }
template<typename T> T f2_conj (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_conj(x); else return ops::r_conj(x); }
template<typename T> T f2_imag (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_imag(x); else return ops::r_imag(x); }
template<typename T> T f2_real (const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_real(x); else return ops::r_real(x); }
template<typename T> T f2_atan2(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_atan2(a, b); else return ops::r_atan2(a, b); }
template<typename T> T f2_hypot(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_hypot(a, b); else return ops::r_hypot(a, b); }
template<typename T> T f2_min  (const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_min(a, b); else return ops::r_min(a, b); }
template<typename T> T f2_max  (const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_max(a, b); else return ops::r_max(a, b); }
template<typename T> T f2_mod  (const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_mod(a, b); else return ops::r_mod(a, b); }
template<typename T> T f2_pow  (const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_pow(a, b); else return ops::r_pow(a, b); }
template<typename T> T f2_polar(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_polar(a, b); else return ops::r_polar(a, b); }

// Legacy: log2/log10 are log(x) * constant for both real and complex.
template<typename T> T f2_log2 (const T& x) { return f2_log(x) * (T)ops::kLog2Inv; }
template<typename T> T f2_log10(const T& x) { return f2_log(x) * (T)ops::kLog10Inv; }
// Legacy: exp2 = fp_pow(2, x) for reals; polar form for complex.
template<typename T> T f2_exp2(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::c_exp2(x); else return ops::r_exp2(x); }

template<typename T> bool f2_truth(const T& x)
{ if constexpr (Fp2IsComplex<T>::value) return ops::cTruth(x); else return ops::rTruth(x); }
template<typename T> bool f2_eq(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::cEqual(a, b); else return ops::rEqual(a, b); }
template<typename T> bool f2_ne(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::cNEqual(a, b); else return ops::rNEqual(a, b); }
template<typename T> bool f2_lt(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::cLess(a, b); else return ops::rLess(a, b); }
template<typename T> bool f2_le(const T& a, const T& b)
{ if constexpr (Fp2IsComplex<T>::value) return ops::cLessOrEq(a, b); else return ops::rLessOrEq(a, b); }

// ---------------------------------------------------------------------------
// Evaluation context + cycle.
// ---------------------------------------------------------------------------
template<typename T>
struct EvalCtx
{
    std::vector<T>* slots;      // psh()/get() storage (own or shared)
    unsigned        slotCount;
    int             err;        // 0 = none, else EvalErrorType value
    T               abortVal;   // the value the legacy VM returned on abort
    std::vector<T>  inlineEnv;  // inline-variable values
};

template<typename T>
T evalNode(ParserData<T>& d, const Node<T>* n, const T* vars, EvalCtx<T>& ctx);

template<typename T>
T evalData(ParserData<T>& d, const T* vars)
{
    EvalCtx<T> ctx;
    ctx.slots = d.slots();
    ctx.slotCount = (unsigned)ctx.slots->size();
    ctx.err = 0;
    ctx.abortVal = T();
    ctx.inlineEnv.assign(d.inlineVarNames.size(), T());

    T r = evalNode(d, d.root, vars, ctx);
    if (ctx.err)
    {
        d.evalErrorType = ctx.err;
        return ctx.abortVal;
    }
    d.evalErrorType = 0;      // legacy: reset at the end of a successful Eval
    return r;
}

#define FP2_CHK if (ctx.err) return ctx.abortVal;

// Set the error and return the legacy abort value (7 for slot overflow,
// 0 everywhere else).
template<typename T>
static T fp2Abort(EvalCtx<T>& ctx, int code)
{
    ctx.err = code;
    ctx.abortVal = (code == VAR_OVERFLOW) ? (T)7 : (T)0;
    return ctx.abortVal;
}

// ---------------------------------------------------------------------------
// Legacy parse-time pow expansions — effective semantics, verified by probe.
//
// The legacy compiler (via its obfuscated opcode-add layer) expands a POW
// whose EXPONENT is a literal into one of:
//   1. eligible long-integer n (n != 0, |n| <= 46, or |n| <= 1024 and a
//      power of two)  ->  a multiplication chain (CompilePowi: factor /
//      cSqr / cDup+cMul tree) plus a reciprocal for n < 0 (zero base ->
//      DIVISION_BY_ZERO, i.e. error 1 — NOT the pow-domain error 3);
//   2. otherwise, for a complex value type (and for real bases the legacy
//      deems "never negative": sqrt/abs/sqr/rsqrt/hypot/acos/cosh, logical
//      and comparison results)  ->  exp(n * log(x)) with the checked log
//      (this uses the COMPLEX arg convention: (-1)^0.5 -> +i);
//   3. otherwise the plain cPow path (domain check + fp_pow).
// Replicating 1./2. at eval time keeps results bit-identical without
// reintroducing parse-time bytecode magic. Bases e/2 fold to exp/exp2
// earlier (parser level), so they never reach here.
// ---------------------------------------------------------------------------

// Legacy powi_factor_table[128] (fast odd factors for the chain).
static int fp2PowiFactor(long n)
{
    static const unsigned char kTable[128] =
    {
         0,1,0,0,0,0,0,0,  0, 0,0,0,0,0,0,3,
         0,0,0,0,0,0,0,0,  0, 5,0,3,0,0,3,0,
         0,0,0,0,0,0,0,3,  0, 0,0,0,0,5,0,0,
         0,0,5,3,0,0,3,5,  0, 3,0,0,3,0,0,3,
         0,0,0,0,0,0,0,0,  0, 0,0,3,0,0,3,0,
         0,9,0,0,0,5,0,3,  0, 0,5,7,0,0,0,5,
         0,0,0,3,5,0,3,0,  0, 3,0,0,3,0,5,3,
         0,0,3,5,0,9,0,7,  3,11,0,3,0,5,3,0,
    };
    if (n < 0 || n >= 128) return 0;
    return kTable[n];
}

static bool fp2PowiEligible(long n)
{
    if (n == 0) return false;
    long a = n < 0 ? -n : n;
    return a >= 1 && (a <= 46 || (a <= 1024 && (a & (a - 1)) == 0));
}

// Mirrors CompilePowi's opcode chain on a small stack (cSqr / factor
// recursion / cDup + trailing cMuls), preserving the legacy multiplication
// order bit-for-bit.
template<typename T>
static void fp2PowiChainInto(std::vector<T>& st, long n)
{
    long numMuls = 0;
    while (n > 1)
    {
        int f = fp2PowiFactor(n);
        if (f)
        {
            fp2PowiChainInto(st, f);   // recursive call flushes its own muls
            n /= f;
            continue;
        }
        if (!(n & 1))
        {
            T t = st.back(); st.pop_back();
            st.push_back(t * t);       // cSqr
            n >>= 1;
        }
        else
        {
            st.push_back(st.back());   // cDup
            n -= 1;
            ++numMuls;
        }
    }
    while (numMuls-- > 0)
    {
        T b = st.back(); st.pop_back();
        T a = st.back(); st.pop_back();
        st.push_back(a * b);           // cMul: Stack[SP-1] * Stack[SP]
    }
}

// Legacy IsNeverNegativeValueOpcode (real tail gate): comparison/logical
// results and the never-negative functions.
template<typename T>
static bool fp2NeverNegativeBase(const Node<T>* n)
{
    switch (n->kind)
    {
    case NK_NOT: return true;
    case NK_BIN:
        switch (n->aux)
        {
        case BO_EQ: case BO_NE: case BO_LT: case BO_LE: case BO_GT: case BO_GE:
        case BO_AND: case BO_OR:  return true;
        default: return false;
        }
    case NK_FUNC:
        switch (n->aux)
        {
        case B_SQRT: case B_HYPOT: case B_ABS: case B_ACOS: case B_COSH:
            return true;
        default: return false;
        }
    default: return false;
    }
}

// Extract a literal exponent value, seeing through a sign flip (the legacy
// compiler folds '-literal' into its immediate).
template<typename T>
static bool fp2LiteralValue(const Node<T>* n, double& out)
{
    bool neg = false;
    if (n->kind == NK_NEG
        && (n->kids[0]->kind == NK_LIT || n->kids[0]->kind == NK_CONST))
    { n = n->kids[0]; neg = true; }
    if (n->kind != NK_LIT && n->kind != NK_CONST) return false;
    if constexpr (Fp2IsComplex<T>::value) out = n->lit.real();
    else                                  out = (double)n->lit;
    if (neg) out = -out;
    return true;
}

// Try the legacy literal-exponent expansions. Returns false when the plain
// cPow path applies (caller then runs the domain check + f2_pow).
// On success *out holds the legacy-effective result (or an error was set).
template<typename T>
static bool fp2PowLiteralPath(EvalCtx<T>& ctx, const T& x, double nRaw,
                              const Node<T>* baseNode, T& out)
{
    // 1) eligible long-integer exponent -> multiplication chain (+1/x)
    if (std::fabs(nRaw) <= 4096.0 && nRaw == std::floor(nRaw))
    {
        long n = (long)nRaw;
        if (fp2PowiEligible(n))
        {
            std::vector<T> st;
            st.push_back(x);
            fp2PowiChainInto(st, n < 0 ? -n : n);
            T r = st.back();
            if (n < 0)
            {
                if (r == T()) { fp2Abort(ctx, DIVISION_BY_ZERO); out = ctx.abortVal; return true; }
                r = (T)1 / r;
            }
            out = r;
            return true;
        }
    }

    // 2) tail: exp(n * log(x)) — complex: always; real: never-negative base.
    // The complex tail runs the log unchecked (the legacy rewrite path does
    // not go through the checked cLog opcode — probe-verified: 0^0.5 yields
    // (0,0) with no error).
    if constexpr (Fp2IsComplex<T>::value)
    {
        out = ops::c_exp(ops::Cplx(nRaw, 0.0) * ops::c_log(x));
        return true;
    }
    else
    {
        if (!fp2NeverNegativeBase(baseNode)) return false;
        if (!(x > 0.0))
        { fp2Abort(ctx, EXP_FUNCT_ERROR); out = ctx.abortVal; return true; }
        out = ops::r_exp(nRaw * ops::r_log(x));
        return true;
    }
}

// Legacy cPow/cSqrt/cLog/cAsin/... domain checks.
template<typename T>
static bool fp2PowDomainError(const T& x, const T& y)
{
    if constexpr (Fp2IsComplex<T>::value)
    {
        const std::complex<double> z(0.0);
        return x == z && ops::scalarizeC(y) < ops::scalarizeC(z);
    }
    else
    {
        return x == 0.0 && y < 0.0;
    }
}

// Legacy psh()/get() slot-index bounds + subscript, both value types.
// Real:  idx in [0, slotCount); subscript = (size_t)idx.
// Complex (legacy scalar VM): bounds via the scalarized operators against
// T(slotCount)/T(0); subscript = std::abs(idx) converted to size_t.
template<typename T>
static bool fp2SlotBadIndex(const T& idx, unsigned slotCount)
{
    if constexpr (Fp2IsComplex<T>::value)
    {
        const std::complex<double> z(0.0);
        const std::complex<double> n((double)slotCount);
        return ops::scalarizeC(idx) >= ops::scalarizeC(n)
            || ops::scalarizeC(idx) <  ops::scalarizeC(z);
    }
    else
    {
        return (double)idx >= (double)slotCount || (double)idx < 0.0;
    }
}

template<typename T>
static size_t fp2SlotIndex(const T& idx)
{
    if constexpr (Fp2IsComplex<T>::value)
        return (size_t)std::abs(idx);     // legacy: StackSave[abs(idx)]
    else
        return (size_t)idx;               // bounds already ensure idx >= 0
}

// ---------------------------------------------------------------------------
// The tree-walking evaluator.
// ---------------------------------------------------------------------------
template<typename T>
T evalNode(ParserData<T>& d, const Node<T>* n, const T* vars, EvalCtx<T>& ctx)
{
    if (!n) return T();
    switch (n->kind)
    {
    case NK_LIT:
    case NK_CONST:
        return n->lit;

    case NK_VAR:
        return vars[n->aux];

    case NK_INLINE:
        return ctx.inlineEnv[n->aux];

    case NK_NEG:
    {
        T a = evalNode(d, n->kids[0], vars, ctx);
        FP2_CHK;
        return -a;
    }
    case NK_NOT:
    {
        T a = evalNode(d, n->kids[0], vars, ctx);
        FP2_CHK;
        return f2_truth(a) ? T() : (T)1;
    }

    case NK_BIN:
    {
        T a = evalNode(d, n->kids[0], vars, ctx);
        FP2_CHK;
        T b = evalNode(d, n->kids[1], vars, ctx);
        FP2_CHK;
        switch (n->aux)
        {
        case BO_ADD: return a + b;
        case BO_SUB: return a - b;
        case BO_MUL: return a * b;
        case BO_DIV:
            if (b == T()) return fp2Abort(ctx, DIVISION_BY_ZERO);
            return a / b;
        case BO_MOD:
            if (b == T()) return fp2Abort(ctx, DIVISION_BY_ZERO);
            return f2_mod(a, b);
        case BO_POW:
        {
            // Legacy literal-exponent expansions take precedence over the
            // plain pow path (see fp2PowLiteralPath).
            // The legacy compiler folds '-literal' into the immediate, so
            // Z^-1 reaches the powi/reciprocal expansion too — see through
            // a sign flip here (fp2LiteralValue).
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                T pr;
                if (fp2PowLiteralPath(ctx, a, nv, n->kids[0], pr))
                    return pr;
            }
            if (fp2PowDomainError(a, b))
                return fp2Abort(ctx, EXP_FUNCT_ERROR);
            return f2_pow(a, b);
        }
        case BO_EQ: return f2_eq(a, b) ? (T)1 : T();
        case BO_NE: return f2_ne(a, b) ? (T)1 : T();
        case BO_LT: return f2_lt(a, b) ? (T)1 : T();
        case BO_LE: return f2_le(a, b) ? (T)1 : T();
        case BO_GT: return f2_lt(b, a) ? (T)1 : T();   // legacy: fp_less(b, a)
        case BO_GE: return f2_le(b, a) ? (T)1 : T();   // legacy: fp_lessOrEq(b, a)
        case BO_AND:
            return (f2_truth(a) && f2_truth(b)) ? (T)1 : T();
        case BO_OR:
            return (f2_truth(a) || f2_truth(b)) ? (T)1 : T();
        default:
            return T();
        }
    }

    case NK_IF:
    {
        T c = evalNode(d, n->kids[0], vars, ctx);
        FP2_CHK;
        // Lazy: only the taken branch is evaluated (legacy jump-based cIf).
        if (f2_truth(c))
        {
            T r = evalNode(d, n->kids[1], vars, ctx);
            FP2_CHK;
            return r;
        }
        else
        {
            T r = evalNode(d, n->kids[2], vars, ctx);
            FP2_CHK;
            return r;
        }
    }

    case NK_EVAL:
    {
        // Legacy cEval: collect the N argument values, re-run the whole
        // function with them (slots are NOT saved/restored — writes made
        // inside the recursion persist), then splice the result in. An
        // error inside the recursion aborts the outer evaluation with 0.
        const unsigned N = (unsigned)n->kids.size();
        std::vector<T> args(N);
        for (unsigned i = 0; i < N; ++i)
        {
            args[i] = evalNode(d, n->kids[i], vars, ctx);
            FP2_CHK;
        }
        T inner = evalNode(d, d.root, args.data(), ctx);
        if (ctx.err)
        {
            ctx.abortVal = T(0);       // legacy: hardcoded 0 for cEval errors
            return T(0);
        }
        return inner;
    }

    case NK_RAWCALL:
    {
        std::vector<T> args(n->kids.size());
        for (size_t i = 0; i < n->kids.size(); ++i)
        {
            args[i] = evalNode(d, n->kids[i], vars, ctx);
            FP2_CHK;
        }
        typedef T (*FnPtr)(const T*);
        FnPtr fn = (FnPtr)d.rawFuncs[n->aux].fn;
        return fn(args.data());
    }

    case NK_SUBCALL:
    {
        // Legacy cPCall: run the linked sub-parser with the arguments; on
        // its error, copy the code into this parser and abort with 0.
        ParserData<T>& sub = *d.subFuncs[n->aux].data;
        if (sub.parseErrorType != FP_NO_ERROR)
        {
            // Legacy: an unparsed/failed sub-parser's Eval() returns 0
            // immediately; the caller only copies a (possibly stale)
            // sub error code when one is set.
            if (sub.evalErrorType != 0)
            {
                ctx.err = sub.evalErrorType;
                ctx.abortVal = T(0);
                return T(0);
            }
            return T(0);
        }
        std::vector<T> args(n->kids.size());
        for (size_t i = 0; i < n->kids.size(); ++i)
        {
            args[i] = evalNode(d, n->kids[i], vars, ctx);
            FP2_CHK;
        }
        T r = evalData(sub, args.data());
        if (sub.evalErrorType != 0)
        {
            ctx.err = sub.evalErrorType;
            ctx.abortVal = T(0);
            return T(0);
        }
        return r;
    }

    case NK_LET:
    {
        T v = evalNode(d, n->kids[0], vars, ctx);
        FP2_CHK;
        ctx.inlineEnv[n->aux] = v;
        T r = evalNode(d, n->kids[1], vars, ctx);
        return r;
    }

    case NK_FUNC:
    {
        const unsigned id = n->aux;
        const size_t nk = n->kids.size();
        std::vector<T> args(nk);
        for (size_t i = 0; i < nk; ++i)
        {
            args[i] = evalNode(d, n->kids[i], vars, ctx);
            FP2_CHK;
        }

        switch (id)
        {
        // --- domain-checked (legacy VM cases; complex comparisons use the
        // scalarized operators via the f2_* dispatchers) ---
        case B_SQRT:
            if constexpr (!Fp2IsComplex<T>::value)
                if (args[0] < 0.0)
                    return fp2Abort(ctx, COTAN_FUNCT_ERROR);   // legacy code 2
            return f2_sqrt(args[0]);
        case B_LOG: case B_LOG2: case B_LOG10:
            if constexpr (Fp2IsComplex<T>::value)
            {
                if (args[0] == std::complex<double>(0.0))
                    return fp2Abort(ctx, EXP_FUNCT_ERROR);
            }
            else
            {
                if (!(args[0] > 0.0))
                    return fp2Abort(ctx, EXP_FUNCT_ERROR);
            }
            return id == B_LOG  ? f2_log(args[0])
                 : id == B_LOG2 ? f2_log2(args[0])
                                : f2_log10(args[0]);
        case B_ACOS: case B_ASIN:
            if constexpr (!Fp2IsComplex<T>::value)
                if (args[0] < -1.0 || args[0] > 1.0)
                    return fp2Abort(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR);
            return id == B_ACOS ? f2_acos(args[0]) : f2_asin(args[0]);
        case B_ATANH:
            if constexpr (Fp2IsComplex<T>::value)
            {
                if (args[0] == std::complex<double>(-1.0)
                    || args[0] == std::complex<double>(1.0))
                    return fp2Abort(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR);
            }
            else
            {
                if (args[0] <= -1.0 || args[0] >= 1.0)
                    return fp2Abort(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR);
            }
            return f2_atanh(args[0]);
        case B_POW:
        {
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                T pr;
                if (fp2PowLiteralPath(ctx, args[0], nv, n->kids[0], pr))
                    return pr;
            }
            if (fp2PowDomainError(args[0], args[1]))
                return fp2Abort(ctx, EXP_FUNCT_ERROR);
            return f2_pow(args[0], args[1]);
        }

        // --- reciprocal poles (legacy: denominator == 0 -> error 1) ---
        case B_COT: case B_CSC: case B_SEC:
        case B_COTH: case B_SECH: case B_CSCH:
        {
            T den = id == B_COT  ? f2_tan(args[0])
                  : id == B_CSC  ? f2_sin(args[0])
                  : id == B_SEC  ? f2_cos(args[0])
                  : id == B_COTH ? f2_tanh(args[0])
                  : id == B_SECH ? f2_cosh(args[0])
                                 : f2_sinh(args[0]);
            if (den == T()) return fp2Abort(ctx, DIVISION_BY_ZERO);
            return (T)1 / den;
        }

        // --- slots ---
        case B_GET:
            if (fp2SlotBadIndex(args[0], ctx.slotCount))
                return fp2Abort(ctx, VAR_OVERFLOW);
            return (*ctx.slots)[fp2SlotIndex(args[0])];
        case B_PSH:
            if (fp2SlotBadIndex(args[0], ctx.slotCount))
                return fp2Abort(ctx, VAR_OVERFLOW);
            (*ctx.slots)[fp2SlotIndex(args[0])] = args[1];
            return (T)1;                    // legacy: psh() evaluates to 1

        // --- plain ---
        case B_ABS:   return f2_abs(args[0]);
        case B_ACOSH: return f2_acosh(args[0]);
        case B_ARG:   return f2_arg(args[0]);
        case B_ASINH: return f2_asinh(args[0]);
        case B_ATAN:  return f2_atan(args[0]);
        case B_ATAN2: return f2_atan2(args[0], args[1]);
        case B_CBRT:  return f2_cbrt(args[0]);
        case B_CEIL:  return f2_ceil(args[0]);
        case B_CONJ:  return f2_conj(args[0]);
        case B_COS:   return f2_cos(args[0]);
        case B_COSH:  return f2_cosh(args[0]);
        case B_EXP:   return f2_exp(args[0]);
        case B_EXP2:  return f2_exp2(args[0]);
        case B_FLOOR: return f2_floor(args[0]);
        case B_HYPOT: return f2_hypot(args[0], args[1]);
        case B_IMAG:  return f2_imag(args[0]);
        case B_INT:   return f2_int(args[0]);
        case B_MAX:   return f2_max(args[0], args[1]);
        case B_MIN:   return f2_min(args[0], args[1]);
        case B_POLAR: return f2_polar(args[0], args[1]);
        case B_REAL:  return f2_real(args[0]);
        case B_SIN:   return f2_sin(args[0]);
        case B_SINH:  return f2_sinh(args[0]);
        case B_TAN:   return f2_tan(args[0]);
        case B_TANH:  return f2_tanh(args[0]);
        case B_TRUNC: return f2_trunc(args[0]);
        case B_ERF:   return f2_erf(args[0]);
        case B_ROUND: return f2_round(args[0]);
        case B_SIGN:  return f2_sign(args[0]);

        default:
            return T();
        }
    }

    default:
        return T();
    }
}

// ---------------------------------------------------------------------------
// Phase 2 — batched evaluation (Eval2/Eval4 compatibility).
//
// Column-vectorized evaluation over the same AST. The status protocol and
// every error/return pairing mirror the legacy batch VM (source-verified):
//   success            -> returns T(6) (EVAL_NO_ERROR), EvalError()=6
//   div/mod/cInv zero  -> error 1, returns T(1)   (batch quirk: scalar is 0)
//   reciprocal poles   -> error 1, returns T(1)
//   sqrt(neg real)     -> error 2, returns T(0)
//   log domain / pow   -> error 3, returns T(0)
//   asin/acos/atanh    -> error 4, returns T(0)
//   if divergence      -> error 5, returns T(5)   (Eval2 only)
//   slot overflow      -> error 7, returns T(7)
// Sub-run statuses translate at eval()/sub-parser boundaries: 5->5, 7->7,
// otherwise error=int(ret), return ret; 6 = success. Peel-dispatch failure
// returns T(0) with the sub's error code kept.
//
// Tiling mirrors the legacy engine: TileSize = 32768/(8*stackDepth), and a
// run with a colMap is a single-tile segment sub-batch. Eval4 peels the
// divergent false-branch columns into vectorized sub-batches carrying the
// composed slot-column map; peeled results override the write-back.
//
// Performance: every temporary column block (node results, argument packs,
// sub-run buffers, write-back storage) is carved from ONE chunked bump
// arena per top-level call, so the hot recursion path (eval() at every
// level) performs no heap allocation of its own. Blocks are never freed
// until the call ends; peak memory ~ (nodes evaluated) * E * sizeof(T) —
// a few MB for realistic DE models. Operation order is unchanged, so all
// results stay bit-identical to the allocating version.
// ---------------------------------------------------------------------------

template<typename T>
static int fp2StatusInt(const T& v)
{
    if constexpr (Fp2IsComplex<T>::value) return (int)v.real();
    else                                  return (int)v;
}

// Chunked bump arena with RAW (uninitialized) chunks: every block handed
// out by the evaluator is fully written before it is read (error paths
// return nullptr and are never read; peelVal is only read where a peel
// wrote it). The one exception — the inline-variable env, whose INLINE
// nodes could in theory be read before their LET writes — is zeroed at
// allocation by the caller. Chunks live in a deque (stable addresses) and
// are freed by the destructor.
template<typename T>
struct Fp2Arena
{
    std::deque<T*> chunks;
    T* cur;
    size_t curLeft;

    Fp2Arena() : cur(nullptr), curLeft(0) {}
    ~Fp2Arena() { for (T* c : chunks) delete[] c; }

    static const size_t kChunk = 65536;  // elements per chunk (512 KB for double)

    T* alloc(size_t n)
    {
        if (n == 0) return cur ? cur : nullptr;
        if (n > kChunk)                  // oversized request: own chunk
        {
            T* c = new T[n];             // uninitialized (trivially copyable T)
            chunks.push_back(c);
            return c;
        }
        if (curLeft < n)
        {
            size_t cap = kChunk > n ? kChunk : n;
            T* c = new T[cap];
            chunks.push_back(c);
            cur = c; curLeft = cap;
        }
        T* p = cur;
        cur += n; curLeft -= n;
        return p;
    }
};

template<typename T>
struct BatchCtx
{
    ParserData<T>*            d;
    const T*                  vars;
    unsigned                  nbVar;      // Vars stride factor (point-major count)
    unsigned                  vStride;
    std::vector<T>*           slots;
    unsigned                  SStride;    // slot stride
    unsigned                  SlotBase;   // slot base offset
    unsigned                  slotCount;  // VarSize
    const std::vector<int>*   colMap;     // null = identity
    bool                      divergence;
    Fp2Arena<T>*              arena;
    // current tile view (positions 0..E-1 -> run positions base..base+E-1)
    unsigned                  base;
    unsigned                  E;
    unsigned                  vcolBase;   // vars column of position k = vcolBase+k
    const int*                scolsPtr;   // slot column per position (null =
                                          // computed: scolsOff + k)
    int                       scolsOff;
    std::vector<unsigned char>* peeled;   // run-level, indexed by run position
    T*                        peelVal;    // run-level arena block
    T*                        finalVals;  // run-level arena block
    T*                        env;        // per-tile inline env [aux*E + k]
    unsigned                  depth;      // this parser's batch depth (cached)
    int                       err;        // 0 = none
    T                         ret;        // legacy return value paired with err
};

template<typename T>
static void fp2BatchFail(BatchCtx<T>& ctx, int code, const T& ret)
{
    ctx.err = code;
    ctx.ret = ret;
}

#define FP2_BATCH_CHK if (ctx.err) return nullptr;

// Argument-slot helper: child blocks as pointers, stack-buffered for the
// common small arities (zero allocation in the hot path).
template<typename T, size_t N>
struct Fp2ArgSlots
{
    const T* ap[N];
    std::vector<const T*> hp;
    const T** use(size_t nk)
    {
        if (nk <= N) return ap;
        hp.resize(nk);
        return hp.data();
    }
};

// Max operand-stack depth of the expression tree — the batch engine's
// counterpart of the legacy compile-time mStackSize (tile-size input).
template<typename T>
static unsigned fp2BatchDepth(const Node<T>* n)
{
    if (!n) return 1;
    switch (n->kind)
    {
    case NK_LIT: case NK_CONST: case NK_VAR: case NK_INLINE:
        return 1;
    case NK_NEG: case NK_NOT:
        return fp2BatchDepth(n->kids[0]);
    case NK_BIN:
    {
        unsigned l = fp2BatchDepth(n->kids[0]);
        unsigned r = fp2BatchDepth(n->kids[1]);
        return l > 1 + r ? l : 1 + r;   // left stored, right evaluated on top
    }
    case NK_IF:
    {
        unsigned c = fp2BatchDepth(n->kids[0]);
        unsigned t = fp2BatchDepth(n->kids[1]);
        unsigned e = fp2BatchDepth(n->kids[2]);
        unsigned m = t > e ? t : e;
        return c > m ? c : m;           // condition popped before branches
    }
    case NK_LET:
    {
        unsigned v = fp2BatchDepth(n->kids[0]);
        unsigned b = fp2BatchDepth(n->kids[1]);
        return v > b ? v : b;
    }
    default:
    {
        // n-ary: argument i is evaluated with i values already stacked
        unsigned peak = 0;
        for (size_t i = 0; i < n->kids.size(); ++i)
        {
            unsigned tot = (unsigned)i + fp2BatchDepth(n->kids[i]);
            if (tot > peak) peak = tot;
        }
        return peak ? peak : 1;
    }
    }
}

// Legacy literal-exponent expansions with BATCH error semantics
// (reciprocal zero -> error 1 + T(1); tail log checked -> error 3 + T(0)).
// x/out are arena blocks of E elements.
template<typename T>
static bool fp2PowLiteralBatch(BatchCtx<T>& ctx, const T* x, unsigned E,
                               double nRaw, const Node<T>* baseNode, T* out)
{
    if (std::fabs(nRaw) <= 4096.0 && nRaw == std::floor(nRaw))
    {
        long n = (long)nRaw;
        if (fp2PowiEligible(n))
        {
            std::vector<T> st;          // one scratch, reused per column
            st.reserve(24);
            for (unsigned k = 0; k < E; ++k)
            {
                st.clear();
                st.push_back(x[k]);
                fp2PowiChainInto(st, n < 0 ? -n : n);
                T r = st.back();
                if (n < 0)
                {
                    if (r == T()) { fp2BatchFail(ctx, DIVISION_BY_ZERO, (T)1); return true; }
                    r = (T)1 / r;
                }
                out[k] = r;
            }
            return true;
        }
    }
    if constexpr (Fp2IsComplex<T>::value)
    {
        for (unsigned k = 0; k < E; ++k)
            if (x[k] == std::complex<double>(0.0))
            { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return true; }
        for (unsigned k = 0; k < E; ++k)
            out[k] = ops::c_exp(ops::Cplx(nRaw, 0.0) * ops::c_log(x[k]));
    }
    else
    {
        if (!fp2NeverNegativeBase(baseNode)) return false;
        for (unsigned k = 0; k < E; ++k)
            if (!(x[k] > 0.0))
            { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return true; }
        for (unsigned k = 0; k < E; ++k)
            out[k] = ops::r_exp(nRaw * ops::r_log(x[k]));
    }
    return true;
}

// One batch run: tiles, dispatches, write-back. Returns the legacy status
// value (T(6) = success). scolsPtr: caller-owned slot-column array (nbStack
// entries) or null = identity; the arena is shared across the whole call
// chain.
template<typename T>
T* evalBatchNode(ParserData<T>& d, const Node<T>* n, BatchCtx<T>& ctx);

template<typename T>
T evalBatchRun(ParserData<T>& d, const T* vars, unsigned nbVar, T* results,
               unsigned nbStack, unsigned vStride, unsigned slotStride,
               unsigned slotOffset, bool divergence,
               const std::vector<int>* colMap,
               const int* scolsPtr, int scolsOff,
               unsigned depthCache, Fp2Arena<T>& arena)
{
    if (d.parseErrorType != FP_NO_ERROR) return (T)0;
    if (nbStack == 0) return (T)6;

    T* finalVals = arena.alloc(nbStack);
    // Peel bookkeeping only exists in divergence (Eval4) mode.
    T* peelVal = divergence ? arena.alloc(nbStack) : nullptr;
    std::vector<unsigned char> peeled;
    if (divergence) peeled.assign(nbStack, 0);

    BatchCtx<T> ctx;
    ctx.d = &d;
    ctx.vars = vars;
    ctx.nbVar = nbVar;
    ctx.vStride = vStride;
    ctx.slots = d.slots();
    ctx.SStride = slotStride ? slotStride : nbStack;
    ctx.SlotBase = slotOffset;
    ctx.slotCount = (unsigned)ctx.slots->size();
    ctx.colMap = colMap;
    ctx.divergence = divergence;
    ctx.arena = &arena;
    ctx.scolsPtr = scolsPtr;      // run-level (absolute) slot columns
    ctx.scolsOff = scolsOff;
    ctx.peeled = &peeled;
    ctx.peelVal = peelVal;
    ctx.finalVals = finalVals;
    ctx.err = 0;
    ctx.ret = T();

    // Tiling (legacy formula; colMap runs are single-tile segments).
    // depthCache: sub-runs of the same parser inherit the computed depth.
    unsigned depth = depthCache ? depthCache : fp2BatchDepth(d.root);
    ctx.depth = depth;
    unsigned tileSize = 32768u / (8u * (depth > 1 ? depth : 1u));
    if (tileSize < 1) tileSize = 1;
    if (tileSize > nbStack) tileSize = nbStack;
    if (colMap) tileSize = nbStack;

    for (unsigned base = 0; base < nbStack; base += tileSize)
    {
        unsigned tn = (base + tileSize <= nbStack) ? tileSize : nbStack - base;
        ctx.base = base;
        ctx.E = tn;
        ctx.vcolBase = base;                    // vars columns are identity
        ctx.scolsPtr = scolsPtr ? scolsPtr + base : nullptr;
        ctx.scolsOff = scolsOff + (int)base;
        ctx.err = 0;
        ctx.env = arena.alloc((size_t)d.inlineVarNames.size() * tn);
        if (ctx.env)                     // env is the one block that may be
            for (size_t k = 0; k < (size_t)d.inlineVarNames.size() * tn; ++k)
                ctx.env[k] = T();        // read before written (safe default)
        T* vals = evalBatchNode(d, d.root, ctx);
        if (ctx.err)
        {
            d.evalErrorType = ctx.err;
            return ctx.ret;
        }
        for (unsigned k = 0; k < tn; ++k)
            finalVals[base + k] = vals[k];
    }

    d.evalErrorType = EVAL_NO_ERROR;      // legacy batch tail: EVAL_NO_ERROR (=6)
    for (unsigned k = 0; k < nbStack; ++k)
    {
        results[k] = finalVals[k];
        if (divergence && peeled[k]) results[k] = peelVal[k];
    }
    return (T)6;
}

// Column-vectorized node evaluation over the current tile view. Returns an
// arena block of E values, or nullptr once ctx.err is set.
template<typename T>
T* evalBatchNode(ParserData<T>& d, const Node<T>* n, BatchCtx<T>& ctx)
{
    const unsigned E = ctx.E;
    T* out = ctx.arena->alloc(E);

    // slot column for position k
    auto colAt = [&](size_t k) -> unsigned {
        return ctx.colMap ? (unsigned)(*ctx.colMap)[ctx.base + k]
                          : (ctx.scolsPtr ? (unsigned)ctx.scolsPtr[k]
                                          : (unsigned)(ctx.scolsOff + (int)k));
    };

    if (!n) { for (unsigned k = 0; k < E; ++k) out[k] = T(); return out; }
    switch (n->kind)
    {
    case NK_LIT:
    case NK_CONST:
        for (unsigned k = 0; k < E; ++k) out[k] = n->lit;
        return out;

    case NK_VAR:
        for (unsigned k = 0; k < E; ++k)
            out[k] = ctx.vars[(size_t)n->aux * ctx.vStride
                              + (size_t)ctx.nbVar
                              * (size_t)(ctx.vcolBase + k)];
        return out;

    case NK_INLINE:
        // (batch inline env is per-column; legacy cFetch reads the operand
        //  stack — same values.)
        for (unsigned k = 0; k < E; ++k)
            out[k] = ctx.env[(size_t)n->aux * E + k];
        return out;

    case NK_NEG:
    {
        const T* a = evalBatchNode(d, n->kids[0], ctx);
        FP2_BATCH_CHK;
        for (unsigned k = 0; k < E; ++k) out[k] = -a[k];
        return out;
    }
    case NK_NOT:
    {
        const T* a = evalBatchNode(d, n->kids[0], ctx);
        FP2_BATCH_CHK;
        for (unsigned k = 0; k < E; ++k) out[k] = f2_truth(a[k]) ? T() : (T)1;
        return out;
    }

    case NK_BIN:
    {
        const T* a = evalBatchNode(d, n->kids[0], ctx);
        FP2_BATCH_CHK;
        const T* b = evalBatchNode(d, n->kids[1], ctx);
        FP2_BATCH_CHK;
        switch (n->aux)
        {
        case BO_ADD: for (unsigned k=0;k<E;++k) out[k]=a[k]+b[k]; return out;
        case BO_SUB: for (unsigned k=0;k<E;++k) out[k]=a[k]-b[k]; return out;
        case BO_MUL: for (unsigned k=0;k<E;++k) out[k]=a[k]*b[k]; return out;
        case BO_DIV:
            for (unsigned k=0;k<E;++k)
                if (b[k] == T()) { fp2BatchFail(ctx, DIVISION_BY_ZERO, (T)1); return nullptr; }
            for (unsigned k=0;k<E;++k) out[k]=a[k]/b[k];
            return out;
        case BO_MOD:
            for (unsigned k=0;k<E;++k)
                if (b[k] == T()) { fp2BatchFail(ctx, DIVISION_BY_ZERO, (T)1); return nullptr; }
            for (unsigned k=0;k<E;++k) out[k]=f2_mod(a[k],b[k]);
            return out;
        case BO_POW:
        {
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                if (fp2PowLiteralBatch(ctx, a, E, nv, n->kids[0], out))
                    return ctx.err ? nullptr : out;
            }
            for (unsigned k=0;k<E;++k)
                if (fp2PowDomainError(a[k], b[k]))
                { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return nullptr; }
            for (unsigned k=0;k<E;++k) out[k]=f2_pow(a[k],b[k]);
            return out;
        }
        case BO_EQ: for (unsigned k=0;k<E;++k) out[k]=f2_eq(a[k],b[k])?(T)1:T(); return out;
        case BO_NE: for (unsigned k=0;k<E;++k) out[k]=f2_ne(a[k],b[k])?(T)1:T(); return out;
        case BO_LT: for (unsigned k=0;k<E;++k) out[k]=f2_lt(a[k],b[k])?(T)1:T(); return out;
        case BO_LE: for (unsigned k=0;k<E;++k) out[k]=f2_le(a[k],b[k])?(T)1:T(); return out;
        case BO_GT: for (unsigned k=0;k<E;++k) out[k]=f2_lt(b[k],a[k])?(T)1:T(); return out;
        case BO_GE: for (unsigned k=0;k<E;++k) out[k]=f2_le(b[k],a[k])?(T)1:T(); return out;
        case BO_AND: for (unsigned k=0;k<E;++k) out[k]=(f2_truth(a[k])&&f2_truth(b[k]))?(T)1:T(); return out;
        case BO_OR:  for (unsigned k=0;k<E;++k) out[k]=(f2_truth(a[k])||f2_truth(b[k]))?(T)1:T(); return out;
        default: for (unsigned k=0;k<E;++k) out[k]=T(); return out;
        }
    }

    case NK_IF:
    {
        const T* c = evalBatchNode(d, n->kids[0], ctx);
        FP2_BATCH_CHK;
        bool valid = f2_truth(c[0]);
        bool diverged = false;
        for (unsigned k = 1; k < E; ++k)
            if (valid != f2_truth(c[k])) { diverged = true; break; }
        if (!diverged)
            return evalBatchNode(d, valid ? n->kids[1] : n->kids[2], ctx);
        if (!ctx.divergence)
        {
            fp2BatchFail(ctx, IF_FUNCT_ERROR, (T)5);
            return nullptr;
        }
        // Eval4 peel: dispatch the still-recursing (false) columns as ONE
        // vectorized sub-batch of the WHOLE function, carrying the composed
        // slot-column map; the main run continues down the true branch and
        // the peeled columns ride along as inert data until the write-back.
        std::vector<int> peelPos;
        for (unsigned k = 0; k < E; ++k)
            if (!(*ctx.peeled)[ctx.base + k] && !f2_truth(c[k]))
                peelPos.push_back((int)k);
        if (!peelPos.empty())
        {
            const unsigned nVars = d.varCount;
            T* segArgs = ctx.arena->alloc(peelPos.size() * nVars);
            std::vector<int> segCols(peelPos.size());
            std::vector<int> segMap(peelPos.size());
            for (size_t j = 0; j < peelPos.size(); ++j)
            {
                unsigned k = (unsigned)peelPos[j];
                segCols[j] = (int)colAt(k);          // run-absolute column
                segMap[j] = (int)colAt(k);           // composed slot column
                for (unsigned v = 0; v < nVars; ++v)
                    segArgs[j*nVars+v] =
                        ctx.vars[(size_t)v * ctx.vStride
                                 + (size_t)ctx.nbVar
                                 * (size_t)(ctx.vcolBase + k)];
            }
            T* segRes = ctx.arena->alloc(peelPos.size());
            T st = evalBatchRun(*ctx.d, segArgs, nVars, segRes,
                                (unsigned)peelPos.size(), 1,
                                ctx.SStride, ctx.SlotBase, true, &segMap,
                                segCols.data(), 0, ctx.depth, *ctx.arena);
            if (st != (T)6)
            {
                // Sub failed: its error code stands; the batch aborts with 0.
                fp2BatchFail(ctx, fp2StatusInt(st), (T)0);
                return nullptr;
            }
            for (size_t j = 0; j < peelPos.size(); ++j)
            {
                unsigned k = (unsigned)peelPos[j];
                (*ctx.peeled)[ctx.base + k] = 1;
                ctx.peelVal[ctx.base + k] = segRes[j];
            }
        }
        // Continue down the TRUE branch for ALL columns (peeled ones inert).
        return evalBatchNode(d, n->kids[1], ctx);
    }

    case NK_EVAL:
    {
        // Recursive self-call: column-major argument buffer, sub-run with
        // vStride=E, nbVar=1, inherited slot layout, inherited colMap and
        // divergence mode. Slots are shared (writes persist) — legacy parity.
        const unsigned N = (unsigned)n->kids.size();
        Fp2ArgSlots<T, 8> slots;
        const T** args = slots.use(N);
        for (unsigned i = 0; i < N; ++i)
        {
            args[i] = evalBatchNode(d, n->kids[i], ctx);
            FP2_BATCH_CHK;
        }
        T* evalArgs = ctx.arena->alloc((size_t)N * E);
        for (unsigned i = 0; i < N; ++i)
            std::memcpy(evalArgs + (size_t)i * E, args[i], E * sizeof(T));
        T* subRes = ctx.arena->alloc(E);
        T st = evalBatchRun(*ctx.d, N ? evalArgs : nullptr, 1,
                            subRes, E, E,
                            ctx.SStride, ctx.SlotBase, ctx.divergence,
                            ctx.colMap, ctx.scolsPtr, ctx.scolsOff,
                            ctx.depth, *ctx.arena);
        if (st == (T)5) { fp2BatchFail(ctx, IF_FUNCT_ERROR, (T)5); return nullptr; }
        if (st == (T)7) { fp2BatchFail(ctx, VAR_OVERFLOW, (T)7);  return nullptr; }
        if (st != (T)6) { fp2BatchFail(ctx, fp2StatusInt(st), st); return nullptr; }
        return subRes;
    }

    case NK_RAWCALL:
    {
        const size_t nk = n->kids.size();
        Fp2ArgSlots<T, 8> slots;
        const T** args = slots.use(nk);
        for (size_t i = 0; i < nk; ++i)
        {
            args[i] = evalBatchNode(d, n->kids[i], ctx);
            FP2_BATCH_CHK;
        }
        typedef T (*FnPtr)(const T*);
        FnPtr fn = (FnPtr)d.rawFuncs[n->aux].fn;
        T prm[8];
        T* prmHeap = nullptr;
        T* usePrm = prm;
        if (nk > 8) { prmHeap = ctx.arena->alloc(nk); usePrm = prmHeap; }
        for (unsigned k = 0; k < E; ++k)
        {
            for (size_t i = 0; i < nk; ++i) usePrm[i] = args[i][k];
            out[k] = fn(usePrm);
        }
        return out;
    }

    case NK_SUBCALL:
    {
        ParserData<T>& sub = *d.subFuncs[n->aux].data;
        if (sub.parseErrorType != FP_NO_ERROR)
        {
            if (sub.evalErrorType != 0)
            { fp2BatchFail(ctx, sub.evalErrorType, (T)0); return nullptr; }
            for (unsigned k = 0; k < E; ++k) out[k] = T();
            return out;
        }
        const unsigned P = (unsigned)n->kids.size();
        Fp2ArgSlots<T, 8> slots;
        const T** args = slots.use(P);
        for (unsigned i = 0; i < P; ++i)
        {
            args[i] = evalBatchNode(d, n->kids[i], ctx);
            FP2_BATCH_CHK;
        }
        T* subVars = ctx.arena->alloc((size_t)P * E);
        for (unsigned i = 0; i < P; ++i)
            std::memcpy(subVars + (size_t)i * E, args[i], E * sizeof(T));
        T* subRes = ctx.arena->alloc(E);
        sub.evalErrorType = 0;
        // different parser: it computes its own batch depth (0 = compute)
        T st = evalBatchRun(sub, subVars, 1, subRes, E, E,
                            ctx.SStride, ctx.SlotBase, ctx.divergence,
                            ctx.colMap, ctx.scolsPtr, ctx.scolsOff,
                            0, *ctx.arena);
        if (st == (T)5) { fp2BatchFail(ctx, IF_FUNCT_ERROR, (T)5); return nullptr; }
        if (st == (T)7) { fp2BatchFail(ctx, VAR_OVERFLOW, (T)7);  return nullptr; }
        if (st != (T)6) { fp2BatchFail(ctx, fp2StatusInt(st), st); return nullptr; }
        return subRes;
    }

    case NK_LET:
    {
        const T* v = evalBatchNode(d, n->kids[0], ctx);
        FP2_BATCH_CHK;
        for (unsigned k = 0; k < E; ++k)
            ctx.env[(size_t)n->aux * E + k] = v[k];
        return evalBatchNode(d, n->kids[1], ctx);
    }

    case NK_FUNC:
    {
        const unsigned id = n->aux;
        const size_t nk = n->kids.size();
        Fp2ArgSlots<T, 8> slots;
        const T** args = slots.use(nk);
        for (size_t i = 0; i < nk; ++i)
        {
            args[i] = evalBatchNode(d, n->kids[i], ctx);
            FP2_BATCH_CHK;
        }
        const T* x0 = args[0];

        switch (id)
        {
        // --- domain-checked (batch VM pairings) ---
        case B_SQRT:
            if constexpr (!Fp2IsComplex<T>::value)
                for (unsigned k = 0; k < E; ++k)
                    if (x0[k] < 0.0)
                    { fp2BatchFail(ctx, COTAN_FUNCT_ERROR, (T)0); return nullptr; }
            for (unsigned k = 0; k < E; ++k) out[k] = f2_sqrt(x0[k]);
            return out;
        case B_LOG: case B_LOG2: case B_LOG10:
            if constexpr (Fp2IsComplex<T>::value)
            {
                for (unsigned k = 0; k < E; ++k)
                    if (x0[k] == std::complex<double>(0.0))
                    { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return nullptr; }
            }
            else
            {
                for (unsigned k = 0; k < E; ++k)
                    if (!(x0[k] > 0.0))
                    { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return nullptr; }
            }
            for (unsigned k = 0; k < E; ++k)
                out[k] = id == B_LOG ? f2_log(x0[k])
                       : id == B_LOG2 ? f2_log2(x0[k]) : f2_log10(x0[k]);
            return out;
        case B_ACOS: case B_ASIN:
            if constexpr (!Fp2IsComplex<T>::value)
                for (unsigned k = 0; k < E; ++k)
                    if (x0[k] < -1.0 || x0[k] > 1.0)
                    { fp2BatchFail(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR, (T)0); return nullptr; }
            for (unsigned k = 0; k < E; ++k)
                out[k] = id == B_ACOS ? f2_acos(x0[k]) : f2_asin(x0[k]);
            return out;
        case B_ATANH:
            if constexpr (Fp2IsComplex<T>::value)
            {
                for (unsigned k = 0; k < E; ++k)
                    if (x0[k] == std::complex<double>(-1.0)
                        || x0[k] == std::complex<double>(1.0))
                    { fp2BatchFail(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR, (T)0); return nullptr; }
            }
            else
            {
                for (unsigned k = 0; k < E; ++k)
                    if (x0[k] <= -1.0 || x0[k] >= 1.0)
                    { fp2BatchFail(ctx, ARC_TRIGONOMETRIC_FUNCT_ERROR, (T)0); return nullptr; }
            }
            for (unsigned k = 0; k < E; ++k) out[k] = f2_atanh(x0[k]);
            return out;
        case B_POW:
        {
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                if (fp2PowLiteralBatch(ctx, x0, E, nv, n->kids[0], out))
                    return ctx.err ? nullptr : out;
            }
            const T* x1 = args[1];
            for (unsigned k = 0; k < E; ++k)
                if (fp2PowDomainError(x0[k], x1[k]))
                { fp2BatchFail(ctx, EXP_FUNCT_ERROR, (T)0); return nullptr; }
            for (unsigned k = 0; k < E; ++k) out[k] = f2_pow(x0[k], x1[k]);
            return out;
        }

        // --- reciprocal poles (error 1, return T(1)) ---
        case B_COT: case B_CSC: case B_SEC:
        case B_COTH: case B_SECH: case B_CSCH:
            for (unsigned k = 0; k < E; ++k)
            {
                T den = id == B_COT  ? f2_tan(x0[k])
                      : id == B_CSC  ? f2_sin(x0[k])
                      : id == B_SEC  ? f2_cos(x0[k])
                      : id == B_COTH ? f2_tanh(x0[k])
                      : id == B_SECH ? f2_cosh(x0[k])
                                     : f2_sinh(x0[k]);
                if (den == T()) { fp2BatchFail(ctx, DIVISION_BY_ZERO, (T)1); return nullptr; }
                out[k] = (T)1 / den;
            }
            return out;

        // --- slots (legacy stt arithmetic + bounds; error 7, return T(7)) ---
        case B_GET:
        case B_PSH:
        {
            const T* idxv = args[0];
            for (unsigned k = 0; k < E; ++k)
            {
                T stt = (T)ctx.SStride * idxv[k]
                      + (T)((long)ctx.SlotBase + (long)colAt(k));
                bool bad;
                if constexpr (Fp2IsComplex<T>::value)
                {
                    const std::complex<double> z(0.0);
                    const std::complex<double> sc((double)ctx.slotCount);
                    bad = ops::scalarizeC(stt) >= ops::scalarizeC(sc)
                       || ops::scalarizeC(stt) <  ops::scalarizeC(z);
                }
                else
                    bad = (double)stt >= (double)ctx.slotCount || (double)stt < 0.0;
                if (bad)
                { fp2BatchFail(ctx, VAR_OVERFLOW, (T)7); return nullptr; }
                size_t si;
                if constexpr (Fp2IsComplex<T>::value) si = (size_t)std::abs(stt);
                else                                  si = (size_t)std::fabs((double)stt);
                if (id == B_GET) out[k] = (*ctx.slots)[si];
                else { (*ctx.slots)[si] = args[1][k]; out[k] = (T)1; }
            }
            return out;
        }

        // --- plain ---
        case B_ABS:   for (unsigned k=0;k<E;++k) out[k]=f2_abs(x0[k]);   return out;
        case B_ACOSH: for (unsigned k=0;k<E;++k) out[k]=f2_acosh(x0[k]); return out;
        case B_ARG:   for (unsigned k=0;k<E;++k) out[k]=f2_arg(x0[k]);   return out;
        case B_ASINH: for (unsigned k=0;k<E;++k) out[k]=f2_asinh(x0[k]); return out;
        case B_ATAN:  for (unsigned k=0;k<E;++k) out[k]=f2_atan(x0[k]);  return out;
        case B_ATAN2: for (unsigned k=0;k<E;++k) out[k]=f2_atan2(args[0][k],args[1][k]); return out;
        case B_CBRT:  for (unsigned k=0;k<E;++k) out[k]=f2_cbrt(x0[k]);  return out;
        case B_CEIL:  for (unsigned k=0;k<E;++k) out[k]=f2_ceil(x0[k]);  return out;
        case B_CONJ:  for (unsigned k=0;k<E;++k) out[k]=f2_conj(x0[k]);  return out;
        case B_COS:   for (unsigned k=0;k<E;++k) out[k]=f2_cos(x0[k]);   return out;
        case B_COSH:  for (unsigned k=0;k<E;++k) out[k]=f2_cosh(x0[k]);  return out;
        case B_EXP:   for (unsigned k=0;k<E;++k) out[k]=f2_exp(x0[k]);   return out;
        case B_EXP2:  for (unsigned k=0;k<E;++k) out[k]=f2_exp2(x0[k]);  return out;
        case B_FLOOR: for (unsigned k=0;k<E;++k) out[k]=f2_floor(x0[k]); return out;
        case B_HYPOT: for (unsigned k=0;k<E;++k) out[k]=f2_hypot(args[0][k],args[1][k]); return out;
        case B_IMAG:  for (unsigned k=0;k<E;++k) out[k]=f2_imag(x0[k]);  return out;
        case B_INT:   for (unsigned k=0;k<E;++k) out[k]=f2_int(x0[k]);   return out;
        case B_MAX:   for (unsigned k=0;k<E;++k) out[k]=f2_max(args[0][k],args[1][k]); return out;
        case B_MIN:   for (unsigned k=0;k<E;++k) out[k]=f2_min(args[0][k],args[1][k]); return out;
        case B_POLAR: for (unsigned k=0;k<E;++k) out[k]=f2_polar(args[0][k],args[1][k]); return out;
        case B_REAL:  for (unsigned k=0;k<E;++k) out[k]=f2_real(x0[k]);  return out;
        case B_SIN:   for (unsigned k=0;k<E;++k) out[k]=f2_sin(x0[k]);   return out;
        case B_SINH:  for (unsigned k=0;k<E;++k) out[k]=f2_sinh(x0[k]);  return out;
        case B_TAN:   for (unsigned k=0;k<E;++k) out[k]=f2_tan(x0[k]);   return out;
        case B_TANH:  for (unsigned k=0;k<E;++k) out[k]=f2_tanh(x0[k]);  return out;
        case B_TRUNC: for (unsigned k=0;k<E;++k) out[k]=f2_trunc(x0[k]); return out;
        case B_ERF:   for (unsigned k=0;k<E;++k) out[k]=f2_erf(x0[k]);   return out;
        case B_ROUND: for (unsigned k=0;k<E;++k) out[k]=f2_round(x0[k]); return out;
        case B_SIGN:  for (unsigned k=0;k<E;++k) out[k]=f2_sign(x0[k]);  return out;

        default: for (unsigned k=0;k<E;++k) out[k]=T(); return out;
        }
    }

    default:
        for (unsigned k=0;k<E;++k) out[k]=T();
        return out;
    }
}
// ---------------------------------------------------------------------------
// Facade: Parser<T>.
// ---------------------------------------------------------------------------

// Deep-clone an arena, remapping child pointers. Returns the cloned root.
template<typename T>
static const Node<T>* fp2CloneArena(const ParserData<T>& s, ParserData<T>& t)
{
    std::unordered_map<const Node<T>*, size_t> idx;
    idx.reserve(s.arena.size() * 2 + 1);
    for (size_t i = 0; i < s.arena.size(); ++i)
    {
        idx[s.arena[i].get()] = i;
        t.arena.push_back(std::unique_ptr<Node<T> >(new Node<T>(*s.arena[i])));
    }
    for (auto& up : t.arena)
    {
        Node<T>& nn = *up;
        for (auto& k : nn.kids)
            if (k)
            {
                auto it = idx.find(k);
                k = (it != idx.end()) ? t.arena[it->second].get() : nullptr;
            }
    }
    if (!s.root) return nullptr;
    auto it = idx.find(s.root);
    return (it != idx.end()) ? t.arena[it->second].get() : nullptr;
}

template<typename T>
static void fp2CopyData(const ParserData<T>& s, ParserData<T>& t)
{
    t.parseErrorType = s.parseErrorType;
    t.evalErrorType  = s.evalErrorType;
    t.useDegrees     = s.useDegrees;
    t.errorLocation  = s.errorLocation;
    t.varNames       = s.varNames;
    t.constants      = s.constants;
    t.units          = s.units;
    t.rawFuncs       = s.rawFuncs;
    t.subFuncs       = s.subFuncs;
    t.inlineVarNames = s.inlineVarNames;
    t.varCount       = s.varCount;
    t.ownSlots       = s.ownSlots;
    t.sharedSlots    = s.sharedSlots;
    t.root = fp2CloneArena(s, t);
}

// Legacy CheckRecursiveLinking: does `from` transitively link to `target`?
template<typename T>
static bool fp2LinksBack(const ParserData<T>* from,
                         const ParserData<T>* target,
                         std::set<const ParserData<T>* >& seen)
{
    for (auto& s : from->subFuncs)
    {
        if (s.data == target) return true;
        if (seen.insert(s.data).second
            && fp2LinksBack(s.data, target, seen))
            return true;
    }
    return false;
}

// Legacy ParseVariables.
template<typename T>
static bool fp2ParseVariables(ParserData<T>& d, const std::string& vars)
{
    d.varNames.clear();
    const char* beginPtr = vars.c_str();
    const char* finalPtr = beginPtr + vars.size();
    while (beginPtr < finalPtr)
    {
        ExprParser<T>::skipSpace(beginPtr);
        std::string name;
        const unsigned nameLength = ExprParser<T>::readIdent(beginPtr, name);
        if (nameLength == 0
            || builtinIndexOf<T>(name.c_str(), nameLength) != BUILTIN_AMOUNT)
            return false;
        const char* endPtr = beginPtr + nameLength;
        ExprParser<T>::skipSpace(endPtr);
        if (endPtr != finalPtr && *endPtr != ',') return false;
        // A variable may not collide with any existing name-table entry
        // (legacy addNewNameData: var redefinition and type changes fail).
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

template<typename T> Parser<T>::Parser()
    : m(new ParserData<T>())
{
}

template<typename T> Parser<T>::Parser(const Parser<T>& other)
    : m(other.m)          // copy-on-write share, like the legacy Data refcount
{
}

template<typename T> Parser<T>& Parser<T>::operator=(const Parser<T>& other)
{
    if (this != &other)
    {
        std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
        fp2CopyData(*other.m, *nd);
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
        fp2CopyData(*m, *nd);
        m = nd;
    }
}

template<typename T>
void Parser<T>::ForceDeepCopy()
{
    std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
    fp2CopyData(*m, *nd);
    m = nd;
}

template<typename T>
int Parser<T>::Parse(const char* function, const std::string& vars,
                     bool useDegrees)
{
    detach();
    if (!fp2ParseVariables(*m, vars))
    {
        m->parseErrorType = INVALID_VARS;
        return (int)std::strlen(function);
    }

    // Legacy ParseFunction:
    m->useDegrees = useDegrees;
    m->parseErrorType = FP_NO_ERROR;
    m->inlineVarNames.clear();
    m->arena.clear();
    m->root = nullptr;

    ExprParser<T> parser(*m, function);
    if (!parser.run())
    {
        if (m->parseErrorType != FP_NO_ERROR)
            return (int)(m->errorLocation - function);
        return -1;   // legacy assert path (unreachable in practice)
    }
    return -1;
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
    return evalData(*m, vars);
}

template<typename T>
std::complex<double> Parser<T>::EvalC(const std::complex<double>* vars)
{
    if (m->parseErrorType != FP_NO_ERROR) return std::complex<double>(0.0);
    if constexpr (Fp2IsComplex<T>::value)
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
        return (double)evalData(*m, rv.data());
    }
}

template<typename T>
void Parser<T>::AllocateStackMemory(unsigned nbStack, int nbvar)
{
    // Legacy: mStackSave.resize(nbvar * nbStack). (The batch tile buffer
    // mStacki belongs to the phase-2 batch policy.)
    m->ownSlots.resize((size_t)nbStack * (size_t)(nbvar < 0 ? 0 : nbvar));
}

template<typename T>
void Parser<T>::SetSharedStackSave(std::vector<T>* slots)
{
    m->sharedSlots = slots;    // legacy: no copy-on-write here either
}

template<typename T>
bool Parser<T>::AddConstant(const std::string& name, T value)
{
    if (!fp2NameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;                       // var clash
    if (m->findUnit(name) || m->findRawFunc(name) >= 0
        || m->findSubFunc(name) >= 0) return false;                // type clash
    const T* existing = m->findConst(name);
    if (existing) { *const_cast<T*>(existing) = value; return true; }  // replace
    m->constants.push_back(std::make_pair(name, value));
    return true;
}

template<typename T>
bool Parser<T>::AddUnit(const std::string& name, T value)
{
    if (!fp2NameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findRawFunc(name) >= 0
        || m->findSubFunc(name) >= 0) return false;
    const T* existing = m->findUnit(name);
    if (existing) { *const_cast<T*>(existing) = value; return true; }
    m->units.push_back(std::make_pair(name, value));
    return true;
}

template<typename T>
bool Parser<T>::AddFunction(const std::string& name, FunctionPtr fn,
                            unsigned params)
{
    if (!fp2NameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findUnit(name)
        || m->findSubFunc(name) >= 0) return false;
    int ri = m->findRawFunc(name);
    RawEntry e; e.name = name; e.params = params; e.fn = (const void*)fn;
    if (ri >= 0) { m->rawFuncs[ri] = e; return true; }
    m->rawFuncs.push_back(e);
    return true;
}

template<typename T>
bool Parser<T>::AddFunction(const std::string& name, Parser<T>& subParser)
{
    if (!fp2NameIsIdent(name)) return false;
    if (subParser.m == m) return false;                 // direct self-link
    std::set<const ParserData<T>* > seen;
    if (fp2LinksBack(subParser.m.get(), m.get(), seen)) return false;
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
    if constexpr (Fp2IsComplex<T>::value) return (T)ops::epsilonC();
    else                                  return ops::epsilonD();
}

template<typename T>
void Parser<T>::setEpsilon(T value)
{
    if constexpr (Fp2IsComplex<T>::value) ops::epsilonC() = value;
    else                                  ops::epsilonD() = (double)value;
}

template<typename T>
unsigned Parser<T>::variablesAmount() const
{
    return m->varCount;
}

// ---- Phase 2 facade: batched evaluation ---------------------------------

template<typename T>
T Parser<T>::Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride, unsigned slotStride,
                   unsigned slotOffset)
{
    (void)position;   // legacy SP entry point; -1 in all app usage
    Fp2Arena<T> arena;    // one chunked bump arena per top-level call
    return evalBatchRun(*m, Vars, Nbvar, results, NbStack, vStride,
                        slotStride, slotOffset, false, nullptr, nullptr, 0, 0, arena);
}

template<typename T>
T Parser<T>::Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride, unsigned slotStride,
                   unsigned slotOffset)
{
    (void)position;
    Fp2Arena<T> arena;
    return evalBatchRun(*m, Vars, Nbvar, results, NbStack, vStride,
                        slotStride, slotOffset, true, nullptr, nullptr, 0, 0, arena);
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
    Fp2Arena<T> arena;
    return evalBatchRun(*m, Vars, NbVar, results, NbStack, vStride,
                        slotStride, slotOffset, divergence, pcm, nullptr, 0, 0, arena);
}

// ---------------------------------------------------------------------------
// Explicit instantiations (phase 1: double + complex<double>).
// ---------------------------------------------------------------------------
template class Parser<double>;
template class Parser<std::complex<double> >;

} // namespace fp2