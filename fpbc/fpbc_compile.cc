/***************************************************************************\
|*  fpbc â€” single-pass compiler: source text -> flat bytecode program.      *|
|*                                                                         *|
|*  There is no AST: the recursive-descent grammar below emits instructions *|
|*  directly while parsing (every rule leaves exactly one value on the      *|
|*  virtual operand stack). Parse-time folding baked into the stream:       *|
|*   - literal exponents -> DUP/SQR/MUL(+INV) powi chains or OP_POW_TAIL;   *|
|*   - e^x / 2^x         -> exp()/exp2() builtin calls;                     *|
|*   - '-literal'        -> a single negated PUSH_LIT (descriptor tracked); *|
|*   - degree-mode angle conversions, unit suffixes.                        *|
|*                                                                         *|
|*  Each parse level returns a small value-class descriptor so the pow      *|
|*  rules can reproduce the legacy node inspections exactly:                *|
|*   LEAF     literal/constant (one '-' may be folded in â€” matching the     *|
|*            legacy fp2LiteralValue which sees through ONE NEG only);      *|
|*   NEVERNEG ! results, comparison/logic binary results and calls to       *|
|*            sqrt/hypot/abs/acos/cosh (legacy IsNeverNegativeValueOpcode); *|
|*   OTHER    everything else. Parenthesized expressions and operator-free  *|
|*            precedence levels pass their operand's descriptor through,    *|
|*            exactly like the legacy AST passthrough.                      *|
\***************************************************************************/

#include "fpbc_internal.h"
#include "fpbc_ops.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

#ifdef FPBC_PROF
double g_fpbcPhaseNs[5];   // global scope, matching the header declaration
unsigned long g_fpbcCountEmits = 0;   // instructions emitted
unsigned long g_fpbcCountIdents = 0;  // identifier tokens resolved in parseElement
unsigned long g_fpbcCountLits = 0;    // literal tokens parsed
#endif

