/***************************************************************************\
|*  fpbc â€” execution engines.                                               *|
|*                                                                          *|
|*  Two interpreters share the same flat bytecode program:                  *|
|*   - a scalar interpreter (Eval / EvalC) with a small operand vector and  *|
|*     shared error context (abort-with-0 semantics, slot overflow -> 7);   *|
|*   - the column-stack batch engine (Eval2/Eval4): stack[(SP)*E + e] tile  *|
|*     loops, trampoline eval() recursion, Eval4 divergence peel with       *|
|*     resume-at-else-branch state fork.                                    *|
|*                                                                          *|
|*  fpbc FIX (vs the fparser2 VM): OP_POW_TAIL is DEPTH-NEUTRAL â€” it        *|
|*  rewrites the base in place without popping, matching the compiler's     *|
|*  depth accounting. The fparser2 emitter/VM disagreed there by one row    *|
|*  (silent column misalignment after any complex literal-exponent tail),   *|
|*  so fpbc does not replicate that defect; legacy scalar semantics are the *|
|*  compatibility target and both engines here agree with it.               *|
\***************************************************************************/

#include "fpbc_internal.h"
#include "fpbc_ops.h"

#include <cmath>
#include <complex>
#include <cstring>
#include <vector>

namespace fpbc {

// ---------------------------------------------------------------------------
// Slot index helpers (legacy psh()/get() rules, both value types).
// Real:    idx in [0, slotCount); subscript = (size_t)idx.
// Complex: bounds via the scalarized operators against T(slotCount)/T(0);
//          subscript = std::abs(idx) converted to size_t.
// ---------------------------------------------------------------------------
template<typename T>
static bool fbSlotBadIndex(const T& idx, unsigned slotCount)
{
    if constexpr (FbIsComplex<T>::value)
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
static size_t fbSlotIndex(const T& idx)
{
    if constexpr (FbIsComplex<T>::value)
        return (size_t)std::abs(idx);     // legacy: StackSave[abs(idx)]
    else
        return (size_t)idx;               // bounds already ensure idx >= 0
}

// ---------------------------------------------------------------------------
// Scalar interpreter. Runs one point through the program with a small
// operand vector; errors set ctx.err and unwind via early returns. The
// abort VALUE is 7 for slot overflow, 0 elsewhere â€” except under eval() /
// sub-parser boundaries which force 0 (legacy cEval/cPCall).
// ---------------------------------------------------------------------------

#define FPBC_CHK if (ctx.err) return T();

template<typename T>
static T scalarExec(ParserData<T>& d, const Program<T>& prog, const T* vars,
                    unsigned nbVar, std::vector<T>* slots, ScalarCtx& ctx);

// One builtin call with its arguments already on the operand stack:
// argument rows occupy [base, base+arity). Each case pops its argument
// rows (down to `base`) and RETURNS the result; the caller pushes it.
template<typename T>
static T scalarBuiltin(ParserData<T>& d, unsigned id, std::vector<T>& st,
                       std::vector<T>* slots, unsigned slotCount,
                       ScalarCtx& ctx)
{
    FPBC_CHK;
    const size_t base = st.size();   // first argument row sits here
    switch (id)
    {
    // --- domain-checked (legacy VM cases) ---
    case B_SQRT:
        if constexpr (!FbIsComplex<T>::value)
            if (st.back() < 0.0) { ctx.err = COTAN_FUNCT_ERROR; return T(); }
        { const T x = st.back(); st.pop_back(); return fb_sqrt(x); }

    case B_LOG: case B_LOG2: case B_LOG10:
        if constexpr (FbIsComplex<T>::value) {
            if (st.back() == std::complex<double>(0.0))
            { ctx.err = EXP_FUNCT_ERROR; return T(); }
        } else {
            if (!(st.back() > 0.0)) { ctx.err = EXP_FUNCT_ERROR; return T(); }
        }
        { const T x = st.back(); st.pop_back();
          return id == B_LOG ? fb_log(x) : id == B_LOG2 ? fb_log2(x)
                             : fb_log10(x); }

    case B_ACOS: case B_ASIN:
        if constexpr (!FbIsComplex<T>::value)
            if (st.back() < -1.0 || st.back() > 1.0)
            { ctx.err = ARC_TRIGONOMETRIC_FUNCT_ERROR; return T(); }
        { const T x = st.back(); st.pop_back();
          return id == B_ACOS ? fb_acos(x) : fb_asin(x); }

    case B_ATANH:
        if constexpr (FbIsComplex<T>::value) {
            if (st.back() == std::complex<double>(-1.0)
                || st.back() == std::complex<double>(1.0))
            { ctx.err = ARC_TRIGONOMETRIC_FUNCT_ERROR; return T(); }
        } else {
            if (st.back() <= -1.0 || st.back() >= 1.0)
            { ctx.err = ARC_TRIGONOMETRIC_FUNCT_ERROR; return T(); }
        }
        { const T x = st.back(); st.pop_back(); return fb_atanh(x); }

    case B_POW:
    {
        // Non-literal exponents only (literals compile away at parse time).
        const T b = st.back(); st.pop_back();
        const T a = st.back(); st.pop_back();
        if (fbPowDomainError(a, b)) { ctx.err = EXP_FUNCT_ERROR; return T(); }
        return fb_pow(a, b);
    }

    // --- reciprocal poles (error 1) ---
    case B_COT: case B_CSC: case B_SEC:
    case B_COTH: case B_SECH: case B_CSCH:
    {
        const T x = st.back();
        const T den = id == B_COT  ? fb_tan(x)
                    : id == B_CSC  ? fb_sin(x)
                    : id == B_SEC  ? fb_cos(x)
                    : id == B_COTH ? fb_tanh(x)
                    : id == B_SECH ? fb_cosh(x)
                                   : fb_sinh(x);
        st.pop_back();
        if (den == T()) { ctx.err = DIVISION_BY_ZERO; return T(1); }
        return (T)1 / den;
    }

    // --- slots (GET has its own opcode in the program stream) ---

    case B_PSH:
        if (fbSlotBadIndex(st[base], slotCount))
        { ctx.err = VAR_OVERFLOW; return T(7); }
        { const size_t si = fbSlotIndex(st[base]);
          (*slots)[si] = st.back();      // value row
          st.resize(base);
          return (T)1; }                 // legacy: psh() evaluates to 1

    // --- plain unary ---
    case B_ABS:   { const T x=st.back(); st.pop_back(); return fb_abs(x); }
    case B_ACOSH: { const T x=st.back(); st.pop_back(); return fb_acosh(x); }
    case B_ARG:   { const T x=st.back(); st.pop_back(); return fb_arg(x); }
    case B_ASINH: { const T x=st.back(); st.pop_back(); return fb_asinh(x); }
    case B_ATAN:  { const T x=st.back(); st.pop_back(); return fb_atan(x); }
    case B_CBRT:  { const T x=st.back(); st.pop_back(); return fb_cbrt(x); }
    case B_CEIL:  { const T x=st.back(); st.pop_back(); return fb_ceil(x); }
    case B_CONJ:  { const T x=st.back(); st.pop_back(); return fb_conj(x); }
    case B_COS:   { const T x=st.back(); st.pop_back(); return fb_cos(x); }
    case B_COSH:  { const T x=st.back(); st.pop_back(); return fb_cosh(x); }
    case B_EXP:   { const T x=st.back(); st.pop_back(); return fb_exp(x); }
    case B_EXP2:  { const T x=st.back(); st.pop_back(); return fb_exp2(x); }
    case B_FLOOR: { const T x=st.back(); st.pop_back(); return fb_floor(x); }
    case B_IMAG:  { const T x=st.back(); st.pop_back(); return fb_imag(x); }
    case B_INT:   { const T x=st.back(); st.pop_back(); return fb_int(x); }
    case B_REAL:  { const T x=st.back(); st.pop_back(); return fb_real(x); }
    case B_SIN:   { const T x=st.back(); st.pop_back(); return fb_sin(x); }
    case B_SINH:  { const T x=st.back(); st.pop_back(); return fb_sinh(x); }
    case B_TAN:   { const T x=st.back(); st.pop_back(); return fb_tan(x); }
    case B_TANH:  { const T x=st.back(); st.pop_back(); return fb_tanh(x); }
    case B_TRUNC: { const T x=st.back(); st.pop_back(); return fb_trunc(x); }
    case B_ERF:   { const T x=st.back(); st.pop_back(); return fb_erf(x); }
    case B_ROUND: { const T x=st.back(); st.pop_back(); return fb_round(x); }
    case B_SIGN:  { const T x=st.back(); st.pop_back(); return fb_sign(x); }

    // --- plain binary (pop b, a; push result) ---
    case B_MAX:   { const T b=st.back(); st.pop_back(); const T a=st.back(); st.pop_back(); return fb_max(a,b); }
    case B_MIN:   { const T b=st.back(); st.pop_back(); const T a=st.back(); st.pop_back(); return fb_min(a,b); }
    case B_HYPOT: { const T b=st.back(); st.pop_back(); const T a=st.back(); st.pop_back(); return fb_hypot(a,b); }
    case B_ATAN2: { const T b=st.back(); st.pop_back(); const T a=st.back(); st.pop_back(); return fb_atan2(a,b); }
    case B_POLAR: { const T b=st.back(); st.pop_back(); const T a=st.back(); st.pop_back(); return fb_polar(a,b); }

    default:
        // Unreachable for the opcodes routed here (PSH handled above;
        // IF/EVAL/PCALL/RAWCALL have their own execution paths).
        ctx.err = UNEXPECTED_ERROR;
        return T();
    }
}

template<typename T>
static T scalarExec(ParserData<T>& d, const Program<T>& prog, const T* vars,
                    unsigned nbVar, std::vector<T>* slots, ScalarCtx& ctx)
{
    FPBC_CHK;
    if (!prog.valid || prog.code.empty()) return T();

    // Operand stack. One vector reused across calls would need care with
    // the eval() recursion (which swaps in its own args view); a local is
    // simplest and the scalar path is not the hot one.
    std::vector<T> st;
    st.reserve(prog.maxDepth + 4);

    const FbInstr* code = prog.code.data();
    const unsigned codeSize = (unsigned)prog.code.size();
    // slots may be null for programs without psh()/get() (defensive: the
    // facade always passes valid storage, direct engine callers may not).
    const unsigned slotCount = slots ? (unsigned)slots->size() : 0u;

    unsigned IP = 0;
    while (IP < codeSize)
    {
        FPBC_CHK;
        const FbInstr in = code[IP++];

        switch (in.op)
        {
        case OP_PUSH_VAR:
            st.push_back(vars[(size_t)in.arg * nbVar]);   // vars view is 1-D here
            break;

        case OP_PUSH_LIT:
            st.push_back(prog.lits[in.arg]);
            break;

        case OP_FETCH: {
            // in.arg is an ABSOLUTE stack offset recorded at compile time;
            // the compiler guarantees it stays below the current depth.
            const size_t abs = (size_t)in.arg;
            st.push_back(st[abs]);
            break; }

        case OP_NEG: { T& v = st.back(); v = -v; } break;
        case OP_NOT: { const bool t = fb_truth(st.back()); st.pop_back();
                       st.push_back(t ? T() : (T)1); } break;
        case OP_NOTNOT: { const bool t = fb_truth(st.back());
                          st.back() = t ? (T)1 : T(); } break;

        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        {
            const T b = st.back(); st.pop_back();
            T& a = st.back();
            switch (in.op)
            {
            case OP_ADD: a = a + b; break;
            case OP_SUB: a = a - b; break;
            case OP_MUL: a = a * b; break;
            case OP_DIV: if (b == T()) { ctx.err = DIVISION_BY_ZERO; return T(); }
                         a = a / b; break;
            default:     if (b == T()) { ctx.err = DIVISION_BY_ZERO; return T(); }
                         a = fb_mod(a, b); break;
            }
            break;
        }

        case OP_POW:
        {
            const T b = st.back(); st.pop_back();
            T& a = st.back();
            if (fbPowDomainError(a, b)) { ctx.err = EXP_FUNCT_ERROR; return T(); }
            a = fb_pow(a, b);
            break;
        }

        case OP_POW_TAIL:
            // DEPTH-NEUTRAL (fpbc fix): rewrites the base in place.
        {
            double nv;
            if constexpr (FbIsComplex<T>::value) nv = prog.lits[in.arg].real();
            else                                 nv = (double)prog.lits[in.arg];
            T& a = st.back();
            if constexpr (FbIsComplex<T>::value)
                a = ops::c_exp(ops::Cplx(nv, 0.0) * ops::c_log(a));
            else
            {
                // Real tail: the compiler only emits it for positive-checked
                // or complex-capable bases; mirror the checked-log legacy path.
                if (!(a > 0.0)) { ctx.err = EXP_FUNCT_ERROR; return T(); }
                a = ops::r_exp(nv * ops::r_log(a));
            }
            break;
        }

        case OP_DUP: st.push_back(st.back()); break;
        case OP_SQR: { T& v = st.back(); v = v * v; } break;
        // Legacy scalar cInv/cRSqrt: zero -> err 1 and Eval returns Value_t(0)
        // (NOT 1 — the batch engine below is the one that yields 1).
        case OP_INV: if (st.back() == T()) { ctx.err = DIVISION_BY_ZERO; return T(); }
                     { T& v = st.back(); v = (T)1 / v; } break;
        // Legacy scalar cRSqrt: zero -> err 1, return 0; else 1/fp_sqrt(x).
        // No negative-domain check (only reached for x^-0.5-style chains,
        // where the legacy engine likewise does not check).
        case OP_RSQRT: if (st.back() == T()) { ctx.err = DIVISION_BY_ZERO; return T(); }
                       { T& v = st.back(); v = (T)1 / fb_sqrt(v); } break;

        case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
        case OP_AND: case OP_OR:
        {
            const T b = st.back(); st.pop_back();
            T& a = st.back();
            bool r;
            switch (in.op)
            {
            case OP_EQ:  r = fb_eq(a, b); break;
            case OP_NE:  r = fb_ne(a, b); break;
            case OP_LT:  r = fb_lt(a, b); break;
            case OP_LE:  r = fb_le(a, b); break;
            case OP_GT:  r = fb_lt(b, a); break;   // legacy: fp_less(b, a)
            case OP_GE:  r = fb_le(b, a); break;   // legacy: fp_lessOrEq(b, a)
            case OP_AND: r = fb_truth(a) && fb_truth(b); break;
            default:     r = fb_truth(a) || fb_truth(b); break;
            }
            a = r ? (T)1 : T();
            break;
        }

        case OP_JZ:
            // Pop the condition; jump when false (legacy cIf).
            { const bool t = fb_truth(st.back()); st.pop_back();
              if (!t) IP = in.arg; }
            break;

        case OP_JMP:
            IP = in.arg;
            break;

        case OP_EVAL:
        {
            // Legacy cEval: collect the N argument values, re-run the whole
            // function with them as the vars view (slots NOT saved/restored),
            // splice the result. An error inside aborts the outer eval with a
            // hardcoded 0 (the slot-overflow 7 override does not apply).
            const unsigned N = in.arg;
            std::vector<T> args(N);
            for (unsigned v = 0; v < N; ++v)
                args[v] = st[st.size() - (size_t)N + (size_t)v];
            st.resize(st.size() - N);
            ScalarCtx sub; sub.err = 0;
            T inner = scalarExec(d, prog, args.data(), 1, slots, sub);
            if (sub.err) { ctx.err = sub.err; return T(); }
            st.push_back(inner);
            break;
        }

        case OP_PCALL:
        {
            const unsigned idx = in.arg & 0xFFFFu;
            const unsigned P   = in.arg >> 16;
            ParserData<T>& subD = *d.subFuncs[idx].data;
            if (subD.parseErrorType != FP_NO_ERROR)
            {
                st.resize(st.size() - P);
                if (subD.evalErrorType != 0)
                { ctx.err = subD.evalErrorType; return T(); }
                st.push_back(T());       // unparsed sub-parser evaluates to 0
                break;
            }
            std::vector<T> args(P);
            for (unsigned v = 0; v < P; ++v)
                args[v] = st[st.size() - (size_t)P + (size_t)v];
            st.resize(st.size() - P);
            subD.evalErrorType = 0;
            ScalarCtx sub; sub.err = 0;
            T r = scalarExec(subD, subD.program, args.data(), 1, slots, sub);
            if (sub.err) { ctx.err = sub.err; return T(); }
            st.push_back(r);
            break;
        }

        case OP_RAWCALL:
        {
            const unsigned idx = in.arg & 0xFFFFu;
            const unsigned P   = in.arg >> 16;
            typedef T (*FnPtr)(const T*);
            FnPtr fn = (FnPtr)d.rawFuncs[idx].fn;
            std::vector<T> args(P);
            for (unsigned v = 0; v < P; ++v)
                args[v] = st[st.size() - (size_t)P + (size_t)v];
            st.resize(st.size() - P);
            st.push_back(fn(args.data()));
            break;
        }

        case OP_PSH:
        {
            // Stack layout: [... index value]; legacy psh writes the slot and
            // evaluates to 1, collapsing both rows.
            const T val = st.back();
            const T idx = st[st.size() - 2];
            if (fbSlotBadIndex(idx, slotCount))
            { ctx.err = VAR_OVERFLOW; return T(7); }
            const size_t si = fbSlotIndex(idx);
            (*slots)[si] = val;
            st.resize(st.size() - 2);
            st.push_back((T)1);
            break;
        }

        case OP_GET:
        {
            // Legacy cGet: replace the index row IN PLACE with the slot
            // value (depth-neutral; the compiler emits no collapsing op).
            const T idx = st.back();
            if (fbSlotBadIndex(idx, slotCount))
            { ctx.err = VAR_OVERFLOW; return T(7); }
            const size_t si = fbSlotIndex(idx);
            st.back() = (*slots)[si];
            break;
        }

        default: // OP_FBASE + BuiltinId
        {
            const unsigned id = in.op - OP_FBASE;
            if (id == B_PSH)   // handled by its own opcode; unreachable here
            { ctx.err = UNEXPECTED_ERROR; return T(); }
            // All argument rows stay on the stack: scalarBuiltin pops them
            // down to `base` and RETURNS the result, which we push.
            st.push_back(scalarBuiltin(d, id, st, slots, slotCount, ctx));
            break;
        }
        } // switch
    } // while IP

    FPBC_CHK;
    return st.empty() ? T() : st.back();
}

// ---------------------------------------------------------------------------
// Public scalar entry points.
// ---------------------------------------------------------------------------
template<typename T>
T fpbcScalarRun(ParserData<T>& d, const Program<T>& prog, const T* vars,
                std::vector<T>* slots, ScalarCtx& ctx)
{
    return scalarExec(d, prog, vars, 1, slots, ctx);
}

template<typename T>
T fpbcScalarEval(ParserData<T>& d, const T* vars)
{
    if (d.parseErrorType != FP_NO_ERROR) return T(0);
    ScalarCtx ctx; ctx.err = 0;
    std::vector<T>* slots = d.slots();
    T r = scalarExec(d, d.program, vars, 1, slots, ctx);
    if (ctx.err) { d.evalErrorType = ctx.err; return r; }
    d.evalErrorType = 0;      // legacy: reset at the end of a successful Eval
    return r;
}

// ---------------------------------------------------------------------------
// Column-stack batch engine (Eval2/Eval4). Ported from the fparser2 VM with
// the OP_POW_TAIL depth fix applied below.
// ---------------------------------------------------------------------------
template<typename T>
T fpbcRunVM(ParserData<T>& d, const T* vars, unsigned nbVar, T* results,
           unsigned nbStack, unsigned vStride, unsigned slotStride,
           unsigned slotOffset, bool divergence,
           const std::vector<int>* colMap,
           const int* scolsPtr, int scolsOff, Arena<T>& arena,
           const Resume<T>* resume)
{
    if (d.parseErrorType != FP_NO_ERROR) return (T)0;
    if (nbStack == 0) return (T)6;
    const Program<T>& prog = d.program;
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

    const FbInstr* code = prog.code.data();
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
        // column map and continue at the else branch Ã¢â‚¬â€ no prefix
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
        #define FB_COLAT(e) ((colMap) ? (unsigned)(*colMap)[base + (e)] \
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
                           T* peelVal; };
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
            const FbInstr in = code[IP++];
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
                    top[e] = fb_truth(top[e]) ? T() : (T)1;
                break;

            case OP_NOTNOT:
                for (unsigned e = 0; e < tn; ++e)
                    top[e] = fb_truth(top[e]) ? (T)1 : T();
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

            // Legacy batch cRSqrt: per-element zero -> DIVISION_BY_ZERO with
            // the whole tile returning Value_t(1); else 1/fp_sqrt(x), no
            // negative-domain check.
            case OP_RSQRT:
                for (unsigned e = 0; e < tn; ++e)
                    if (top[e] == T())
                    { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                if (!err)
                    for (unsigned e = 0; e < tn; ++e) top[e] = (T)1 / fb_sqrt(top[e]);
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
                            a[e] = fb_mod(a[e], top[e]);
                    break;
                }
                --SP;
                break;
            }

