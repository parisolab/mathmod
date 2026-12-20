/***************************************************************************\
|*  fpbc — internal shared declarations (compiler <-> VMs <-> facade).      *|
|*  Not part of the public API.                                             *|
|*                                                                          *|
|*  Architecture note: there is NO AST in fpbc. The compiler lexes and      *|
|*  parses the source ONCE, emitting the flat bytecode program directly     *|
|*  (every grammar rule leaves exactly one value on the virtual operand     *|
|*  stack). Both execution engines — the scalar interpreter behind Eval()   *|
|*  and the column-stack batch engine behind Eval2()/Eval4() — run that     *|
|*  same program, so parse output, semantics and performance are shared.    *|
\***************************************************************************/

#ifndef FPBC_INTERNAL_H
#define FPBC_INTERNAL_H

#include "fpbc.h"
#include "fpbc_ops.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Optional parse-phase profiling (build with -DFPBC_PROF). Phases:
//   0 = fbParseVariables, 1 = full fpbcCompile, 2 = transformSquareComparisons,
//   3 = finalize() slow path, 4 = Parser::Parse total.
// ---------------------------------------------------------------------------
#ifdef FPBC_PROF
extern double g_fpbcPhaseNs[5];
inline void fpbcProfReset()
{ for (int i = 0; i < 5; ++i) g_fpbcPhaseNs[i] = 0.0; }
#define FPBC_PROF_TAP(idx, stmt) \
    do { auto _t0 = std::chrono::steady_clock::now(); stmt; \
         g_fpbcPhaseNs[idx] += std::chrono::duration<double, std::nano>( \
             std::chrono::steady_clock::now() - _t0).count(); } while (0)
#else
#define FPBC_PROF_TAP(idx, stmt) do { stmt; } while (0)
#endif