namespace fpbc {

// ---------------------------------------------------------------------------
// Builtin function table (name, params, flags) â€” mirrors the legacy
// FUNCTIONPARSERTYPES::Functions[] array one-for-one.
// ---------------------------------------------------------------------------
const BuiltinDef kBuiltinTable[BUILTIN_AMOUNT] =
{
    /* B_ABS    */ { "abs",   1, 0 },
    /* B_ACOS   */ { "acos",  1, BF_ANGLE_OUT },
    /* B_ACOSH  */ { "acosh", 1, BF_ANGLE_OUT },
    /* B_ARG    */ { "arg",   1, BF_ANGLE_OUT | BF_COMPLEX_ONLY },
    /* B_ASIN   */ { "asin",  1, BF_ANGLE_OUT },
    /* B_ASINH  */ { "asinh", 1, BF_ANGLE_OUT },
    /* B_ATAN   */ { "atan",  1, BF_ANGLE_OUT },
    /* B_ATAN2  */ { "atan2", 2, BF_ANGLE_OUT },
    /* B_ATANH  */ { "atanh", 1, 0 },
    /* B_CBRT   */ { "cbrt",  1, 0 },
    /* B_CEIL   */ { "ceil",  1, 0 },
    /* B_CONJ   */ { "conj",  1, BF_COMPLEX_ONLY },
    /* B_COS    */ { "cos",   1, BF_ANGLE_IN },
    /* B_COSH   */ { "cosh",  1, BF_ANGLE_IN },
    /* B_COT    */ { "cot",   1, BF_ANGLE_IN },
    /* B_CSC    */ { "csc",   1, BF_ANGLE_IN },
    /* B_EXP    */ { "exp",   1, 0 },
    /* B_EXP2   */ { "exp2",  1, 0 },
    /* B_FLOOR  */ { "floor", 1, 0 },
    /* B_GET    */ { "get",   1, 0 },
    /* B_HYPOT  */ { "hypot", 2, 0 },
    /* B_IF     */ { "if",    0, 0 },
    /* B_IMAG   */ { "imag",  1, BF_COMPLEX_ONLY },
    /* B_INT    */ { "int",   1, 0 },
    /* B_LOG    */ { "log",   1, 0 },
    /* B_LOG10  */ { "log10", 1, 0 },
    /* B_LOG2   */ { "log2",  1, 0 },
    /* B_MAX    */ { "max",   2, 0 },
    /* B_MIN    */ { "min",   2, 0 },
    /* B_POLAR  */ { "polar", 2, BF_ANGLE_IN | BF_COMPLEX_ONLY },
    /* B_POW    */ { "pow",   2, 0 },
    /* B_PSH    */ { "psh",   2, 0 },
    /* B_REAL   */ { "real",  1, BF_COMPLEX_ONLY },
    /* B_SEC    */ { "sec",   1, BF_ANGLE_IN },
    /* B_SIN    */ { "sin",   1, BF_ANGLE_IN },
    /* B_SINH   */ { "sinh",  1, BF_ANGLE_IN },
    /* B_SQRT   */ { "sqrt",  1, 0 },
    /* B_TAN    */ { "tan",   1, BF_ANGLE_IN },
    /* B_TANH   */ { "tanh",  1, BF_ANGLE_IN },
    /* B_TRUNC  */ { "trunc", 1, 0 },
    /* B_COTH   */ { "coth",  1, BF_ANGLE_IN },
    /* B_CSCH   */ { "csch",  1, BF_ANGLE_IN },
    /* B_ERF    */ { "erf",   1, 0 },
    /* B_ROUND  */ { "round", 1, 0 },
    /* B_SECH   */ { "sech",  1, BF_ANGLE_IN },
    /* B_SIGN   */ { "sign",  1, 0 },
    /* B_EVAL   */ { "eval",  0, 0 },
};

// Legacy parse-error message table (ErrorMsg()).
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
// Lexer helpers.
// ---------------------------------------------------------------------------

// Legacy SkipSpace: ASCII whitespace plus the Unicode space characters the
// legacy tokenizer accepts (NBSP, U+2000..U+200A, U+202F, U+205F, U+3000).
void fbSkipSpace(const char*& s)
{
    for (;;)
    {
        const unsigned char c = (unsigned char)*s;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v')
        { ++s; continue; }
        if (c == 0xC2 && (unsigned char)s[1] == 0xA0)
        { s += 2; continue; }
        if (c == 0xE2 && (unsigned char)s[1] == 0x80)
        {
            const unsigned char c2 = (unsigned char)s[2];
            if ((c2 >= 0x80 && c2 <= 0x8A) || c2 == 0xAF || c2 == 0x9F)
            { s += 3; continue; }
        }
        if (c == 0xE3 && (unsigned char)s[1] == 0x80
            && (unsigned char)s[2] == 0x80)
        { s += 3; continue; }
        break;
    }
}

// Legacy containsOnlyValidIdentifierChars().
bool fbNameIsIdent(const std::string& name)
{
    if (name.empty()) return false;
    const unsigned char* u = (const unsigned char*)name.c_str();
    if (!fbIdentStart(u[0])) return false;
    unsigned i = 0;
    while (u[i] && fbIdentChar(u[i])) ++i;
    return i == name.size();
}

unsigned fbReadIdent(const char* s, std::string& out)
{
    if (!fbIdentStart((unsigned char)*s)) return 0;
    unsigned n = 0;
    while (fbIdentChar((unsigned char)s[n])) ++n;
    out.assign(s, n);
    return n;
}

// ---------------------------------------------------------------------------
// Operand-stack delta per opcode — the contract documented at emit().
// Tabulated for the hot path; EVAL/PCALL/RAWCALL depend on their argument
// (param count) and stay branches in emit(). Built once before main.
// ---------------------------------------------------------------------------
struct FbDeltaTable
{
    signed char v[0x150];   // covers every opcode incl. OP_FBASE + id
    FbDeltaTable()
    {
        for (unsigned i = 0; i < 0x150u; ++i) v[i] = 0;
        v[OP_PUSH_VAR] = v[OP_PUSH_LIT] = v[OP_FETCH] = v[OP_DUP] = 1;
        static const unsigned collapsing[] = {
            OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW,
            OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_AND, OP_OR,
            OP_JZ, OP_PSH };
        for (unsigned op : collapsing) v[op] = -1;
        static const unsigned multiArg[] = {
            B_MAX, B_MIN, B_HYPOT, B_ATAN2, B_POLAR, B_POW };
        for (unsigned id : multiArg) v[OP_FBASE + id] = -1;
    }
};
inline const FbDeltaTable kFbDelta = {};

// ---------------------------------------------------------------------------
// Fast decimal literal parsing.
//
// Bit-exact with std::strtod for every input whose significand has <= 15
// significant digits and whose decimal exponent lands in [-22, 22]: the
// mantissa (< 10^15 < 2^53) and the power of ten (5^k <= 5^22 < 2^53 for
// k <= 22) are BOTH exactly representable as doubles, so the IEEE multiply
// / divide below is correctly rounded — identical to what a correctly
// rounded strtod must return. The app never calls setlocale(), so '.' is
// always the decimal separator (a ',' input fails this scanner and falls
// back to strtod, preserving legacy locale behaviour exactly).
// Everything else (long significands, extreme exponents, "." alone) returns
// false and the caller uses std::strtod.
// ---------------------------------------------------------------------------
static const double kPow10[] = {
    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9,
    1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19,
    1e20, 1e21, 1e22 };

static inline bool fbFastNumber(const char* s, double& outVal, const char*& end)
{
    unsigned long long mant = 0;
    int ndig = 0;          // significant digits stored in mant
    int exp10 = 0;         // value == mant * 10^exp10
    bool sawDigit = false;
    const char* q = s;

    while (*q >= '0' && *q <= '9')
    {
        sawDigit = true;
        if (mant == 0)
        { if (*q == '0') { ++q; continue; } }   // leading zero: no value
        else if (ndig == 15) return false;      // significand too long
        mant = mant * 10 + (unsigned)(*q - '0');
        ++ndig;
        ++q;
    }

    if (*q == '.')
    {
        ++q;
        while (*q >= '0' && *q <= '9')
        {
            --exp10;                            // every fraction digit shifts
            sawDigit = true;
            if (mant == 0)
            { if (*q == '0') { ++q; continue; } }
            else if (ndig == 15) return false;
            mant = mant * 10 + (unsigned)(*q - '0');
            ++ndig;
            ++q;
        }
    }

    int e10 = 0;
    if (*q == 'e' || *q == 'E')
    {
        const char* save = q;
        ++q;
        bool neg = false;
        if (*q == '+' || *q == '-') { neg = (*q == '-'); ++q; }
        int ev = 0, ed = 0;
        while (*q >= '0' && *q <= '9')
        {
            if (ev < 1000) ev = ev * 10 + (*q - '0');   // clamp -> fallback
            ++ed; ++q;
        }
        if (ed == 0) q = save;                 // "1e": exponent not part of number
        else e10 = neg ? -ev : ev;
    }

    if (!sawDigit) return false;               // "." alone -> strtod path errors
    exp10 += e10;
    if (exp10 < -22 || exp10 > 22) return false;

    const double m = (double)mant;             // exact: mant < 2^53
    outVal = (exp10 >= 0) ? m * kPow10[exp10]  // exact operands -> correctly rounded
                          : m / kPow10[-exp10];
    end = q;
    return true;
}



// Degree/radian factors for the current value type (exact legacy constants).
template<typename T> T fbDegFactor();
template<> double fbDegFactor<double>() { return ops::degToRad(); }
template<> std::complex<double> fbDegFactor<std::complex<double> >()
{ return ops::degToRadC(); }
template<typename T> T fbRadFactor();
template<> double fbRadFactor<double>() { return ops::radToDeg(); }
template<> std::complex<double> fbRadFactor<std::complex<double> >()
{ return ops::radToDegC(); }

// ---------------------------------------------------------------------------
// The compiler.
// ---------------------------------------------------------------------------

// Value-class descriptor (see file header).
template<typename T>
struct FbDesc
{
    enum { OTHER = 0, LEAF, NEG_LEAF, NEVERNEG } cls;
    T val;   // literal/constant value (LEAF / NEG_LEAF)
};

template<typename T>
class Compiler
{
public:
    Compiler(ParserData<T>& data, const char* src)
        : d(data), p(src), cur(0) {}

    bool run();

private:
    ParserData<T>&  d;
    const char*     p;
    Program<T>*     prog;      // == &d.program once compiling starts
    unsigned        cur;       // current operand-stack depth (emit tracking)

    const char* fail(int type);

