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
|*  mathmodparser — the virtual machine + compatibility facade.                  *|
|*                                                                         *|
|*  ONE executor evaluates scalars (a batch of one column) and batches.    *|
|*                                                                         *|
|*  Batch divergence: when a batched if() is not uniform across columns,   *|
|*  the columns are PARTITIONED into the two branch groups; each group      *|
|*  runs its branch to the end of the enclosing program scope as one        *|
|*  vectorized sub-batch (recursive call of mmpExecute) and the results     *|
|*  are merged back per column. The column groups are disjoint, so the      *|
|*  total work of a divergent region stays linear in (columns x program     *|
|*  depth) — no exponential blowup — and there is no peel/resume/snapshot  *|
|*  machinery to debug.                                                     *|
|*                                                                         *|
|*  Column bookkeeping: every run carries two absolute-column vectors       *|
|*  (parallel to its positions): vcols (variable column per position) and   *|
|*  acols (psh()/get() slot column per position). They are partitioned      *|
|*  together at a fork; eval()/sub-parser calls build positional argument   *|
|*  views (identity vcols) while acols passes through untouched.            *|
\***************************************************************************/

#include "mmp_internal.h"

#include <cstring>
#ifdef MMP_DEBUG
#include <sstream>
#endif
#include <deque>
#include <set>

namespace mmp {

#ifdef MMP_COUNT_INSTR
// Instrumented builds only: executed-instruction counter (profiling).
static thread_local unsigned long long t_mmpInstr = 0;
void mmpInstrCountReset() { t_mmpInstr = 0; }
unsigned long long mmpInstrCount() { return t_mmpInstr; }
#endif

// ---------------------------------------------------------------------------
// Parse-error message table (ErrorMsg()).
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
// Persistent per-thread arena (chunked bump allocator; chunks stay
// cache-warm across calls — reset() reuses them).
// ---------------------------------------------------------------------------
template<typename T>
struct MmpArena
{
    std::deque<T*> smalls;
    std::deque<std::pair<T*, size_t> > bigs;
    size_t si;
    T* cur;
    size_t curLeft;

    MmpArena() : si(0), cur(nullptr), curLeft(0) {}
    ~MmpArena()
    {
        for (T* c : smalls) delete[] c;
        for (auto& b : bigs) delete[] b.first;
    }

    static const size_t kChunk = 65536;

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
        if (n > kChunk)
        {
            T* c = new T[n];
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

    T* allocZeroed(size_t n)
    {
        T* p = alloc(n);
        for (size_t i = 0; i < n; ++i) p[i] = T();
        return p;
    }
};

// ---------------------------------------------------------------------------
// Compile-time operand-stack depth (buffer sizing for the runs).
// ---------------------------------------------------------------------------
template<typename T>
unsigned mmpComputeMaxDepth(const MmpProgram<T>& prog)
{
    unsigned depth = 0, maxD = 1;
    for (size_t i = 0; i < prog.code.size(); ++i)
    {
        const MmpInstr& in = prog.code[i];
        switch (in.op)
        {
        case I_LIT: case I_VAR: case I_INL: case I_DUP:
            ++depth; break;
        case I_LET:
            if (depth) --depth; break;
        case I_ADD: case I_SUB: case I_MUL: case I_DIV: case I_MOD:
        case I_POW: case I_EQ: case I_NE: case I_LT: case I_LE:
        case I_GT: case I_GE: case I_AND: case I_OR: case I_JZ:
        case I_BIN: case I_PSH:
            if (depth) --depth; break;
        case I_EVAL: case I_PCALL: case I_RAW:
        {
            // I_EVAL carries the plain arg count; I_PCALL/I_RAW pack
            // funcIdx | (nParams << 16) — the count is the HIGH half.
            const unsigned nA = (in.op == I_EVAL)
                ? in.arg : (in.arg >> 16);
            depth = depth > (int)nA ? depth - (int)nA : 0;
            ++depth; break;
        }
        default: break;   // NEG NOT SQR INV POWT JMP UN GET: net 0
        }
        if (depth > maxD) maxD = depth;
    }
    return maxD + 2;   // slack for fork merges
}

// ---------------------------------------------------------------------------
// The run context.
// ---------------------------------------------------------------------------
template<typename T>
struct MmpRun
{
    ParserData<T>* d;
    std::vector<T>* slots;
    unsigned slotCount;
    unsigned slotStride;   // resolved: 0 -> column count at entry
    unsigned slotOffset;
    bool     tolerant;     // Eval4: partition divergent ifs; Eval2: abort
    int      err;          // 0 = none; else EvalErrorType value
    T        errRet;       // the status/value the batch returns on error
};

// Identity column-map check (one pass per run, on entry).
static bool mmpIsIdentity(const std::vector<unsigned>& v, unsigned n)
{
    for (unsigned k = 0; k < n; ++k) if (v[k] != k) return false;
    return true;
}

template<typename T>
static bool mmpSlotBadAddr(const T& addr, unsigned slotCount)
{
    if constexpr (MmpIsComplex<T>::value)
    {
        const std::complex<double> z(0.0);
        const std::complex<double> n((double)slotCount);
        return ops::scalarizeC(addr) >= ops::scalarizeC(n)
            || ops::scalarizeC(addr) <  ops::scalarizeC(z);
    }
    else
    {
        return (double)addr >= (double)slotCount || (double)addr < 0.0;
    }
}

template<typename T>
static size_t mmpSlotSubscript(const T& addr)
{
    if constexpr (MmpIsComplex<T>::value)
        return (size_t)std::abs(addr);     // slots addressed by |addr|
    else
        return (size_t)addr;               // bounds already ensure >= 0
}

// Forward declarations. mmpExecuteBody is the single executor, templated
// on the single-column (scalar) case: with Single=true the column count
// is the compile-time constant 1, so every column loop compiles to
// straight-line code and the row pointer arithmetic strength-reduces —
// one source, two instantiations, still ONE execution path.
template<typename T, bool Single>
T* mmpExecuteBody(MmpRun<T>& R, const MmpProgram<T>* prog,
                  const T* vars, unsigned vStride,
                  std::vector<unsigned>& vcols, std::vector<unsigned>& acols,
                  T* regs, unsigned ip0, int startSP, T* preStack,
                  unsigned& outSP, MmpArena<T>& arena);

template<typename T>
T* mmpExecute(MmpRun<T>& R, const MmpProgram<T>* prog,
              const T* vars, unsigned vStride,
              std::vector<unsigned>& vcols, std::vector<unsigned>& acols,
              T* regs, unsigned ip0, int startSP, T* preStack,
              unsigned& outSP, MmpArena<T>& arena);

// ---------------------------------------------------------------------------
// The virtual machine.
//
// Runs the program of `prog` from `ip0` over the given columns until the
// end of the program (or an error). `vars` is a column-major view:
// variable j of position k is vars[j*vStride + vcols[k]]. `acols[k]` is
// the psh()/get() slot column of position k. `regs` holds the inline
// variables (nInline rows of n). Returns the operand-stack base (rows
// 0..SP); on error returns nullptr with R.err/R.errRet set.
// ---------------------------------------------------------------------------
template<typename T, bool Single>
T* mmpExecuteBody(MmpRun<T>& R, const MmpProgram<T>* prog,
                  const T* vars, unsigned vStride,
                  std::vector<unsigned>& vcols, std::vector<unsigned>& acols,
                  T* regs, unsigned ip0, int startSP, T* preStack,
                  unsigned& outSP, MmpArena<T>& arena)
{
    const MmpInstr* code = prog->code.data();
    const unsigned codeSize = (unsigned)prog->code.size();
    // Single: the compile-time constant 1 folds every column loop below
    // into straight-line code (the scalar fast path).
    const unsigned n = Single ? 1u : (unsigned)vcols.size();
    // Identity column maps allow contiguous (vectorizable) variable
    // loads; computed once per run.
    const bool vIdent = !Single && mmpIsIdentity(vcols, n);
    const unsigned maxRows = prog->maxDepth;
    const unsigned nInline = (unsigned)R.d->inlineVarNames.size();

    // A fork sub-run resumes mid-program on a caller-provided stack
    // (rows 0..startSP pre-copied); fresh runs (top level, eval and
    // sub-parser calls) start empty.
    T* stack = preStack ? preStack : arena.alloc((size_t)(maxRows + 1) * n);
    int  SP = startSP;
    unsigned IP = ip0;
    T* slotData = R.slots->data();

    while (IP < codeSize)
    {
#ifdef MMP_COUNT_INSTR
        ++t_mmpInstr;
#endif
        const MmpInstr in = code[IP++];
#ifdef MMP_BOUNDS
        if ((unsigned)(SP + 1) > maxRows)
        {
            fprintf(stderr, "[OVF ip=%u op=%u arg=%u SP=%d maxRows=%u n=%u "
                    "code=%p size=%u ip0=%u vStride=%u]\n",
                    IP-1, in.op, in.arg, SP, maxRows, n,
                    (const void*)code, codeSize, ip0, vStride);
            break;
        }
#endif
        T* top = stack + (size_t)SP * n;    // valid only after a push

        switch (in.op)
        {
        case I_LIT:
            ++SP; top = stack + (size_t)SP * n;
            {
                T* __restrict dst = top;
                const T lv = prog->lits[in.arg];
                for (unsigned k = 0; k < n; ++k) dst[k] = lv;
            }
            break;

        case I_VAR:
            ++SP; top = stack + (size_t)SP * n;
            if (vIdent)
            {
                // Contiguous columns: plain vectorizable copy.
                const T* __restrict src = vars + (size_t)in.arg * vStride;
                T* __restrict dst = top;
                for (unsigned k = 0; k < n; ++k) dst[k] = src[k];
            }
            else
            {
                for (unsigned k = 0; k < n; ++k)
                    top[k] = vars[(size_t)in.arg * vStride + vcols[k]];
            }
            break;

        case I_INL:
            ++SP; top = stack + (size_t)SP * n;
            {
                const T* __restrict src = regs + (size_t)in.arg * n;
                T* __restrict dst = top;
                for (unsigned k = 0; k < n; ++k) dst[k] = src[k];
            }
            break;

        case I_LET:
            {
                T* __restrict dst = regs + (size_t)in.arg * n;
                const T* __restrict src = top;
                for (unsigned k = 0; k < n; ++k) dst[k] = src[k];
            }
            --SP;
            break;

        case I_NEG:
            {
                T* __restrict t = top;
                for (unsigned k = 0; k < n; ++k) t[k] = -t[k];
            }
            break;

        case I_NOT:
            for (unsigned k = 0; k < n; ++k)
                top[k] = f3_truth(top[k]) ? T() : (T)1;
            break;

        case I_ADD: case I_SUB: case I_MUL:
        {
            // The opcode is loop-invariant: dispatch OUTSIDE the column
            // loop so the body is a plain vectorizable binop.
            T* __restrict a = top - n;
            const T* __restrict b = top;
            if (in.op == I_ADD)
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] + b[k];
            else if (in.op == I_SUB)
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] - b[k];
            else
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] * b[k];
            --SP;
            break;
        }

