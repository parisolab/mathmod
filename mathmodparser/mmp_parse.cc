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
|*  mathmodparser — builtin table + recursive-descent parser compiled directly  *|
|*  into flat bytecode.                                                    *|
|*                                                                         *|
|*  The grammar (MathMod dialect, compiled directly to bytecode):         *|
|*    expression  := and ( '|' and )*                                      *|
|*    and         := comparison ( '&' comparison )*                        *|
|*    comparison  := chained-comparison loop (quirks included:            *|
|*                   included: '1<x<2' folds as ((1<x)<2))                 *|
|*    addition    := mult ( ('+'|'-') mult )*                              *|
|*    mult        := unary ( ('*'|'/'|'%') unary )*                        *|
|*    unary       := ('-'|'!') unary | pow                                 *|
|*    pow         := element [unit] ( '^' unary )?   (right-assoc;         *|
|*                   'e^x' folds to exp, '2^x' folds to exp2;              *|
|*                   literal exponents expand to the powi chain /        *|
|*                   exp(n*log(x)) tail at COMPILE time)                   *|
|*    element     := literal | identifier | '(' expression ')'              *|
|*  Top level additionally supports inline variables:                         *|
|*    'name := expr ; ' sequences before the main expression.               *|
|*                                                                         *|
|*  Stack discipline: every parseX leaves EXACTLY one value on the operand  *|
|*  stack. The chained-comparison fold emits each comparison as soon as     *|
|*  its operator is seen (the previous operand is then the top of stack),   *|
|*  which gives the left-fold evaluation order bit-for-bit.               *|
\***************************************************************************/

#include "mmp_internal.h"

#include <cstdlib>
#include <cstring>

namespace mmp {

// ---------------------------------------------------------------------------
// Builtin function table (name, params, flags) — one entry per builtin;
// its order is part of the stable BuiltinId numbering.
// ---------------------------------------------------------------------------
const BuiltinDef kBuiltinMmp[BUILTIN_AMOUNT] =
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
    /* B_DF     */ { "df",    0, BF_REAL_ONLY },
};

template<typename T>
struct IsComplexTrait3 : std::false_type {};
template<typename T>
struct IsComplexTrait3<std::complex<T> > : std::true_type {};

// A builtin name is visible for value type T unless it is complex-only;
// hidden names fall back to being plain identifiers.
template<typename T>
bool builtinVisible3(unsigned id)
{
    if (kBuiltinMmp[id].flags & BF_COMPLEX_ONLY)
        return IsComplexTrait3<T>::value;
    if (kBuiltinMmp[id].flags & BF_REAL_ONLY)
        return !IsComplexTrait3<T>::value;
    return true;
}

template<typename T>
unsigned builtinIndexOf(const char* name, unsigned len)
{
    for (unsigned i = 0; i < BUILTIN_AMOUNT; ++i)
    {
        const BuiltinDef& bd = kBuiltinMmp[i];
        unsigned n = (unsigned)std::strlen(bd.name);
        if (n == len && std::memcmp(bd.name, name, n) == 0
            && builtinVisible3<T>(i))
            return i;
    }
    return BUILTIN_AMOUNT;
}

// Explicit instantiations of the public template helpers.
template unsigned builtinIndexOf<double>(const char*, unsigned);
template unsigned builtinIndexOf<std::complex<double> >(const char*, unsigned);

// Degree/radian factors for the current value type (exact constants).
template<typename T> T degFactor();
template<> double degFactor<double>() { return ops::degToRad(); }
template<> std::complex<double> degFactor<std::complex<double> >()
{ return ops::degToRadC(); }
template<typename T> T radFactor();
template<> double radFactor<double>() { return ops::radToDeg(); }
template<> std::complex<double> radFactor<std::complex<double> >()
{ return ops::radToDegC(); }

bool mmpNameIsIdent(const std::string& name)
{
    if (name.empty()) return false;
    const unsigned char* u = (const unsigned char*)name.c_str();
    if (!mmpIdentStart(u[0])) return false;
    unsigned i = 0;
    while (u[i] && mmpIdentChar(u[i])) ++i;
    return i == name.size();
}

// ---------------------------------------------------------------------------
// ExprParser
// ---------------------------------------------------------------------------
template<typename T>
ExprParser<T>::ExprParser(ParserData<T>& data, const char* src)
    : d(data), p(src), prog(data.program)
{
}