    // Emit one instruction with exact operand-stack depth accounting.
    // The deltas below are the contract shared by BOTH engines:
    //   pushes +1; collapsing ops -1; in-place ops (NEG/NOT/SQR/INV/JMP/
    // GET/POW_TAIL and unary FBASE) 0; calls collapse N args -> 1 result.
    void emit(unsigned op, unsigned arg = 0)
    {
#ifdef FPBC_PROF
        ++g_fpbcCountEmits;
#endif
        // Incremental literal folding (legacy fires its peephole rules during
        // compilation too): [PUSH_LIT a][PUSH_LIT b] <arith> collapses to one
        // PUSH_LIT of the folded value. Bit-exact by construction — same IEEE
        // operations, same order as the old finalize() pass; DIV/MOD stay
        // unfolded when the divisor literal is zero so the runtime error
        // semantics survive. Folding at emit time means no instruction index
        // ever shifts afterwards, so finalize() needs no jump remap.
        if ((op == OP_ADD || op == OP_SUB || op == OP_MUL
          || op == OP_DIV || op == OP_MOD)
            && prog->code.size() >= 2)
        {
            const size_t sz = prog->code.size();
            if (prog->code[sz-1].op == OP_PUSH_LIT
                && prog->code[sz-2].op == OP_PUSH_LIT)
            {
                // code[sz-2] was pushed FIRST -> left operand; code[sz-1]
                // last -> right operand. (Swapping these silently breaks
                // SUB/DIV/MOD: 10-4-3 must fold as (10-4)-3, not 4-10.)
                const T a = prog->lits[prog->code[sz-2].arg];
                const T b = prog->lits[prog->code[sz-1].arg];
                bool foldable = true;
                if ((op == OP_DIV || op == OP_MOD) && b == T())
                    foldable = false;   // keep the runtime error
                if (foldable)
                {
                    T v;
                    switch (op)
                    {
                    case OP_ADD: v = a + b; break;
                    case OP_SUB: v = a - b; break;
                    default:     v = a * b; break;   // MUL
                    }
                    // Legacy folds literal division as a * (1/b), not a/b:
                    // verified empirically against legacy PrintByteCode/Eval
                    // (e.g. 437585453/10000 -> 43758.545300000005, which is
                    // a*(1/b), one ulp off the correctly-rounded quotient).
                    if (op == OP_DIV) v = a * (T(1) / b);
                    else if (op == OP_MOD) v = fb_mod(a, b);
                    prog->code.resize(sz - 2);
                    cur -= 2;               // the two literal pushes go away
                    op  = OP_PUSH_LIT;
                    arg = litIndex(v);
                }
            }
        }
        prog->code.push_back(FbInstr{op, arg});
        int delta;
        if      (op == OP_EVAL) delta = 1 - (int)arg;
        else if (op == OP_PCALL || op == OP_RAWCALL)
                                 delta = 1 - (int)(arg >> 16);
        else                     delta = kFbDelta.v[op];
        cur += (unsigned)delta;
        if ((int)cur > (int)prog->maxDepth) prog->maxDepth = cur;
    }

    unsigned litIndex(const T& v)
    { return (unsigned)(prog->lits.push_back(v), prog->lits.size() - 1); }

    // --- grammar chain (lowest to highest precedence) -----------------------
    bool parseExpression(FbDesc<T>& out);   // '|' chain
    bool parseAnd(FbDesc<T>& out);          // '&' chain
    bool parseComparison(FbDesc<T>& out);   // legacy chained-comparison loop
    bool parseAddition(FbDesc<T>& out);
    bool parseMult(FbDesc<T>& out);         // '*' '/' '%'
    bool parseUnary(FbDesc<T>& out);        // '-' '!'
    bool parsePow(FbDesc<T>& out);          // '^' (right-assoc, unary rhs)
    bool parseElement(FbDesc<T>& out);      // literal | identifier | '(' expr ')'

    // --- pow helpers ---------------------------------------------------------
    void emitPowiChain(long n);                       // DUP/SQR/MUL(+INV)
    // Literal-exponent expansion for '^' / pow(): operates IN PLACE on the
    // base, so the speculatively emitted exponent instructions (from
    // codeMark) are truncated away. Returns true when consumed.
    bool tryLiteralPow(const FbDesc<T>& base, const FbDesc<T>& exp,
                       size_t codeMark, unsigned curSaved);

    // --- call-argument parsing (mirrors CompileFunctionParams) ---------------
    // Parses "( a1, ..., aN )" with each argument emitted in turn. The
    // caller emits the call opcode afterwards.
    bool parseCallArgs(unsigned required);
    // pow(a, b) with the literal-exponent compile-away path (needs the
    // descriptor/code mark BETWEEN the two arguments).
    bool parsePowCall(FbDesc<T>& out);
    // Parses if(a,b,c): emits cond / JZ / then / JMP / else inline.
    bool parseIf();

    // --- literal -------------------------------------------------------------
    bool parseLiteral(FbDesc<T>& out);      // strtod + legacy 0x hex fallback

