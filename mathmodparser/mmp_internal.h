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
|*  mathmodparser — internal shared declarations (parser <-> VM <-> facade).    *|
|*  Not part of the public API.                                            *|
\***************************************************************************/

#ifndef MMP_INTERNAL_H
#define MMP_INTERNAL_H

#include "mmp.h"
#include "mmp_ops.h"
#include <algorithm>
#include <utility>
#include <string>

namespace mmp {

// Identifier characters (shared by the parser TU and the facade TU):
// [A-Za-z_], digits after the first position, and any byte >= 0x80
// (UTF-8 identifier support).
inline bool mmpIdentStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || c == '_' || c >= 0x80;
}
inline bool mmpIdentChar(unsigned char c)
{
    return mmpIdentStart(c) || (c >= '0' && c <= '9');
}

// The whole string must be exactly one identifier (used by
// AddConstant/AddUnit/AddFunction name checks).
bool mmpNameIsIdent(const std::string& name);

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
    B_COTH, B_CSCH, B_ERF, B_ROUND, B_SECH, B_SIGN, B_EVAL, B_DF,
    B_HEXID,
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
    BF_COMPLEX_ONLY = 0x10, // only registered for complex Value_t
    BF_REAL_ONLY   = 0x20  // only registered for real Value_t (df)
};

// The table is defined in mmp_parse.cc (its order is part of the stable
// BuiltinId numbering).
extern const BuiltinDef kBuiltinMmp[];

// Index of a builtin name for value type T, or BUILTIN_AMOUNT if absent.
template<typename T> unsigned builtinIndexOf(const char* name, unsigned len);

// ---------------------------------------------------------------------------
// Flat bytecode program.
//
// The parser compiles the expression directly into this stream (no AST).
// Literal-exponent powers are expanded at COMPILE time into a
// DUP/SQR/MUL(+INV) powi chain or an exp(n*log(x)) tail, so results stay
// bit-identical to the repeated-multiplication definition and the VM has
// no special pow paths.
// ---------------------------------------------------------------------------
enum MmpOp : uint16_t
{
    I_LIT = 1,    // arg = literal index: push lits[arg]
    I_VAR,        // arg = variable index: push vars row
    I_INL,        // arg = inline register index: push registers[arg]
    I_LET,        // arg = inline register index: pop value -> registers[arg]
    I_NEG, I_NOT,
    I_ADD, I_SUB, I_MUL, I_DIV, I_MOD,
    I_POW,        // domain check (0^negative) + f3_pow
    I_POWT,       // arg = literal index: exp(n*log(base)); checked log for
                  // reals (base must be > 0), zero-check for complex
    I_DUP, I_SQR, I_INV,      // powi chain pieces (INV: 1/x, error 1 at 0)
    I_EQ, I_NE, I_LT, I_LE, I_GT, I_GE, I_AND, I_OR,
    I_JZ,         // arg = target: pop condition; jump when !truth
    I_JMP,        // arg = target
    I_UN,         // arg = BuiltinId (unary builtin, incl. domain checks)
    I_BIN,        // arg = BuiltinId (binary builtin)
    I_PSH,        // stack [index, value] -> slots[...] = value; push 1
    I_GET,        // pop index -> push slots[...]
    I_EVAL,       // arg = nArgs: top nArgs rows are the call arguments;
                  // recursive self-call with them; push the result row
    I_PCALL,      // arg = funcIdx | (nActual << 16): linked sub-parser call;
                  // nActual <= subFuncs[funcIdx].params — the unbound
                  // trailing parameters evaluate to 0 (short-arity calls)
    I_RAW,        // arg = funcIdx | (nParams << 16): raw C function call
    I_DERIV,      // arg = funcIdx | (k << 16) | (hasH << 24) | (isRaw << 25):
                  // central-difference derivative df(f,k[,h]) of a linked
                  // sub-parser (isRaw=0) or raw C function (isRaw=1) w.r.t.
                  // its k-th (1-based) parameter, taken at the CALLER's
                  // current variable values. The top stack row is the step:
                  // either the explicit h expression, or a dummy row (the
                  // VM computes 1e-6*max(1,|arg|) per column). The row is
                  // replaced in place by the derivative (net 0).
    // --- fused binops (compile-time pattern fusion, see tryFuseBin) ---
    // Each consumes the left row in place and pops it: SP-- afterwards.
    I_ADDL,       // arg = literal index:        row op= lits[arg]
    I_SUBL, I_MULL, I_DIVL,     // DIV: zero-checked
    I_GADD,       // arg = slot index (resolved value): row op= slots[...]
    I_GSUB, I_GMUL, I_GDIV,
    I_VADD,       // arg = variable index: row op= vars[...]
    I_VSUB, I_VMUL, I_VDIV
};

