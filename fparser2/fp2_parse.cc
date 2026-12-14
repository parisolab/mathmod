/***************************************************************************\
|*  fparser2 — builtin table + recursive-descent parser.                   *|
|*                                                                         *|
|*  The grammar mirrors the legacy Compile* chain exactly:                 *|
|*    expression  := and ( '|' and )*                                      *|
|*    and         := comparison ( '&' comparison )*                        *|
|*    comparison  := chained-comparison loop (legacy structure, quirks      *|
|*                   included: '1<x<2' parses as ((1<x)<2))                *|
|*    addition    := mult ( ('+'|'-') mult )*                              *|
|*    mult        := unary ( ('*'|'/'|'%') unary )*                        *|
|*    unary       := ('-'|'!') unary | pow                                 *|
|*    pow         := element [unit] ( '^' unary )?   (right-assoc;         *|
|*                   'e^x' folds to exp, '2^x' folds to exp2)              *|
|*    element     := literal | identifier | '(' expression ')'              *|
|*  Top level additionally supports legacy inline variables:                *|
|*    'name := expr ; ' sequences before the main expression.               *|
\***************************************************************************/

#include "fp2_internal.h"
#include "fp2_ops.h"

#include <cstdlib>
#include <cstring>

namespace fp2 {

// ---------------------------------------------------------------------------
// Builtin function table (name, params, flags) — mirrors the legacy
// FUNCTIONPARSERTYPES::Functions[] array one-for-one.
// ---------------------------------------------------------------------------
const BuiltinDef kBuiltins[BUILTIN_AMOUNT] =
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

template<typename T>
struct IsComplexTrait : std::false_type {};
template<typename T>
struct IsComplexTrait<std::complex<T> > : std::true_type {};

// A builtin name is visible for value type T unless it is complex-only
// and T is real (legacy readIdentifier behaviour: the name then falls
// back to being a plain identifier).
template<typename T>
bool builtinVisible(unsigned id)
{
    if (kBuiltins[id].flags & BF_COMPLEX_ONLY)
        return IsComplexTrait<T>::value;
    return true;
}

template<typename T>
unsigned builtinIndexOf(const char* name, unsigned len)
{
    for (unsigned i = 0; i < BUILTIN_AMOUNT; ++i)
    {
        const BuiltinDef& bd = kBuiltins[i];
        unsigned n = (unsigned)std::strlen(bd.name);
        if (n == len && std::memcmp(bd.name, name, n) == 0
            && builtinVisible<T>(i))
            return i;
    }
    return BUILTIN_AMOUNT;
}

// Explicit instantiations of the public template helpers.
template unsigned builtinIndexOf<double>(const char*, unsigned);
template unsigned builtinIndexOf<std::complex<double> >(const char*, unsigned);

// Degree/radian factors for the current value type (exact legacy constants:
// cRad multiplies by pi/180, cDeg by 180/pi; complex variants via complex
// division exactly like the legacy fp_const_* helpers).
template<typename T> T degFactor();
template<> double degFactor<double>() { return ops::degToRad(); }
template<> std::complex<double> degFactor<std::complex<double> >()
{ return ops::degToRadC(); }
template<typename T> T radFactor();
template<> double radFactor<double>() { return ops::radToDeg(); }
template<> std::complex<double> radFactor<std::complex<double> >()
{ return ops::radToDegC(); }

// ---------------------------------------------------------------------------
// ExprParser
// ---------------------------------------------------------------------------
template<typename T>
ExprParser<T>::ExprParser(ParserData<T>& data, const char* src)
    : d(data), p(src), srcBeg(src)
{
}

// Legacy SkipSpace: ASCII whitespace plus the Unicode space characters the
// legacy tokenizer accepts (NBSP, U+2000..U+200A, U+202F, U+205F, U+3000).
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

// Legacy containsOnlyValidIdentifierChars().
bool fp2NameIsIdent(const std::string& name)
{
    if (name.empty()) return false;
    const unsigned char* u = (const unsigned char*)name.c_str();
    if (!fp2IdentStart(u[0])) return false;
    unsigned i = 0;
    while (u[i] && fp2IdentChar(u[i])) ++i;
    return i == name.size();
}

template<typename T>
unsigned ExprParser<T>::readIdent(const char* s, std::string& out)
{
    if (!fp2IdentStart((unsigned char)*s)) return 0;
    unsigned n = 0;
    while (fp2IdentChar((unsigned char)s[n])) ++n;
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

template<typename T>
Node<T>* ExprParser<T>::mk(uint8_t kind)
{
    Node<T>* n = d.alloc();
    n->kind = kind;
    n->aux = 0;
    n->lit = T();
    return n;
}

template<typename T>
Node<T>* ExprParser<T>::mkBin(uint8_t op, const Node<T>* a, const Node<T>* b)
{
    Node<T>* n = mk(NK_BIN);
    n->aux = op;
    n->kids.push_back(a);
    n->kids.push_back(b);
    return n;
}

template<typename T>
Node<T>* ExprParser<T>::mkLit(const T& v)
{
    Node<T>* n = mk(NK_LIT);
    n->lit = v;
    return n;
}

// --- grammar ---------------------------------------------------------------

template<typename T>
const Node<T>* ExprParser<T>::parseExpression()
{
    // Legacy CompileExpression skips spaces at the top of its loop — this
    // is what makes 'if(1, psh(...))', 'f( x )' and 'a := 2 ; ...' parse.
    skipSpace(p);
    const Node<T>* left = parseAnd();
    if (!left) return nullptr;
    while (*p == '|')
    {
        ++p;
        skipSpace(p);
        const Node<T>* right = parseAnd();
        if (!right) return nullptr;
        left = mkBin(BO_OR, left, right);
    }
    return left;
}

template<typename T>
const Node<T>* ExprParser<T>::parseAnd()
{
    const Node<T>* left = parseComparison();
    if (!left) return nullptr;
    while (*p == '&')
    {
        ++p;
        skipSpace(p);
        const Node<T>* right = parseComparison();
        if (!right) return nullptr;
        left = mkBin(BO_AND, left, right);
    }
    return left;
}

// Legacy chained-comparison loop, reproduced structure-for-structure:
// each iteration emits a binary comparison combining the accumulated
// result (or the previous operand on the first emission) with the newly
// parsed operand — so '1<x<2' builds ((1<x)<2), exactly like the legacy
// bytecode (quirk included).
template<typename T>
const Node<T>* ExprParser<T>::parseComparison()
{
    uint8_t op = 0xFF;              // 0xFF = no pending operator
    const Node<T>* acc = nullptr;
    const Node<T>* prev = nullptr;  // first emission combines (prev, v)
    for (;;)
    {
        const Node<T>* v = parseAddition();
        if (!v) return nullptr;
        if (op != 0xFF) acc = mkBin(op, acc ? acc : prev, v);
        prev = v;

        // peek a comparison operator (legacy switch on the next char)
        switch (*p)
        {
        case '=':
            ++p; op = BO_EQ; break;
        case '!':
            if (p[1] == '=') { p += 2; op = BO_NE; }
            else return acc ? acc : v;   // lone '!': left for the outer level
            break;
        case '<':
            if (p[1] == '=') { p += 2; op = BO_LE; }
            else { ++p; op = BO_LT; }
            break;
        case '>':
            if (p[1] == '=') { p += 2; op = BO_GE; }
            else { ++p; op = BO_GT; }
            break;
        default:
            return acc ? acc : v;
        }
        skipSpace(p);
    }
}

template<typename T>
const Node<T>* ExprParser<T>::parseAddition()
{
    const Node<T>* left = parseMult();
    if (!left) return nullptr;
    for (;;)
    {
        uint8_t op;
        if (*p == '+')      op = BO_ADD;
        else if (*p == '-') op = BO_SUB;
        else return left;
        ++p;
        skipSpace(p);
        const Node<T>* right = parseMult();
        if (!right) return nullptr;
        left = mkBin(op, left, right);
    }
}

template<typename T>
const Node<T>* ExprParser<T>::parseMult()
{
    const Node<T>* left = parseUnary();
    if (!left) return nullptr;
    for (;;)
    {
        uint8_t op;
        if      (*p == '*') op = BO_MUL;
        else if (*p == '/') op = BO_DIV;
        else if (*p == '%') op = BO_MOD;
        else return left;
        ++p;
        skipSpace(p);
        const Node<T>* right = parseUnary();
        if (!right) return nullptr;
        left = mkBin(op, left, right);
    }
}

template<typename T>
const Node<T>* ExprParser<T>::parseUnary()
{
    if (*p == '-')
    {
        ++p;
        skipSpace(p);
        const Node<T>* operand = parseUnary();
        if (!operand) return nullptr;
        Node<T>* n = mk(NK_NEG);
        n->kids.push_back(operand);
        return n;
    }
    if (*p == '!')
    {
        ++p;
        skipSpace(p);
        const Node<T>* operand = parseUnary();
        if (!operand) return nullptr;
        Node<T>* n = mk(NK_NOT);
        n->kids.push_back(operand);
        return n;
    }
    return parsePow();
}

// Returns true if the node is an immediate-like leaf (literal or constant)
// whose value equals v (legacy: the cImmed checks in CompilePow).
template<typename T>
static bool nodeIsImmedEq(const Node<T>* n, const T& v)
{
    return n && (n->kind == NK_LIT || n->kind == NK_CONST) && n->lit == v;
}

template<typename T>
const Node<T>* ExprParser<T>::parsePow()
{
    const Node<T>* left = parseElement();
    if (!left) return nullptr;

    // Legacy CompilePossibleUnit: a registered unit name directly after
    // the element multiplies it in (the element paths all leave the cursor
    // past any trailing spaces, exactly like the legacy chain).
    {
        std::string name;
        const unsigned len = readIdent(p, name);
        if (len > 0 && builtinIndexOf<T>(name.c_str(), len) == BUILTIN_AMOUNT)
        {
            const T* uv = d.findUnit(name);
            if (uv)
            {
                left = mkBin(BO_MUL, left, mkLit(*uv));
                p += len;
                skipSpace(p);
            }
        }
    }

    if (*p == '^')
    {
        ++p;
        skipSpace(p);

        // Legacy parse-time folding: e^x -> exp(x), 2^x -> exp2(x).
        uint8_t foldFunc = 0xFF;
        if (nodeIsImmedEq(left, (T)ops::kE))       foldFunc = B_EXP;
        else if (nodeIsImmedEq(left, (T)2.0))      foldFunc = B_EXP2;

        const Node<T>* right = parseUnary();
        if (!right) return nullptr;

        Node<T>* n;
        if (foldFunc != 0xFF)
        {
            n = mk(NK_FUNC);
            n->aux = foldFunc;
            n->kids.push_back(right);
        }
        else
        {
            n = mkBin(BO_POW, left, right);
        }
        return n;
    }
    return left;
}

// --- identifier resolution -------------------------------------------------

template<typename T>
typename ExprParser<T>::Resolved
ExprParser<T>::resolveName(const std::string& name, bool /*forCall*/)
{
    Resolved r;
    r.kind = R_NONE; r.index = 0; r.cval = nullptr;

    // Legacy order: builtin names are flagged by the identifier reader
    // first (type-gated), then the name table {variable, constant, unit,
    // raw function, sub-parser}, then inline variables, then unknown.

    // 1) builtins (type-gated)
    unsigned bi = builtinIndexOf<T>(name.c_str(), (unsigned)name.size());
    if (bi != BUILTIN_AMOUNT) { r.kind = R_BUILTIN; r.index = bi; return r; }

    // 2) variables
    int vi = d.findVar(name);
    if (vi >= 0) { r.kind = R_VAR; r.index = (unsigned)vi; return r; }

    // 3) constants
    const T* cv = d.findConst(name);
    if (cv) { r.kind = R_CONST; r.cval = cv; return r; }

    // 4) units (a bare unit as an operand is a syntax error, legacy)
    if (d.findUnit(name)) { r.kind = R_UNIT; return r; }

    // 5) raw C functions
    int ri = d.findRawFunc(name);
    if (ri >= 0) { r.kind = R_RAW; r.index = (unsigned)ri; return r; }

    // 6) linked sub-parsers
    int si = d.findSubFunc(name);
    if (si >= 0) { r.kind = R_SUB; r.index = (unsigned)si; return r; }

    // 7) inline variables (last definition wins — legacy reverse iteration)
    int ii = d.findInlineVar(name);
    if (ii >= 0) { r.kind = R_INLINE; r.index = (unsigned)ii; return r; }

    return r;
}

// --- call-argument parsing (mirrors CompileFunctionParams) ------------------

template<typename T>
bool ExprParser<T>::parseCallArgs(Node<T>* node, unsigned required)
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    if (required > 0)
    {
        const Node<T>* first = parseExpression();
        if (!first)
        {
            // Legacy: if the failure was caused by "()" right after '(',
            // report ILL_PARAMS_AMOUNT instead.
            const char* save = p;
            skipSpace(save);
            if (*save == ')') { p = save; return fail(ILL_PARAMS_AMOUNT), false; }
            return false;   // inner error already reported
        }
        node->kids.push_back(first);

        for (unsigned i = 1; i < required; ++i)
        {
            if (*p != ',')
                return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
            ++p;
            const Node<T>* arg = parseExpression();
            if (!arg) return false;
            node->kids.push_back(arg);
        }
    }

    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    skipSpace(p);
    return true;
}

template<typename T>
bool ExprParser<T>::parseIf(Node<T>* node)
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p;