    void transformSquareComparisons();  // legacy optimizer square-cmp rewrite
    void finalize();       // peephole folding + jump remap + finishProgram
    void finishProgram();  // tile-size formula + valid flag
};

// --- error helper (mirrors SetErrorType) ------------------------------------
template<typename T>
const char* Compiler<T>::fail(int type)
{
    d.parseErrorType = type;
    d.errorLocation = p;
    return nullptr;
}

// Legacy CompilePowi opcode chain: DUP/SQR pieces followed by the trailing
// MULs, an exact mirror of the scalar stack dance (multiplication order
// preserved bit-for-bit).
template<typename T>
void Compiler<T>::emitPowiChain(long n)
{
    long numMuls = 0;
    while (n > 1)
    {
        int f = fbPowiFactor(n);
        if (f)
        {
            emitPowiChain(f);   // recursion flushes its own muls
            n /= f;
            continue;
        }
        if (!(n & 1)) { emit(OP_SQR); n >>= 1; }
        else          { emit(OP_DUP); n -= 1; ++numMuls; }
    }
    while (numMuls-- > 0) emit(OP_MUL);
}

// Legacy TryCompilePowi literal-exponent expansion for '^' / pow().
// Operates IN PLACE on the base, so the exponent instructions emitted
// speculatively are truncated away (codeMark). Returns true when consumed;
// false = keep the emitted exponent code and use the plain cPow path.
//
// Structure-for-structure mirror of the legacy algorithm:
//  1. Doubling loop: changed_immed starts at the literal and doubles up to
//     sqrt_count=4 times; each step tests makeLongInteger/isLongInteger plus
//     IsEligibleIntPowiExponent. On a hit it emits [cSqrt x(k-1)] +
//     [cRSqrt when k==1 && exponent<0, flipping the sign] + CompilePowi(|e|)
//     + cInv if still negative — so x^0.5 -> Sqrt(x), x^-0.5 -> RSqrt(x),
//     x^-2 -> SQR+INV, etc.
//  2. Otherwise an exp(n*log(x)) tail (OP_POW_TAIL) when the base can never
//     be negative (legacy IsNeverNegativeValueOpcode — gates BOTH real and
//     complex value types), else the plain cPow opcode at runtime.
//
// Legacy integer tests mirrored EXACTLY, quirks included (all verified
// empirically against legacy PrintByteCode output):
//  - fp_int() rounds away from zero, so isLongInteger(v) holds precisely
//    when v is an integral double (guarded here against long-cast UB).
//  - complex makeLongInteger() uses std::abs(), so the comparison
//    z == T(makeLongInteger(z)) FAILS for every negative real literal:
//    Z^-2 / Z^-3 never enter the powi chain and stay a runtime cPow.
//  - BUT two peephole rules in fp_opcode_add.inc (rules 335/336) fire on
//    the FOLDED constant exponent for BOTH value types, before/independent
//    of the integer test: x^(-1) -> INV and x^(-0.5) -> RSQRT. So legacy
//    compiles Z^-1 as [INV] (err=DIVISION_BY_ZERO on zero base) while
//    Z^-2 stays a plain pow opcode. Do NOT "improve" either behaviour.
//
// Descriptor convention: LEAF/NEG_LEAF .val stores the literal AS WRITTEN;
// the effective numeric value is -val for NEG_LEAF. For complex T only the
// real part participates (legacy fp2LiteralValue behaviour).
template<typename T>
bool Compiler<T>::tryLiteralPow(const FbDesc<T>& base, const FbDesc<T>& exp,
                                size_t codeMark, unsigned curSaved)
{
    double nv;
    if constexpr (FbIsComplex<T>::value)
    {
        if      (exp.cls == FbDesc<T>::LEAF)     nv =  exp.val.real();
        else if (exp.cls == FbDesc<T>::NEG_LEAF) nv = -exp.val.real();
        else return false;
    }
    else
    {
        if      (exp.cls == FbDesc<T>::LEAF)     nv =  (double)exp.val;
        else if (exp.cls == FbDesc<T>::NEG_LEAF) nv = -(double)exp.val;
        else return false;
    }

    // Peephole rules for the folded constant exponent (legacy .inc rules
    // 335/336): x^-1 -> INV, x^-0.5 -> RSQRT. For real T these are already
    // produced by the doubling loop below with identical opcodes, so firing
    // them here first is behaviour-neutral; for complex T they are the ONLY
    // negative exponents that compile away (see comment above).
    if (nv == -1.0)
    {
        prog->code.resize(codeMark);
        cur = curSaved;
        emit(OP_INV);
        return true;
    }
    if (nv == -0.5)
    {
        prog->code.resize(codeMark);
        cur = curSaved;
        emit(OP_RSQRT);
        return true;
    }

    // Legacy doubling loop over changed_immed (= nv * 2^sqrtCount).
    double changed = nv;
    for (int sqrtCount = 0; ; ++sqrtCount)
    {
        const bool inRange = !(std::fabs(changed) >= 9.2e18); // long-cast guard
        bool   longInt = false;
        long   ie      = 0;
        // NOTE: keep BOTH branches fully braced! GCC 16.2 (MinGW-W64 r3)
        // silently drops a braceless inner 'if' under the ELSE of an
        // 'if constexpr' in template bodies — it compiled away the whole
        // assignment for real T while the complex instantiation kept working.
        // Minimal repro: scratchpad dbg15_min.cc. Do not "simplify" this.
        if constexpr (FbIsComplex<T>::value)
        {
            // abs-based legacy test: only NON-NEGATIVE integral literals pass.
            if (inRange && changed >= 0.0 && changed == std::floor(changed))
            { longInt = true; ie = (long)changed; }
        }
        else
        {
            if (inRange && changed == std::floor(changed))
            { longInt = true; ie = (long)changed; }
        }

        if (longInt && fbPowiEligible(ie))
        {
            long absExp = ie < 0 ? -ie : ie;
            prog->code.resize(codeMark);   // pop the speculative cPow immed+op
            cur = curSaved;                // (maxDepth keeps the historical max)

            int scc = sqrtCount;
            while (scc > 0)
            {
                unsigned op = OP_FBASE + B_SQRT;
                if (scc == 1 && ie < 0)    // dead for complex T (ie >= 0 there)
                { op = OP_RSQRT; ie = -ie; }   // legacy flips sign, skips INV
                emit(op);
                --scc;
            }
            emitPowiChain(absExp);         // covers the legacy even pre-step
            if (ie < 0) emit(OP_INV);      // trailing reciprocal for x^-n
            return true;
        }
        if (sqrtCount >= 4) break;
        changed += changed;
    }

    // Tail: exp(n*log(x)) with the ORIGINAL literal — legacy gates on the
    // base's last opcode being never-negative, for real AND complex types.
    if (base.cls == FbDesc<T>::NEVERNEG)
    {
        prog->code.resize(codeMark);
        cur = curSaved;
        emit(OP_POW_TAIL, litIndex(T(nv)));
        return true;
    }
    return false;   // plain cPow path: the emitted exponent stays on stack
}

// --- grammar ---------------------------------------------------------------

template<typename T>
bool Compiler<T>::parseExpression(FbDesc<T>& out)
{
    // Legacy CompileExpression skips spaces at the top of its loop â€” this
    // is what makes 'if(1, psh(...))', 'f( x )' and 'a := 2 ; ...' parse.
    fbSkipSpace(p);
    if (!parseAnd(out)) return false;
    while (*p == '|')
    {
        ++p;
        fbSkipSpace(p);
        FbDesc<T> r;
        if (!parseAnd(r)) return false;
        emit(OP_OR);
        out.cls = FbDesc<T>::NEVERNEG;   // logic result: never negative
    }
    return true;
}

template<typename T>
bool Compiler<T>::parseAnd(FbDesc<T>& out)
{
    if (!parseComparison(out)) return false;
    while (*p == '&')
    {
        ++p;
        fbSkipSpace(p);
        FbDesc<T> r;
        if (!parseComparison(r)) return false;
        emit(OP_AND);
        out.cls = FbDesc<T>::NEVERNEG;
    }
    return true;
}

// Legacy chained-comparison loop, reproduced structure-for-structure: the
// first emission combines (operand0, operand1) and each subsequent one
// combines the accumulated result with the next operand â€” so '1<x<2' runs
// ((1<x)<2), exactly like the legacy bytecode (quirk included). On the
// stack this is simply "emit operand, emit comparison opcode" per step.
template<typename T>
bool Compiler<T>::parseComparison(FbDesc<T>& out)
{
    if (!parseAddition(out)) return false;   // passthrough desc when no cmp
    unsigned op = 0;
    for (;;)
    {
        switch (*p)
        {
        case '=': ++p; op = OP_EQ; break;
        case '!':
            if (p[1] == '=') { p += 2; op = OP_NE; }
            else return true;   // lone '!': left for the outer level
            break;
        case '<':
            if (p[1] == '=') { p += 2; op = OP_LE; }
            else { ++p; op = OP_LT; }
            break;
        case '>':
            if (p[1] == '=') { p += 2; op = OP_GE; }
            else { ++p; op = OP_GT; }
            break;
        default: return true;
        }
        fbSkipSpace(p);
        FbDesc<T> r;
        if (!parseAddition(r)) return false;
        emit(op);
        out.cls = FbDesc<T>::NEVERNEG;   // comparison result: never negative
    }
}

template<typename T>
bool Compiler<T>::parseAddition(FbDesc<T>& out)
{
    if (!parseMult(out)) return false;
    for (;;)
    {
        unsigned op;
        if      (*p == '+') op = OP_ADD;
        else if (*p == '-') op = OP_SUB;
        else return true;
        ++p;
        fbSkipSpace(p);
        FbDesc<T> r;
        if (!parseMult(r)) return false;
        emit(op);
        out.cls = FbDesc<T>::OTHER;   // arithmetic result
    }
}

template<typename T>
bool Compiler<T>::parseMult(FbDesc<T>& out)
{
    if (!parseUnary(out)) return false;
    for (;;)
    {
        unsigned op;
        if      (*p == '*') op = OP_MUL;
        else if (*p == '/') op = OP_DIV;
        else if (*p == '%') op = OP_MOD;
        else return true;
        ++p;
        fbSkipSpace(p);
        FbDesc<T> r;
        if (!parseUnary(r)) return false;
        emit(op);
        out.cls = FbDesc<T>::OTHER;
    }
}

template<typename T>
bool Compiler<T>::parseUnary(FbDesc<T>& out)
{
    if (*p == '-')
    {
        ++p;
        fbSkipSpace(p);
        FbDesc<T> operand;
        if (!parseUnary(operand)) return false;
        // '-literal' folds into a single negated PUSH_LIT. The descriptor
        // only sees through ONE fold (legacy fp2LiteralValue inspects one
        // NEG node), so '- -2' becomes OTHER and takes the plain pow path.
        if (operand.cls == FbDesc<T>::LEAF)
        {
            // The PUSH_LIT was already emitted; negate it in place. The
            // descriptor keeps the ORIGINAL value and marks NEG_LEAF so the
            // pow rules see through this ONE fold (legacy fp2LiteralValue).
            emit(OP_NEG);
            out.cls = FbDesc<T>::NEG_LEAF;
            out.val = operand.val;   // as written; effective value is -val
            return true;
        }
        emit(OP_NEG);                    // operand code already on the stack
        out.cls = FbDesc<T>::OTHER;
        return true;
    }
    if (*p == '!')
    {
        ++p;
        fbSkipSpace(p);
        FbDesc<T> operand;
        if (!parseUnary(operand)) return false;
        emit(OP_NOT);
        out.cls = FbDesc<T>::NEVERNEG;      // legacy IsNeverNegativeValueOpcode
        return true;
    }
    return parsePow(out);
}

template<typename T>
bool Compiler<T>::parsePow(FbDesc<T>& out)
{
    // markBase/curAtBase: state before the base element's code. The e^x /
    // 2^x fold below must DISCARD the base instructions (legacy pops the
    // immediate off mByteCode and decrements mStackPtr, fparser.cc
    // CompilePossiblePow) — keeping them would leave a stray stack row.
    const size_t markBase = prog->code.size();
    const unsigned curAtBase = cur;

    if (!parseElement(out)) return false;

    // Legacy CompilePossibleUnit: a registered unit name directly after the
    // element multiplies it in (the element paths all leave the cursor past
    // any trailing spaces, exactly like the legacy chain). A unit-suffixed
    // left operand is an arithmetic node -> OTHER descriptor.
    {
        const char* uStart = p;
        const unsigned len = fbIdentLen(p);
        if (len > 0 && builtinIndexOf<T>(uStart, len) == BUILTIN_AMOUNT)
        {
            const T* uv = d.findUnit(uStart, len);
            if (uv)
            {
                emit(OP_PUSH_LIT, litIndex(*uv));   // factor row...
                emit(OP_MUL);                     // ...then collapse (value below)
                p += len;
                fbSkipSpace(p);
                out.cls = FbDesc<T>::OTHER;
            }
        }
    }

    if (*p != '^') return true;
    ++p;
    fbSkipSpace(p);

    // Legacy parse-time folding: e^x -> exp(x), 2^x -> exp2(x). Only a
    // bare literal/constant element qualifies (a '-' in front does not â€”
    // the legacy check looks at the node kind directly).
    unsigned foldFunc = 0xFF;
    if (out.cls == FbDesc<T>::LEAF)
    {
        if (out.val == T(ops::kE))      foldFunc = B_EXP;
        else if (out.val == T(2.0))     foldFunc = B_EXP2;
    }

    // The exponent is emitted speculatively; a literal-exponent expansion
    // truncates its instructions again (the chain/tail works in place on
    // the base, so the exponent must not remain on the stack).
    const size_t codeMark = prog->code.size();
    const unsigned curSaved = cur;
    FbDesc<T> exp;
    if (!parseUnary(exp)) return false;

    if (foldFunc != 0xFF)
    {
        // Legacy CompilePossiblePow pops the base immediate off the
        // bytecode before swapping in cExp/cExp2, so the base's emitted
        // instructions must NOT remain on the stack. Drop [markBase,
        // codeMark) and shift the exponent block down into its place.
        const unsigned expDelta = cur - curSaved;
        std::vector<FbInstr> expCode(prog->code.begin() + (long)codeMark,
                                     prog->code.end());
        prog->code.resize(markBase);
        prog->code.insert(prog->code.end(), expCode.begin(), expCode.end());
        cur = curAtBase + expDelta;
        if ((int)cur > (int)prog->maxDepth) prog->maxDepth = cur;
        emit(OP_FBASE + foldFunc);       // consumes the exponent value
    }
    else if (!tryLiteralPow(out, exp, codeMark, curSaved))
        emit(OP_POW);                    // plain cPow path: exponent stays

    out.cls = FbDesc<T>::OTHER;             // every pow result is arithmetic
    return true;
}

// --- literals -----------------------------------------------------------------

static inline bool fbBeginsLiteral(unsigned char c)
{
    return (c >= '0' && c <= '9') || c == '.';
}

// Legacy ParseLiteral: strtod, plus the '0x' hexadecimal fallback.
template<typename T>
bool Compiler<T>::parseLiteral(FbDesc<T>& out)
{
    double val = 0;
    const char* end = nullptr;

    if (p[0] == '0' && p[1] == 'x')
    {
        // Hex literal: mirror legacy exactly — strtod runs first, and the
        // hex-integer path only fires when strtod consumed just "0" (a C99
        // hex float like 0x1.8p3 keeps the strtod value/end).
        char* endptr = nullptr;
        const double v = std::strtod(p, &endptr);
        if (endptr == p + 1)
        {
            const char* h = p + 2;
            unsigned long hv = 0;
            int digits = 0;
            while (true)
            {
                char c = *h;
                unsigned dv;
                if      (c >= '0' && c <= '9') dv = (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') dv = (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') dv = (unsigned)(c - 'A' + 10);
                else break;
                hv = hv * 16 + dv;
                ++h;
                ++digits;
            }
            if (digits == 0) return fail(SYNTAX_ERROR), false;
            val = (double)hv;
            end = h;
        }
        else { val = v; end = endptr; }
    }
    else if (!fbFastNumber(p, val, end))
    {
        char* endptr = nullptr;
        val = std::strtod(p, &endptr);
        end = endptr;
        if (end == p) return fail(SYNTAX_ERROR), false;
    }

    // Imaginary literal (complex parsers): a number followed by 'i'/'I' and
    // a NON-alphanumeric next character is the imaginary unit — "1i" is
    // complex(0,1), "3*1i" works, "-2i" works via unary minus. When the
    // character after 'i' IS alphanumeric ("1ix") the literal stays real
    // and 'i' begins an identifier — mmp's exact rule.
    if (*end == 'i' || *end == 'I')
    {
        const unsigned char nx = (unsigned char)end[1];
        const bool alnum = (nx >= '0' && nx <= '9') || (nx >= 'a' && nx <= 'z')
                        || (nx >= 'A' && nx <= 'Z');
        if constexpr (FbIsComplex<T>::value)
        {
            if (!alnum)
            {
                ++end;
                out.cls = FbDesc<T>::LEAF;
                out.val = T(0.0, val);
                emit(OP_PUSH_LIT, litIndex(out.val));
                p = end;
                fbSkipSpace(p);
                return true;
            }
        }
        // real parsers (and the alnum case) fall through: the 'i' is left
        // for the identifier parser, exactly like mmp's behavior.
    }

#ifdef FPBC_PROF
    ++g_fpbcCountLits;
#endif
    out.cls = FbDesc<T>::LEAF;
    out.val = T(val);
    emit(OP_PUSH_LIT, litIndex(out.val));
    p = end;
    fbSkipSpace(p);          // legacy CompileLiteral skips trailing space
    return true;
}

// --- elements -----------------------------------------------------------------

template<typename T>
bool Compiler<T>::parseElement(FbDesc<T>& out)
{
    if (fbBeginsLiteral((unsigned char)*p))
        return parseLiteral(out);

    const char* nameStart = p;
    const unsigned len = fbIdentLen(p);
#ifdef FPBC_PROF
    if (len > 0) ++g_fpbcCountIdents;
#endif
    if (len == 0)
    {
        if (*p == '(')
        {
            ++p;
            fbSkipSpace(p);
            if (*p == ')') return fail(EMPTY_PARENTH), false;
            // Parenthesized expression: the legacy AST returns the inner
            // node itself, so its descriptor passes through unchanged.
            if (!parseExpression(out)) return false;
            if (*p != ')') return fail(MISSING_PARENTH), false;
            ++p;
            fbSkipSpace(p);
            return true;
        }
        if (*p == ')') return fail(MISM_PARENTH), false;
        return fail(SYNTAX_ERROR), false;
    }
    p += len;
    fbSkipSpace(p);          // legacy: SkipSpace(endPtr) before resolution

    // Identifier resolution — legacy order (pointer-based, no temporaries).
    unsigned bi = builtinIndexOf<T>(nameStart, len);
    if (bi != BUILTIN_AMOUNT)
    {
        const unsigned id = bi;
        if (id == B_IF)
        {
            if (!parseIf()) return false;
            out.cls = FbDesc<T>::OTHER;
            return true;
        }

        // pow() gets a dedicated path: the literal-exponent compile-away
        // needs the descriptor/code mark BETWEEN its two arguments.
        if (id == B_POW) return parsePowCall(out);

        // Parse the call arguments first (they emit their code).
        unsigned required = kBuiltinTable[id].params;
        if (id == B_EVAL) required = d.varCount;   // eval() arity
        if (!parseCallArgs(required)) return false;

        if (id == B_EVAL)
        {
            emit(OP_EVAL, required);
            out.cls = FbDesc<T>::OTHER;
            return true;
        }

        if (id == B_PSH || id == B_GET)
        {
            emit(id == B_PSH ? OP_PSH : OP_GET);
            out.cls = FbDesc<T>::OTHER;
            return true;
        }

        // Degree-mode angle wrapping (legacy cRad/cDeg around the call):
        // AngleIn converts the LAST argument BEFORE the call, AngleOut
        // converts the result AFTER it.
        const BuiltinDef& bd = kBuiltinTable[id];
        if (d.useDegrees && (bd.flags & BF_ANGLE_IN) && required > 0)
        {
            // Last argument is on top: push the factor row and multiply.
            emit(OP_PUSH_LIT, litIndex(fbDegFactor<T>()));
            emit(OP_MUL);
        }

        emit(OP_FBASE + id);

        out.cls = FbDesc<T>::NEVERNEG;   // default: plain call result
        switch (id)
        {
        case B_SQRT: case B_HYPOT: case B_ABS: case B_ACOS: case B_COSH:
            break;                    // legacy IsNeverNegativeValueOpcode
        default:
            out.cls = FbDesc<T>::OTHER;
            break;
        }

        if (d.useDegrees && (bd.flags & BF_ANGLE_OUT))
        {
            emit(OP_PUSH_LIT, litIndex(fbRadFactor<T>()));
            emit(OP_MUL);
            out.cls = FbDesc<T>::OTHER;   // the MUL makes it arithmetic
        }
        return true;
    }

    int vi = d.findVar(nameStart, len);
    if (vi >= 0)
    {
        emit(OP_PUSH_VAR, (unsigned)vi);
        out.cls = FbDesc<T>::OTHER;
        return true;
    }

    const T* cv = d.findConst(nameStart, len);
    if (cv)
    {
        emit(OP_PUSH_LIT, litIndex(*cv));   // value baked at compile time
        out.cls = FbDesc<T>::LEAF;
        out.val = *cv;
        return true;
    }

    if (d.findUnit(nameStart, len))
        return fail(SYNTAX_ERROR), false;   // legacy: bare unit operand

    int ri = d.findRawFunc(nameStart, len);
    if (ri >= 0)
    {
        const unsigned params = d.rawFuncs[ri].params;
        if (!parseCallArgs(params)) return false;
        emit(OP_RAWCALL, (unsigned)ri | (params << 16));
        out.cls = FbDesc<T>::OTHER;
        return true;
    }

    int si = d.findSubFunc(nameStart, len);
    if (si >= 0)
    {
        const unsigned params = d.subFuncs[si].params;
        if (!parseCallArgs(params)) return false;
        emit(OP_PCALL, (unsigned)si | (params << 16));
        out.cls = FbDesc<T>::OTHER;
        return true;
    }

    // Inline variables: last definition wins (legacy cFetch reverse scan).
    for (size_t i = d.inlineVarNames.size(); i-- > 0;)
        if (d.inlineVarNames[i].size() == len
            && !std::memcmp(d.inlineVarNames[i].data(), nameStart, len))
        {
            emit(OP_FETCH, (unsigned)i);   // offset == definition index
            out.cls = FbDesc<T>::OTHER;
            return true;
        }

    return fail(UNKNOWN_IDENTIFIER), false;
}

// --- pow(a, b): mirrors parseCallArgs(2) but captures the base descriptor
// and the code mark BETWEEN the arguments so a literal exponent can still be
// compiled away in place (the chain/tail never needs the exponent value).

template<typename T>
bool Compiler<T>::parsePowCall(FbDesc<T>& out)
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    FbDesc<T> base;
    if (!parseExpression(base))
    {
        const char* save = p;
        fbSkipSpace(save);
        if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
        return false;
    }