// SkipSpace: ASCII whitespace plus the Unicode space characters the
// tokenizer accepts (NBSP, U+2000..U+200A, U+202F, U+205F, U+3000).
template<typename T>
void ExprParser<T>::skipSpace(const char*& s)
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

template<typename T>
unsigned ExprParser<T>::readIdent(const char* s, std::string& out)
{
    if (!mmpIdentStart((unsigned char)*s)) return 0;
    unsigned n = 0;
    while (mmpIdentChar((unsigned char)s[n])) ++n;
    out.assign(s, n);
    return n;
}

template<typename T>
const char* ExprParser<T>::fail(int type)
{
    d.parseErrorType = type;
    d.errorLocation = p;
    return nullptr;
}

// --- emitting helpers ------------------------------------------------------

// Emits the powi multiplication chain as DUP/SQR/MUL opcodes (the
// repeated-multiplication expansion, verified against the scalar
// reference).
template<typename T>
void ExprParser<T>::emitPowiChain(long n)
{
    long numMuls = 0;
    while (n > 1)
    {
        int f = mmpPowiFactor(n);
        if (f)
        {
            emitPowiChain(f);   // recursion flushes its own muls
            n /= f;
            continue;
        }
        if (!(n & 1)) { emit(I_SQR); n >>= 1; }
        else          { emit(I_DUP); n -= 1; ++numMuls; }
    }
    while (numMuls-- > 0) emit(I_MUL);
}

// True if the last emitted instruction is a literal push of value v.
template<typename T>
bool ExprParser<T>::lastIsLit(T& v) const
{
    if (prog.code.empty()) return false;
    const MmpInstr& last = prog.code.back();
    if (last.op != I_LIT) return false;
    v = prog.lits[last.arg];
    return true;
}

// --- grammar ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::parseExpression()
{
    // Spaces are skipped at the top of every expression — this is what
    // makes 'if(1, psh(...))', 'f( x )' and 'a := 2 ; ...' parse.
    skipSpace(p);
    if (!parseAnd()) return false;
    while (*p == '|')
    {
        ++p;
        skipSpace(p);
        if (!parseAnd()) return false;
        emit(I_OR);
    }
    return true;
}

template<typename T>
bool ExprParser<T>::parseAnd()
{
    if (!parseComparison()) return false;
    while (*p == '&')
    {
        ++p;
        skipSpace(p);
        if (!parseComparison()) return false;
        emit(I_AND);
    }
    return true;
}

// The chained-comparison loop: each comparison is emitted as soon as its
// operator is seen — the previous operand is then the top of the operand
// stack — so '1<x<2' folds left as ((1<x)<2) (this quirk is part of the
// language).
template<typename T>
bool ExprParser<T>::parseComparison()
{
    uint8_t op = 0xFF;              // 0xFF = no pending operator
    for (;;)
    {
        if (!parseAddition()) return false;
        if (op != 0xFF)
        {
            emit((MmpOp)op);        // pops (acc|prev, v), pushes the result
        }

        // peek a comparison operator (switch on the next char)
        switch (*p)
        {
        case '=':
            ++p; op = I_EQ; break;
        case '!':
            if (p[1] == '=') { p += 2; op = I_NE; }
            else return true;       // lone '!': left for the outer level
            break;
        case '<':
            if (p[1] == '=') { p += 2; op = I_LE; }
            else { ++p; op = I_LT; }
            break;
        case '>':
            if (p[1] == '=') { p += 2; op = I_GE; }
            else { ++p; op = I_GT; }
            break;
        default:
            return true;
        }
        skipSpace(p);
    }
}

template<typename T>
bool ExprParser<T>::parseAddition()
{
    if (!parseMult()) return false;
    for (;;)
    {
        MmpOp op;
        if (*p == '+')      op = I_ADD;
        else if (*p == '-') op = I_SUB;
        else return true;
        ++p;
        skipSpace(p);
        const size_t rhsStart = prog.code.size();
        if (!parseMult()) return false;
        emit(op);
        tryFuseBin(op, rhsStart);
    }
}

