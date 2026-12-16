/***************************************************************************\
|*  fparser2 — internal shared declarations (parser <-> evaluator).        *|
|*  Not part of the public API.                                            *|
\***************************************************************************/

#ifndef FP2_INTERNAL_H
#define FP2_INTERNAL_H

#include "fp2.h"
#include "fp2_ops.h"
#include <deque>
#include <memory>
#include <utility>
#include <string>

namespace fp2 {

// Identifier characters (shared by the parser TU and the facade TU):
// [A-Za-z_], digits after the first position, and any byte >= 0x80
// (legacy UTF-8 identifier support).
inline bool fp2IdentStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || c == '_' || c >= 0x80;
}
inline bool fp2IdentChar(unsigned char c)
{
    return fp2IdentStart(c) || (c >= '0' && c <= '9');
}

// Legacy containsOnlyValidIdentifierChars(): the whole string must be one
// identifier (used by AddConstant/AddUnit/AddFunction name checks).
bool fp2NameIsIdent(const std::string& name);

// ---------------------------------------------------------------------------
// Flat bytecode program (batched Eval2/Eval4 execution).
//
// The parser builds an immutable AST; before the first batch call the AST
// is compiled once into a flat instruction stream (eagerly, at the end of
// Parse) and the batched engines execute it on a column stack:
// stack[(SP)*E + e], E = tile width. Literal-exponent powers are expanded
// at COMPILE time into the legacy DUP/SQR/MUL(+INV) chain, so the VM has
// no special pow paths. Operation order matches the scalar evaluator and
// the legacy batch VM bit-for-bit.
// ---------------------------------------------------------------------------

enum Fp2Op
{
    OP_PUSH_VAR = 1,     // arg = variable index
    OP_PUSH_LIT,         // arg = index into program literals
    OP_FETCH,            // arg = absolute stack offset (inline variable)
    OP_NEG, OP_NOT,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_POW,              // non-literal exponent: domain check + f2_pow
    OP_POW_TAIL,         // arg = literal index: exp(n*log(x)), checked log
    OP_DUP, OP_SQR, OP_INV,          // powi chain pieces (INV: err1/T(1))
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_AND, OP_OR,
    OP_JZ,               // arg = target: pop condition; jump when false
    OP_JMP,              // arg = target
    OP_EVAL,             // arg = nArgs: recursive self-call
    OP_PCALL,            // arg = funcIdx | (nParams << 16): sub-parser call
    OP_RAWCALL,          // arg = funcIdx | (nParams << 16): C function call
    OP_PSH, OP_GET,      // psh()/get() slot access (index on stack)
    OP_FBASE = 0x100     // + BuiltinId: builtin functions
};

struct Fp2Instr { unsigned op; unsigned arg; };

template<typename T>
struct Fp2Program
{
    std::vector<Fp2Instr> code;
    std::vector<T>        lits;      // literal values (exponents, tails)
    unsigned              maxDepth;  // compile-time max stack depth
    unsigned              tileSize;  // legacy tile formula from maxDepth
    bool                  valid;

    Fp2Program() : maxDepth(1), tileSize(4096), valid(false) {}
    void reset() { code.clear(); lits.clear(); maxDepth = 1; tileSize = 4096;
                   valid = false; }
};

// Chunked bump arena with RAW (uninitialized) chunks: every block the VM
// hands out is fully written before it is read (error paths abort the run;
// the inline env is the one read-before-write possibility and is zeroed at
// allocation).
//
// The arena is designed to PERSIST ACROSS top-level calls (one thread_local
// instance per engine, reset() between calls): the fixed-size chunks stay
// allocated and cache-warm, so a batch call performs no malloc/free and
// touches no cold pages after the first call — the same execution model as
// the legacy engine's persistent operand-stack buffer. Oversized requests
// get their own chunks and are released by reset().
template<typename T>
struct Fp2Arena
{
    std::deque<T*> smalls;                   // fixed-size reusable chunks
    std::deque<std::pair<T*, size_t> > bigs; // oversized (freed by reset)
    size_t si;                               // index of the current small
    T* cur;
    size_t curLeft;

    Fp2Arena() : si(0), cur(nullptr), curLeft(0) {}
    ~Fp2Arena()
    {
        for (T* c : smalls) delete[] c;
        for (auto& b : bigs) delete[] b.first;
    }

    static const size_t kChunk = 65536;  // elements per chunk (512 KB dbl)