    const size_t codeMark = prog->code.size();
    const unsigned curSaved = cur;

    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    fbSkipSpace(p);
    FbDesc<T> exp;
    if (!parseExpression(exp))
    {
        const char* save = p;
        fbSkipSpace(save);
        if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
        return false;
    }

    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    fbSkipSpace(p);

    // Literal exponent: compile away in place (legacy CompilePowi / tail).
    if (!tryLiteralPow(base, exp, codeMark, curSaved))
        emit(OP_FBASE + B_POW);   // plain cPow path: both values on stack

    out.cls = FbDesc<T>::OTHER;
    return true;
}

// --- call-argument parsing (mirrors CompileFunctionParams) --------------------

template<typename T>
bool Compiler<T>::parseCallArgs(unsigned required)
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    for (unsigned i = 0; i < required; ++i)
    {
        if (i > 0)
        {
            if (*p != ',')
                return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
            ++p;
        }
        FbDesc<T> a;
        if (!parseExpression(a))
        {
            // Legacy: if the failure was caused by "()" right after '(',
            // report ILL_PARAMS_AMOUNT instead.
            const char* save = p;
            fbSkipSpace(save);
            if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
            return false;   // inner error already reported
        }
    }

    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    fbSkipSpace(p);
    return true;
}

template<typename T>
bool Compiler<T>::parseIf()
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    FbDesc<T> cond;
    if (!parseExpression(cond)) return false;
    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    fbSkipSpace(p);
    const unsigned jz = (unsigned)prog->code.size();
    emit(OP_JZ, 0);                       // patch: else target

    FbDesc<T> a;
    if (!parseExpression(a)) return false;   // then branch
    const unsigned jm = (unsigned)prog->code.size();
    emit(OP_JMP, 0);                          // patch: end target
    prog->code[jz].arg = (unsigned)prog->code.size();   // else starts here

    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    fbSkipSpace(p);
    if (!parseExpression(a)) return false;      // else branch
    prog->code[jm].arg = (unsigned)prog->code.size();

    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    fbSkipSpace(p);
    return true;
}