template<typename T>
bool ExprParser<T>::parseMult()
{
    if (!parseUnary()) return false;
    for (;;)
    {
        MmpOp op;
        if      (*p == '*') op = I_MUL;
        else if (*p == '/') op = I_DIV;
        else if (*p == '%') op = I_MOD;
        else return true;
        ++p;
        skipSpace(p);
        const size_t rhsStart = prog.code.size();
        if (!parseUnary()) return false;
        emit(op);
        tryFuseBin(op, rhsStart);
    }
}

// ---------------------------------------------------------------------------
// Compile-time binop fusion. The right operand has just been emitted; if
// it ended with exactly one load instruction, fold that load into the
// binop. Tail patterns (BIN is the last emitted instruction):
//   [I_LIT i][BIN]            -> [I_ADDL/I_SUBL/I_MULL/I_DIVL i]
//   [I_VAR j][BIN]            -> [I_VADD/I_VSUB/I_VMUL/I_VDIV j]
//   [I_LIT g][I_GET][BIN]     -> [I_GADD/I_GSUB/I_GMUL/I_GDIV g-value]
// Any other tail (the common case) is left untouched. Fusion is purely
// local to the emitted tail, so semantics are unchanged: the fused op
// performs the identical per-lane arithmetic on the same operands.
// ---------------------------------------------------------------------------
template<typename T>
bool ExprParser<T>::tryFuseBin(MmpOp op, size_t rhsStart)
{
    if (op != I_ADD && op != I_SUB && op != I_MUL && op != I_DIV)
        return false;
    std::vector<MmpInstr>& code = prog.code;
    const size_t sz = code.size();
    if (sz < 2) return false;

    // Guard: never fuse across CONTROL FLOW emitted while parsing the
    // right operand. When the RHS is an if(), the tail instruction the
    // patterns below inspect belongs to the else-branch (or a jump
    // target) — fusing would destroy the branch and strand the binop
    // inside it (observed: "A(u,v+if(...),t)" losing the addition).
    // rhsStart = program length before the RHS was parsed.
    for (size_t k = rhsStart; k + 1 < sz; ++k)
        if (code[k].op == I_JZ || code[k].op == I_JMP)
            return false;

    const MmpOp fused = (op == I_ADD) ? I_ADDL : (op == I_SUB) ? I_SUBL
                      : (op == I_MUL) ? I_MULL : I_DIVL;

    // [I_LIT i][BIN]
    if (code[sz-2].op == I_LIT)
    {
        const uint32_t litIdx = code[sz-2].arg;
        code.pop_back();                       // drop the LIT push
        code.back().op  = fused;               // rewrite the BIN in place
        code.back().arg = litIdx;
        return true;
    }
    // [I_VAR j][BIN]  (the redundant variable push is removed too)
    if (code[sz-2].op == I_VAR)
    {
        const uint32_t varIdx = code[sz-2].arg;
        code.pop_back();                   // drop the BIN
        code.pop_back();                   // drop the I_VAR push
        emit((MmpOp)(fused + (I_VADD - I_ADDL)), varIdx);
        return true;
    }
    // [I_LIT g][I_GET][BIN]  (g is a literal -> its VALUE is the slot
    // index; resolve it at compile time)
    if (sz >= 3 && code[sz-3].op == I_LIT && code[sz-2].op == I_GET)
    {
        double g = 0.0;
        if constexpr (MmpIsComplex<T>::value)
            g = prog.lits[code[sz-3].arg].real();
        else
            g = (double)prog.lits[code[sz-3].arg];
        if (g >= 0.0 && g < 4294967296.0 && g == (double)(uint64_t)g)
        {
            code.pop_back();                   // drop the BIN
            code.pop_back();                   // drop the GET
            code.back().op  = (MmpOp)(fused + (I_GADD - I_ADDL));
            code.back().arg = (uint32_t)(uint64_t)g;
            return true;
        }
    }
    return false;
}

template<typename T>
bool ExprParser<T>::parseUnary()
{
    if (*p == '-')
    {
        ++p;
        skipSpace(p);
        if (!parseUnary()) return false;
        emit(I_NEG);
        return true;
    }
    if (*p == '!')
    {
        ++p;
        skipSpace(p);
        if (!parseUnary()) return false;
        emit(I_NOT);
        return true;
    }
    return parsePow();
}