namespace fpbc {

// Identifier characters (shared by the compiler TU and the facade TU):
// [A-Za-z_], digits after the first position, and any byte >= 0x80
// (legacy UTF-8 identifier support).
inline bool fbIdentStart(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || c == '_' || c >= 0x80;
}
inline bool fbIdentChar(unsigned char c)
{
    return fbIdentStart(c) || (c >= '0' && c <= '9');
}

// Length of the identifier at s (0 if none). The compiler resolves tokens
// through this + pointer-based table lookups — no per-token std::string.
inline unsigned fbIdentLen(const char* s)
{
    if (!fbIdentStart((unsigned char)*s)) return 0;
    unsigned n = 0;
    while (fbIdentChar((unsigned char)s[n])) ++n;
    return n;
}

// Legacy containsOnlyValidIdentifierChars(): the whole string must be one
// identifier (used by AddConstant/AddUnit/AddFunction name checks).
bool fbNameIsIdent(const std::string& name);

// Index of a builtin name for value type T, or BUILTIN_AMOUNT if absent.
// (Declared in fpbc.h; complex-only names fall back to plain identifiers
// for real parsers — legacy readIdentifier behaviour.)
//
// O(1)-ish lookup: every builtin name is at most 5 chars, so the identifier
// packs into a uint64 key and a small open-chaining hash table resolves it.
// (The previous linear scan over all 46 entries ran for EVERY identifier
// token — variables/constants never match and paid the full scan.)
inline uint64_t fbPackName(const char* s, unsigned len)
{
    uint64_t k = 0;
    for (unsigned i = 0; i < len && i < 8; ++i)
        k |= (uint64_t)(unsigned char)s[i] << (8 * i);
    return k;
}

struct BuiltinHash
{
    unsigned head[128];              // bucket -> index+1, 0 = empty
    int      next[BUILTIN_AMOUNT];   // chain
    uint64_t key[BUILTIN_AMOUNT];    // packed name (len <= 5)
};

// C++17 inline variable: initialized once before main, no per-call
// thread-safe-static guard (the old function-local static paid an atomic
// load + branch on EVERY identifier token).
inline const BuiltinHash kBuiltinH = []
{
    BuiltinHash r;
    for (unsigned i = 0; i < 128; ++i) r.head[i] = 0;
    for (int i = 0; i < BUILTIN_AMOUNT; ++i) r.next[i] = -1;
    for (unsigned i = 0; i < BUILTIN_AMOUNT; ++i)
    {
        const char* nm = kBuiltinTable[i].name;
        unsigned len = 0;
        while (nm[len]) ++len;
        r.key[i] = fbPackName(nm, len);
        const unsigned b = (unsigned)(r.key[i] & 127u);
        r.next[i] = (int)r.head[b];
        r.head[b] = i + 1;
    }
    return r;
}();

template<typename T>
unsigned builtinIndexOf(const char* name, unsigned len)
{
    if (len == 0 || len > 8) return BUILTIN_AMOUNT;   // no builtin is longer
    const uint64_t k = fbPackName(name, len);
    for (unsigned c = kBuiltinH.head[k & 127u]; c != 0; c = (unsigned)kBuiltinH.next[(int)c - 1])
    {
        const unsigned i = c - 1;
        if (kBuiltinH.key[i] != k) continue;
        if ((kBuiltinTable[i].flags & BF_COMPLEX_ONLY)
            && !FbIsComplex<T>::value)
            continue;
        return i;
    }
    return BUILTIN_AMOUNT;
}

// ---------------------------------------------------------------------------
// Flat bytecode program. The compiler emits this in a single pass over the
// source; both engines execute it unchanged.
//
//   stack[(SP)*E + e]  — batch column layout, E = tile width.
//
// Literal-exponent powers are expanded at COMPILE time into the legacy
// DUP/SQR/MUL(+INV) chain or an exp(n*log(x)) tail (OP_POW_TAIL), so no
// engine carries a special pow path. Degree-mode angle conversions, unit
// suffixes and e^x / 2^x folding are baked in at compile time as well.
// ---------------------------------------------------------------------------

enum FbOp
{
    OP_PUSH_VAR = 1,     // arg = variable index
    OP_PUSH_LIT,         // arg = index into program literals
    OP_FETCH,            // arg = absolute stack offset (inline variable)
    OP_NEG, OP_NOT, OP_NOTNOT,   // NOTNOT = legacy cNotNot (truth test)
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_POW,              // non-literal exponent: domain check + fb_pow
    OP_POW_TAIL,         // arg = literal index: exp(n*log(x)), checked log
    OP_DUP, OP_SQR, OP_INV, OP_RSQRT, // powi/sqrt-chain pieces
                                      // (scalar INV/RSQRT zero -> err1, T();
                                      //  batch INV/RSQRT zero -> err1, T(1))
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_AND, OP_OR,
    OP_JZ,               // arg = target: pop condition; jump when false
    OP_JMP,              // arg = target
    OP_EVAL,             // arg = nArgs: recursive self-call (vars view swap)
    OP_PCALL,            // arg = funcIdx | (nParams << 16): sub-parser call
    OP_RAWCALL,          // arg = funcIdx | (nParams << 16): C function call
    OP_PSH, OP_GET,      // psh()/get() slot access (index on stack)
    OP_FBASE = 0x100     // + BuiltinId: builtin functions
};

struct FbInstr { unsigned op; unsigned arg; };

template<typename T>
struct Program
{
    std::vector<FbInstr> code;
    std::vector<T>       lits;      // literal values (exponents, tails)
    unsigned             maxDepth;  // exact compile-time max stack depth+1
    unsigned             tileSize;  // legacy tile formula from maxDepth
    bool                 valid;

    Program() : maxDepth(1), tileSize(4096), valid(false) {}
    void reset() { code.clear(); lits.clear(); maxDepth = 1; tileSize = 4096;
                   valid = false; }
};

// Legacy Eval2/Eval4 status -> int (complex: real part).
template<typename T>
static inline int fbStatusInt(const T& v)
{
    if constexpr (FbIsComplex<T>::value) return (int)v.real();
    else                                  return (int)v;
}

// Chunked bump arena with RAW (uninitialized) chunks: every block the VM
// hands out is fully written before it is read. The arena PERSISTS ACROSS
// top-level calls (one thread_local instance per engine, reset() between
// calls): fixed-size chunks stay allocated and cache-warm, so a batch call
// performs no malloc/free after the first — the legacy engine's persistent
// operand-stack buffer model. Oversized requests get their own chunks and
// are released by reset().
template<typename T>
struct Arena
{
    std::deque<T*> smalls;                   // fixed-size reusable chunks
    std::deque<std::pair<T*, size_t> > bigs; // oversized (freed by reset)
    size_t si;                               // index of the current small
    T* cur;
    size_t curLeft;