// --- top level ---------------------------------------------------------------

template<typename T>
bool Compiler<T>::run()
{
    prog = &d.program;
    prog->reset();
    // Legacy ParseFunction reserves its bytecode/immediate vectors up front
    // (reserve(128)); do the same so a typical parse performs no vector
    // growth reallocations (corpus average is ~102 emits/parser).
    prog->code.reserve(128);
    prog->lits.reserve(32);

    // Legacy Compile(): leading 'name := expr ;' inline-variable definitions.
    // Only for names that are neither builtins nor known in the name table
    // (previously defined inline variables may be redefined â€” references
    // resolve to the newest definition). Definitions emit sequentially; each
    // value stays on the stack and is fetched by OP_FETCH at references.
    d.inlineVarNames.clear();

    for (;;)
    {
        fbSkipSpace(p);
        const char* nameStart = p;
        const unsigned len = fbIdentLen(p);
        if (len > 0 && builtinIndexOf<T>(nameStart, len) == BUILTIN_AMOUNT
            && d.findVar(nameStart, len) < 0
            && d.findConst(nameStart, len) == nullptr
            && d.findUnit(nameStart, len) == nullptr
            && d.findRawFunc(nameStart, len) < 0
            && d.findSubFunc(nameStart, len) < 0)
        {
            const char* q = nameStart + len;
            fbSkipSpace(q);
            if (q[0] == ':' && q[1] == '=')
            {
                p = q + 2;
                FbDesc<T> val;
                if (!parseExpression(val)) return false;
                if (*p != ';') { fail(EXPECT_OPERATOR); return false; }
                ++p;
                d.inlineVarNames.emplace_back(nameStart, len);   // offset == index
                continue;
            }
        }
        break;
    }

    FbDesc<T> main;
    if (!parseExpression(main)) return false;

    // Legacy ParseFunction tail: any trailing character is an error
    // (EXPECT_OPERATOR; the legacy delimiter mechanism is not supported â€”
    // MathMod never uses setDelimiterChar).
    if (*p != 0) { fail(EXPECT_OPERATOR); return false; }

    (void)main;
    FPBC_PROF_TAP(3, finalize());
    return true;
}