template<typename T>
bool ExprParser<T>::parsePow()
{
    if (!parseElement()) return false;

    // A registered unit name directly after the element multiplies it in.
    {
        std::string name;
        const unsigned len = readIdent(p, name);
        if (len > 0 && builtinIndexOf<T>(name.c_str(), len) == BUILTIN_AMOUNT)
        {
            const T* uv = d.findUnit(name);
            if (uv)
            {
                emit(I_LIT, litIndex(*uv));
                emit(I_MUL);
                p += len;
                skipSpace(p);
            }
        }
    }

    if (*p == '^')
    {
        ++p;
        skipSpace(p);

        // Parse-time folding: e^x -> exp(x), 2^x -> exp2(x).
        T bv;
        if (lastIsLit(bv) && bv == (T)ops::kE)
        {
            prog.code.pop_back();               // drop the folded base
            if (!parseUnary()) return false;
            emit(I_UN, B_EXP);
            return true;
        }
        if (lastIsLit(bv) && bv == (T)2.0)
        {
            prog.code.pop_back();               // drop the folded base
            if (!parseUnary()) return false;
            emit(I_UN, B_EXP2);
            return true;
        }

        // The base's code ends here; the exponent rows start here.
        const size_t expStart = prog.code.size();
        if (!parseUnary()) return false;

        // Literal-exponent expansions (powi chain / exp(n*log) tail):
        // shared with the pow() function form (see emitPowExpansion).
        return emitPowExpansion(expStart, expStart);
    }
    return true;
}

// The shared pow completion: the exponent rows are [expStart, code.size()).
template<typename T>
bool ExprParser<T>::emitPowExpansion(size_t baseEnd, size_t expStart)
{
    const size_t before = prog.code.size();
    bool neg = false;
    T ev;
    bool isLit = false;
    if (before >= expStart + 2
        && prog.code[before-2].op == I_LIT
        && prog.code[before-1].op == I_NEG)
    {
        // '-literal': the sign is folded into the immediate (the NEG
        // opcode follows its operand).
        neg = true;
        isLit = true;
        ev = prog.lits[prog.code[before-2].arg];
    }
    else if (before >= expStart + 1 && prog.code[before-1].op == I_LIT)
    {
        isLit = true;
        ev = prog.lits[prog.code[before-1].arg];
    }

    if (!isLit)
    {
        // Non-literal exponent: plain checked pow.
        emit(I_POW);
        return true;
    }

    if (neg) ev = -ev;
    // The exponent rows are inert here (a literal pushes a value the
    // expansions discard): drop them.
    prog.code.resize(before - (neg ? 2u : 1u));

    double nv;
    if constexpr (MmpIsComplex<T>::value) nv = ev.real();
    else                                  nv = (double)ev;
    if (std::fabs(nv) <= 4096.0 && nv == std::floor(nv))
    {
        long nn = (long)nv;
        if (mmpPowiEligible(nn))
        {
            emitPowiChain(nn < 0 ? -nn : nn);
            if (nn < 0) emit(I_INV);
            return true;
        }
    }
    // Base-is-never-negative gate: the base's code ends at `baseEnd` —
    // check its last opcode.
    bool neverNeg = false;
    if (baseEnd > 0 && baseEnd <= prog.code.size())
    {
        const MmpInstr& b = prog.code[baseEnd-1];
        neverNeg = mmpNeverNegOp(b.op, b.arg);
    }
    if (MmpIsComplex<T>::value || neverNeg)
    {
        emit(I_POWT, litIndex(ev));
        return true;
    }
    // Plain pow path: re-push the exponent, checked domain.
    emit(I_LIT, litIndex(ev));
    emit(I_POW);
    return true;
}

// --- identifier resolution -------------------------------------------------

