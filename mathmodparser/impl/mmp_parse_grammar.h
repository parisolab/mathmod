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

// ExprParser core: construction, identifiers, emission helpers and the grammar rules.
//
// Implementation section of mathmodparser — included by mmp_parse.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_PARSE_GRAMMAR_H
#define MMP_PARSE_GRAMMAR_H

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
// ExprParser
// ---------------------------------------------------------------------------
template<typename T>
ExprParser<T>::ExprParser(ParserData<T>& data, const char* src)
    : d(data), p(src), prog(data.program)
{
}

// SkipSpace: ASCII whitespace plus the Unicode space characters the
// tokenizer accepts (NBSP, U+2000..U+200A, U+202F, U+205F, U+3000).
template<typename T>
void ExprParser<T>::skipSpace(const char*& s)
{
    for (;;)
    {
        const unsigned char c = (unsigned char)*s;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v')
        { ++s; continue; }
        if (c == 0xC2 && (unsigned char)s[1] == 0xA0)
        { s += 2; continue; }
        if (c == 0xE2 && (unsigned char)s[1] == 0x80)
        {
            const unsigned char c2 = (unsigned char)s[2];
            if ((c2 >= 0x80 && c2 <= 0x8A) || c2 == 0xAF || c2 == 0x9F)
            { s += 3; continue; }
        }
        if (c == 0xE3 && (unsigned char)s[1] == 0x80
            && (unsigned char)s[2] == 0x80)
        { s += 3; continue; }
        break;
    }
}

template<typename T>
unsigned ExprParser<T>::readIdent(const char* s, std::string& out)
{
    if (!mmpIdentStart((unsigned char)*s)) return 0;
    unsigned n = 0;
    while (mmpIdentChar((unsigned char)s[n])) ++n;
    out.assign(s, n);
    return n;
}

template<typename T>
const char* ExprParser<T>::fail(int type)
{
    d.parseErrorType = type;
    d.errorLocation = p;
    return nullptr;
}

// --- emitting helpers ------------------------------------------------------

// Emits the powi multiplication chain as DUP/SQR/MUL opcodes (the
// repeated-multiplication expansion, verified against the scalar
// reference).
template<typename T>
void ExprParser<T>::emitPowiChain(long n)
{
    long numMuls = 0;
    while (n > 1)
    {
        int f = mmpPowiFactor(n);
        if (f)
        {
            emitPowiChain(f);   // recursion flushes its own muls
            n /= f;
            continue;
        }
        if (!(n & 1)) { emit(I_SQR); n >>= 1; }
        else          { emit(I_DUP); n -= 1; ++numMuls; }
    }
    while (numMuls-- > 0) emit(I_MUL);
}

// True if the last emitted instruction is a literal push of value v.
template<typename T>
bool ExprParser<T>::lastIsLit(T& v) const
{
    if (prog.code.empty()) return false;
    const MmpInstr& last = prog.code.back();
    if (last.op != I_LIT) return false;
    v = prog.lits[last.arg];
    return true;
}

// --- grammar ---------------------------------------------------------------

template<typename T>
bool ExprParser<T>::parseExpression()
{
    // Spaces are skipped at the top of every expression — this is what
    // makes 'if(1, psh(...))', 'f( x )' and 'a := 2 ; ...' parse.
    skipSpace(p);
    if (!parseAnd()) return false;
    while (*p == '|')
    {
        ++p;
        skipSpace(p);
        if (!parseAnd()) return false;
        emit(I_OR);
    }
    return true;
}

template<typename T>
bool ExprParser<T>::parseAnd()
{
    if (!parseComparison()) return false;
    while (*p == '&')
    {
        ++p;
        skipSpace(p);
        if (!parseComparison()) return false;
        emit(I_AND);
    }
    return true;
}

// The chained-comparison loop: each comparison is emitted as soon as its
// operator is seen — the previous operand is then the top of the operand
// stack — so '1<x<2' folds left as ((1<x)<2) (this quirk is part of the
// language).
template<typename T>
bool ExprParser<T>::parseComparison()
{
    uint8_t op = 0xFF;              // 0xFF = no pending operator
    for (;;)
    {
        if (!parseAddition()) return false;
        if (op != 0xFF)
        {
            emit((MmpOp)op);        // pops (acc|prev, v), pushes the result
        }

        // peek a comparison operator (switch on the next char)
        switch (*p)
        {
        case '=':
            ++p; op = I_EQ; break;
        case '!':
            if (p[1] == '=') { p += 2; op = I_NE; }
            else return true;       // lone '!': left for the outer level
            break;
        case '<':
            if (p[1] == '=') { p += 2; op = I_LE; }
            else { ++p; op = I_LT; }
            break;
        case '>':
            if (p[1] == '=') { p += 2; op = I_GE; }
            else { ++p; op = I_GT; }
            break;
        default:
            return true;
        }
        skipSpace(p);
    }
}

template<typename T>
bool ExprParser<T>::parseAddition()
{
    if (!parseMult()) return false;
    for (;;)
    {
        MmpOp op;
        if (*p == '+')      op = I_ADD;
        else if (*p == '-') op = I_SUB;
        else return true;
        ++p;
        skipSpace(p);
        const size_t rhsStart = prog.code.size();
        if (!parseMult()) return false;
        emit(op);
        tryFuseBin(op, rhsStart);
    }
}

template<typename T>
bool ExprParser<T>::parseMult()
{
    if (!parseUnary()) return false;
    for (;;)
    {
        MmpOp op;
        if      (*p == '*') op = I_MUL;
        else if (*p == '/') op = I_DIV;
        else if (*p == '%') op = I_MOD;
        else return true;
        ++p;
        skipSpace(p);
        const size_t rhsStart = prog.code.size();
        if (!parseUnary()) return false;
        emit(op);
        tryFuseBin(op, rhsStart);
    }
}

} // namespace mmp

#endif // MMP_PARSE_GRAMMAR_H