    const Node<T>* cond = parseExpression();
    if (!cond) return false;
    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    const Node<T>* thenE = parseExpression();
    if (!thenE) return false;
    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p;
    const Node<T>* elseE = parseExpression();
    if (!elseE) return false;
    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p;
    skipSpace(p);

    node->kids.push_back(cond);
    node->kids.push_back(thenE);
    node->kids.push_back(elseE);
    return true;
}

// --- literals ---------------------------------------------------------------

static inline bool fp2BeginsLiteral(unsigned char c)
{
    return (c >= '0' && c <= '9') || c == '.';
}

// Legacy ParseLiteral: strtod, plus the '0x' hexadecimal fallback.
template<typename T>
bool ExprParser<T>::parseLiteralNode(Node<T>* node)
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

    node->kind = NK_LIT;
    node->lit = (T)val;
    p = end;
    skipSpace(p);          // legacy CompileLiteral skips trailing space
    return true;
}

// --- elements ---------------------------------------------------------------

template<typename T>
const Node<T>* ExprParser<T>::parseElement()
{
    if (fp2BeginsLiteral((unsigned char)*p))
    {
        Node<T>* n = mk(NK_LIT);
        if (!parseLiteralNode(n)) return nullptr;
        return n;
    }

    std::string name;
    const unsigned len = readIdent(p, name);
    if (len == 0)
    {
        if (*p == '(')
        {
            ++p;
            skipSpace(p);
            if (*p == ')') return fail(EMPTY_PARENTH), nullptr;
            const Node<T>* inner = parseExpression();
            if (!inner) return nullptr;
            if (*p != ')') return fail(MISSING_PARENTH), nullptr;
            ++p;
            skipSpace(p);
            return inner;
        }
        if (*p == ')') return fail(MISM_PARENTH), nullptr;
        return fail(SYNTAX_ERROR), nullptr;
    }
    p += len;
    skipSpace(p);          // legacy: SkipSpace(endPtr) before resolution

    const Resolved r = resolveName(name, true);
    switch (r.kind)
    {
    case R_VAR:
    {
        Node<T>* n = mk(NK_VAR);
        n->aux = r.index;
        return n;
    }
    case R_CONST:
    {
        Node<T>* n = mk(NK_CONST);
        n->lit = *r.cval;
        return n;
    }
    case R_INLINE:
    {
        Node<T>* n = mk(NK_INLINE);
        n->aux = r.index;
        return n;
    }
    case R_UNIT:
        fail(SYNTAX_ERROR);                                   // legacy: unit operand
        return nullptr;

    case R_BUILTIN:
    {
        const unsigned id = r.index;
        if (id == B_IF)
        {
            Node<T>* n = mk(NK_IF);
            if (!parseIf(n)) return nullptr;
            return n;
        }
        if (id == B_EVAL)
        {
            // eval() arity = the variable count of the parser being parsed
            Node<T>* n = mk(NK_EVAL);
            if (!parseCallArgs(n, d.varCount)) return nullptr;
            return n;
        }
        Node<T>* n = mk(NK_FUNC);
        n->aux = id;
        if (!parseCallArgs(n, kBuiltins[id].params)) return nullptr;

        // Degree-mode angle wrapping (legacy cRad/cDeg around the call):
        // AngleIn converts the LAST argument, AngleOut converts the result.
        const BuiltinDef& bd = kBuiltins[id];
        if (d.useDegrees)
        {
            if ((bd.flags & BF_ANGLE_IN) && !n->kids.empty())
                n->kids.back() = mkBin(BO_MUL, n->kids.back(),
                                       mkLit(degFactor<T>()));
            else if (bd.flags & BF_ANGLE_OUT)
                n = mkBin(BO_MUL, n, mkLit(radFactor<T>()));
        }
        return n;
    }
    case R_RAW:
    {
        Node<T>* n = mk(NK_RAWCALL);
        n->aux = r.index;
        if (!parseCallArgs(n, d.rawFuncs[r.index].params)) return nullptr;
        return n;
    }
    case R_SUB:
    {
        Node<T>* n = mk(NK_SUBCALL);
        n->aux = r.index;
        if (!parseCallArgs(n, d.subFuncs[r.index].params)) return nullptr;
        return n;
    }
    default:
        return fail(UNKNOWN_IDENTIFIER), nullptr;
    }
}

