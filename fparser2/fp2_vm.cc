/***************************************************************************\
|*  fparser2 — flat bytecode compiler + column-stack VM for the batched     *|
|*  Eval2/Eval4 engines.                                                     *|
|*                                                                            *|
|*  The AST is compiled once (end of Parse) into a flat instruction stream;  *|
|*  batched execution runs it on a column stack stack[(SP)*E + e] with tight *|
|*  per-opcode column loops — the legacy VM's execution model, rebuilt       *|
|*  cleanly on top of the fp2 AST. Literal-exponent powers are expanded at   *|
|*  COMPILE time into the legacy DUP/SQR/MUL(+INV) chain, so the VM has no   *|
|*  special pow paths. Operation order is identical to the scalar evaluator  *|
|*  (and the legacy batch VM), so every result stays bit-identical.          *|
|*                                                                            *|
|*  The observable contract is unchanged (see fp2.h / README):               *|
|*    success T(6)/EvalError 6; div/mod/inv/pole err1+T(1); sqrt err2+T(0);  *|
|*    log/pow err3+T(0); asin/acos/atanh err4+T(0); Eval2 if-divergence      *|
|*    err5+T(5); slot overflow err7+T(7); sub-run status translation;        *|
|*    Eval4 peel dispatch with composed slot-column maps.                    *|
\***************************************************************************/

#include "fp2_internal.h"
#include "fp2_ops.h"

#include <cstring>
#ifdef FP2_VMCOUNT
#include <cstdio>
#endif