template<typename T>
typename ExprParser<T>::Resolved
ExprParser<T>::resolveName(const std::string& name)
{
    Resolved r;
    r.kind = R_NONE; r.index = 0; r.cval = nullptr;

    // Resolution order: builtin names first (type-gated), then the name
    // table {variable, constant, unit, raw function, sub-parser}, then
    // inline variables, then unknown.

    // 1) builtins (type-gated). The df built-in yields to a linked
    // sub-parser or raw function of the same name — collection scripts
    // use "df" as an ordinary function name (the Lattice models), and
    // those must keep resolving as calls.
    unsigned bi = builtinIndexOf<T>(name.c_str(), (unsigned)name.size());
    if (bi != BUILTIN_AMOUNT
        && !(bi == B_DF && (d.findSubFunc(name) >= 0
                            || d.findRawFunc(name) >= 0)))
    { r.kind = R_BUILTIN; r.index = bi; return r; }

    // 2) variables
    int vi = d.findVar(name);
    if (vi >= 0) { r.kind = R_VAR; r.index = (unsigned)vi; return r; }

    // 3) constants
    const T* cv = d.findConst(name);
    if (cv) { r.kind = R_CONST; r.cval = cv; return r; }

    // 4) units (a bare unit as an operand is a syntax error)
    if (d.findUnit(name)) { r.kind = R_UNIT; return r; }

    // 5) raw C functions
    int ri = d.findRawFunc(name);
    if (ri >= 0) { r.kind = R_RAW; r.index = (unsigned)ri; return r; }

    // 6) linked sub-parsers
    int si = d.findSubFunc(name);
    if (si >= 0) { r.kind = R_SUB; r.index = (unsigned)si; return r; }

    // 7) inline variables (last definition wins)
    for (size_t i = mScope.defs.size(); i-- > 0; )
        if (mScope.defs[i].first == name)
        { r.kind = R_INLINE; r.index = mScope.defs[i].second; return r; }

    return r;
}

// --- call-argument parsing (mirrors CompileFunctionParams) ------------------

template<typename T>
bool ExprParser<T>::parseCallArgs(unsigned required)
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    if (required > 0)
    {
        if (!parseExpression())
        {
            // If the failure was caused by "()" right after '(',
            // report ILL_PARAMS_AMOUNT instead.
            const char* save = p;
            skipSpace(save);
            if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
            return false;   // inner error already reported
        }
        for (unsigned i = 1; i < required; ++i)
        {
            if (*p != ',')
                return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
            ++p;
            if (!parseExpression()) return false;
        }
    }

    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    skipSpace(p);
    return true;
}

template<typename T>
bool ExprParser<T>::parseIf()
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    if (!parseExpression()) return false;
    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    const unsigned jzAt = mark();
    emit(I_JZ);                        // target patched after the then-branch
    if (!parseExpression()) return false;
    const unsigned jmpAt = mark();
    emit(I_JMP);                       // target patched after the else-branch
    patch(jzAt);                       // else-branch entry
    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    if (!parseExpression()) return false;
    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    skipSpace(p);
    patch(jmpAt);                      // merge point
    return true;
}