    Arena() : si(0), cur(nullptr), curLeft(0) {}
    ~Arena()
    {
        for (T* c : smalls) delete[] c;
        for (auto& b : bigs) delete[] b.first;
    }

    static const size_t kChunk = 65536;  // elements per chunk (512 KB dbl)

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
    T* allocFast(size_t n)
    {
        if (curLeft >= n) { T* p = cur; cur += n; curLeft -= n; return p; }
        return alloc(n);
    }
};

// Legacy raw-C-function registration entry.
struct RawEntry
{
    std::string name;
    unsigned    params;
    const void* fn;    // FunctionPtr (T(*)(const T*)); type-erased here
};

// ---------------------------------------------------------------------------
// Parser data — everything both engines and the facade share.
// ---------------------------------------------------------------------------
template<typename T>
struct ParserData
{
    // --- state ---
    int         parseErrorType;   // ParseErrorType
    int         evalErrorType;    // EvalErrorType (legacy scalar: 0 on success)
    bool        useDegrees;
    const char* errorLocation;

    // Last successfully parsed source. Kept so that a post-parse mutation
    // of an existing constant/unit value can rebuild the program (the
    // bytecode bakes values at compile time; legacy read constants through
    // pointers, i.e. observed such updates — recompiling preserves that).
    std::string src;

    // --- name tables (linear search; counts are small) ---
    std::vector<std::string>               varNames;
    std::vector<std::pair<std::string,T> > constants;
    std::vector<std::pair<std::string,T> > units;
    std::vector<RawEntry>                  rawFuncs;
    struct SubEntry { std::string name; unsigned params; struct ParserData<T>* data; };
    std::vector<SubEntry>                  subFuncs;

    // Inline variables defined by 'name := expr ;' prefixes. The compiler
    // emits definitions sequentially (value slot kept below the body) and
    // records name -> stack offset; references emit OP_FETCH(offset).
    std::vector<std::string> inlineVarNames;

    // --- program + variable count ---
    Program<T> program;
    unsigned   varCount;

    // --- psh()/get() slot storage ---
    std::vector<T>  ownSlots;
    std::vector<T>* sharedSlots;   // null = private

    ParserData()
        : parseErrorType(NO_FUNCTION_PARSED_YET), evalErrorType(EVAL_ERROR),
          useDegrees(false), errorLocation(nullptr),
          varCount(0), sharedSlots(nullptr) {}

    std::vector<T>* slots() { return sharedSlots ? sharedSlots : &ownSlots; }

