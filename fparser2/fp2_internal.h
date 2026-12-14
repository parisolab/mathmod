/***************************************************************************\
|*  fparser2 — internal shared declarations (parser <-> evaluator).        *|
|*  Not part of the public API.                                            *|
\***************************************************************************/

#ifndef FP2_INTERNAL_H
#define FP2_INTERNAL_H

#include "fp2.h"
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

} // namespace fp2

#endif // FP2_INTERNAL_H