    // Return all blocks to the pool: cursors restart at the first chunk.
    void reset()
    {
        for (auto& b : bigs) delete[] b.first;
        bigs.clear();
        si = 0;
        cur = smalls.empty() ? nullptr : smalls[0];
        curLeft = smalls.empty() ? 0 : kChunk;
    }

    T* alloc(size_t n)
    {
        if (n == 0) return cur ? cur : nullptr;
        if (n > kChunk)                  // oversized request: own chunk
        {
            T* c = new T[n];             // uninitialized (trivially copyable T)
            bigs.push_back(std::make_pair(c, n));
            return c;
        }
        if (curLeft < n)
        {
            if (si + 1 < smalls.size()) { ++si; cur = smalls[si]; }
            else
            {
                T* c = new T[kChunk];
                smalls.push_back(c);
                si = smalls.size() - 1;
                cur = c;
            }
            curLeft = kChunk;
        }
        T* p = cur;
        cur += n; curLeft -= n;
        return p;
    }

    // Hot path: the common case is a pure bump within the current chunk.
    // Keeps the per-run allocations off the out-of-line call path.
    T* allocFast(size_t n)
    {
        if (curLeft >= n) { T* p = cur; cur += n; curLeft -= n; return p; }
        return alloc(n);
    }
};

// Legacy Eval2/Eval4 status -> int (complex: real part).
template<typename T>
static int fp2StatusInt(const T& v)
{
    if constexpr (Fp2IsComplex<T>::value) return (int)v.real();
    else                                  return (int)v;
}

// powi eligibility + largest-odd-factor table (shared by the scalar chain
// and the bytecode emitter's compile-time chain expansion).
inline bool fp2PowiEligible(long n)
{
    if (n == 0) return false;
    long a = n < 0 ? -n : n;
    return a >= 1 && (a <= 46 || (a <= 1024 && (a & (a - 1)) == 0));
}

inline int fp2PowiFactor(long n)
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

// ---------------------------------------------------------------------------
// AST node. Immutable once built; the evaluator is a pure function of
// (node, context). `kind` selects the interpretation of `aux`/`kids`/`lit`.
// ---------------------------------------------------------------------------
template<typename T>
struct Node
{
    uint8_t  kind;
    uint32_t aux;   // variable / builtin / raw-function / sub-parser / inline index
    T        lit;   // NK_LIT / NK_CONST payload
    std::vector<const Node<T>*> kids;
};

// Legacy raw-C-function registration entry.
struct RawEntry
{
    std::string name;
    unsigned    params;
    const void* fn;    // FunctionPtr (T(*)(const T*)); type-erased here
};

// ---------------------------------------------------------------------------
// Parser data (the "Data" of the legacy design, cleaned up).
// ---------------------------------------------------------------------------
// Legacy IsNeverNegativeValueOpcode (real pow-tail gate).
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

// Literal exponent value, seeing through a sign flip (the legacy compiler
// folds '-literal' into the immediate).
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

// Legacy cPow domain error: 0^negative.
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

template<typename T>
struct ParserData
{
    // --- state ---
    int         parseErrorType;   // ParseErrorType
    int         evalErrorType;    // EvalErrorType (legacy starts at 0)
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

    // --- AST ---
    std::deque<std::unique_ptr<Node<T> > > arena;
    const Node<T>* root;
    unsigned varCount;

    // --- flat bytecode program (compiled at end of Parse; invalidated by
    // any post-parse mutation) ---
    Fp2Program<T> program;

    // --- psh()/get() slot storage ---
    std::vector<T>    ownSlots;
    std::vector<T>*   sharedSlots;   // null = private

    ParserData()
        : parseErrorType(NO_FUNCTION_PARSED_YET), evalErrorType(EVAL_ERROR),
          useDegrees(false), errorLocation(nullptr),
          root(nullptr), varCount(0), sharedSlots(nullptr) {}

    Node<T>* alloc()
    {
        arena.emplace_back(new Node<T>());
        return arena.back().get();
    }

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
    // Reverse scan: the LAST definition of a name wins (legacy cFetch
    // semantics — verified empirically: 'a:=1;a:=2;a*x' uses a=2).
    int findInlineVar(const std::string& n) const
    {
        for (size_t i = inlineVarNames.size(); i-- > 0;)
            if (inlineVarNames[i] == n) return (int)i;
        return -1;
    }
};

// ---------------------------------------------------------------------------
// The internal recursive-descent parser. Mirrors the legacy Compile* chain
// exactly (precedence, the chained-comparison structure, unit suffixes,
// inline variables, degree-mode angle wrapping, error types/positions).
// ---------------------------------------------------------------------------
template<typename T>
class ExprParser
{
public:
    ExprParser(ParserData<T>& data, const char* src);