struct MmpInstr { uint16_t op; uint32_t arg; };

template<typename T>
struct MmpProgram
{
    std::vector<MmpInstr> code;
    std::vector<T>        lits;      // literal values (exponents, tails)
    unsigned              maxDepth;  // max operand-stack depth (compile)
    bool                  valid;

    MmpProgram() : maxDepth(1), valid(false) {}
    void reset() { code.clear(); lits.clear(); maxDepth = 1; valid = false; }
};

// Raw-C-function registration entry.
struct RawEntry
{
    std::string name;
    unsigned    params;
    const void* fn;    // FunctionPtr (T(*)(const T*)); type-erased here
};

// ---------------------------------------------------------------------------
// Parser data.
// ---------------------------------------------------------------------------

template<typename T>
struct ParserData
{
    // --- state ---
    int         parseErrorType;   // ParseErrorType
    int         evalErrorType;    // EvalErrorType (starts at 0 = no error)
    bool        useDegrees;
    const char* errorLocation;

    // --- name tables (linear search; counts are small) ---
    std::vector<std::string>          varNames;
    std::vector<std::pair<std::string,T> > constants;
    std::vector<std::pair<std::string,T> > units;
    std::vector<RawEntry>             rawFuncs;
    struct SubEntry { std::string name; unsigned params; struct ParserData<T>* data; };
    std::vector<SubEntry>             subFuncs;
    std::vector<std::string>          inlineVarNames;  // definition order
    unsigned                          varCount;

    // --- compiled program ---
    MmpProgram<T> program;

    // --- psh()/get() slot storage ---
    std::vector<T>    ownSlots;
    std::vector<T>*   sharedSlots;   // null = private

    ParserData()
        : parseErrorType(NO_FUNCTION_PARSED_YET), evalErrorType(EVAL_ERROR),
          useDegrees(false), errorLocation(nullptr), varCount(0),
          sharedSlots(nullptr) {}

    std::vector<T>* slots() { return sharedSlots ? sharedSlots : &ownSlots; }

    // Name lookups.
    int findVar(const std::string& n) const
    {
        for (unsigned i = 0; i < varNames.size(); ++i)
            if (varNames[i] == n) return (int)i;
        return -1;
    }
    const T* findConst(const std::string& n) const
    {
        for (size_t i = 0; i < constants.size(); ++i)
            if (constants[i].first == n) return &constants[i].second;
        return nullptr;
    }
    const T* findUnit(const std::string& n) const
    {
        for (size_t i = 0; i < units.size(); ++i)
            if (units[i].first == n) return &units[i].second;
        return nullptr;
    }
    int findRawFunc(const std::string& n) const
    {
        for (size_t i = 0; i < rawFuncs.size(); ++i)
            if (rawFuncs[i].name == n) return (int)i;
        return -1;
    }
    int findSubFunc(const std::string& n) const
    {
        for (size_t i = 0; i < subFuncs.size(); ++i)
            if (subFuncs[i].name == n) return (int)i;
        return -1;
    }
    // Reverse scan: the LAST definition of a name wins (verified
    // empirically: 'a:=1;a:=2;a*x' uses a=2).
    int findInlineVar(const std::string& n) const
    {
        for (size_t i = inlineVarNames.size(); i-- > 0;)
            if (inlineVarNames[i] == n) return (int)i;
        return -1;
    }
};

// The real pow-tail gate, by (op, builtin): logical/comparison results
// and the never-negative value producers.
inline bool mmpNeverNegOp(uint16_t op, uint32_t arg)
{
    switch (op)
    {
    case I_NOT:
    case I_EQ: case I_NE: case I_LT: case I_LE: case I_GT: case I_GE:
    case I_AND: case I_OR:
        return true;
    case I_UN:
        switch (arg)
        {
        case B_SQRT: case B_HYPOT: case B_ABS: case B_ACOS: case B_COSH:
            return true;
        default: return false;
        }
    default: return false;
    }
}

// powi eligibility + largest-odd-factor table (compile-time chain emission).
inline bool mmpPowiEligible(long n)
{
    if (n == 0) return false;
    long a = n < 0 ? -n : n;
    return a >= 1 && (a <= 46 || (a <= 1024 && (a & (a - 1)) == 0));
}

inline int mmpPowiFactor(long n)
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

// Pow domain error: 0^negative.
template<typename T>
static bool mmpPowDomainError(const T& x, const T& y)
{
    if constexpr (MmpIsComplex<T>::value)
    {
        const std::complex<double> z(0.0);
        return x == z && ops::scalarizeC(y) < ops::scalarizeC(z);
    }
    else
    {
        return x == 0.0 && y < 0.0;
    }
}