// --- literals ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::parseLiteral()
{
    char* endptr = nullptr;
    double val = std::strtod(p, &endptr);
    const char* end = endptr;

    if (end == p + 1 && p[0] == '0' && p[1] == 'x')
    {
        // hex integer literal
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
    else if (end == p)
    {
        return fail(SYNTAX_ERROR), false;
    }

    // Imaginary literal (complex parsers): a number followed by 'i'/'I' and
    // a NON-alphanumeric next character is the imaginary unit — "1i" is
    // complex(0,1), "3*1i" works, "-2i" works via unary minus. When the
    // character after 'i' IS alphanumeric ("1ix") the literal stays real
    // and 'i' begins an identifier — the legacy complex parser's exact rule.
    if (*end == 'i' || *end == 'I')
    {
        const unsigned char nx = (unsigned char)end[1];
        const bool alnum = (nx >= '0' && nx <= '9') || (nx >= 'a' && nx <= 'z')
                        || (nx >= 'A' && nx <= 'Z');
        if constexpr (MmpIsComplex<T>::value)
        {
            if (!alnum)
            {
                const T im(0.0, val);
                ++end;
                emit(I_LIT, litIndex(im));
                p = end;
                skipSpace(p);
                return true;
            }
        }
        // real parsers (and the alnum case) fall through: the 'i' is left
        // for the identifier parser, exactly like the legacy behavior.
    }

    emit(I_LIT, litIndex((T)val));
    p = end;
    skipSpace(p);          // trailing space after the literal is skipped
    return true;
}

// --- elements ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::parseElement()
{
    const unsigned char c0 = (unsigned char)*p;
    if ((c0 >= '0' && c0 <= '9') || c0 == '.')
        return parseLiteral();

    std::string name;
    const unsigned len = readIdent(p, name);
    if (len == 0)
    {
        if (*p == '(')
        {
            ++p;
            skipSpace(p);
            if (*p == ')') return fail(EMPTY_PARENTH), false;
            if (!parseExpression()) return false;
            if (*p != ')') return fail(MISSING_PARENTH), false;
            ++p;
            skipSpace(p);
            return true;
        }
        if (*p == ')') return fail(MISM_PARENTH), false;
        return fail(SYNTAX_ERROR), false;
    }
    p += len;
    skipSpace(p);          // skip trailing space before resolution

    const Resolved r = resolveName(name);
    switch (r.kind)
    {
    case R_VAR:
        emit(I_VAR, r.index);
        return true;

    case R_CONST:
        emit(I_LIT, litIndex(*r.cval));
        return true;

    case R_INLINE:
        emit(I_INL, r.index);
        return true;

    case R_UNIT:
        fail(SYNTAX_ERROR);                            // unit used as operand
        return false;

    case R_BUILTIN:
    {
        const unsigned id = r.index;
        if (id == B_IF)
            return parseIf();
        if (id == B_EVAL)
        {
            // eval() arity = the variable count of the parser being parsed
            if (!parseCallArgs(d.varCount)) return false;
            emit(I_EVAL, d.varCount);
            return true;
        }
        if (id == B_DF)
            return parseDeriv();
        if (id == B_POW)
        {
            // pow(a, b): a literal exponent is expanded exactly like the
            // '^' operator (chain/tail in place on the base). Parse the
            // two arguments with the standard parameter
            // error behaviour, then run the shared expansion.
            if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
            ++p;
            if (!parseExpression())
            {
                const char* save = p;
                skipSpace(save);
                if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
                return false;
            }
            if (*p != ',')
                return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
            ++p;
            const size_t baseEnd = prog.code.size();
            if (!parseExpression()) return false;
            if (*p != ')')
                return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
            ++p;
            skipSpace(p);
            return emitPowExpansion(baseEnd, baseEnd);
        }
        if (!parseCallArgs(kBuiltinMmp[id].params)) return false;

        // Degree-mode angle wrapping around the call: AngleIn converts
        // the LAST argument (BEFORE the call opcode), AngleOut converts
        // the result (AFTER the call opcode).
        const BuiltinDef& bd = kBuiltinMmp[id];
        if (d.useDegrees
            && (bd.flags & BF_ANGLE_IN) && kBuiltinMmp[id].params > 0)
        {
            emit(I_LIT, litIndex(degFactor<T>()));
            emit(I_MUL);
        }

        if (id == B_PSH)      emit(I_PSH);
        else if (id == B_GET) emit(I_GET);
        else if (kBuiltinMmp[id].params == 1) emit(I_UN, id);
        else                                     emit(I_BIN, id);

        if (d.useDegrees && (bd.flags & BF_ANGLE_OUT))
        {
            emit(I_LIT, litIndex(radFactor<T>()));
            emit(I_MUL);
        }
        return true;
    }
    case R_RAW:
        if (!parseCallArgs(d.rawFuncs[r.index].params)) return false;
        emit(I_RAW, r.index | (d.rawFuncs[r.index].params << 16));
        return true;

    case R_SUB:
    {
        // Linked sub-parser calls accept FEWER arguments than the sub's
        // parameter list: the k arguments bind positionally to the first
        // k parameters and the remaining parameters evaluate to 0 (the
        // I_PCALL zero-fills them at run time). Full-arity calls are
        // unchanged; more than params arguments is still
        // ILL_PARAMS_AMOUNT.
        const unsigned maxP = d.subFuncs[r.index].params;
        if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
        ++p;
        if (!parseExpression())
        {
            const char* save = p;
            skipSpace(save);
            if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
            return false;   // inner error already reported
        }
        unsigned nArgs = 1;
        while (*p == ',')
        {
            ++p;
            if (!parseExpression()) return false;
            if (++nArgs > maxP) return fail(ILL_PARAMS_AMOUNT), false;
        }
        if (*p != ')') return fail(MISSING_PARENTH), false;
        ++p; skipSpace(p);
        emit(I_PCALL, r.index | (nArgs << 16));
        return true;
    }

    default:
        return fail(UNKNOWN_IDENTIFIER), false;
    }
}

// --- df(f, k[, h]) : central-difference derivative --------------------------
//
// f : the name of a LINKED sub-parser or raw C function (resolved at compile
//     time; the function must already be added to the parser).
// k : 1-based integer parameter index (1..params of f).
// h : optional per-column step expression. When absent a dummy row is pushed
//     and the VM computes 1e-6*max(1,|arg|) per column.
//
// The derivative is taken at the CALLER's current variable values:
// sub-parameter j of the call reads caller variable j (0 when the caller
// has fewer variables than f has parameters).
//
// Emission: [h bytecode | dummy I_LIT 1] then I_DERIV (the step row is
// replaced in place by the result — net stack effect 0).
template<typename T>
bool ExprParser<T>::parseDeriv()
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p; skipSpace(p);

    // First argument: the function name.
    std::string fname;
    const unsigned len = readIdent(p, fname);
    if (len == 0) return fail(SYNTAX_ERROR), false;
    p += len;
    skipSpace(p);
    const int si = d.findSubFunc(fname);
    const int ri = (si < 0) ? d.findRawFunc(fname) : -1;
    if (si < 0 && ri < 0) return fail(UNKNOWN_IDENTIFIER), false;
    const unsigned params = (si >= 0) ? (unsigned)d.subFuncs[si].params
                                      : (unsigned)d.rawFuncs[ri].params;
    const unsigned isRaw  = (si >= 0) ? 0u : 1u;

    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p; skipSpace(p);

    // Second argument: the 1-based parameter index (integer literal).
    char* endp = nullptr;
    const long k = std::strtol(p, &endp, 10);
    if (endp == p) return fail(SYNTAX_ERROR), false;
    p = endp; skipSpace(p);
    if (k < 1 || (unsigned long)k > (long)params)
        return fail(ILL_PARAMS_AMOUNT), false;

    // Optional third argument: the step expression.
    bool hasH = false;
    if (*p == ',')
    {
        ++p;
        if (!parseExpression()) return false;
        hasH = true;
    }
    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p; skipSpace(p);

    if (!hasH)
        emit(I_LIT, litIndex((T)1));   // dummy step row (VM computes the default)
    const unsigned fidx = (si >= 0) ? (unsigned)si : (unsigned)ri;
    emit(I_DERIV, (int)(fidx
                        | ((unsigned)k << 16)
                        | ((hasH ? 1u : 0u) << 24)
                        | (isRaw << 25)));
    return true;
}

