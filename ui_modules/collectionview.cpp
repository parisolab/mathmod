/***************************************************************************
 *   Copyright (C) 2027 by Abderrahman Taha                                *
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
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA          *
 ***************************************************************************/

// collectionview — GUI-convergence glue. See collectionview.h.

#include "collectionview.h"

jcollection::jcollection() {}
jcollection::~jcollection() {}

namespace collectionview {

using namespace scriptmodel;

// The model node's Name[0] (scripts sometimes store numbers).
static QString modelNameOf(const nlohmann::json& node)
{
    if (node.is_object() && node.contains("Name") && node["Name"].is_array()
        && node["Name"].size() > 0)
    {
        const nlohmann::json& v = node["Name"][0];
        if (v.is_string()) return QString::fromStdString(v.get<std::string>());
        if (v.is_number()) return QString::number(v.get<double>());
    }
    return QString();
}

void populateModels(jcollection& pariso, const scriptmodel::Collection& core,
                    QStringList& lst)
{
    for (const CollectionEntry& entry : core.models)
    {
        const nlohmann::json& script = entry.script;
        if (entry.isPariso)
        {
            // The GUI's part set: Param3D / Param3D_C / Param4D_C / Iso3D
            // (no Param4D); the entry-level "Name" titles the list.
            jpariso newjpariso;
            for (const nlohmann::json& part : script["ParIso"])
            {
                if (!part.is_object())
                    continue;
                if (part.contains("Param3D") && part["Param3D"].is_object())
                {
                    jpar j; j.read(part["Param3D"]); newjpariso.JPar = j;
                }
                else if (part.contains("Param3D_C") && part["Param3D_C"].is_object())
                {
                    jpar j; j.read(part["Param3D_C"]); newjpariso.JPar = j;
                }
                else if (part.contains("Param4D_C") && part["Param4D_C"].is_object())
                {
                    jpar j; j.read(part["Param4D_C"]); newjpariso.JPar = j;
                }
                else if (part.contains("Iso3D") && part["Iso3D"].is_object())
                {
                    jiso j; j.read(part["Iso3D"]); newjpariso.JIso = j;
                }
            }
            newjpariso.Name = entry.name;
            lst.append(QString::fromStdString(newjpariso.Name));
            pariso.JParIso.append(newjpariso);
        }
        else if (entry.isIso)
        {
            jiso newjiso;
            newjiso.read(script["Iso3D"]);
            pariso.JIso.append(newjiso);
            lst.append(modelNameOf(script["Iso3D"]));
        }
        else if (entry.isParametric)
        {
            // The GUI's key order: Param3D, Param4D, Param3D_C, Param4D_C.
            static const char* keys[] = {"Param3D", "Param4D",
                                         "Param3D_C", "Param4D_C"};
            for (const char* key : keys)
            {
                if (script.contains(key) && script[key].is_object())
                {
                    jpar newjpar;
                    newjpar.read(script[key]);
                    pariso.JPar.append(newjpar);
                    lst.append(modelNameOf(script[key]));
                    break;
                }
            }
        }
    }
}

// An aux entry's inner object name ("Texture"/"Pigment"/"Material" ->
// "Name"), when present.
static void auxNames(const nlohmann::json& list, const char* key,
                     QStringList& out)
{
    if (!list.is_array())
        return;
    for (const nlohmann::json& entry : list)
    {
        if (!entry.is_object() || !entry.contains(key)
            || !entry[key].is_object())
            continue;
        const nlohmann::json& inner = entry[key];
        if (inner.contains("Name") && inner["Name"].is_string())
            out.append(QString::fromStdString(inner["Name"].get<std::string>()));
    }
}

void fillAuxLists(const scriptmodel::Collection& core,
                  QStringList& textures, QStringList& pigments,
                  QStringList& materials)
{
    auxNames(core.textures, "Texture", textures);
    auxNames(core.pigments, "Pigment", pigments);
    auxNames(core.materials, "Material", materials);
}

// ---- nlohmann -> QJson bridge -------------------------------------------

QJsonValue qvalueFromNlohmann(const nlohmann::json& j)
{
    if (j.is_object())  return QJsonValue(qobjFromNlohmann(j));
    if (j.is_array())   return QJsonValue(qarrayFromNlohmann(j));
    if (j.is_boolean()) return QJsonValue(j.get<bool>());
    if (j.is_number())  return QJsonValue(double(j.get<double>()));
    if (j.is_string())  return QJsonValue(QString::fromStdString(j.get<std::string>()));
    return QJsonValue();
}

QJsonArray qarrayFromNlohmann(const nlohmann::json& j)
{
    QJsonArray a;
    if (j.is_array())
        for (const nlohmann::json& v : j)
            a.append(qvalueFromNlohmann(v));
    return a;
}

QJsonObject qobjFromNlohmann(const nlohmann::json& j)
{
    QJsonObject o;
    if (j.is_object())
        for (auto it = j.begin(); it != j.end(); ++it)
            o.insert(QString::fromStdString(it.key()),
                     qvalueFromNlohmann(it.value()));
    return o;
}

} // namespace collectionview