namespace fp2 {

#ifdef FP2_VMCOUNT
// Opt-in opcode counters for profiling builds (-DFP2_VMCOUNT).
namespace { uint64_t g_fp2Count[6]; }   // 0:psh 1:get 2:calls 3:dispatch
void fp2DumpCounters()
{
    fprintf(stderr, "VMCOUNT psh=%llu get=%llu calls=%llu dispatch=%llu\n",
            (unsigned long long)g_fp2Count[0],
            (unsigned long long)g_fp2Count[1],
            (unsigned long long)g_fp2Count[2],
            (unsigned long long)g_fp2Count[3]);
}
static struct Fp2CountAtExit { Fp2CountAtExit() { atexit(fp2DumpCounters); } } g_fp2CountAtExit;
#endif

// ---------------------------------------------------------------------------
// Compiler: AST -> flat program.
// ---------------------------------------------------------------------------

// Emit the legacy powi multiplication chain as DUP/SQR/MUL opcodes —
// an exact opcode-level mirror of the scalar fp2PowiChainInto stack dance.
template<typename T>
static void fp2EmitPowiChain(Fp2Program<T>& p, long n)
{
    long numMuls = 0;
    while (n > 1)
    {
        int f = fp2PowiFactor(n);
        if (f)
        {
            fp2EmitPowiChain(p, f);   // recursion flushes its own muls
            n /= f;
            continue;
        }
        if (!(n & 1)) { p.code.push_back(Fp2Instr{OP_SQR, 0}); n >>= 1; }
        else          { p.code.push_back(Fp2Instr{OP_DUP, 0}); n -= 1; ++numMuls; }
    }
    while (numMuls-- > 0) p.code.push_back(Fp2Instr{OP_MUL, 0});
}

struct Fp2EmitCtx
{
    std::vector<std::pair<unsigned,unsigned> > scope;   // (inline aux, stack offset)
};

// Emit one expression; it leaves exactly one value on the stack. Returns
// the stack depth after the node.
template<typename T>
static unsigned fp2EmitExpr(ParserData<T>& d, Fp2EmitCtx& ec,
                            const Node<T>* n, unsigned sp)
{
    Fp2Program<T>& p = d.program;
    if (sp > p.maxDepth) p.maxDepth = sp;

    if (!n) { p.code.push_back(Fp2Instr{OP_PUSH_LIT,
                        (unsigned)(p.lits.push_back(T()), p.lits.size()-1)});
              return sp + 1; }

    switch (n->kind)
    {
    case NK_LIT:
    case NK_CONST:
        p.code.push_back(Fp2Instr{OP_PUSH_LIT,
            (unsigned)(p.lits.push_back(n->lit), p.lits.size()-1)});
        return sp + 1;

    case NK_VAR:
        p.code.push_back(Fp2Instr{OP_PUSH_VAR, n->aux});
        return sp + 1;

    case NK_INLINE:
    {
        // last definition wins (legacy cFetch reverse scan)
        unsigned off = 0;
        for (size_t i = ec.scope.size(); i-- > 0;)
            if (ec.scope[i].first == n->aux) { off = ec.scope[i].second; break; }
        p.code.push_back(Fp2Instr{OP_FETCH, off});
        return sp + 1;
    }

    case NK_NEG:
    case NK_NOT:
        fp2EmitExpr(d, ec, n->kids[0], sp);
        p.code.push_back(Fp2Instr{n->kind == NK_NEG ? OP_NEG : OP_NOT, 0});
        return sp + 1;

    case NK_BIN:
    {
        if (n->aux == BO_POW)
        {
            // Literal exponents compile away (legacy CompilePowi / tail):
            // the chain/tail operates IN PLACE on the BASE, so the exponent
            // literal must not be pushed.
            unsigned l = fp2EmitExpr(d, ec, n->kids[0], sp);
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                if (std::fabs(nv) <= 4096.0 && nv == std::floor(nv))
                {
                    long nn = (long)nv;
                    if (fp2PowiEligible(nn))
                    {
                        fp2EmitPowiChain(p, nn < 0 ? -nn : nn);
                        if (nn < 0) p.code.push_back(Fp2Instr{OP_INV, 0});
                        return l;
                    }
                }
                if (Fp2IsComplex<T>::value
                    || fp2NeverNegativeBase(n->kids[0]))
                {
                    p.code.push_back(Fp2Instr{OP_POW_TAIL,
                        (unsigned)(p.lits.push_back(T(nv)), p.lits.size()-1)});
                    return l;
                }
                unsigned r2 = fp2EmitExpr(d, ec, n->kids[1], l);
                p.code.push_back(Fp2Instr{OP_POW, 0});
                return r2 - 1;
            }
            unsigned r = fp2EmitExpr(d, ec, n->kids[1], l);
            p.code.push_back(Fp2Instr{OP_POW, 0});
            return r - 1;
        }
        unsigned l = fp2EmitExpr(d, ec, n->kids[0], sp);
        unsigned r = fp2EmitExpr(d, ec, n->kids[1], l);
        static const unsigned kBinOps[16] =
        {
            OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
            OP_POW /*unused: handled above*/,
            OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
            OP_AND, OP_OR, OP_ADD /*pad*/, OP_ADD /*pad*/
        };
        // BO_* enum order: ADD SUB MUL DIV MOD POW EQ NE LT LE GT GE AND OR
        p.code.push_back(Fp2Instr{kBinOps[n->aux], 0});
        return r - 1;   // two operands collapse to one
    }

    case NK_IF:
    {
        unsigned c = fp2EmitExpr(d, ec, n->kids[0], sp);
        unsigned jz = (unsigned)p.code.size();
        p.code.push_back(Fp2Instr{OP_JZ, 0});          // patch: else target
        unsigned t = fp2EmitExpr(d, ec, n->kids[1], c);
        unsigned jm = (unsigned)p.code.size();
        p.code.push_back(Fp2Instr{OP_JMP, 0});          // patch: end target
        p.code[jz].arg = (unsigned)p.code.size();       // else starts here
        fp2EmitExpr(d, ec, n->kids[2], t);
        p.code[jm].arg = (unsigned)p.code.size();
        return sp + 1;
    }

    case NK_EVAL:
    case NK_RAWCALL:
    case NK_SUBCALL:
    {
        unsigned s = sp;
        for (size_t i = 0; i < n->kids.size(); ++i)
            s = fp2EmitExpr(d, ec, n->kids[i], s);
        const unsigned P = (unsigned)n->kids.size();
        if (n->kind == NK_EVAL)
            p.code.push_back(Fp2Instr{OP_EVAL, P});
        else if (n->kind == NK_RAWCALL)
            p.code.push_back(Fp2Instr{OP_RAWCALL, n->aux | (P << 16)});
        else
            p.code.push_back(Fp2Instr{OP_PCALL, n->aux | (P << 16)});
        return s + 1;
    }

    case NK_LET:
    {
        unsigned v = fp2EmitExpr(d, ec, n->kids[0], sp);
        ec.scope.push_back(std::make_pair(n->aux, v - 1));
        unsigned b = fp2EmitExpr(d, ec, n->kids[1], v);
        ec.scope.pop_back();
        return b;   // the saved value slot stays below (harmless, accounted)
    }

    case NK_FUNC:
    {
        const unsigned id = n->aux;
        if (id == B_POW && n->kids.size() == 2)
        {
            // pow() with a literal exponent compiles like BO_POW: the
            // chain/tail works IN PLACE on the BASE only (exponent not
            // pushed).
            double nv;
            if (fp2LiteralValue<T>(n->kids[1], nv))
            {
                unsigned l = fp2EmitExpr(d, ec, n->kids[0], sp);
                if (std::fabs(nv) <= 4096.0 && nv == std::floor(nv))
                {
                    long nn = (long)nv;
                    if (fp2PowiEligible(nn))
                    {
                        fp2EmitPowiChain(p, nn < 0 ? -nn : nn);
                        if (nn < 0) p.code.push_back(Fp2Instr{OP_INV, 0});
                        return l;
                    }
                }
                if (Fp2IsComplex<T>::value
                    || fp2NeverNegativeBase(n->kids[0]))
                {
                    p.code.push_back(Fp2Instr{OP_POW_TAIL,
                        (unsigned)(p.lits.push_back(T(nv)), p.lits.size()-1)});
                    return l;
                }
                unsigned r = fp2EmitExpr(d, ec, n->kids[1], l);
                p.code.push_back(Fp2Instr{OP_FBASE + B_POW, 0});
                return r - 1;
            }
        }
        unsigned s = sp;
        for (size_t i = 0; i < n->kids.size(); ++i)
            s = fp2EmitExpr(d, ec, n->kids[i], s);
        if (id == B_PSH)       p.code.push_back(Fp2Instr{OP_PSH, 0});
        else if (id == B_GET)  p.code.push_back(Fp2Instr{OP_GET, 0});
        else
            p.code.push_back(Fp2Instr{(unsigned)(OP_FBASE + id), 0});
        return s + 1;
    }

    default:
        p.code.push_back(Fp2Instr{OP_PUSH_LIT,
            (unsigned)(p.lits.push_back(T()), p.lits.size()-1)});
        return sp + 1;
    }
}

template<typename T>
void fp2CompileProgram(ParserData<T>& d)
{
    d.program.reset();
    if (d.parseErrorType != FP_NO_ERROR || !d.root) return;
    Fp2EmitCtx ec;
    fp2EmitExpr(d, ec, d.root, 0);
    if (d.program.maxDepth < 1) d.program.maxDepth = 1;
    // Legacy tile formula, computed once at compile time.
    unsigned md = d.program.maxDepth < 2 ? 2 : d.program.maxDepth;
    unsigned ts = 32768u / (8u * md);
    d.program.tileSize = ts < 1 ? 1 : ts;
    d.program.valid = true;
}

// ---------------------------------------------------------------------------
// Column-stack VM (Eval2/Eval4 engine).
// ---------------------------------------------------------------------------