// ---------------------------------------------------------------------------
// Legacy optimizer square-comparison transform (fpoptimizer.cc, enabled by
// default via FP_SUPPORT_OPTIMIZER in fpconfig.hh). Comparisons of the form
//   coef * E^2  <op>  c
// with E a simple single-evaluation subexpression and a positive foldable
// literal coefficient are rewritten into truth/abs forms that bypass the
// epsilon-tolerant comparison rules (verified against legacy PrintByteCode):
//   <   -> !(E*k)        >=  -> !!(E*k)      k = 0.5/sqrt(c/coef)
//   <=,>,=,!= -> cmp(abs(E), s)              s = sqrt(c/coef)
// Requirements: c > 0 (c == 0 also allowed for = / !=); negative or
// non-foldable shapes are left untouched, exactly like the legacy dumps.
// ---------------------------------------------------------------------------

template<typename T>
void Compiler<T>::transformSquareComparisons()
{
    if constexpr (FbIsComplex<T>::value) return;   // complex compares scalarize

    std::vector<FbInstr>& code = prog->code;
    const size_t n = code.size();
    if (n < 5) return;

    // A "simple base" is a jump-free run of at most 4 instructions made only
    // of variable pushes and unary builtin calls (legacy transforms x*x and
    // sin(x)*sin(x), but not (x+1)*(x+1)).
    auto simpleBase = [&](size_t b, size_t e) -> bool
    {
        if (e <= b || e - b > 4) return false;
        for (size_t q = b; q < e; ++q)
        {
            const unsigned op = code[q].op;
            if (op == OP_PUSH_VAR) continue;
            if ((op & 0xFFFFFF00u) == OP_FBASE)
            {
                const unsigned id = op - OP_FBASE;
                if (id == B_MAX || id == B_MIN || id == B_HYPOT
                 || id == B_ATAN2 || id == B_POLAR || id == B_POW) return false;
                continue;
            }
            return false;   // literals, binary ops, jumps: not a simple base
        }
        return true;
    };

    struct Edit { size_t start, end; std::vector<FbInstr> repl; };
    std::vector<Edit> edits;

    for (size_t i = 2; i < n; ++i)
    {
        const unsigned cmp = code[i].op;
        if (cmp != OP_EQ && cmp != OP_NE && cmp != OP_LT
         && cmp != OP_LE && cmp != OP_GT && cmp != OP_GE) continue;
        if (code[i-1].op != OP_PUSH_LIT) continue;
        const double c = std::real(prog->lits[code[i-1].arg]);
        const bool eqForm = (cmp == OP_EQ || cmp == OP_NE);
        if (!(c > 0.0) && !(eqForm && c == 0.0)) continue;   // legacy: no sqrt of <=0

        // Fold positive literal coefficients directly left of the RHS:
        // [*m] multiplies, [/m] divides the squared term's coefficient.
        double coef = 1.0;
        size_t j = i - 2;
        for (;;)
        {
            if (j >= 1 && code[j-1].op == OP_PUSH_LIT)
            {
                const double m = std::real(prog->lits[code[j-1].arg]);
                if (m > 0.0)
                {
                    if (code[j].op == OP_MUL) { coef *= m; j -= 2; continue; }
                    if (code[j].op == OP_DIV) { coef /= m; j -= 2; continue; }
                }
            }
            break;
        }

        // Square marker: [E][SQR] or [E][E][MUL] with identical simple E.
        size_t s = 0, e1 = 0;   // E occupies [s,e1); copies+marker occupy [e1,j)
        if (j >= 1 && code[j].op == OP_SQR)
        {
            for (size_t L = 1; L <= 4 && L <= j; ++L)
                if (simpleBase(j - L, j)) { s = j - L; e1 = j; break; }
        }
        else if (j >= 2 && code[j].op == OP_MUL)
        {
            for (size_t L = 1; L <= 4 && 2*L <= j; ++L)
            {
                const FbInstr* a = code.data() + (j - 2*L);
                const FbInstr* b = code.data() + (j - L);
                bool same = simpleBase(j - 2*L, j - L);
                for (size_t q = 0; same && q < L; ++q)
                    if (!(a[q].op == b[q].op && a[q].arg == b[q].arg)) same = false;
                if (same) { s = j - 2*L; e1 = j - L; break; }
            }
        }
        if (e1 == 0) continue;

        const double sRoot = std::sqrt(c / coef);
        Edit ed;
        ed.start = s; ed.end = i + 1;
        ed.repl.assign(code.begin() + s, code.begin() + e1);   // one copy of E
        if (cmp == OP_LT || cmp == OP_GE)
        {
            const double k = 0.5 / sRoot;
            ed.repl.push_back(FbInstr{OP_PUSH_LIT, litIndex(T(k))});
            ed.repl.push_back(FbInstr{OP_MUL});
            ed.repl.push_back(FbInstr{cmp == OP_LT ? OP_NOT : OP_NOTNOT});
        }
        else
        {
            ed.repl.push_back(FbInstr{OP_FBASE + B_ABS});
            ed.repl.push_back(FbInstr{OP_PUSH_LIT, litIndex(T(sRoot))});
            ed.repl.push_back(FbInstr{cmp});
        }
        edits.push_back(std::move(ed));
    }

    if (edits.empty()) return;

    // db[q] = total length change of all edits ending at or before original
    // position q; jump targets outside the edited ranges shift by it. The
    // consumed ranges never contain JMP/JZ (simple bases exclude them and
    // coefficient ops are literal-only), so no target can land inside one.
    std::vector<long> db(n + 1, 0);
    {
        long acc = 0; size_t ei = 0;
        for (size_t q = 0; q <= n; ++q)
        {
            while (ei < edits.size() && (long)edits[ei].end <= (long)q)
                { acc += (long)edits[ei].repl.size()
                          - (long)(edits[ei].end - edits[ei].start); ++ei; }
            db[q] = acc;
        }
    }

    std::vector<FbInstr> out;
    out.reserve(n);
    size_t src = 0;
    for (const Edit& ed : edits)
    {
        for (size_t q = src; q < ed.start; ++q)
        {
            FbInstr in = code[q];
            if (in.op == OP_JZ || in.op == OP_JMP) in.arg += (unsigned)db[in.arg];
            out.push_back(in);
        }
        out.insert(out.end(), ed.repl.begin(), ed.repl.end());
        src = ed.end;
    }
    for (size_t q = src; q < n; ++q)
    {
        FbInstr in = code[q];
        if (in.op == OP_JZ || in.op == OP_JMP) in.arg += (unsigned)db[in.arg];
        out.push_back(in);
    }
    code.swap(out);
}