// --- top level ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::run()
{
    // Legacy Compile(): leading 'name := expr ;' inline-variable
    // definitions. Only for names that are neither builtins nor known in
    // the name table (previously defined inline variables may be
    // redefined — the legacy reverse-order lookup then picks the newest).
    std::vector<std::pair<const Node<T>*, unsigned> > defs;   // value, inline idx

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
                const Node<T>* val = parseExpression();
                if (!val) return false;
                if (*p != ';') { fail(EXPECT_OPERATOR); return false; }
                ++p;
                d.inlineVarNames.push_back(name);
                defs.push_back(std::make_pair(val,
                              (unsigned)(d.inlineVarNames.size() - 1)));
                continue;
            }
        }
        break;
    }

    const Node<T>* main = parseExpression();
    if (!main) return false;

    // Wrap the main expression in LET nodes (innermost = first definition).
    const Node<T>* root = main;
    for (size_t i = defs.size(); i-- > 0; )
    {
        Node<T>* let = mk(NK_LET);
        let->aux = defs[i].second;
        let->kids.push_back(defs[i].first);
        let->kids.push_back(root);
        root = let;
    }

    // Legacy ParseFunction tail: any trailing character is an error
    // (EXPECT_OPERATOR; the legacy delimiter mechanism is not supported —
    // MathMod never uses setDelimiterChar).
    if (*p != 0)
    {
        fail(EXPECT_OPERATOR);
        return false;
    }

    d.root = root;
    return true;
}

// Explicit instantiations.
template class ExprParser<double>;
template class ExprParser<std::complex<double> >;

} // namespace fp2