template<typename T>
T fp2RunVM(ParserData<T>& d, const T* vars, unsigned nbVar, T* results,
           unsigned nbStack, unsigned vStride, unsigned slotStride,
           unsigned slotOffset, bool divergence,
           const std::vector<int>* colMap,
           const int* scolsPtr, int scolsOff, Fp2Arena<T>& arena,
           const Fp2Resume<T>* resume,
           const std::vector<unsigned char>* inheritFrozen,
           unsigned inheritBase)
{
    if (d.parseErrorType != FP_NO_ERROR) return (T)0;
    if (nbStack == 0) return (T)6;
    const Fp2Program<T>& prog = d.program;
    if (!prog.valid) return (T)0;
#ifdef FP2_VMCOUNT
    ++g_fp2Count[2];
#endif

    std::vector<T>* slots = d.slots();
    const unsigned slotCount = (unsigned)slots->size();
    const unsigned SStride = slotStride ? slotStride : nbStack;
    const unsigned SlotBase = slotOffset;

    // Tiling (legacy formula, precomputed at compile time). A resumed run
    // is always a single tile (the peel always carries a colMap).
    unsigned tileSize = (colMap || resume) ? nbStack : prog.tileSize;

    // Single-tile non-divergent runs (the common Eval2 case, incl. every
    // recursion sub-run) write their results directly: no finalVals block
    // and no write-back copy per run.
    const bool directResults = (nbStack <= tileSize) && !divergence;

    T* finalVals = directResults ? results : arena.allocFast(nbStack);
    // Peel bookkeeping only exists in divergence (Eval4) mode.
    T* peelVal = divergence ? arena.allocFast(nbStack) : nullptr;
    std::vector<unsigned char> peeled;
    if (divergence) peeled.assign(nbStack, 0);

    // Authoritative slot snapshots for TOP-PASS peeled columns. After a
    // peel sub-run returns, every later slot write for those columns comes
    // from the wrong branch path (the inert TRUE continuation, trampoline
    // frames, unguarded sub-calls), so the values the sub-run left are by
    // definition the final scalar state. Snapshot them at dispatch time
    // and restore at run end, so get() reads after the run (e.g. the
    // caller's expression reading get(4..8) after SOLVE returned) observe
    // exactly the scalar evaluation's slot state.
    std::vector<int> snapCols;
    std::vector<T> snapVals;
    const unsigned snapN = divergence ? (unsigned)(slotCount / SStride) + 1u
                                      : 0u;

    // Inherited frozen columns (slot-write-guard set), absolute-indexed
    // in THIS run's coordinates: columns whose slot rows are owned by an
    // outer dispatch. PCALL subs skip slot writes for frozen columns so
    // inert continuations cannot clobber authoritative slot state.
    std::vector<unsigned char> frozenOwn;
    if (inheritFrozen)
    {
        const size_t fsrc = inheritFrozen->size();
        frozenOwn.assign(nbStack, 0);
        for (unsigned i = 0; i < nbStack; ++i)
            if ((size_t)inheritBase + i < fsrc)
                frozenOwn[i] = (*inheritFrozen)[inheritBase + i];
    }

    const Fp2Instr* code = prog.code.data();
    const unsigned codeSize = (unsigned)prog.code.size();
    int  err = 0;
    T    errRet = T();

    for (unsigned base = 0; base < nbStack && !err; base += tileSize)
    {
        const unsigned tn = (base + tileSize <= nbStack)
                              ? tileSize : nbStack - base;
        T* stack = arena.allocFast((size_t)prog.maxDepth * tn);
        const int* scolTile = scolsPtr ? scolsPtr + base : nullptr;
        const int  soffTile = scolsOff + (int)base;

        // Resumed (peel) run: pack the live operand-stack rows through the
        // column map and continue at the else branch — no prefix
        // re-execution. The copy is bit-identical to re-running the prefix
        // (same deterministic values), and the slot state the prefix wrote
        // is already in place (the sub-run only touches the mapped false
        // columns, exactly as before).
        int SP = -1;
        unsigned IP = 0;
        const int* vcolPtr = nullptr;   // non-null: vars columns via map
        if (resume)
        {
            if (resume->sp >= 0)          // sp == -1: empty stack, nothing
                for (unsigned s = 0; s <= (unsigned)resume->sp; ++s)
                    for (unsigned j = 0; j < tn; ++j)
                        stack[(size_t)s * tn + j] =
                            resume->srcStack[(size_t)s * resume->srcStride
                                             + ((unsigned)resume->vcols[j]
                                                - resume->srcBase)];
            SP = resume->sp;
            IP = resume->ip;
            vcolPtr = resume->vcols;
        }

        // slot column for tile position e
        #define FP2_COLAT(e) ((colMap) ? (unsigned)(*colMap)[base + (e)] \
                                : (unsigned)(scolTile ? scolTile[e] \
                                                      : soffTile + (int)(e)))

        // eval() self-recursion is TRAMPOLINED, not called: the run's
        // program, column mapping and slot state are identical at every
        // level, so a level only swaps its operand stack, vars view and IP.
        // This removes one full function call (huge prologue + preamble)
        // per recursion level; errors propagate by aborting the whole run,
        // exactly like the old per-level status translation did.
        // Peel bookkeeping is scoped to the PASS (trampoline frame), not the
        // whole run: a peel inside frame Fk must not override the parent
        // pass's continuation after Fk's hand-off. The frame's hand-off
        // writes its peeled columns' sub-run results into the parent's
        // result row; the parent then continues (e.g. the +1 after an
        // eval() call inside the else branch) with the correct values.
        struct EvalFrame { unsigned retIP; int targetSP; T* stk;
                           const T* frVars; unsigned frNbVar, frVStride;
                           const int* frVcolPtr;
                           std::vector<unsigned char> peeled;  // per-frame
                           // Authoritative slot rows of this pass's
                           // dispatched columns, captured right after
                           // each dispatch sub-run returns. The pass's
                           // inert continuation (and any frames it pushes)
                           // may clobber those rows with wrong-path
                           // writes; the hand-off restores the captured
                           // values so the parent's legitimate continuation
                           // reads the scalar path's slot state.
                           std::vector<int> authCols;
                           std::vector<T> authVals;
                           T* peelVal; };
        // The current pass's frozen set (absolute-indexed): the top pass
        // uses the run-level set; a trampoline frame uses that frame's set
        // (seeded from the parent pass at push time).
        std::vector<EvalFrame> frames;
        // Operand-stack block free list: a trampoline level's block is
        // recycled once its frame hands its result to the parent, so the
        // hot blocks stay cache-warm across levels and sibling calls
        // (no per-level arena traffic after the first pass of max depth).
        std::vector<T*> stackFree;

        bool tileDone = false;
        while (!tileDone)
        {
        while (IP < codeSize)
        {
            const Fp2Instr in = code[IP++];
#ifdef FP2_VMCOUNT
            ++g_fp2Count[3];
#endif
            T* top = stack + (size_t)SP * tn;      // valid only after pushes

            switch (in.op)
            {
            case OP_PUSH_VAR:
                ++SP; top = stack + (size_t)SP * tn;
                if (vcolPtr)
                    for (unsigned e = 0; e < tn; ++e)
                        top[e] = vars[(size_t)in.arg * vStride
                                      + (size_t)nbVar * (size_t)vcolPtr[e]];
                else
                    for (unsigned e = 0; e < tn; ++e)
                        top[e] = vars[(size_t)in.arg * vStride
                                      + (size_t)nbVar * (size_t)(base + e)];
                break;

            case OP_PUSH_LIT:
                ++SP; top = stack + (size_t)SP * tn;
                { const T v = prog.lits[in.arg];
                  for (unsigned e = 0; e < tn; ++e) top[e] = v; }
                break;

            case OP_FETCH:
                ++SP; top = stack + (size_t)SP * tn;
                for (unsigned e = 0; e < tn; ++e)
                    top[e] = stack[(size_t)in.arg * tn + e];
                break;

            case OP_NEG:
                for (unsigned e = 0; e < tn; ++e) top[e] = -top[e];
                break;

            case OP_NOT:
                for (unsigned e = 0; e < tn; ++e)
                    top[e] = f2_truth(top[e]) ? T() : (T)1;
                break;

            case OP_DUP:
                ++SP; top = stack + (size_t)SP * tn;
                { const T* src = top - tn;
                  for (unsigned e = 0; e < tn; ++e) top[e] = src[e]; }
                break;

            case OP_SQR:
                for (unsigned e = 0; e < tn; ++e) top[e] = top[e] * top[e];
                break;

            case OP_INV:
                for (unsigned e = 0; e < tn; ++e)
                    if (top[e] == T())
                    { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                if (!err)
                    for (unsigned e = 0; e < tn; ++e) top[e] = (T)1 / top[e];
                break;

            case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
            {
                T* a = top - tn;
                switch (in.op)
                {
                case OP_ADD:
                    for (unsigned e = 0; e < tn; ++e) a[e] = a[e] + top[e];
                    break;
                case OP_SUB:
                    for (unsigned e = 0; e < tn; ++e) a[e] = a[e] - top[e];
                    break;
                case OP_MUL:
                    for (unsigned e = 0; e < tn; ++e) a[e] = a[e] * top[e];
                    break;
                case OP_DIV:
                    for (unsigned e = 0; e < tn; ++e)
                        if (top[e] == T())
                        { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e) a[e] = a[e] / top[e];
                    break;
                default: // OP_MOD
                    for (unsigned e = 0; e < tn; ++e)
                        if (top[e] == T())
                        { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            a[e] = f2_mod(a[e], top[e]);
                    break;
                }
                --SP;
                break;
            }

            case OP_POW:
            {
                T* a = top - tn;
                for (unsigned e = 0; e < tn; ++e)
                    if (fp2PowDomainError(a[e], top[e]))
                    { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                if (!err)
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = f2_pow(a[e], top[e]);
                --SP;
                break;
            }

            case OP_POW_TAIL:
            {
                double nv;
                if constexpr (Fp2IsComplex<T>::value) nv = prog.lits[in.arg].real();
                else                                  nv = (double)prog.lits[in.arg];
                if constexpr (Fp2IsComplex<T>::value)
                {
                    for (unsigned e = 0; e < tn; ++e)
                        if (top[e] == std::complex<double>(0.0))
                        { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            top[e] = ops::c_exp(ops::Cplx(nv, 0.0)
                                                * ops::c_log(top[e]));
                }
                else
                {
                    for (unsigned e = 0; e < tn; ++e)
                        if (!(top[e] > 0.0))
                        { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            top[e] = ops::r_exp(nv * ops::r_log(top[e]));
                }
                --SP;
                break;
            }

            case OP_EQ: case OP_NE: case OP_LT: case OP_LE:
            case OP_GT: case OP_GE: case OP_AND: case OP_OR:
            {
                T* a = top - tn;
                switch (in.op)
                {
                case OP_EQ: for (unsigned e=0;e<tn;++e) a[e]=f2_eq(a[e],top[e])?(T)1:T(); break;
                case OP_NE: for (unsigned e=0;e<tn;++e) a[e]=f2_ne(a[e],top[e])?(T)1:T(); break;
                case OP_LT: for (unsigned e=0;e<tn;++e) a[e]=f2_lt(a[e],top[e])?(T)1:T(); break;
                case OP_LE: for (unsigned e=0;e<tn;++e) a[e]=f2_le(a[e],top[e])?(T)1:T(); break;
                case OP_GT: for (unsigned e=0;e<tn;++e) a[e]=f2_lt(top[e],a[e])?(T)1:T(); break;
                case OP_GE: for (unsigned e=0;e<tn;++e) a[e]=f2_le(top[e],a[e])?(T)1:T(); break;
                case OP_AND: for (unsigned e=0;e<tn;++e) a[e]=(f2_truth(a[e])&&f2_truth(top[e]))?(T)1:T(); break;
                default:    for (unsigned e=0;e<tn;++e) a[e]=(f2_truth(a[e])||f2_truth(top[e]))?(T)1:T(); break;
                }
                --SP;
                break;
            }

            case OP_JZ:
            {
                bool valid = f2_truth(top[0]);
                bool diverged = false;
                for (unsigned e = 1; e < tn; ++e)
                    if (valid != f2_truth(top[e])) { diverged = true; break; }
                if (!diverged)
                {
                    if (!valid) IP = in.arg;
                    --SP;
                    break;
                }
                if (!divergence)
                { err = IF_FUNCT_ERROR; errRet = (T)5; break; }

                // Eval4 peel (state-fork): dispatch the still-recursing
                // (false) columns as ONE vectorized sub-run that RESUMES at
                // the else branch with their live operand-stack state — no
                // pre-if() prefix re-execution. The sub-run carries the
                // composed slot-column map (slotStride/slotOffset plumbing
                // identical to Eval2) and an absolute vars-column map, so
                // its psh()/get() and variable reads address exactly the
                // parent's false columns. The run continues down the true
                // branch; peeled columns ride along as inert data until the
                // write-back overrides them.
                // The active peel bookkeeping: the top pass uses the run-
                // level sets; a peel inside a trampoline frame uses that
                // frame's sets (applied at the frame's hand-off).
                std::vector<unsigned char>& actPeeled =
                    frames.empty() ? peeled : frames.back().peeled;
                T*& actPeelVal = frames.empty() ? peelVal
                                                : frames.back().peelVal;

                std::vector<int> peelPos;   // ABSOLUTE parent columns
                // Columns peeled earlier IN THIS PASS are excluded: their
                // authoritative values are already recorded (peelVal), and
                // a re-dispatch would resume the ELSE branch from THEN-
                // path operand rows — corrupting the sub-run's inputs.
                // (This exclusion is REQUIRED for value integrity: a
                // re-dispatched column would mix wrong-path operand state
                // into its authoritative sub-run.)
                for (unsigned e = 0; e < tn; ++e)
                    if ((actPeeled.empty() || !actPeeled[base + e])
                        && !f2_truth(top[e]))
                        peelPos.push_back((int)(base + e));
                if (!peelPos.empty())
                {
                    std::vector<int> segMap(peelPos.size());
                    for (size_t j = 0; j < peelPos.size(); ++j)
                        segMap[j] = (int)FP2_COLAT((unsigned)peelPos[j] - base);
                    T* segRes = arena.allocFast(peelPos.size());
                    Fp2Resume<T> rc;
                    rc.srcStack  = stack;
                    rc.srcStride = tn;
                    rc.srcBase   = base;
                    rc.sp        = SP - 1;        // condition row is dropped
                    rc.ip        = in.arg;        // else branch
                    rc.vcols     = peelPos.data();
                    T st = fp2RunVM(d, vars, nbVar, segRes,
                                    (unsigned)peelPos.size(), vStride,
                                    SStride, SlotBase, true, &segMap,
                                    nullptr, 0, arena, &rc);
                    if (st != (T)6)
                    { err = fp2StatusInt(st); errRet = (T)0; break; }
                    if (actPeeled.empty())      // lazy per-frame bookkeeping
                    {                           // sized nbStack: peelPos and
                        actPeeled.assign(nbStack, 0);   // the run-level sets
                        if (!actPeelVal) actPeelVal = arena.allocFast(nbStack);
                    }
                    for (size_t j = 0; j < peelPos.size(); ++j)
                    {
                        // Frame-level dispatch: capture the sub-run's
                        // authoritative slot rows for this column now
                        // (before any inert continuation clobbers them);
                        // the frame's hand-off restores them.
                        if (!frames.empty())
                        {
                            EvalFrame& F = frames.back();
                            F.authCols.push_back(peelPos[j]);
                            for (unsigned q = 0; q < snapN; ++q)
                            {
                                const long idx = (long)q * (long)SStride
                                               + (long)SlotBase + (long)peelPos[j];
                                F.authVals.push_back(
                                    (idx >= 0 && idx < (long)slotCount)
                                        ? (*slots)[(size_t)idx] : (T)0);
                            }
                        }
                        actPeeled[peelPos[j]] = 1;
                        actPeelVal[peelPos[j]] = segRes[j];
                    }
                    // Snapshot the authoritative slot rows the sub-run
                    // just left. Top-pass dispatches always snapshot:
                    // their operand rows are path-consistent. Frame-pass
                    // dispatches snapshot only columns the TOP pass has
                    // not already dispatched: a frame re-dispatching a
                    // top-pass-peeled column rides inert garbage rows
                    // (its result goes to the frame hand-off, never to
                    // the final results), and snapshotting it would let
                    // that garbage override the authoritative values at
                    // the run-end restore. Restore order is push order
                    // (last wins): a later legitimate dispatch of the
                    // same column — e.g. a top-pass peel after a frame
                    // hand-off — supersede earlier snapshots correctly.
                    {
                        T* sd = slots->data();
                        for (size_t j = 0; j < peelPos.size(); ++j)
                        {
                            const int k = peelPos[j];
                            if (!frames.empty()) continue;   // frame-pass
                            // peels: post-hand-off parent writes are
                            // legitimate scalar writes — no snapshot
                            snapCols.push_back(k);
                            for (unsigned q = 0; q < snapN; ++q)
                            {
                                const long idx = (long)q * (long)SStride
                                               + (long)SlotBase + (long)k;
                                snapVals.push_back(
                                    (idx >= 0 && idx < (long)slotCount)
                                        ? sd[idx] : T());
                            }
                        }
                    }
                }
                --SP;   // continue down the TRUE branch (fall through)
                break;
            }

            case OP_JMP:
                IP = in.arg;
                break;

            case OP_EVAL:
            {
                const unsigned N = in.arg;
                const int targetSP = SP - (int)N + 1;
                T* evalArgs = arena.allocFast((size_t)N * tn);
                for (unsigned v = 0; v < N; ++v)
                    std::memcpy(evalArgs + (size_t)v * tn,
                                stack + (size_t)(targetSP + (int)v) * tn,
                                tn * sizeof(T));
                // Trampoline: push the return context, then restart at
                // IP=0 on a fresh operand stack with the copied args as
                // the vars view.
                EvalFrame fr;
                fr.retIP = IP; fr.targetSP = targetSP; fr.stk = stack;
                fr.frVars = vars; fr.frNbVar = nbVar; fr.frVStride = vStride;
                fr.frVcolPtr = vcolPtr;
                fr.peelVal = nullptr;              // peeled starts empty;
                frames.push_back(fr);              // peelVal allocated lazily
                vcolPtr = nullptr;   // the eval() frame reads its args view
                                     // with identity columns
                if (!stackFree.empty()) { stack = stackFree.back();
                                          stackFree.pop_back(); }
                else                      stack = arena.allocFast((size_t)prog.maxDepth * tn);
                vars = evalArgs; nbVar = 1; vStride = tn;
                SP = -1; IP = 0;
                break;
            }

            case OP_PCALL:
            {
                const unsigned idx = in.arg & 0xFFFFu;
                const unsigned P   = in.arg >> 16;
                ParserData<T>& sub = *d.subFuncs[idx].data;
                const int baseSlot = SP - (int)P + 1;
                if (sub.parseErrorType != FP_NO_ERROR)
                {
                    if (sub.evalErrorType != 0)
                    { err = sub.evalErrorType; errRet = (T)0; break; }
                    for (unsigned e = 0; e < tn; ++e)
                        stack[(size_t)baseSlot * tn + e] = T();
                    SP = baseSlot;
                    break;
                }
                // Sub-parser vars point into the stack (no copy); its result
                // is written straight into the collapsed slot.
                T* subRes = stack + (size_t)baseSlot * tn;
                const T* subVars = subRes;
                sub.evalErrorType = 0;
                // Pass the current pass's guard set down: the sub's
                // columns j map to parent columns base+j (identity slot
                // mapping for sub-calls), and the sub skips slot writes
                // for frozen columns — their slot rows are owned by the
                // outer dispatch. The typed null cast is required: a bare
                // nullptr at the Fp2Resume<T>* position defeats template
                // argument deduction in this context.
                std::vector<unsigned char> pcMerged;   // union, parent coords
                const std::vector<unsigned char>* pcFroz = nullptr;
                if (divergence)
                {
                    const std::vector<unsigned char>* ownG = nullptr;
                    if (frames.empty())
                    { if (!peeled.empty()) ownG = &peeled; }
                    else if (!frames.back().peeled.empty())
                        ownG = &frames.back().peeled;
                    if (ownG && !frozenOwn.empty())
                    {
                        pcMerged.assign(nbStack, 0);
                        for (unsigned j = 0; j < tn; ++j)
                            pcMerged[base + j] =
                                ((*ownG)[base + j] || frozenOwn[base + j]) ? 1 : 0;
                        pcFroz = &pcMerged;
                    }
                    else if (ownG) pcFroz = ownG;
                    else if (!frozenOwn.empty()) pcFroz = &frozenOwn;
                }
                T st = fp2RunVM(sub, subVars, 1, subRes, tn, tn,
                                SStride, SlotBase, divergence,
                                colMap, scolTile, soffTile, arena,
                                static_cast<const Fp2Resume<T>*>(nullptr),
                                pcFroz, base);
                if (st == (T)5) { err = IF_FUNCT_ERROR; errRet = (T)5; break; }
                if (st == (T)7) { err = VAR_OVERFLOW;   errRet = (T)7; break; }
                if (st != (T)6) { err = fp2StatusInt(st); errRet = st; break; }
                SP = baseSlot;
                break;
            }

            case OP_RAWCALL:
            {
                const unsigned idx = in.arg & 0xFFFFu;
                const unsigned P   = in.arg >> 16;
                typedef T (*FnPtr)(const T*);
                FnPtr fn = (FnPtr)d.rawFuncs[idx].fn;
                const int baseSlot = SP - (int)P + 1;
                T prm[8];
                T* prmHeap = nullptr;
                if (P > 8) prmHeap = arena.alloc(P);
                T* usePrm = prmHeap ? prmHeap : prm;
                for (unsigned e = 0; e < tn; ++e)
                {
                    for (unsigned i = 0; i < P; ++i)
                        usePrm[i] = stack[(size_t)(baseSlot + (int)i) * tn + e];
                    stack[(size_t)baseSlot * tn + e] = fn(usePrm);
                }
                SP = baseSlot;
                break;
            }

            case OP_PSH:
            case OP_GET:
            {
#ifdef FP2_VMCOUNT
                ++g_fp2Count[in.op == OP_PSH ? 0 : 1];
#endif
                // Hoisted data pointer: keeps the slot base in a register
                // across the column loop (a vector<T>* would be reloaded
                // per column because the loop's stores may alias it).
                T* slotData = slots->data();
                // Peeled-column write guard: a column peeled by an earlier
                // if() in this pass already has its authoritative slot state
                // (written by the peel sub-run, which computed its exact
                // branch path). The pass continues down the TRUE branch for
                // those columns as inert data; skipping their slot writes
                // keeps the common inert-continuation case clean. (Later
                // wrong-path writers — trampoline frames, unguarded sub-
                // calls — are covered by the run-end slot restore.) The
                // active set is the pass's: the top pass uses the run-level
                // set, a trampoline frame uses that frame's set.
                const std::vector<unsigned char>* peelGuard = nullptr;
                if (divergence)
                {
                    if (frames.empty())
                    { if (!peeled.empty()) peelGuard = &peeled; }
                    else if (!frames.back().peeled.empty())
                        peelGuard = &frames.back().peeled;
                }
                const bool frozenCol = !frozenOwn.empty();
                const T* idxCol = (in.op == OP_PSH) ? top - tn : top;
                for (unsigned e = 0; e < tn; ++e)
                {
                    T stt = (T)SStride * idxCol[e]
                          + (T)((long)SlotBase + (long)FP2_COLAT(e));
                    bool bad;
                    if constexpr (Fp2IsComplex<T>::value)
                    {
                        const std::complex<double> z(0.0);
                        const std::complex<double> sc((double)slotCount);
                        bad = ops::scalarizeC(stt) >= ops::scalarizeC(sc)
                           || ops::scalarizeC(stt) <  ops::scalarizeC(z);
                    }
                    else
                        bad = (double)stt >= (double)slotCount
                           || (double)stt < 0.0;
                    if (bad) { err = VAR_OVERFLOW; errRet = (T)7; break; }
                    size_t si;
                    if constexpr (Fp2IsComplex<T>::value) si = (size_t)std::abs(stt);
                    else                                  si = (size_t)std::fabs((double)stt);
                    if (in.op == OP_GET) top[e] = slotData[si];
                    else
                    {
                        if ((!peelGuard || !(*peelGuard)[base + e])
                            && !(frozenCol && frozenOwn[base + e]))
                        slotData[si] = top[e];
                        (top - tn)[e] = (T)1;
                    }
                }
                if (err) break;
                if (in.op == OP_PSH) --SP;   // collapse [index, value] -> 1
                break;
            }

            default: // OP_FBASE + BuiltinId
            {
                const unsigned id = in.op - OP_FBASE;
                switch (id)
                {
                // --- domain-checked (batch VM pairings) ---
                case B_SQRT:
                    if constexpr (!Fp2IsComplex<T>::value)
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] < 0.0)
                            { err = COTAN_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e) top[e] = f2_sqrt(top[e]);
                    break;
                case B_LOG: case B_LOG2: case B_LOG10:
                    if constexpr (Fp2IsComplex<T>::value)
                    {
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] == std::complex<double>(0.0))
                            { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    }
                    else
                    {
                        for (unsigned e = 0; e < tn; ++e)
                            if (!(top[e] > 0.0))
                            { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            top[e] = id == B_LOG ? f2_log(top[e])
                                   : id == B_LOG2 ? f2_log2(top[e])
                                                  : f2_log10(top[e]);
                    break;
                case B_ACOS: case B_ASIN:
                    if constexpr (!Fp2IsComplex<T>::value)
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] < -1.0 || top[e] > 1.0)
                            { err = ARC_TRIGONOMETRIC_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            top[e] = id == B_ACOS ? f2_acos(top[e])
                                                  : f2_asin(top[e]);
                    break;
                case B_ATANH:
                    if constexpr (Fp2IsComplex<T>::value)
                    {
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] == std::complex<double>(-1.0)
                                || top[e] == std::complex<double>(1.0))
                            { err = ARC_TRIGONOMETRIC_FUNCT_ERROR; errRet = (T)0; break; }
                    }
                    else
                    {
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] <= -1.0 || top[e] >= 1.0)
                            { err = ARC_TRIGONOMETRIC_FUNCT_ERROR; errRet = (T)0; break; }
                    }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e) top[e] = f2_atanh(top[e]);
                    break;
                case B_POW:
                {
                    // non-literal exponents only (literals compile away)
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        if (fp2PowDomainError(a[e], top[e]))
                        { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            a[e] = f2_pow(a[e], top[e]);
                    --SP;
                    break;
                }

                // --- reciprocal poles (error 1, return T(1)) ---
                case B_COT: case B_CSC: case B_SEC:
                case B_COTH: case B_SECH: case B_CSCH:
                    for (unsigned e = 0; e < tn; ++e)
                    {
                        T den = id == B_COT  ? f2_tan(top[e])
                              : id == B_CSC  ? f2_sin(top[e])
                              : id == B_SEC  ? f2_cos(top[e])
                              : id == B_COTH ? f2_tanh(top[e])
                              : id == B_SECH ? f2_cosh(top[e])
                                             : f2_sinh(top[e]);
                        if (den == T())
                        { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                        top[e] = (T)1 / den;
                    }
                    break;

                // --- plain unary ---
                case B_ABS:   for (unsigned e=0;e<tn;++e) top[e]=f2_abs(top[e]);   break;
                case B_ACOSH: for (unsigned e=0;e<tn;++e) top[e]=f2_acosh(top[e]); break;
                case B_ARG:   for (unsigned e=0;e<tn;++e) top[e]=f2_arg(top[e]);   break;
                case B_ASINH: for (unsigned e=0;e<tn;++e) top[e]=f2_asinh(top[e]); break;
                case B_ATAN:  for (unsigned e=0;e<tn;++e) top[e]=f2_atan(top[e]);  break;
                case B_CBRT:  for (unsigned e=0;e<tn;++e) top[e]=f2_cbrt(top[e]);  break;
                case B_CEIL:  for (unsigned e=0;e<tn;++e) top[e]=f2_ceil(top[e]);  break;
                case B_CONJ:  for (unsigned e=0;e<tn;++e) top[e]=f2_conj(top[e]);  break;
                case B_COS:   for (unsigned e=0;e<tn;++e) top[e]=f2_cos(top[e]);   break;
                case B_COSH:  for (unsigned e=0;e<tn;++e) top[e]=f2_cosh(top[e]);  break;
                case B_EXP:   for (unsigned e=0;e<tn;++e) top[e]=f2_exp(top[e]);   break;
                case B_EXP2:  for (unsigned e=0;e<tn;++e) top[e]=f2_exp2(top[e]);  break;
                case B_FLOOR: for (unsigned e=0;e<tn;++e) top[e]=f2_floor(top[e]); break;
                case B_IMAG:  for (unsigned e=0;e<tn;++e) top[e]=f2_imag(top[e]);  break;
                case B_INT:   for (unsigned e=0;e<tn;++e) top[e]=f2_int(top[e]);   break;
                case B_REAL:  for (unsigned e=0;e<tn;++e) top[e]=f2_real(top[e]);  break;
                case B_SIN:   for (unsigned e=0;e<tn;++e) top[e]=f2_sin(top[e]);   break;
                case B_SINH:  for (unsigned e=0;e<tn;++e) top[e]=f2_sinh(top[e]);  break;
                case B_TAN:   for (unsigned e=0;e<tn;++e) top[e]=f2_tan(top[e]);   break;
                case B_TANH:  for (unsigned e=0;e<tn;++e) top[e]=f2_tanh(top[e]);  break;
                case B_TRUNC: for (unsigned e=0;e<tn;++e) top[e]=f2_trunc(top[e]); break;
                case B_ERF:   for (unsigned e=0;e<tn;++e) top[e]=f2_erf(top[e]);   break;
                case B_ROUND: for (unsigned e=0;e<tn;++e) top[e]=f2_round(top[e]); break;
                case B_SIGN:  for (unsigned e=0;e<tn;++e) top[e]=f2_sign(top[e]);  break;

                // --- plain binary (collapse to the lower slot) ---
                case B_MAX: case B_MIN:
                {
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = id == B_MAX ? f2_max(a[e], top[e])
                                           : f2_min(a[e], top[e]);
                    --SP;
                    break;
                }
                case B_HYPOT: case B_ATAN2: case B_POLAR:
                {
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = id == B_HYPOT ? f2_hypot(a[e], top[e])
                             : id == B_ATAN2 ? f2_atan2(a[e], top[e])
                                             : f2_polar(a[e], top[e]);
                    --SP;
                    break;
                }

                default: break;   // unreachable (PSH/GET have own opcodes)
                }
                break;
            }
            } // switch
            if (err) break;
        } // while IP

        if (err) break;

        if (!frames.empty())
        {
            // Inner eval() frame finished: hand its final column to the
            // parent frame's collapsed slot and resume there.
            EvalFrame fr = frames.back();
            frames.pop_back();
            if (fr.peeled.empty())
                for (unsigned e = 0; e < tn; ++e)
                    fr.stk[(size_t)fr.targetSP * tn + e] =
                        stack[(size_t)SP * tn + e];
            else
            {
                // This pass peeled columns internally: its peeled columns'
                // values are the sub-run results (complete up to this pass's
                // end); the parent continues with them. The per-frame sets
                // are ABSOLUTE-column sized — index them with the tile
                // base (e is tile-local; the old local indexing read
                // ANOTHER tile's peel marks/values for base>0 tiles and
                // cross-corrupted the hand-off).
                for (unsigned e = 0; e < tn; ++e)
                    fr.stk[(size_t)fr.targetSP * tn + e] =
                        fr.peeled[base + e] ? fr.peelVal[base + e]
                                            : stack[(size_t)SP * tn + e];
                // Restore the dispatched columns' authoritative slot rows:
                // the inert continuation (and any frames it pushed) may
                // have clobbered them with wrong-path writes; the parent's
                // post-eval continuation legitimately reads them.
                for (size_t a = 0; a < fr.authCols.size(); ++a)
                {
                    const long cIdx = (long)fr.authCols[a];
                    for (unsigned q = 0; q < snapN; ++q)
                    {
                        const long idx = (long)q * (long)SStride
                                       + (long)SlotBase + cIdx;
                        if (idx >= 0 && idx < (long)slotCount)
                            (*slots)[(size_t)idx] = fr.authVals[a * snapN + q];
                    }
                }
            }
            stackFree.push_back(stack);   // the child's block is done
            stack = fr.stk; vars = fr.frVars; nbVar = fr.frNbVar;
            vStride = fr.frVStride; vcolPtr = fr.frVcolPtr;
            SP = fr.targetSP; IP = fr.retIP;
            continue;   // resume the parent frame's instruction loop
        }

        for (unsigned e = 0; e < tn; ++e)
            finalVals[base + e] = stack[(size_t)SP * tn + e];
        tileDone = true;
        } // while !tileDone

        #undef FP2_COLAT
    }

    if (err) { d.evalErrorType = err; return errRet; }

    d.evalErrorType = EVAL_NO_ERROR;      // legacy batch tail: EVAL_NO_ERROR (=6)
    if (!directResults)                   // else results were written directly
        for (unsigned k = 0; k < nbStack; ++k)
        {
            results[k] = finalVals[k];
            if (divergence && peeled[k]) results[k] = peelVal[k];
        }
    // Restore the authoritative slot rows for top-pass peeled columns
    // (snapshots taken at dispatch time — see the declaration above).
    if (!snapCols.empty())
    {
        T* sd = slots->data();
        for (size_t i = 0; i < snapCols.size(); ++i)
        {
            const int k = snapCols[i];
            const T* src = &snapVals[i * snapN];
            for (unsigned q = 0; q < snapN; ++q)
            {
                const long idx = (long)q * (long)SStride
                               + (long)SlotBase + (long)k;
                if (idx >= 0 && idx < (long)slotCount) sd[idx] = src[q];
            }
        }
    }
    return (T)6;
}


// ---------------------------------------------------------------------------
// Explicit instantiations (the facade TU references these declarations).
// ---------------------------------------------------------------------------
template void fp2CompileProgram<double>(ParserData<double>&);
template void fp2CompileProgram<std::complex<double> >(
    ParserData<std::complex<double> >&);
template double fp2RunVM<double>(ParserData<double>&, const double*, unsigned,
    double*, unsigned, unsigned, unsigned, unsigned, bool,
    const std::vector<int>*, const int*, int, Fp2Arena<double>&,
    const Fp2Resume<double>*, const std::vector<unsigned char>*, unsigned);
template std::complex<double> fp2RunVM<std::complex<double> >(
    ParserData<std::complex<double> >&, const std::complex<double>*, unsigned,
    std::complex<double>*, unsigned, unsigned, unsigned, unsigned, bool,
    const std::vector<int>*, const int*, int,
    Fp2Arena<std::complex<double> >&, const Fp2Resume<std::complex<double> >*,
    const std::vector<unsigned char>*, unsigned);

} // namespace fp2