    // Parses the whole source. On success sets data.root and returns true.
    // On failure sets data.parseErrorType / data.errorLocation, returns false.
    bool run();

    // --- tokenizer helpers (public: the facade's ParseVariables uses them) ---
    // Legacy SkipSpace: ASCII whitespace plus the Unicode space characters
    // the legacy tokenizer accepts.
    static void skipSpace(const char*& s);
    // Reads an identifier at s. Returns its length, or 0 if none.
    static unsigned readIdent(const char* s, std::string& out);

private:
    ParserData<T>& d;
    const char*    p;      // cursor
    const char*    srcBeg;

    // --- error helper (mirrors SetErrorType) ---
    const char* fail(int type);

    // --- grammar chain (lowest to highest precedence) ---
    const Node<T>* parseExpression();   // '|' chain
    const Node<T>* parseAnd();          // '&' chain
    const Node<T>* parseComparison();   // legacy chained-comparison loop
    const Node<T>* parseAddition();
    const Node<T>* parseMult();         // '*' '/' '%'
    const Node<T>* parseUnary();        // '-' '!'
    const Node<T>* parsePow();          // '^' (right-assoc, unary rhs)
    const Node<T>* parseElement();      // literal | identifier | '(' expr ')'

    // --- node builders ---
    Node<T>* mk(uint8_t kind);
    Node<T>* mkBin(uint8_t op, const Node<T>* a, const Node<T>* b);
    Node<T>* mkLit(const T& v);

    // --- identifier resolution ---
    enum ResKind { R_NONE, R_VAR, R_CONST, R_UNIT, R_INLINE,
                   R_BUILTIN, R_RAW, R_SUB };
    struct Resolved
    {
        ResKind kind;
        unsigned index;     // var / builtin / raw / sub index
        const T* cval;      // constant / unit value
    };
    Resolved resolveName(const std::string& name, bool forCall);

    // --- function-call argument parsing ---
    // Parses "( a1, ..., aN )" into kids. Mirrors CompileFunctionParams
    // error behaviour. Returns false on error (error already set).
    bool parseCallArgs(Node<T>* node, unsigned required);
    // Parses if(a,b,c).
    bool parseIf(Node<T>* node);

    // --- literal ---
    // Parses a numeric literal at the cursor (strtod + legacy 0x hex
    // fallback). Returns false on error. Applies the unit suffix exactly
    // like CompilePossibleUnit (including the post-literal space skip).
    bool parseLiteralNode(Node<T>* node);
};

// ---------------------------------------------------------------------------
// Public facade helpers shared between the facade TU and the parser TU.
// ---------------------------------------------------------------------------
template<typename T> const char* const* builtinTable();

// ---------------------------------------------------------------------------
// Flat bytecode VM (fp2_vm.cc): compile the AST once at the end of Parse;
// the batched Eval2/Eval4 engines execute the program on a column stack.
// ---------------------------------------------------------------------------
template<typename T> void fp2CompileProgram(ParserData<T>& d);

// Resume context for the Eval4 peel state-fork: instead of re-executing the
// whole function for the diverging (false) columns — which re-runs the
// pre-if() prefix at every recursion level — the peel copies the live
// operand-stack rows through the column map and resumes the sub-run directly
// at the else-branch instruction. Operation order for the peeled columns is
// identical to the re-execution scheme (the prefix is deterministic), so
// results stay bit-identical.
template<typename T>
struct Fp2Resume
{
    const T* srcStack;    // parent operand stack (tile columns are local)
    unsigned srcStride;   // parent tile width
    unsigned srcBase;     // parent tile base (vcols are absolute)
    int      sp;          // resume SP; rows 0..sp are copied
    unsigned ip;          // resume instruction pointer (else branch)
    const int* vcols;     // per sub-position: parent ABSOLUTE vars column
};

template<typename T>
T fp2RunVM(ParserData<T>& d, const T* vars, unsigned nbVar, T* results,
           unsigned nbStack, unsigned vStride, unsigned slotStride,
           unsigned slotOffset, bool divergence,
           const std::vector<int>* colMap,
           const int* scolsPtr, int scolsOff, Fp2Arena<T>& arena,
           const Fp2Resume<T>* resume = nullptr,
           const std::vector<unsigned char>* inheritFrozen = nullptr,
           unsigned inheritBase = 0);

} // namespace fp2

#endif // FP2_INTERNAL_H