// ---------------------------------------------------------------------------
// The parser/compiler. Recursive descent directly into bytecode with the
// MathMod grammar (precedence, the chained-comparison structure, unit
// suffixes, inline variables, degree-mode angle wrapping, error
// types/positions).
// ---------------------------------------------------------------------------
template<typename T>
class ExprParser
{
public:
    ExprParser(ParserData<T>& data, const char* src);

    // Parses and compiles the whole source. On success the program is in
    // data.program and the result is true; on failure data.parseErrorType /
    // data.errorLocation are set and the result is false.
    bool run();

    // Tokenizer helpers (public: the facade's ParseVariables uses them).
    static void skipSpace(const char*& s);
    static unsigned readIdent(const char* s, std::string& out);

private:
    ParserData<T>& d;
    const char*    p;      // cursor
    MmpProgram<T>& prog;   // output stream (d.program)

    // --- error helper ---
    const char* fail(int type);

    // --- emitting helpers ---
    unsigned litIndex(const T& v) { prog.lits.push_back(v);
                                        return (unsigned)prog.lits.size()-1; }
    void emit(MmpOp op, uint32_t arg = 0)
    { prog.code.push_back(MmpInstr{op, arg}); }

    // Compile-time binop fusion: after emitting an arithmetic binop, look
    // at the instruction tail and collapse common single-operand-right
    // patterns into one fused opcode (fewer dispatches, fewer stack
    // round-trips; identical arithmetic per lane).
    bool tryFuseBin(MmpOp op, size_t rhsStart);
    // Back-patching label: record the instruction index to patch.
    unsigned mark() { return (unsigned)prog.code.size(); }
    void patch(unsigned at) { prog.code[at].arg = (uint32_t)prog.code.size(); }

    // --- grammar chain (lowest to highest precedence) ---
    bool parseExpression();   // '|' chain
    bool parseAnd();          // '&' chain
    bool parseComparison();   // chained-comparison loop
    bool parseAddition();
    bool parseMult();         // '*' '/' '%'
    bool parseUnary();        // '-' '!'
    bool parsePow();          // '^' (right-assoc, unary rhs)
    bool parseElement();      // literal | identifier | '(' expr ')'

    // --- identifier resolution ---
    enum ResKind { R_NONE, R_VAR, R_CONST, R_UNIT, R_INLINE,
                   R_BUILTIN, R_RAW, R_SUB };
    struct Resolved
    {
        ResKind kind;
        unsigned index;     // var / builtin / raw / sub index
        const T* cval;      // constant / unit value
    };
    Resolved resolveName(const std::string& name);

    // --- function-call argument parsing ---
    // Parses "( a1, ..., aN )" for a node whose op/arg is already emitted
    // as a placeholder... Instead: each call site emits its argument rows
    // and then the call opcode itself. These helpers parse args and return
    // the count parsed; the caller emits the opcode.
    bool parseCallArgs(unsigned required);   // leaves arg rows on the stack
    bool parseDeriv();                       // df(f, k[, h]) — emits the step
                                             // row (dummy when absent) + I_DERIV
    bool parseIf();                          // emits cond/branches + JZ/JMP

    // --- literal ---
    bool parseLiteral();                     // emits I_LIT

    // --- pow support ---
    // True if the last emitted instruction is a literal push of value v
    // (from I_LIT); used for the e^x / 2^x folding and literal exponents.
    bool lastIsLit(T& v) const;
    // Emits the powi chain for |n| (repeated-multiplication expansion).
    void emitPowiChain(long n);
    // Completes a pow: the base's code ends at `baseEnd`; the exponent
    // rows are [expStart, code.size()). If the exponent is a (possibly
    // sign-flipped) literal, the compile-time expansion applies (powi
    // chain / exp(n*log) tail / plain checked pow); otherwise the plain
    // checked pow is emitted. Shared by the '^' operator and the pow()
    // function form (both are expanded identically).
    bool emitPowExpansion(size_t baseEnd, size_t expStart);

    // Inline-variable scope: (name index -> register index) resolved at
    // definition time; references look up the newest definition.
    struct InlineScope { std::vector<std::pair<std::string,unsigned> > defs; };
    InlineScope mScope;
};

// ---------------------------------------------------------------------------
// Variable-list parsing (shared by the facade).
// ---------------------------------------------------------------------------
template<typename T>
bool mmpParseVariables(ParserData<T>& d, const std::string& vars);

} // namespace mmp

#endif // MMP_INTERNAL_H