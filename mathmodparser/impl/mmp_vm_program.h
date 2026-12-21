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

// Program data helpers: back-link detection and deep-copy bookkeeping for linked sub-parsers.
//
// Implementation section of mathmodparser — included by mmp_vm.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_VM_PROGRAM_H
#define MMP_VM_PROGRAM_H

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

} // namespace mmp

#endif // MMP_VM_PROGRAM_H
