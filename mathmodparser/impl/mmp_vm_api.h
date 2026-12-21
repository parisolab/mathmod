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

// Parser<T> compatibility facade: construction/copy, Parse, Eval, stack and slot management.
//
// Implementation section of mathmodparser — included by mmp_vm.cc in order; NOT a standalone translation unit (the template machinery
// compiles as ONE unit so cross-section helpers stay inlinable). See the
// README ("Source layout").

#ifndef MMP_VM_API_H
#define MMP_VM_API_H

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

} // namespace mmp

#endif // MMP_VM_API_H
