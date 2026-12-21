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

// VM run state: instrumented instruction counter, scratch arena, computed stack depth, run context and slot addressing.
//
// Implementation section of mathmodparser — included by mmp_vm.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_VM_ARENA_H
#define MMP_VM_ARENA_H

#include "../mmp_internal.h"

#include <cmath>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <deque>
#include <set>
#ifdef MMP_DEBUG
#include <sstream>
#endif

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

} // namespace mmp

#endif // MMP_VM_ARENA_H
