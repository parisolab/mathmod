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

// Builtin function table, complex traits and builtin lookup (stable BuiltinId numbering).
//
// Implementation section of mathmodparser — included by mmp_parse.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_PARSE_TABLES_H
#define MMP_PARSE_TABLES_H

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
// Builtin function table (name, params, flags) — one entry per builtin;
// its order is part of the stable BuiltinId numbering.
// ---------------------------------------------------------------------------
const BuiltinDef kBuiltinMmp[BUILTIN_AMOUNT] =
{
    /* B_ABS    */ { "abs",   1, 0 },
    /* B_ACOS   */ { "acos",  1, BF_ANGLE_OUT },
    /* B_ACOSH  */ { "acosh", 1, BF_ANGLE_OUT },
    /* B_ARG    */ { "arg",   1, BF_ANGLE_OUT | BF_COMPLEX_ONLY },
    /* B_ASIN   */ { "asin",  1, BF_ANGLE_OUT },
    /* B_ASINH  */ { "asinh", 1, BF_ANGLE_OUT },
    /* B_ATAN   */ { "atan",  1, BF_ANGLE_OUT },
    /* B_ATAN2  */ { "atan2", 2, BF_ANGLE_OUT },
    /* B_ATANH  */ { "atanh", 1, 0 },
    /* B_CBRT   */ { "cbrt",  1, 0 },
    /* B_CEIL   */ { "ceil",  1, 0 },
    /* B_CONJ   */ { "conj",  1, BF_COMPLEX_ONLY },
    /* B_COS    */ { "cos",   1, BF_ANGLE_IN },
    /* B_COSH   */ { "cosh",  1, BF_ANGLE_IN },
    /* B_COT    */ { "cot",   1, BF_ANGLE_IN },
    /* B_CSC    */ { "csc",   1, BF_ANGLE_IN },
    /* B_EXP    */ { "exp",   1, 0 },
    /* B_EXP2   */ { "exp2",  1, 0 },
    /* B_FLOOR  */ { "floor", 1, 0 },
    /* B_GET    */ { "get",   1, 0 },
    /* B_HYPOT  */ { "hypot", 2, 0 },
    /* B_IF     */ { "if",    0, 0 },
    /* B_IMAG   */ { "imag",  1, BF_COMPLEX_ONLY },
    /* B_INT    */ { "int",   1, 0 },
    /* B_LOG    */ { "log",   1, 0 },
    /* B_LOG10  */ { "log10", 1, 0 },
    /* B_LOG2   */ { "log2",  1, 0 },
    /* B_MAX    */ { "max",   2, 0 },
    /* B_MIN    */ { "min",   2, 0 },
    /* B_POLAR  */ { "polar", 2, BF_ANGLE_IN | BF_COMPLEX_ONLY },
    /* B_POW    */ { "pow",   2, 0 },
    /* B_PSH    */ { "psh",   2, 0 },
    /* B_REAL   */ { "real",  1, BF_COMPLEX_ONLY },
    /* B_SEC    */ { "sec",   1, BF_ANGLE_IN },
    /* B_SIN    */ { "sin",   1, BF_ANGLE_IN },
    /* B_SINH   */ { "sinh",  1, BF_ANGLE_IN },
    /* B_SQRT   */ { "sqrt",  1, 0 },
    /* B_TAN    */ { "tan",   1, BF_ANGLE_IN },
    /* B_TANH   */ { "tanh",  1, BF_ANGLE_IN },
    /* B_TRUNC  */ { "trunc", 1, 0 },
    /* B_COTH   */ { "coth",  1, BF_ANGLE_IN },
    /* B_CSCH   */ { "csch",  1, BF_ANGLE_IN },
    /* B_ERF    */ { "erf",   1, 0 },
    /* B_ROUND  */ { "round", 1, 0 },
    /* B_SECH   */ { "sech",  1, BF_ANGLE_IN },
    /* B_SIGN   */ { "sign",  1, 0 },
    /* B_EVAL   */ { "eval",  0, 0 },
    /* B_DF     */ { "df",    0, BF_REAL_ONLY },
    /* B_HEXID  */ { "hexId", 2, BF_REAL_ONLY },
};

template<typename T>
struct IsComplexTrait3 : std::false_type {};
template<typename T>
struct IsComplexTrait3<std::complex<T> > : std::true_type {};

// A builtin name is visible for value type T unless it is complex-only;
// hidden names fall back to being plain identifiers.
template<typename T>
bool builtinVisible3(unsigned id)
{
    if (kBuiltinMmp[id].flags & BF_COMPLEX_ONLY)
        return IsComplexTrait3<T>::value;
    if (kBuiltinMmp[id].flags & BF_REAL_ONLY)
        return !IsComplexTrait3<T>::value;
    return true;
}

template<typename T>
unsigned builtinIndexOf(const char* name, unsigned len)
{
    for (unsigned i = 0; i < BUILTIN_AMOUNT; ++i)
    {
        const BuiltinDef& bd = kBuiltinMmp[i];
        unsigned n = (unsigned)std::strlen(bd.name);
        if (n == len && std::memcmp(bd.name, name, n) == 0
            && builtinVisible3<T>(i))
            return i;
    }
    return BUILTIN_AMOUNT;
}

// Explicit instantiations of the public template helpers.
template unsigned builtinIndexOf<double>(const char*, unsigned);
template unsigned builtinIndexOf<std::complex<double> >(const char*, unsigned);

// Degree/radian factors for the current value type (exact constants).
template<typename T> T degFactor();
template<> double degFactor<double>() { return ops::degToRad(); }
template<> std::complex<double> degFactor<std::complex<double> >()
{ return ops::degToRadC(); }
template<typename T> T radFactor();
template<> double radFactor<double>() { return ops::radToDeg(); }
template<> std::complex<double> radFactor<std::complex<double> >()
{ return ops::radToDegC(); }

bool mmpNameIsIdent(const std::string& name)
{
    if (name.empty()) return false;
    const unsigned char* u = (const unsigned char*)name.c_str();
    if (!mmpIdentStart(u[0])) return false;
    unsigned i = 0;
    while (u[i] && mmpIdentChar(u[i])) ++i;
    return i == name.size();
}

} // namespace mmp

#endif // MMP_PARSE_TABLES_H
