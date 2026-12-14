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

// compiler folds '-literal' into its immediate).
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
    // Compile the flat bytecode program for the batched engines. Post-parse
    // mutators (AddConstant/AddUnit/AddFunction) never touch the AST and
    // literals are baked at parse time, so the program stays valid.
    fp2CompileProgram(*m);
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
    // Persistent per-thread arena: chunks stay allocated and cache-warm
    // across calls (reset() reuses them) — same execution model as the
    // legacy engine's persistent operand-stack buffer.
    thread_local Fp2Arena<T> tlsArena;
    tlsArena.reset();
    return fp2RunVM(*m, Vars, Nbvar, results, NbStack, vStride,
                    slotStride, slotOffset, false, nullptr, nullptr, 0, tlsArena);
}

template<typename T>
T Parser<T>::Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride, unsigned slotStride,
                   unsigned slotOffset)
{
    (void)position;
    thread_local Fp2Arena<T> tlsArena;
    tlsArena.reset();
    return fp2RunVM(*m, Vars, Nbvar, results, NbStack, vStride,
                    slotStride, slotOffset, true, nullptr, nullptr, 0, tlsArena);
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
    thread_local Fp2Arena<T> tlsArena;
    tlsArena.reset();
    return fp2RunVM(*m, Vars, NbVar, results, NbStack, vStride,
                    slotStride, slotOffset, divergence, pcm, nullptr, 0, tlsArena);
}

// ---------------------------------------------------------------------------
// Explicit instantiations (phase 1: double + complex<double>).
// ---------------------------------------------------------------------------
template class Parser<double>;
template class Parser<std::complex<double> >;

} // namespace fp2