    // Name lookups. The pointer form is the hot one (the compiler resolves
    // every identifier token through it): length-first compare, no temporary
    // std::string per token.
    int findVar(const char* n, unsigned len) const
    {
        for (unsigned i = 0; i < varNames.size(); ++i)
            if (varNames[i].size() == len
                && !std::memcmp(varNames[i].data(), n, len))
                return (int)i;
        return -1;
    }
    const T* findConst(const char* n, unsigned len) const
    {
        for (size_t i = 0; i < constants.size(); ++i)
            if (constants[i].first.size() == len
                && !std::memcmp(constants[i].first.data(), n, len))
                return &constants[i].second;
        return nullptr;
    }
    const T* findUnit(const char* n, unsigned len) const
    {
        for (size_t i = 0; i < units.size(); ++i)
            if (units[i].first.size() == len
                && !std::memcmp(units[i].first.data(), n, len))
                return &units[i].second;
        return nullptr;
    }
    int findRawFunc(const char* n, unsigned len) const
    {
        for (size_t i = 0; i < rawFuncs.size(); ++i)
            if (rawFuncs[i].name.size() == len
                && !std::memcmp(rawFuncs[i].name.data(), n, len))
                return (int)i;
        return -1;
    }
    int findSubFunc(const char* n, unsigned len) const
    {
        for (size_t i = 0; i < subFuncs.size(); ++i)
            if (subFuncs[i].name.size() == len
                && !std::memcmp(subFuncs[i].name.data(), n, len))
                return (int)i;
        return -1;
    }
    // std::string conveniences (facade paths) delegate to the pointer form.
    int  findVar(const std::string& n) const
    { return findVar(n.data(), (unsigned)n.size()); }
    const T* findConst(const std::string& n) const
    { return findConst(n.data(), (unsigned)n.size()); }
    const T* findUnit(const std::string& n) const
    { return findUnit(n.data(), (unsigned)n.size()); }
    int  findRawFunc(const std::string& n) const
    { return findRawFunc(n.data(), (unsigned)n.size()); }
    int  findSubFunc(const std::string& n) const
    { return findSubFunc(n.data(), (unsigned)n.size()); }
};

// ---------------------------------------------------------------------------
// Compiler entry point (fpbc_compile.cc): lex + parse `d.src` in a single
// pass, emitting the flat bytecode program. On success marks the program
// valid and returns true; on failure sets d.parseErrorType/errorLocation.
// ---------------------------------------------------------------------------
template<typename T> bool fpbcCompile(ParserData<T>& d);

// Rebuild the program from ParserData::src (used by AddConstant/AddUnit
// when an existing entry's value is replaced after Parse: legacy observed
// such updates through pointers, the bytecode bakes values at compile time).
template<typename T> void fpbcRecompile(ParserData<T>& d);

// Lexer helpers shared by the compiler TU and the facade TU.
void fbSkipSpace(const char*& s);
bool fbNameIsIdent(const std::string& name);
unsigned fbReadIdent(const char* s, std::string& out);

// ---------------------------------------------------------------------------
// Scalar interpreter (fpbc_vm.cc) — runs a program for ONE point. Shared
// error context so eval() recursion / sub-parser calls can propagate the
// legacy abort semantics (abort-with-0; slot overflow 7).
// ---------------------------------------------------------------------------
struct ScalarCtx
{
    int err;         // 0 = none, else EvalErrorType value
};

// Runs `prog` with `vars` (point-major, varCount entries); returns the
// result value. `slots` is the psh()/get() storage; on error the legacy
// abort value is returned (7 for VAR_OVERFLOW, 0 otherwise — except under
// eval()/sub-parser boundaries which force 0).
template<typename T>
T fpbcScalarRun(ParserData<T>& d, const Program<T>& prog, const T* vars,
                std::vector<T>* slots, ScalarCtx& ctx);

// Top-level scalar evaluation (facade Eval): fresh context, sets
// d.evalErrorType (legacy: 0 after success).
template<typename T> T fpbcScalarEval(ParserData<T>& d, const T* vars);

// ---------------------------------------------------------------------------
// Column-stack batch engine (fpbc_vm.cc) — the Eval2/Eval4 execution policy.
// colMap: null = identity; a non-null map makes this a single-tile segment
// sub-run whose psh()/get() slot column is colMap[position] (absolute,
// parent-relative). resume: Eval4 peel continuation state.
// ---------------------------------------------------------------------------

// Resume context for the Eval4 peel state-fork: instead of re-executing
// the whole function for the diverging (false) columns, the peel copies
// the live operand-stack rows through the column map and resumes the
// sub-run directly at the else-branch instruction. Operation order for
// the peeled columns is identical to the re-execution scheme (the prefix
// is deterministic), so results stay bit-identical.
template<typename T>
struct Resume
{
    const T* srcStack;    // parent operand stack (tile columns are local)
    unsigned srcStride;   // parent tile width
    unsigned srcBase;     // parent tile base (vcols are absolute)
    int      sp;          // resume SP; rows 0..sp are copied
    unsigned ip;          // resume instruction pointer (else branch)
    const int* vcols;     // per sub-position: parent ABSOLUTE vars column
};

template<typename T>
T fpbcRunVM(ParserData<T>& d, const T* vars, unsigned nbVar, T* results,
            unsigned nbStack, unsigned vStride, unsigned slotStride,
            unsigned slotOffset, bool divergence,
            const std::vector<int>* colMap,
            const int* scolsPtr, int scolsOff,
            Arena<T>& arena, const Resume<T>* resume = nullptr);

} // namespace fpbc

#endif // FPBC_INTERNAL_H