        case I_DIV: case I_MOD:
        {
            T* __restrict a = top - n;
            const T* __restrict b = top;
            for (unsigned k = 0; k < n; ++k)
                if (b[k] == T())
                { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
            if (in.op == I_DIV)
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] / b[k];
            else
                for (unsigned k = 0; k < n; ++k) a[k] = f3_mod(a[k], b[k]);
            --SP;
            break;
        }

        case I_POW:
        {
            T* a = top - n;
            for (unsigned k = 0; k < n; ++k)
                if (mmpPowDomainError(a[k], top[k]))
                { R.err = EXP_FUNCT_ERROR; R.errRet = (T)0; goto done; }
            for (unsigned k = 0; k < n; ++k) a[k] = f3_pow(a[k], top[k]);
            --SP;
            break;
        }

        case I_POWT:
        {
            double nv;
            if constexpr (MmpIsComplex<T>::value) nv = prog->lits[in.arg].real();
            else                                  nv = (double)prog->lits[in.arg];
            if constexpr (MmpIsComplex<T>::value)
            {
                // The complex rewrite path runs the log UNCHECKED (the
                // language semantics: 0^0.5 evaluates to (0,0), no error).
                for (unsigned k = 0; k < n; ++k)
                    top[k] = ops::c_exp(ops::Cplx(nv, 0.0) * ops::c_log(top[k]));
            }
            else
            {
                for (unsigned k = 0; k < n; ++k)
                    if (!(top[k] > 0.0))
                    { R.err = EXP_FUNCT_ERROR; R.errRet = (T)0; goto done; }
                for (unsigned k = 0; k < n; ++k)
                    top[k] = ops::r_exp(nv * ops::r_log(top[k]));
            }
            break;
        }

        case I_DUP:
            ++SP; top = stack + (size_t)SP * n;
            for (unsigned k = 0; k < n; ++k) top[k] = (top - n)[k];
            break;

        case I_SQR:
            for (unsigned k = 0; k < n; ++k) top[k] = top[k] * top[k];
            break;