// --- top level ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::run()
{
    prog.reset();

    // Leading 'name := expr ;' inline-variable definitions. Only for
    // names that are neither builtins nor known in the name table
    // (previously defined inline variables may be redefined — the
    // reverse-order lookup then picks the newest).
    for (;;)
    {
        skipSpace(p);
        std::string name;
        const unsigned len = readIdent(p, name);
        if (len > 0 && builtinIndexOf<T>(name.c_str(), len) == BUILTIN_AMOUNT
            && d.findVar(name) < 0 && d.findConst(name) == nullptr
            && d.findUnit(name) == nullptr && d.findRawFunc(name) < 0
            && d.findSubFunc(name) < 0)
        {
            const char* q = p + len;
            skipSpace(q);
            if (q[0] == ':' && q[1] == '=')
            {
                p = q + 2;
                if (!parseExpression()) return false;
                if (*p != ';') { fail(EXPECT_OPERATOR); return false; }
                ++p;
                const unsigned reg = (unsigned)d.inlineVarNames.size();
                d.inlineVarNames.push_back(name);
                emit(I_LET, reg);
                mScope.defs.push_back(std::make_pair(name, reg));
                continue;
            }
        }
        break;
    }

    if (!parseExpression()) return false;

    // Any trailing character after the expression is an error
    // (EXPECT_OPERATOR; the delimiter mechanism is not supported —
    // MathMod never uses setDelimiterChar).
    if (*p != 0)
    {
        fail(EXPECT_OPERATOR);
        return false;
    }

    prog.valid = true;
    return true;
}

// Explicit instantiations.
template class ExprParser<double>;
template class ExprParser<std::complex<double> >;

} // namespace mmp