            case OP_POW:
            {
                T* a = top - tn;
                for (unsigned e = 0; e < tn; ++e)
                    if (fbPowDomainError(a[e], top[e]))
                    { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                if (!err)
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = fb_pow(a[e], top[e]);
                --SP;
                break;
            }

            case OP_POW_TAIL:
            // fpbc FIX (fp2 parity bug): the tail is DEPTH-NEUTRAL Ã¢â‚¬â€
            // it rewrites the base in place and does NOT pop. The
            // emitter's depth accounting agrees, so subsequent pushes
            // stay aligned.
            {                double nv;
                if constexpr (FbIsComplex<T>::value) nv = prog.lits[in.arg].real();
                else                                  nv = (double)prog.lits[in.arg];
                if constexpr (FbIsComplex<T>::value)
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
                break;
            }

            case OP_EQ: case OP_NE: case OP_LT: case OP_LE:
            case OP_GT: case OP_GE: case OP_AND: case OP_OR:
            {
                T* a = top - tn;
                switch (in.op)
                {
                case OP_EQ: for (unsigned e=0;e<tn;++e) a[e]=fb_eq(a[e],top[e])?(T)1:T(); break;
                case OP_NE: for (unsigned e=0;e<tn;++e) a[e]=fb_ne(a[e],top[e])?(T)1:T(); break;
                case OP_LT: for (unsigned e=0;e<tn;++e) a[e]=fb_lt(a[e],top[e])?(T)1:T(); break;
                case OP_LE: for (unsigned e=0;e<tn;++e) a[e]=fb_le(a[e],top[e])?(T)1:T(); break;
                case OP_GT: for (unsigned e=0;e<tn;++e) a[e]=fb_lt(top[e],a[e])?(T)1:T(); break;
                case OP_GE: for (unsigned e=0;e<tn;++e) a[e]=fb_le(top[e],a[e])?(T)1:T(); break;
                case OP_AND: for (unsigned e=0;e<tn;++e) a[e]=(fb_truth(a[e])&&fb_truth(top[e]))?(T)1:T(); break;
                default:    for (unsigned e=0;e<tn;++e) a[e]=(fb_truth(a[e])||fb_truth(top[e]))?(T)1:T(); break;
                }
                --SP;
                break;
            }

            case OP_JZ:
            {
                bool valid = fb_truth(top[0]);
                bool diverged = false;
                for (unsigned e = 1; e < tn; ++e)
                    if (valid != fb_truth(top[e])) { diverged = true; break; }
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
                // the else branch with their live operand-stack state Ã¢â‚¬â€ no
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
                // actPeeled may still be empty (lazy per-frame sets)
                for (unsigned e = 0; e < tn; ++e)
                    if ((actPeeled.empty() || !actPeeled[base + e])
                        && !fb_truth(top[e]))
                        peelPos.push_back((int)(base + e));
                if (!peelPos.empty())
                {
                    std::vector<int> segMap(peelPos.size());
                    for (size_t j = 0; j < peelPos.size(); ++j)
                        segMap[j] = (int)FB_COLAT((unsigned)peelPos[j] - base);
                    T* segRes = arena.allocFast(peelPos.size());
                    Resume<T> rc;
                    rc.srcStack  = stack;
                    rc.srcStride = tn;
                    rc.srcBase   = base;
                    rc.sp        = SP - 1;        // condition row is dropped
                    rc.ip        = in.arg;        // else branch
                    rc.vcols     = peelPos.data();
                    T st = fpbcRunVM(d, vars, nbVar, segRes,
                                    (unsigned)peelPos.size(), vStride,
                                    SStride, SlotBase, true, &segMap,
                                    nullptr, 0, arena, &rc);
                    if (st != (T)6)
                    { err = fbStatusInt(st); errRet = (T)0; break; }
                    if (actPeeled.empty())      // lazy per-frame bookkeeping
                    {                           // sized nbStack: peelPos and
                        actPeeled.assign(nbStack, 0);   // the run-level sets
                        if (!actPeelVal) actPeelVal = arena.allocFast(nbStack);
                    }
                    for (size_t j = 0; j < peelPos.size(); ++j)
                    {
                        actPeeled[peelPos[j]] = 1;
                        actPeelVal[peelPos[j]] = segRes[j];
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
                T st = fpbcRunVM(sub, subVars, 1, subRes, tn, tn,
                                SStride, SlotBase, divergence,
                                colMap, scolTile, soffTile, arena);
                if (st == (T)5) { err = IF_FUNCT_ERROR; errRet = (T)5; break; }
                if (st == (T)7) { err = VAR_OVERFLOW;   errRet = (T)7; break; }
                if (st != (T)6) { err = fbStatusInt(st); errRet = st; break; }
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
                const T* idxCol = (in.op == OP_PSH) ? top - tn : top;
                for (unsigned e = 0; e < tn; ++e)
                {
                    T stt = (T)SStride * idxCol[e]
                          + (T)((long)SlotBase + (long)FB_COLAT(e));
                    bool bad;
                    if constexpr (FbIsComplex<T>::value)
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
                    if constexpr (FbIsComplex<T>::value) si = (size_t)std::abs(stt);
                    else                                  si = (size_t)std::fabs((double)stt);
                    if (in.op == OP_GET) top[e] = slotData[si];
                    else { slotData[si] = top[e]; (top - tn)[e] = (T)1; }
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
                    if constexpr (!FbIsComplex<T>::value)
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] < 0.0)
                            { err = COTAN_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e) top[e] = fb_sqrt(top[e]);
                    break;
                case B_LOG: case B_LOG2: case B_LOG10:
                    if constexpr (FbIsComplex<T>::value)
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
                            top[e] = id == B_LOG ? fb_log(top[e])
                                   : id == B_LOG2 ? fb_log2(top[e])
                                                  : fb_log10(top[e]);
                    break;
                case B_ACOS: case B_ASIN:
                    if constexpr (!FbIsComplex<T>::value)
                        for (unsigned e = 0; e < tn; ++e)
                            if (top[e] < -1.0 || top[e] > 1.0)
                            { err = ARC_TRIGONOMETRIC_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            top[e] = id == B_ACOS ? fb_acos(top[e])
                                                  : fb_asin(top[e]);
                    break;
                case B_ATANH:
                    if constexpr (FbIsComplex<T>::value)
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
                        for (unsigned e = 0; e < tn; ++e) top[e] = fb_atanh(top[e]);
                    break;
                case B_POW:
                {
                    // non-literal exponents only (literals compile away)
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        if (fbPowDomainError(a[e], top[e]))
                        { err = EXP_FUNCT_ERROR; errRet = (T)0; break; }
                    if (!err)
                        for (unsigned e = 0; e < tn; ++e)
                            a[e] = fb_pow(a[e], top[e]);
                    --SP;
                    break;
                }

                // --- reciprocal poles (error 1, return T(1)) ---
                case B_COT: case B_CSC: case B_SEC:
                case B_COTH: case B_SECH: case B_CSCH:
                    for (unsigned e = 0; e < tn; ++e)
                    {
                        T den = id == B_COT  ? fb_tan(top[e])
                              : id == B_CSC  ? fb_sin(top[e])
                              : id == B_SEC  ? fb_cos(top[e])
                              : id == B_COTH ? fb_tanh(top[e])
                              : id == B_SECH ? fb_cosh(top[e])
                                             : fb_sinh(top[e]);
                        if (den == T())
                        { err = DIVISION_BY_ZERO; errRet = (T)1; break; }
                        top[e] = (T)1 / den;
                    }
                    break;

                // --- plain unary ---
                case B_ABS:   for (unsigned e=0;e<tn;++e) top[e]=fb_abs(top[e]);   break;
                case B_ACOSH: for (unsigned e=0;e<tn;++e) top[e]=fb_acosh(top[e]); break;
                case B_ARG:   for (unsigned e=0;e<tn;++e) top[e]=fb_arg(top[e]);   break;
                case B_ASINH: for (unsigned e=0;e<tn;++e) top[e]=fb_asinh(top[e]); break;
                case B_ATAN:  for (unsigned e=0;e<tn;++e) top[e]=fb_atan(top[e]);  break;
                case B_CBRT:  for (unsigned e=0;e<tn;++e) top[e]=fb_cbrt(top[e]);  break;
                case B_CEIL:  for (unsigned e=0;e<tn;++e) top[e]=fb_ceil(top[e]);  break;
                case B_CONJ:  for (unsigned e=0;e<tn;++e) top[e]=fb_conj(top[e]);  break;
                case B_COS:   for (unsigned e=0;e<tn;++e) top[e]=fb_cos(top[e]);   break;
                case B_COSH:  for (unsigned e=0;e<tn;++e) top[e]=fb_cosh(top[e]);  break;
                case B_EXP:   for (unsigned e=0;e<tn;++e) top[e]=fb_exp(top[e]);   break;
                case B_EXP2:  for (unsigned e=0;e<tn;++e) top[e]=fb_exp2(top[e]);  break;
                case B_FLOOR: for (unsigned e=0;e<tn;++e) top[e]=fb_floor(top[e]); break;
                case B_IMAG:  for (unsigned e=0;e<tn;++e) top[e]=fb_imag(top[e]);  break;
                case B_INT:   for (unsigned e=0;e<tn;++e) top[e]=fb_int(top[e]);   break;
                case B_REAL:  for (unsigned e=0;e<tn;++e) top[e]=fb_real(top[e]);  break;
                case B_SIN:   for (unsigned e=0;e<tn;++e) top[e]=fb_sin(top[e]);   break;
                case B_SINH:  for (unsigned e=0;e<tn;++e) top[e]=fb_sinh(top[e]);  break;
                case B_TAN:   for (unsigned e=0;e<tn;++e) top[e]=fb_tan(top[e]);   break;
                case B_TANH:  for (unsigned e=0;e<tn;++e) top[e]=fb_tanh(top[e]);  break;
                case B_TRUNC: for (unsigned e=0;e<tn;++e) top[e]=fb_trunc(top[e]); break;
                case B_ERF:   for (unsigned e=0;e<tn;++e) top[e]=fb_erf(top[e]);   break;
                case B_ROUND: for (unsigned e=0;e<tn;++e) top[e]=fb_round(top[e]); break;
                case B_SIGN:  for (unsigned e=0;e<tn;++e) top[e]=fb_sign(top[e]);  break;

                // --- plain binary (collapse to the lower slot) ---
                case B_MAX: case B_MIN:
                {
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = id == B_MAX ? fb_max(a[e], top[e])
                                           : fb_min(a[e], top[e]);
                    --SP;
                    break;
                }
                case B_HYPOT: case B_ATAN2: case B_POLAR:
                {
                    T* a = top - tn;
                    for (unsigned e = 0; e < tn; ++e)
                        a[e] = id == B_HYPOT ? fb_hypot(a[e], top[e])
                             : id == B_ATAN2 ? fb_atan2(a[e], top[e])
                                             : fb_polar(a[e], top[e]);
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
                // This pass peeled columns internally: its peeled columns'
                // values are the sub-run results (complete up to this pass's
                // end); the parent continues with them.
                for (unsigned e = 0; e < tn; ++e)
                    fr.stk[(size_t)fr.targetSP * tn + e] =
                        fr.peeled[e] ? fr.peelVal[e]
                                     : stack[(size_t)SP * tn + e];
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

        #undef FB_COLAT
    }

    if (err) { d.evalErrorType = err; return errRet; }

    d.evalErrorType = EVAL_NO_ERROR;      // legacy batch tail: EVAL_NO_ERROR (=6)
    if (!directResults)                   // else results were written directly
        for (unsigned k = 0; k < nbStack; ++k)
        {
            results[k] = finalVals[k];
            if (divergence && peeled[k]) results[k] = peelVal[k];
        }
    return (T)6;
}



// ---------------------------------------------------------------------------
// Explicit instantiations (the facade TU references these declarations).
// ---------------------------------------------------------------------------
template double fpbcScalarRun<double>(ParserData<double>&, const Program<double>&,
    const double*, std::vector<double>*, ScalarCtx&);
template std::complex<double> fpbcScalarRun<std::complex<double> >(
    ParserData<std::complex<double> >&,
    const Program<std::complex<double> >&, const std::complex<double>*,
    std::vector<std::complex<double> >*, ScalarCtx&);
template double fpbcScalarEval<double>(ParserData<double>&, const double*);
template std::complex<double> fpbcScalarEval<std::complex<double> >(
    ParserData<std::complex<double> >&, const std::complex<double>*);
template double fpbcRunVM<double>(ParserData<double>&, const double*, unsigned,
    double*, unsigned, unsigned, unsigned, unsigned, bool,
    const std::vector<int>*, const int*, int, Arena<double>&,
    const Resume<double>*);
template std::complex<double> fpbcRunVM<std::complex<double> >(
    ParserData<std::complex<double> >&, const std::complex<double>*, unsigned,
    std::complex<double>*, unsigned, unsigned, unsigned, unsigned, bool,
    const std::vector<int>*, const int*, int,
    Arena<std::complex<double> >&, const Resume<std::complex<double> >*);

} // namespace fpbc