// ---------------------------------------------------------------------------
// Peephole constant folding: PUSH_LIT PUSH_LIT {ADD,SUB,MUL,DIV,MOD} -> a
// single PUSH_LIT. Bit-exact by construction (same IEEE operations, same
// order); DIV/MOD are skipped when the divisor literal is zero so the
// runtime error semantics stay intact. Jump targets are remapped.
// ---------------------------------------------------------------------------

template<typename T>
void Compiler<T>::finalize()
{
    // Literal folding now happens incrementally inside emit(), so no
    // instruction index shifts after the fact and no jump remap is needed.
    // What remains: the legacy square-comparison optimizer pass + finishing.
    FPBC_PROF_TAP(2, transformSquareComparisons());
    finishProgram();
}

template<typename T>
void Compiler<T>::finishProgram()
{
    if (prog->maxDepth < 1) prog->maxDepth = 1;
    // Legacy tile formula, computed once at compile time.
    unsigned md = prog->maxDepth < 2 ? 2 : prog->maxDepth;
    unsigned ts = 32768u / (8u * md);
    prog->tileSize = ts < 1 ? 1 : ts;
    prog->valid = true;
}

// ---------------------------------------------------------------------------
// Public entry points.
// ---------------------------------------------------------------------------
template<typename T>
bool fpbcCompile(ParserData<T>& d)
{
    Compiler<T> c(d, d.src.c_str());
    const bool ok = c.run();   // phase-1 tap lives in Parser::Parse (fpbc_api.cc)
    if (!ok)
    {
        d.program.reset();
        return false;
    }
    return true;
}

template<typename T>
void fpbcRecompile(ParserData<T>& d)
{
    // Rebuild the program from the saved source (AddConstant/AddUnit value
    // replacements are visible afterwards, matching legacy pointer reads).
    if (!d.src.empty() || !d.program.code.empty())
        Compiler<T>(d, d.src.c_str()).run();
}

// Explicit instantiations.
template class Compiler<double>;
template class Compiler<std::complex<double> >;
template bool fpbcCompile<double>(ParserData<double>&);
template bool fpbcCompile<std::complex<double> >(
    ParserData<std::complex<double> >&);
template void fpbcRecompile<double>(ParserData<double>&);
template void fpbcRecompile<std::complex<double> >(
    ParserData<std::complex<double> >&);

} // namespace fpbc