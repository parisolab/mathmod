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
#include "parisoobject.h"


std::vector<uint> ParisoObject::IndexPolyTabVector;
std::vector<float> ParisoObject::NormVertexTabVector;
std::vector<uint> ParisoObject::IndexPolyTabMinVector;
std::vector<uint> ParisoObject::IndexPolyTabMinVector2;

ParThickness::ParThickness(){}
ParThickness::~ParThickness(){}
// Lenient JSON accessors: the Operations JSON is built by the GUI's
// Equation generator, which appends scale/flag values as STRINGS (e.g.
// "1.5", "true"). Qt's QJsonValue::toDouble/toBool tolerated that silently;
// nlohmann's get<T>() throws on a type mismatch — these helpers restore
// the tolerant behaviour (and parse numeric strings properly, which the
// old QJson path did not).
namespace {
double jnum(const nlohmann::json& j, size_t i)
{
    if (i >= j.size()) return 0.0;
    const nlohmann::json& v = j[i];
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) return std::strtod(v.get<std::string>().c_str(), nullptr);
    return 0.0;
}
bool jbool(const nlohmann::json& j, size_t i)
{
    if (i >= j.size()) return false;
    const nlohmann::json& v = j[i];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number())  return v.get<int>() != 0;
    if (v.is_string())
    {
        const std::string t = v.get<std::string>();
        return t == "true" || t == "1";
    }
    return false;
}
std::string jstr(const nlohmann::json& j, size_t i)
{
    if (i >= j.size()) return std::string();
    const nlohmann::json& v = j[i];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return std::to_string(v.get<double>());
    return std::string();
}
} // namespace

void ParThickness::loadOperation(const nlohmann::json& ptr)
{
    OpType                 = jstr(ptr, 0);
    OriginalSurf           = jbool(ptr, 1);
    UpperSurf              = jbool(ptr, 2);
    BoumdarySurfs          = jbool(ptr, 3);
    ThExpression           = jstr(ptr, 4);
};
ParScal::ParScal(){};
ParScal::~ParScal(){};
void ParScal::loadOperation(const nlohmann::json& ptr)
{
    OpType                 = jstr(ptr, 0);
    Scx                    = float(jnum(ptr, 1));
    Scy                    = float(jnum(ptr, 2));
    Scz                    = float(jnum(ptr, 3));
};


IsoThickness::IsoThickness(){}
IsoThickness::~IsoThickness(){}
void IsoThickness::loadOperation(const nlohmann::json&)
{
}
IsoScal::IsoScal(){}
IsoScal::~IsoScal(){}
void IsoScal::loadOperation(const nlohmann::json&)
{
}


MasterThread::MasterThread() {}
MasterThread::~MasterThread() {}
void MasterThread::clearTextureInfos()
{
    RGBT_STR = VRGBT_STR = GRADIENT_STR = NOISE_STR="";
}

WorkerThread::WorkerThread() {}
WorkerThread::~WorkerThread() {}
uint WorkerThread::count_comma(const std::string s)
{
    uint count = 0, size=0;
    size=s.size();
    for (uint i = 0; i < size; i++)
        if (s[i] == ',') count++;
    return count;
}
ParisoObject::ParisoObject() {}
ParisoObject::~ParisoObject() {}
uint ParisoObject::CNDtoUse(uint index, struct ComponentInfos *components)
{
    uint idx = 0;
    for (uint i = 0; i < components->NbComponentsType.size() - 1; i++)
        idx += components->NbComponentsType[i];
    for (uint fctnb = 0;
            fctnb < (components->NbComponentsType[components->NbComponentsType.size() - 1]);
            fctnb++)
        if (index <= components->ParisoVertex[2 * (fctnb + idx) + 1] &&
                index >= components->ParisoVertex[2 * (fctnb + idx)])
            return fctnb;
    return 30;
}
void ParisoObject::clear(struct ComponentInfos *cp)
{
    cp->ParisoTriangle.clear();
    cp->ParisoVertex.clear();
    cp->NbComponentsType.clear();
    cp->ThereisCND.clear();
    cp->ParisoCondition.clear();
    cp->hsv.clear();
    cp->ShowParIsoCmp.clear();
    cp->ThereisRGBA.clear();
    cp->NbTrianglesVerifyCND.clear();
    cp->NbTrianglesNoCND.clear();
    cp->NbTrianglesNotVerifyCND.clear();
    cp->NbTrianglesBorderCND.clear();
    cp->NbTrianglesNoCND_perComp.clear();
    cp->NbTrianglesVerifyCND_perComp.clear();
    cp->NbTrianglesNotVerifyCND_perComp.clear();
    cp->ParisoCurrentComponentIndex = 0;
    cp->ParisoNbComponents = 0;
    cp->Interleave = true;
    cp->pariso = false;
    cp->updateviewer = false;
}