        case I_INV:
            for (unsigned k = 0; k < n; ++k)
                if (top[k] == T())
                { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
            for (unsigned k = 0; k < n; ++k) top[k] = (T)1 / top[k];
            break;

        case I_EQ: case I_NE: case I_LT: case I_LE: case I_GT: case I_GE:
        case I_AND: case I_OR:
        {
            T* __restrict a = top - n;
            const T* __restrict b = top;
            switch (in.op)
            {
            case I_EQ:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_eq(a[k], b[k]) ? (T)1 : T();
                break;
            case I_NE:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_ne(a[k], b[k]) ? (T)1 : T();
                break;
            case I_LT:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_lt(a[k], b[k]) ? (T)1 : T();
                break;
            case I_LE:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_le(a[k], b[k]) ? (T)1 : T();
                break;
            case I_GT:   // fold: a > b  ==  b < a
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_lt(b[k], a[k]) ? (T)1 : T();
                break;
            case I_GE:   // fold: a >= b ==  b <= a
                for (unsigned k = 0; k < n; ++k)
                    a[k] = f3_le(b[k], a[k]) ? (T)1 : T();
                break;
            case I_AND:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = (f3_truth(a[k]) && f3_truth(b[k])) ? (T)1 : T();
                break;
            default:
                for (unsigned k = 0; k < n; ++k)
                    a[k] = (f3_truth(a[k]) || f3_truth(b[k])) ? (T)1 : T();
                break;
            }
            --SP;
            break;
        }

        case I_JZ:
        {
            // Uniform condition: plain jump.
            bool t0 = f3_truth(top[0]);
            bool uniform = true;
            for (unsigned k = 1; k < n; ++k)
                if (f3_truth(top[k]) != t0) { uniform = false; break; }
            if (uniform)
            {
                if (!t0) IP = in.arg;
                --SP;
                break;
            }
            if (!R.tolerant)
            { R.err = IF_FUNCT_ERROR; R.errRet = (T)5; goto done; }

            // --- PARTITION (fork) ---
            std::vector<unsigned> vT, vF, aT, aF;
            const unsigned nAll = n;
            std::vector<unsigned> posT(nAll), posF(nAll); // position in side
            vT.reserve(nAll); vF.reserve(nAll);
            aT.reserve(nAll); aF.reserve(nAll);
            unsigned nT = 0, nF = 0;
            for (unsigned k = 0; k < nAll; ++k)
            {
                if (f3_truth(stack[(size_t)SP * nAll + k]))
                { posT[k] = nT; vT.push_back(vcols[k]);
                  aT.push_back(acols[k]); ++nT; }
                else
                { posF[k] = nF; vF.push_back(vcols[k]);
                  aF.push_back(acols[k]); ++nF; }
            }

            T* stkT = arena.alloc((size_t)(maxRows + 1) * (nT ? nT : 1));
            T* stkF = arena.alloc((size_t)(maxRows + 1) * (nF ? nF : 1));
            T* regT = arena.allocZeroed((size_t)nInline * (nT ? nT : 1));
            T* regF = arena.allocZeroed((size_t)nInline * (nF ? nF : 1));

            const T* condRow = stack + (size_t)SP * nAll;
            // Operand-stack rows 0..SP (the condition row itself is
            // dropped — the branches re-establish their own value).
            for (unsigned s = 0; s <= (unsigned)SP; ++s)
            {
                const T* row = stack + (size_t)s * nAll;
                for (unsigned k = 0; k < nAll; ++k)
                {
                    if (f3_truth(condRow[k]))
                        stkT[(size_t)s * nT + posT[k]] = row[k];
                    else
                        stkF[(size_t)s * nF + posF[k]] = row[k];
                }
            }
            // Inline-variable registers partition with the columns.
            for (unsigned r = 0; r < nInline; ++r)
                for (unsigned k = 0; k < nAll; ++k)
                {
                    if (f3_truth(condRow[k]))
                        regT[(size_t)r * nT + posT[k]] = regs[(size_t)r * nAll + k];
                    else
                        regF[(size_t)r * nF + posF[k]] = regs[(size_t)r * nAll + k];
                }

            T* resT = nullptr; T* resF = nullptr;
            unsigned spT = 0, spF = 0;
            resT = mmpExecute(R, prog, vars, vStride, vT, aT, regT,
                              IP /* fall-through: the then branch */,
                              (int)SP - 1, stkT, spT, arena);
            if (!resT) goto done;
            resF = mmpExecute(R, prog, vars, vStride, vF, aF, regF,
                              in.arg /* else branch */,
                              (int)SP - 1, stkF, spF, arena);
            if (!resF) goto done;

            // Merge the two sides per column into a fresh stack.
            T* merged = arena.alloc((size_t)(maxRows + 1) * nAll);
            const unsigned SPF = (spT > spF ? spT : spF);
            for (unsigned s = 0; s <= SPF; ++s)
                for (unsigned k = 0; k < nAll; ++k)
                    merged[(size_t)s * nAll + k] =
                        f3_truth(condRow[k])
                            ? resT[(size_t)s * nT + posT[k]]
                            : resF[(size_t)s * nF + posF[k]];
            // The stack pointer of the merge point: both sides end at the
            // same depth (the branches are net-equivalent); use the then
            // side's.
            SP = (int)spT;
            // Continue executing the MERGED program from ... — the merge is
            // the end of the enclosing scope: the sides ran to the end of
            // the program, so there is nothing left to execute here. The
            // merged stack IS this run's result.
            stack = merged;
            outSP = (unsigned)SP;
            return stack;
        }

        case I_JMP:
            IP = in.arg;
            break;

        case I_UN:
        {
            const unsigned id = in.arg;
            switch (id)
            {
            // --- domain-checked unary ---
            case B_SQRT:
                if constexpr (!MmpIsComplex<T>::value)
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (top[k] < 0.0)
                        { R.err = COTAN_FUNCT_ERROR; R.errRet = (T)0; goto done; }
                }
                for (unsigned k = 0; k < n; ++k) top[k] = f3_sqrt(top[k]);
                break;
            case B_LOG: case B_LOG2: case B_LOG10:
                if constexpr (MmpIsComplex<T>::value)
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (top[k] == std::complex<double>(0.0))
                        { R.err = EXP_FUNCT_ERROR; R.errRet = (T)0; goto done; }
                }
                else
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (!(top[k] > 0.0))
                        { R.err = EXP_FUNCT_ERROR; R.errRet = (T)0; goto done; }
                }
                for (unsigned k = 0; k < n; ++k)
                    top[k] = (id == B_LOG)   ? f3_log(top[k])
                           : (id == B_LOG2)  ? f3_log2(top[k])
                                             : f3_log10(top[k]);
                break;
            case B_ACOS: case B_ASIN:
                if constexpr (!MmpIsComplex<T>::value)
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (top[k] < -1.0 || top[k] > 1.0)
                        { R.err = ARC_TRIGONOMETRIC_FUNCT_ERROR;
                          R.errRet = (T)0; goto done; }
                }
                for (unsigned k = 0; k < n; ++k)
                    top[k] = (id == B_ACOS) ? f3_acos(top[k]) : f3_asin(top[k]);
                break;
            case B_ATANH:
                if constexpr (MmpIsComplex<T>::value)
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (top[k] == std::complex<double>(-1.0)
                            || top[k] == std::complex<double>(1.0))
                        { R.err = ARC_TRIGONOMETRIC_FUNCT_ERROR;
                          R.errRet = (T)0; goto done; }
                }
                else
                {
                    for (unsigned k = 0; k < n; ++k)
                        if (top[k] <= -1.0 || top[k] >= 1.0)
                        { R.err = ARC_TRIGONOMETRIC_FUNCT_ERROR;
                          R.errRet = (T)0; goto done; }
                }
                for (unsigned k = 0; k < n; ++k) top[k] = f3_atanh(top[k]);
                break;

            // --- reciprocal poles (error 1, status T(1)) ---
            case B_COT: case B_CSC: case B_SEC:
            case B_COTH: case B_SECH: case B_CSCH:
                for (unsigned k = 0; k < n; ++k)
                {
                    T den = id == B_COT   ? f3_tan(top[k])
                          : id == B_CSC   ? f3_sin(top[k])
                          : id == B_SEC   ? f3_cos(top[k])
                          : id == B_COTH  ? f3_tanh(top[k])
                          : id == B_SECH  ? f3_cosh(top[k])
                                          : f3_sinh(top[k]);
                    if (den == T())
                    { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
                    top[k] = (T)1 / den;
                }
                break;

            // --- plain unary ---
            case B_ABS:   for (unsigned k=0;k<n;++k) top[k]=f3_abs(top[k]);   break;
            case B_ACOSH: for (unsigned k=0;k<n;++k) top[k]=f3_acosh(top[k]); break;
            case B_ARG:   for (unsigned k=0;k<n;++k) top[k]=f3_arg(top[k]);   break;
            case B_ASINH: for (unsigned k=0;k<n;++k) top[k]=f3_asinh(top[k]); break;
            case B_ATAN:  for (unsigned k=0;k<n;++k) top[k]=f3_atan(top[k]);  break;
            case B_CBRT:  for (unsigned k=0;k<n;++k) top[k]=f3_cbrt(top[k]);  break;
            case B_CEIL:  for (unsigned k=0;k<n;++k) top[k]=f3_ceil(top[k]);  break;
            case B_CONJ:  for (unsigned k=0;k<n;++k) top[k]=f3_conj(top[k]);  break;
            case B_COS:   for (unsigned k=0;k<n;++k) top[k]=f3_cos(top[k]);   break;
            case B_COSH:  for (unsigned k=0;k<n;++k) top[k]=f3_cosh(top[k]);  break;
            case B_EXP:   for (unsigned k=0;k<n;++k) top[k]=f3_exp(top[k]);   break;
            case B_EXP2:  for (unsigned k=0;k<n;++k) top[k]=f3_exp2(top[k]);  break;
            case B_FLOOR: for (unsigned k=0;k<n;++k) top[k]=f3_floor(top[k]); break;
            case B_IMAG:  for (unsigned k=0;k<n;++k) top[k]=f3_imag(top[k]);  break;
            case B_INT:   for (unsigned k=0;k<n;++k) top[k]=f3_int(top[k]);   break;
            case B_REAL:  for (unsigned k=0;k<n;++k) top[k]=f3_real(top[k]);  break;
            case B_SIN:   for (unsigned k=0;k<n;++k) top[k]=f3_sin(top[k]);   break;
            case B_SINH:  for (unsigned k=0;k<n;++k) top[k]=f3_sinh(top[k]);  break;
            case B_TAN:   for (unsigned k=0;k<n;++k) top[k]=f3_tan(top[k]);   break;
            case B_TANH:  for (unsigned k=0;k<n;++k) top[k]=f3_tanh(top[k]);  break;
            case B_TRUNC: for (unsigned k=0;k<n;++k) top[k]=f3_trunc(top[k]); break;
            case B_ERF:   for (unsigned k=0;k<n;++k) top[k]=f3_erf(top[k]);   break;
            case B_ROUND: for (unsigned k=0;k<n;++k) top[k]=f3_round(top[k]); break;
            case B_SIGN:  for (unsigned k=0;k<n;++k) top[k]=f3_sign(top[k]);  break;
            default: break;
            }
            break;
        }

        case I_BIN:
        {
            const unsigned id = in.arg;
            T* __restrict a = top - n;
            const T* __restrict b = top;
            switch (id)
            {
            case B_ATAN2:
                for (unsigned k = 0; k < n; ++k) a[k] = f3_atan2(a[k], b[k]);
                break;
            case B_HYPOT:
                for (unsigned k = 0; k < n; ++k) a[k] = f3_hypot(a[k], b[k]);
                break;
            case B_MAX:
                for (unsigned k = 0; k < n; ++k) a[k] = f3_max(a[k], b[k]);
                break;
            case B_MIN:
                for (unsigned k = 0; k < n; ++k) a[k] = f3_min(a[k], b[k]);
                break;
            case B_POLAR:
                for (unsigned k = 0; k < n; ++k) a[k] = f3_polar(a[k], b[k]);
                break;
            default: break;
            }
            --SP;
            break;
        }

        // ---- fused binops (see ExprParser::tryFuseBin) ----
        // The right-operand load was removed at compile time, so the LEFT
        // operand is the TOP row: each fused op updates row SP in place
        // and does NOT change SP (net stack effect 0 — the result row
        // replaces the left row exactly like the original pair did).
        case I_ADDL: case I_SUBL: case I_MULL: case I_DIVL:
        {
            T* __restrict a = top;
            const T lv = prog->lits[in.arg];
            if (in.op == I_DIVL)
            {
                if (lv == T())
                { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] / lv;
            }
            else if (in.op == I_ADDL)
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] + lv;
            else if (in.op == I_SUBL)
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] - lv;
            else
                for (unsigned k = 0; k < n; ++k) a[k] = a[k] * lv;
            break;
        }

        case I_GADD: case I_GSUB: case I_GMUL: case I_GDIV:
        {
            T* __restrict a = top;
            for (unsigned k = 0; k < n; ++k)
            {
                T stt;
                if constexpr (MmpIsComplex<T>::value)
                    stt = (T)((double)in.arg) * (T)(double)R.slotStride
                        + (T)((double)R.slotOffset + (double)acols[k]);
                else
                    stt = (T)((double)in.arg * (double)R.slotStride
                              + (double)R.slotOffset + (double)acols[k]);
                if (mmpSlotBadAddr(stt, R.slotCount))
                { R.err = VAR_OVERFLOW; R.errRet = (T)7; goto done; }
                const T sv = slotData[mmpSlotSubscript(stt)];
                if (in.op == I_GADD)      a[k] = a[k] + sv;
                else if (in.op == I_GSUB) a[k] = a[k] - sv;
                else if (in.op == I_GMUL) a[k] = a[k] * sv;
                else
                {
                    if (sv == T())
                    { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
                    a[k] = a[k] / sv;
                }
            }
            break;
        }

        case I_VADD: case I_VSUB: case I_VMUL: case I_VDIV:
        {
            T* __restrict a = top;
            if (in.op == I_VDIV)
            {
                for (unsigned k = 0; k < n; ++k)
                    if (vars[(size_t)in.arg * vStride + vcols[k]] == T())
                    { R.err = DIVISION_BY_ZERO; R.errRet = (T)1; goto done; }
                for (unsigned k = 0; k < n; ++k)
                    a[k] = a[k] / vars[(size_t)in.arg * vStride
                                     + vcols[k]];
            }
            else if (vIdent)
            {
                const T* __restrict src = vars + (size_t)in.arg * vStride;
                if (in.op == I_VADD)
                    for (unsigned k = 0; k < n; ++k) a[k] = a[k] + src[k];
                else if (in.op == I_VSUB)
                    for (unsigned k = 0; k < n; ++k) a[k] = a[k] - src[k];
                else
                    for (unsigned k = 0; k < n; ++k) a[k] = a[k] * src[k];
            }
            else
            {
                for (unsigned k = 0; k < n; ++k)
                {
                    const T rv = vars[(size_t)in.arg * vStride + vcols[k]];
                    if (in.op == I_VADD)      a[k] = a[k] + rv;
                    else if (in.op == I_VSUB) a[k] = a[k] - rv;
                    else                      a[k] = a[k] * rv;
                }
            }
            break;
        }

        case I_PSH:
        {
            T* idxRow = top - n;
            for (unsigned k = 0; k < n; ++k)
            {
                // Address in the shared slot layout.
                T stt;
                if constexpr (MmpIsComplex<T>::value)
                    stt = idxRow[k] * (T)(double)R.slotStride
                        + (T)((double)R.slotOffset + (double)acols[k]);
                else
                    stt = (T)((double)idxRow[k] * (double)R.slotStride
                              + (double)R.slotOffset + (double)acols[k]);
                if (mmpSlotBadAddr(stt, R.slotCount))
                { R.err = VAR_OVERFLOW; R.errRet = (T)7; goto done; }
#ifdef MMP_DEBUG
                { std::ostringstream os; os << top[k];
                  fprintf(stderr, "[PSH addr=%zu val=%s ip=%u]\n",
                          mmpSlotSubscript(stt), os.str().c_str(), IP-1); }
#endif
                slotData[mmpSlotSubscript(stt)] = top[k];
            }
            for (unsigned k = 0; k < n; ++k) idxRow[k] = (T)1;  // psh -> 1
            --SP;
            break;
        }

        case I_GET:
            for (unsigned k = 0; k < n; ++k)
            {
                T stt;
                if constexpr (MmpIsComplex<T>::value)
                    stt = top[k] * (T)(double)R.slotStride
                        + (T)((double)R.slotOffset + (double)acols[k]);
                else
                    stt = (T)((double)top[k] * (double)R.slotStride
                              + (double)R.slotOffset + (double)acols[k]);
                if (mmpSlotBadAddr(stt, R.slotCount))
                { R.err = VAR_OVERFLOW; R.errRet = (T)7; goto done; }
#ifdef MMP_DEBUG
                { std::ostringstream os; os << slotData[mmpSlotSubscript(stt)];
                  fprintf(stderr, "[GET addr=%zu val=%s ip=%u]\n",
                          mmpSlotSubscript(stt), os.str().c_str(), IP-1); }
#endif
                top[k] = slotData[mmpSlotSubscript(stt)];
            }
            break;

        case I_EVAL:
        {
            const unsigned N = in.arg;
            // The top N rows are the call arguments: build a positional
            // column-major view (identity vcols); acols passes through so
            // slot writes inside the recursion still hit the caller's
            // exact slot columns.
            T* args = arena.alloc((size_t)N * n);
            for (unsigned v = 0; v < N; ++v)
            {
                const T* row = stack + (size_t)(SP - N + 1 + v) * n;
                for (unsigned k = 0; k < n; ++k) args[(size_t)v * n + k] = row[k];
            }
            // Reusable identity column map (no per-call heap traffic).
            // The usage pattern is LIFO (a run finishes its idV work
            // before its nested call overwrites the buffer).
            static thread_local std::vector<unsigned> idV;
            idV.resize(n);
            for (unsigned k = 0; k < n; ++k) idV[k] = k;
            T* regs2 = arena.allocZeroed((size_t)nInline * n);
            unsigned rsp = 0;
            T* res = mmpExecute(R, prog, args, n, idV, acols, regs2,
                                0, -1, static_cast<T*>(nullptr), rsp, arena);
            if (!res) goto done;      // abort with the propagated code
            // The N argument rows collapse into the call result; the
            // call's value is the TOP row of the nested run (an
            // expression may leave leftover rows, e.g. psh() chains).
            SP -= (int)N - 1;
            top = stack + (size_t)SP * n;
            for (unsigned k = 0; k < n; ++k)
                top[k] = res[(size_t)rsp * n + k];
            break;
        }

        case I_PCALL:
        {
            const unsigned idx = in.arg & 0xFFFFu;
            const unsigned P   = in.arg >> 16;   // ACTUAL argument count
            ParserData<T>& sub = *R.d->subFuncs[idx].data;
            const unsigned subV = R.d->subFuncs[idx].params; // full param list
#ifdef MMP_DEBUG
            fprintf(stderr, "[PCALL idx=%u P=%u/%u n=%u SP=%d]\n",
                    idx, P, subV, n, SP);
#endif
            // Short-arity calls: the trailing sub parameters beyond the
            // P bound rows evaluate to 0.
            T* args = arena.alloc((size_t)subV * n);
            for (unsigned v = 0; v < subV; ++v)
            {
                T* dst = args + (size_t)v * n;
                if (v < P)
                {
                    const T* row = stack + (size_t)(SP - P + 1 + v) * n;
                    for (unsigned k = 0; k < n; ++k) dst[k] = row[k];
                }
                else
                    for (unsigned k = 0; k < n; ++k) dst[k] = T();
            }
            // The P argument rows collapse into the call result.
            SP -= (int)P - 1;

            if (sub.parseErrorType != FP_NO_ERROR)
            {
                // An unparsed/failed sub-parser evaluates to 0; a set
                // sub error code is copied and the call aborts with 0.
                if (sub.evalErrorType != 0)
                { R.err = sub.evalErrorType; R.errRet = (T)0; goto done; }
                top = stack + (size_t)SP * n;
                for (unsigned k = 0; k < n; ++k) top[k] = T();
                break;
            }

            static thread_local std::vector<unsigned> idV2;
            std::vector<unsigned>& idV = idV2;
            idV.resize(n);
            for (unsigned k = 0; k < n; ++k) idV[k] = k;
            const unsigned nIn2 = (unsigned)sub.inlineVarNames.size();
            T* regs2 = arena.allocZeroed((size_t)nIn2 * n);
            MmpRun<T> R2;
            R2.d = &sub;
            R2.slots = sub.slots();
            R2.slotCount = (unsigned)R2.slots->size();
            R2.slotStride = R.slotStride;
            R2.slotOffset = R.slotOffset;
            R2.tolerant = R.tolerant;
            R2.err = 0; R2.errRet = (T)6;
            const MmpProgram<T>* subProg = &sub.program;
            unsigned rsp = 0;
            T* res = mmpExecute(R2, subProg, args, n, idV, acols, regs2,
                                0, -1, static_cast<T*>(nullptr), rsp, arena);
            if (R2.err)
            { R.err = R2.err; R.errRet = R2.errRet; goto done; }
            sub.evalErrorType = EVAL_NO_ERROR;
#ifdef MMP_DEBUG
            { std::ostringstream os; os << res[(size_t)rsp * n];
              fprintf(stderr, "[PCALL rsp=%u top=%s SP=%d]\n", rsp,
                    os.str().c_str(), SP); }
#endif
            top = stack + (size_t)SP * n;
            for (unsigned k = 0; k < n; ++k)
                top[k] = res[(size_t)rsp * n + k];
            break;
        }

        case I_RAW:
        {
            const unsigned idx = in.arg & 0xFFFFu;
            const unsigned P   = in.arg >> 16;
            typedef T (*FnPtr)(const T*);
            FnPtr fn = (FnPtr)R.d->rawFuncs[idx].fn;
            std::vector<T> one(P);
            // The P argument rows collapse into the call result, exactly
            // like I_EVAL/I_PCALL: fold SP first, then write the result
            // into the (new) top row. Reading column-by-column is safe:
            // each column reads all P argument values before its result
            // overwrites arg row 0 of that same column.
            SP -= (int)P - 1;
            top = stack + (size_t)SP * n;
            for (unsigned k = 0; k < n; ++k)
            {
                for (unsigned v = 0; v < P; ++v)
                    one[v] = stack[(size_t)(SP + v) * n + k];
                top[k] = fn(one.data());
            }
            break;
        }

        case I_DERIV:
        {
            // df(f, k[, h]): central-difference derivative of a linked
            // sub-parser (or raw C function) w.r.t. its k-th (1-based)
            // parameter, taken at the CALLER's current variable values.
            // The top stack row holds the step (explicit h, or a dummy the
            // VM fills with the default 1e-6*max(1,|arg|)) and is replaced
            // in place by the result — net stack effect 0.
            const unsigned idx   = in.arg & 0xFFFFu;
            const unsigned k     = (in.arg >> 16) & 0xFFu;
            const bool hasH      = ((in.arg >> 24) & 1u) != 0;
            const bool isRaw     = ((in.arg >> 25) & 1u) != 0;
            T* hRow = stack + (size_t)SP * n;

#ifdef MMP_DEBUG
            fprintf(stderr, "[DERIV idx=%u k=%u hasH=%u raw=%u n=%u]\n",
                    idx, k, hasH, isRaw, n);
#endif

            if (isRaw)
            {
                typedef T (*FnPtr)(const T*);
                FnPtr fn = (FnPtr)R.d->rawFuncs[idx].fn;
                const unsigned P = R.d->rawFuncs[idx].params;
                T* hs = arena.alloc(n);          // the step used per column
                std::vector<T> plus(P), minus(P);
                for (unsigned c = 0; c < n; ++c)
                {
                    const unsigned col = vcols[c];
                    for (unsigned v = 0; v < P; ++v)
                    {
                        const T val = (v < R.d->varCount)
                                        ? vars[(size_t)v * vStride + col]
                                        : T();
                        plus[v] = val;
                        minus[v] = val;
                    }
                    const T ak = plus[k - 1];
                    const T h  = hasH ? hRow[c]
                                      : (T)(1e-6 * std::max(1.0, std::abs(ak)));
                    hs[c] = h;
                    plus[k - 1]  = plus[k - 1]  + h;
                    minus[k - 1] = minus[k - 1] - h;
                    const T rp = fn(plus.data());
                    const T rm = fn(minus.data());
                    hRow[c] = (rp - rm) / ((T)2 * h);
                }
                break;
            }

            ParserData<T>& sub = *R.d->subFuncs[idx].data;
            const unsigned subV = R.d->subFuncs[idx].params;
            if (sub.parseErrorType != FP_NO_ERROR)
            {
                // Same convention as I_PCALL: an unparsed/failed sub-parser
                // yields 0; a set sub error code aborts with 0.
                if (sub.evalErrorType != 0)
                { R.err = sub.evalErrorType; R.errRet = (T)0; goto done; }
                for (unsigned c = 0; c < n; ++c) hRow[c] = T();
                break;
            }

            // Two argument sets: parameter k shifted +h / -h; every other
            // parameter reads the caller's variable j (0 when the caller
            // has fewer variables than f has parameters).
            T* argsP = arena.alloc((size_t)subV * n);
            T* argsM = arena.alloc((size_t)subV * n);
            T* hs    = arena.alloc(n);
            for (unsigned c = 0; c < n; ++c)
            {
                const unsigned col = vcols[c];
                for (unsigned v = 0; v < subV; ++v)
                {
                    const T val = (v < R.d->varCount)
                                    ? vars[(size_t)v * vStride + col]
                                    : T();
                    argsP[(size_t)v * n + c] = val;
                    argsM[(size_t)v * n + c] = val;
                }
                const T ak = argsP[(size_t)(k - 1) * n + c];
                const T h  = hasH ? hRow[c]
                                  : (T)(1e-6 * std::max(1.0, std::abs(ak)));
                hs[c] = h;
                argsP[(size_t)(k - 1) * n + c] = ak + h;
                argsM[(size_t)(k - 1) * n + c] = ak - h;
            }

            // Run the sub program twice (+h / -h) exactly like I_PCALL,
            // then form (f(+h) - f(-h)) / (2h).
            static thread_local std::vector<unsigned> idV3;
            std::vector<unsigned>& idV = idV3;
            idV.resize(n);
            for (unsigned c = 0; c < n; ++c) idV[c] = c;
            const unsigned nIn3 = (unsigned)sub.inlineVarNames.size();
            T* regs3 = arena.allocZeroed((size_t)nIn3 * n);
            T* regs4 = arena.allocZeroed((size_t)nIn3 * n);

            MmpRun<T> R2;
            R2.d = &sub;
            R2.slots = sub.slots();
            R2.slotCount = (unsigned)R2.slots->size();
            R2.slotStride = R.slotStride;
            R2.slotOffset = R.slotOffset;
            R2.tolerant = R.tolerant;
            R2.err = 0; R2.errRet = (T)6;
            unsigned rsp = 0;
            T* resP = mmpExecute(R2, &sub.program, argsP, n, idV, acols, regs3,
                                 0, -1, static_cast<T*>(nullptr), rsp, arena);
            if (!resP || R2.err)
            {
                if (!R2.err) { R.err = EVAL_ERROR; R.errRet = (T)0; }
                else         { R.err = R2.err; R.errRet = R2.errRet; }
                goto done;
            }

            MmpRun<T> R3;
            R3.d = &sub;
            R3.slots = sub.slots();
            R3.slotCount = (unsigned)R3.slots->size();
            R3.slotStride = R.slotStride;
            R3.slotOffset = R.slotOffset;
            R3.tolerant = R.tolerant;
            R3.err = 0; R3.errRet = (T)6;
            unsigned rsp3 = 0;
            T* resM = mmpExecute(R3, &sub.program, argsM, n, idV, acols, regs4,
                                 0, -1, static_cast<T*>(nullptr), rsp3, arena);
            if (!resM || R3.err)
            {
                if (!R3.err) { R.err = EVAL_ERROR; R.errRet = (T)0; }
                else         { R.err = R3.err; R.errRet = R3.errRet; }
                goto done;
            }
            sub.evalErrorType = EVAL_NO_ERROR;

            for (unsigned c = 0; c < n; ++c)
                hRow[c] = (resP[(size_t)rsp  * n + c]
                         - resM[(size_t)rsp3 * n + c]) / ((T)2 * hs[c]);
            break;
        }

        default:
            break;
        }
    }

    outSP = (unsigned)SP;
    return stack;

