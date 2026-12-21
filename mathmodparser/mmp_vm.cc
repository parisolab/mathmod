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
//
// Source layout: the implementation lives in impl/ as named sections
// (arena / exec / program / api / batch) which this driver includes IN
// ORDER. It stays ONE translation unit on purpose: the template machinery
// (explicit instantiations below) and the cross-section helpers must remain
// visible in a single unit so they stay inlinable.

#include "impl/mmp_vm_arena.h"
#include "impl/mmp_vm_exec.h"
#include "impl/mmp_vm_program.h"
#include "impl/mmp_vm_api.h"
#include "impl/mmp_vm_batch.h"

namespace mmp {

// ---------------------------------------------------------------------------
// Explicit instantiations.
// ---------------------------------------------------------------------------
template class Parser<double>;
template class Parser<std::complex<double> >;

} // namespace mmp
