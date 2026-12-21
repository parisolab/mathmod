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
|*  mathmodparser — builtin table + recursive-descent parser compiled directly  *|
|*  into flat bytecode.                                                    *|
|*                                                                         *|
|*  The grammar (MathMod dialect, compiled directly to bytecode):         *|
|*    expression  := and ( '|' and )*                                      *|
|*    and         := comparison ( '&' comparison )*                        *|
|*    comparison  := chained-comparison loop (quirks included:            *|
|*                   included: '1<x<2' folds as ((1<x)<2))                 *|
|*    addition    := mult ( ('+'|'-') mult )*                              *|
|*    mult        := unary ( ('*'|'/'|'%') unary )*                        *|
|*    unary       := ('-'|'!') unary | pow                                 *|
|*    pow         := element [unit] ( '^' unary )?   (right-assoc;         *|
|*                   'e^x' folds to exp, '2^x' folds to exp2;              *|
|*                   literal exponents expand to the powi chain /        *|
|*                   exp(n*log(x)) tail at COMPILE time)                   *|
|*    element     := literal | identifier | '(' expression ')'              *|
|*  Top level additionally supports inline variables:                         *|
|*    'name := expr ; ' sequences before the main expression.               *|
|*                                                                         *|
|*  Stack discipline: every parseX leaves EXACTLY one value on the operand  *|
|*  stack. The chained-comparison fold emits each comparison as soon as     *|
|*  its operator is seen (the previous operand is then the top of stack),   *|
|*  which gives the left-fold evaluation order bit-for-bit.               *|
\***************************************************************************/

//
// Source layout: the implementation lives in impl/ as named sections
// (tables / grammar / expr); the df() built-in and the top-level parse
// driver stay here, followed by the explicit instantiations. This file is
// ONE translation unit on purpose (see README, "Source layout").

#include "impl/mmp_parse_tables.h"
#include "impl/mmp_parse_grammar.h"
#include "impl/mmp_parse_expr.h"

namespace mmp {

// --- df(f, k[, h]) : central-difference derivative --------------------------
//
// f : the name of a LINKED sub-parser or raw C function (resolved at compile
//     time; the function must already be added to the parser).
// k : 1-based integer parameter index (1..params of f).
// h : optional per-column step expression. When absent a dummy row is pushed
//     and the VM computes 1e-6*max(1,|arg|) per column.
//
// The derivative is taken at the CALLER's current variable values:
// sub-parameter j of the call reads caller variable j (0 when the caller
// has fewer variables than f has parameters).
//
// Emission: [h bytecode | dummy I_LIT 1] then I_DERIV (the step row is
// replaced in place by the result — net stack effect 0).
template<typename T>
bool ExprParser<T>::parseDeriv()
{
    if (*p != '(') return fail(EXPECT_PARENTH_FUNC), false;
    ++p; skipSpace(p);

    // First argument: the function name.
    std::string fname;
    const unsigned len = readIdent(p, fname);
    if (len == 0) return fail(SYNTAX_ERROR), false;
    p += len;
    skipSpace(p);
    const int si = d.findSubFunc(fname);
    const int ri = (si < 0) ? d.findRawFunc(fname) : -1;
    if (si < 0 && ri < 0) return fail(UNKNOWN_IDENTIFIER), false;
    const unsigned params = (si >= 0) ? (unsigned)d.subFuncs[si].params
                                      : (unsigned)d.rawFuncs[ri].params;
    const unsigned isRaw  = (si >= 0) ? 0u : 1u;

    if (*p != ',')
        return fail(*p == ')' ? ILL_PARAMS_AMOUNT : SYNTAX_ERROR), false;
    ++p; skipSpace(p);

    // Second argument: the 1-based parameter index (integer literal).
    char* endp = nullptr;
    const long k = std::strtol(p, &endp, 10);
    if (endp == p) return fail(SYNTAX_ERROR), false;
    p = endp; skipSpace(p);
    if (k < 1 || (unsigned long)k > (long)params)
        return fail(ILL_PARAMS_AMOUNT), false;

    // Optional third argument: the step expression.
    bool hasH = false;
    if (*p == ',')
    {
        ++p;
        if (!parseExpression()) return false;
        hasH = true;
    }
    if (*p != ')')
        return fail(*p == ',' ? ILL_PARAMS_AMOUNT : MISSING_PARENTH), false;
    ++p; skipSpace(p);

    if (!hasH)
        emit(I_LIT, litIndex((T)1));   // dummy step row (VM computes the default)
    const unsigned fidx = (si >= 0) ? (unsigned)si : (unsigned)ri;
    emit(I_DERIV, (int)(fidx
                        | ((unsigned)k << 16)
                        | ((hasH ? 1u : 0u) << 24)
                        | (isRaw << 25)));
    return true;
}

// --- top level ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::run()
{
    prog.reset();

    // Leading 'name := expr ;' inline-variable definitions. Only for
    // names that are neither builtins nor known in the name table
    // (previously defined inline variables may be redefined — the
    // reverse-order lookup then picks the newest).
    for (;;)
    {
        skipSpace(p);
        std::string name;
        const unsigned len = readIdent(p, name);
        if (len > 0 && builtinIndexOf<T>(name.c_str(), len) == BUILTIN_AMOUNT
            && d.findVar(name) < 0 && d.findConst(name) == nullptr
            && d.findUnit(name) == nullptr && d.findRawFunc(name) < 0
            && d.findSubFunc(name) < 0)
        {
            const char* q = p + len;
            skipSpace(q);
            if (q[0] == ':' && q[1] == '=')
            {
                p = q + 2;
                if (!parseExpression()) return false;
                if (*p != ';') { fail(EXPECT_OPERATOR); return false; }
                ++p;
                const unsigned reg = (unsigned)d.inlineVarNames.size();
                d.inlineVarNames.push_back(name);
                emit(I_LET, reg);
                mScope.defs.push_back(std::make_pair(name, reg));
                continue;
            }
        }
        break;
    }

    if (!parseExpression()) return false;

    // Any trailing character after the expression is an error
    // (EXPECT_OPERATOR; the delimiter mechanism is not supported —
    // MathMod never uses setDelimiterChar).
    if (*p != 0)
    {
        fail(EXPECT_OPERATOR);
        return false;
    }

    prog.valid = true;
    return true;
}

// Explicit instantiations.
template class ExprParser<double>;
template class ExprParser<std::complex<double> >;

} // namespace mmp