done:
    outSP = (unsigned)SP;
    return nullptr;
}

template<typename T>
T* mmpExecute(MmpRun<T>& R, const MmpProgram<T>* prog,
              const T* vars, unsigned vStride,
              std::vector<unsigned>& vcols, std::vector<unsigned>& acols,
              T* regs, unsigned ip0, int startSP, T* preStack,
              unsigned& outSP, MmpArena<T>& arena)
{
    if (vcols.size() == 1)
        return mmpExecuteBody<T, true >(R, prog, vars, vStride, vcols,
                                       acols, regs, ip0, startSP, preStack,
                                       outSP, arena);
    return mmpExecuteBody<T, false>(R, prog, vars, vStride, vcols,
                                    acols, regs, ip0, startSP, preStack,
                                    outSP, arena);
}

// ---------------------------------------------------------------------------
// ParseVariables: the variable-list parser.
// ---------------------------------------------------------------------------
template<typename T>
bool mmpParseVariables(ParserData<T>& d, const std::string& vars)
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
        // A variable may not collide with any existing name-table entry.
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

// Does `from` transitively link to `target`? (recursion guard)
template<typename T>
static bool mmpLinksBack(const ParserData<T>* from,
                         const ParserData<T>* target,
                         std::set<const ParserData<T>* >& seen)
{
    for (auto& s : from->subFuncs)
    {
        if (s.data == target) return true;
        if (seen.insert(s.data).second
            && mmpLinksBack(s.data, target, seen))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Facade: Parser<T>.
// ---------------------------------------------------------------------------
template<typename T>
static void mmpCopyData(const ParserData<T>& s, ParserData<T>& t)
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
    t.program        = s.program;
}

template<typename T> Parser<T>::Parser()
    : m(new ParserData<T>())
{
}

template<typename T>
Parser<T>::Parser(const Parser<T>& other)
    : m(other.m)          // copy-on-write share of the program data
{
}

template<typename T>
Parser<T>& Parser<T>::operator=(const Parser<T>& other)
{
    if (this != &other)
    {
        std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
        mmpCopyData(*other.m, *nd);
        m = nd;
    }
    return *this;
}

template<typename T>
Parser<T>::~Parser() = default;

template<typename T>
void Parser<T>::detach()
{
    if (m && m.use_count() > 1)
    {
        std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
        mmpCopyData(*m, *nd);
        m = nd;
    }
}

template<typename T>
void Parser<T>::ForceDeepCopy()
{
    std::shared_ptr<ParserData<T> > nd(new ParserData<T>());
    mmpCopyData(*m, *nd);
    m = nd;
}

template<typename T>
int Parser<T>::Parse(const char* function, const std::string& vars,
                     bool useDegrees)
{
    detach();
    if (!mmpParseVariables(*m, vars))
    {
        m->parseErrorType = INVALID_VARS;
        return (int)std::strlen(function);
    }

    m->useDegrees = useDegrees;
    m->parseErrorType = FP_NO_ERROR;
    m->evalErrorType = EVAL_ERROR;
    m->inlineVarNames.clear();

    ExprParser<T> parser(*m, function);
    if (!parser.run())
    {
        if (m->parseErrorType != FP_NO_ERROR)
            return (int)(m->errorLocation - function);
        return -1;   // defensive path (unreachable in practice)
    }
    m->program.maxDepth = mmpComputeMaxDepth(m->program);
#ifdef MMP_DEBUG
    for (auto& s : m->subFuncs)
    {
        fprintf(stderr, "[SUBPROG %s size=%zu depth=%u]\n", s.name.c_str(),
                s.data->program.code.size(), s.data->program.maxDepth);
        for (size_t k = 0; k < s.data->program.code.size(); ++k)
        {
            const MmpInstr& in = s.data->program.code[k];
            fprintf(stderr, "  %zu: op=%u arg=%u\n", k, in.op, in.arg);
        }
    }
    {
        static const char* opNames[] = { "?","LIT","VAR","INL","LET","NEG","NOT",
            "ADD","SUB","MUL","DIV","MOD","POW","POWT","DUP","SQR","INV","EQ","NE",
            "LT","LE","GT","GE","AND","OR","JZ","JMP","UN","BIN","PSH","GET",
            "EVAL","PCALL","RAW","DERIV","ADDL","SUBL","MULL","DIVL","GADD",
            "GSUB","GMUL","GDIV","VADD","VSUB","VMUL","VDIV" };
        fprintf(stderr, "[PROG depth=%u]\n", m->program.maxDepth);
        for (size_t k = 0; k < m->program.code.size(); ++k)
        {
            const MmpInstr& in = m->program.code[k];
            unsigned op = in.op;
            const char* nm = (op <= 46) ? opNames[op] : "?";
            if (op == I_UN || op == I_BIN)
                fprintf(stderr, "  %zu: %s(%u)\n", k, nm, in.arg);
            else if (op == I_LIT)
            {
                std::ostringstream os; os << m->program.lits[in.arg];
                fprintf(stderr, "  %zu: LIT[%u]=%s\n", k, in.arg,
                        os.str().c_str());
            }
            else
                fprintf(stderr, "  %zu: %s(%u)\n", k, nm, in.arg);
        }
    }
#endif
    return -1;
}

template<typename T>
int Parser<T>::Parse(const std::string& function, const std::string& vars,
                     bool useDegrees)
{
    return Parse(function.c_str(), vars, useDegrees);
}

// Normalize the input variables into the internal column-major view
// (cm[v*nb + e]). vStride==1: point-major input (Vars[e*Nbvar+v]);
// vStride>1: already column-major (copy with the internal stride).
template<typename T>
static void mmpNormalizeVars(const T* Vars, unsigned Nbvar, unsigned NbStack,
                             unsigned vStride, std::vector<T>& cm)
{
    cm.assign((size_t)Nbvar * NbStack, T());
    if (vStride == 1 || vStride > NbStack)
        for (unsigned e = 0; e < NbStack; ++e)
            for (unsigned v = 0; v < Nbvar; ++v)
                cm[(size_t)v * NbStack + e] = Vars[(size_t)e * Nbvar + v];
    else
        for (unsigned v = 0; v < Nbvar; ++v)
            for (unsigned e = 0; e < NbStack; ++e)
                cm[(size_t)v * NbStack + e] = Vars[(size_t)v * vStride + e];
}

template<typename T>
T Parser<T>::Eval(const T* vars)
{
    if (m->parseErrorType != FP_NO_ERROR) return T(0);

    MmpRun<T> R;
    R.d = m.get();
    R.slots = m->slots();
    R.slotCount = (unsigned)R.slots->size();
    R.slotStride = 1;            // scalar layout: slot index itself
    R.slotOffset = 0;
    R.tolerant = true;
    R.err = 0; R.errRet = T();

    // Zero-copy scalar path: the caller's dense variable array IS the
    // column-major view (vStride=1, one column), and the column maps /
    // inline registers are persistent buffers (no per-call heap traffic).
    //LET prefixes re-bind every register before any read, so stale
    // register content across calls is never observed.
    static thread_local std::vector<unsigned> scVcol(1, 0), scAcol(1, 0);
    static thread_local std::vector<T> scRegs;
    scRegs.resize((size_t)m->inlineVarNames.size());

    thread_local MmpArena<T> tlsArena;
    tlsArena.reset();
    unsigned rsp = 0;
    T* res = mmpExecute(R, &m->program, vars, 1, scVcol, scAcol,
                        scRegs.data(), 0, -1, static_cast<T*>(nullptr), rsp,
                        tlsArena);
    if (R.err)
    {
        m->evalErrorType = R.err;
        return R.errRet;
    }
    m->evalErrorType = 0;        // reset at the end of a successful Eval
    // The result is the TOP row of the final stack (an expression may
    // leave leftover rows, e.g. psh() chains — the last computed value
    // is returned).
    return res ? res[(size_t)rsp * 1] : T();
}

template<typename T>
std::complex<double> Parser<T>::EvalC(const std::complex<double>* vars)
{
    if (m->parseErrorType != FP_NO_ERROR) return std::complex<double>(0.0);
    if constexpr (MmpIsComplex<T>::value)
    {
        return Eval(vars);
    }
    else
    {
        // MathMod only calls EvalC on complex parsers. Best effort for
        // real parsers: evaluate over the real parts.
        std::vector<T> rv(m->varCount);
        for (unsigned i = 0; i < m->varCount; ++i)
            rv[i] = T(vars[i].real());
        return (double)Eval(rv.data());
    }
}

template<typename T>
void Parser<T>::AllocateStackMemory(unsigned nbStack, int nbvar)
{
    // Private slots: nbvar * nbStack elements.
    m->ownSlots.resize((size_t)nbStack * (size_t)(nbvar < 0 ? 0 : nbvar));
}

template<typename T>
void Parser<T>::SetSharedStackSave(std::vector<T>* slots)
{
    m->sharedSlots = slots;
}

template<typename T>
bool Parser<T>::AddConstant(const std::string& name, T value)
{
    if (!mmpNameIsIdent(name)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findUnit(name) || m->findRawFunc(name) >= 0
        || m->findSubFunc(name) >= 0) return false;
    const T* existing = m->findConst(name);
    if (existing) { *const_cast<T*>(existing) = value; return true; }
    m->constants.push_back(std::make_pair(name, value));
    return true;
}

template<typename T>
bool Parser<T>::AddUnit(const std::string& name, T value)
{
    if (!mmpNameIsIdent(name)) return false;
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
    if (!mmpNameIsIdent(name)) return false;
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
    if (!mmpNameIsIdent(name)) return false;
    if (subParser.m == m) return false;                 // direct self-link
    std::set<const ParserData<T>* > seen;
    if (mmpLinksBack(subParser.m.get(), m.get(), seen)) return false;
    detach();
    if (m->findVar(name) >= 0) return false;
    if (m->findConst(name) || m->findUnit(name)
        || m->findRawFunc(name) >= 0) return false;
    typename ParserData<T>::SubEntry e;
    e.name = name;
    e.params = subParser.m->varCount;    // captured at add time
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
    if constexpr (MmpIsComplex<T>::value) return (T)ops::epsilonC();
    else                                  return ops::epsilonD();
}

template<typename T>
void Parser<T>::setEpsilon(T value)
{
    if constexpr (MmpIsComplex<T>::value) ops::epsilonC() = value;
    else                                  ops::epsilonD() = (double)value;
}

template<typename T>
unsigned Parser<T>::variablesAmount() const
{
    return m->varCount;
}

// ---- batched evaluation ----------------------------------------------------

template<typename T>
static T mmpRunBatch(ParserData<T>& d, const T* Vars, unsigned Nbvar,
                     T* results, unsigned NbStack, unsigned vStride,
                     unsigned slotStride, unsigned slotOffset, bool tolerant)
{
    if (d.parseErrorType != FP_NO_ERROR || NbStack == 0) return T(0);

    MmpRun<T> R;
    R.d = &d;
    R.slots = d.slots();
    R.slotCount = (unsigned)R.slots->size();
    R.slotStride = slotStride ? slotStride : NbStack;   // own layout default
    R.slotOffset = slotOffset;
    R.tolerant = tolerant;
    R.err = 0; R.errRet = T(6);

    // Persistent buffers: no per-call heap traffic after warm-up.
    static thread_local std::vector<T> bCm;
    bCm.resize((size_t)Nbvar * NbStack);
    mmpNormalizeVars(Vars, Nbvar, NbStack, vStride, bCm);
    static thread_local std::vector<unsigned> bVcol, bAcol;
    bVcol.resize(NbStack);
    bAcol.resize(NbStack);
    for (unsigned e = 0; e < NbStack; ++e) { bVcol[e] = e; bAcol[e] = e; }

    thread_local MmpArena<T> tlsArena;
    tlsArena.reset();
    static thread_local std::vector<T> bRegs;
    bRegs.resize((size_t)d.inlineVarNames.size() * NbStack);

    unsigned rsp = 0;
    T* res = mmpExecute(R, &d.program, bCm.data(), NbStack, bVcol, bAcol,
                        bRegs.data(), 0, -1, static_cast<T*>(nullptr), rsp,
                        tlsArena);
    if (R.err)
    {
        d.evalErrorType = R.err;
        return R.errRet;
    }
    d.evalErrorType = EVAL_NO_ERROR;    // batch success status: 6
    for (unsigned e = 0; e < NbStack; ++e)
        results[e] = res[(size_t)rsp * NbStack + e];
    return (T)6;
}

template<typename T>
T Parser<T>::Eval2(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride,
                   unsigned slotStride, unsigned slotOffset)
{
    (void)position;   // SP entry point; -1 in all app usage
    return mmpRunBatch(*m, Vars, Nbvar, results, NbStack, vStride,
                       slotStride, slotOffset, false);
}

template<typename T>
T Parser<T>::Eval4(const T* Vars, unsigned Nbvar, T* results, unsigned NbStack,
                   int position, unsigned vStride,
                   unsigned slotStride, unsigned slotOffset)
{
    (void)position;
    return mmpRunBatch(*m, Vars, Nbvar, results, NbStack, vStride,
                       slotStride, slotOffset, true);
}

// ---------------------------------------------------------------------------
// Explicit instantiations.
// ---------------------------------------------------------------------------
template class Parser<double>;
template class Parser<std::complex<double> >;

} // namespace mmp