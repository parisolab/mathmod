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

// Batched evaluation entry points: mmpRunBatch and the Eval2/Eval4 facade methods.
//
// Implementation section of mathmodparser — included by mmp_vm.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_VM_BATCH_H
#define MMP_VM_BATCH_H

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

} // namespace mmp

#endif // MMP_VM_BATCH_H
