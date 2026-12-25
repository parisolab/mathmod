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

// Collection — Qt-free collection reader (step 3c). See collection.h.

#include "scriptmodel/collection.h"
#include "rtscene/rscene.h"

#include <cctype>
#include <fstream>

namespace scriptmodel {

using rtscene::jarr;
using rtscene::jobj;

// Lenient first-name extraction (scripts sometimes store numbers).
static std::string firstName(const nlohmann::json& node)
{
    for (const nlohmann::json& v : jarr(node, "Name"))
    {
        if (v.is_string()) return v.get<std::string>();
        if (v.is_number()) return std::to_string(v.get<double>());
    }
    return std::string();
}

bool Collection::loadFromJson(const nlohmann::json& root)
{
    models.clear();
    textures = nlohmann::json::array();
    pigments = nlohmann::json::array();
    materials = nlohmann::json::array();

    if (!root.is_object())
    { m_error = "collection: root is not a JSON object"; return false; }
    if (!root.contains("MathModels") || !root["MathModels"].is_array())
    { m_error = "collection: missing \"MathModels\" array"; return false; }

    for (const nlohmann::json& entry : root["MathModels"])
    {
        if (!entry.is_object())
            continue;
        // The accepted model keys — the GUI loader's set, in its order.
        const char* keys[] = {"Iso3D", "Param3D", "Param4D",
                              "Param3D_C", "Param4D_C"};
        bool recognized = false;
        for (const char* key : keys)
            if (entry.contains(key) && entry[key].is_object())
            { recognized = true; break; }
        if (!recognized && entry.contains("ParIso") && entry["ParIso"].is_array())
            recognized = true;
        if (!recognized)
            continue;   // foreign entry: skipped (the GUI does the same)

        CollectionEntry ce;
        ce.script = entry;
        const rtscene::ModelKind kind = rtscene::classifyModel(entry);
        ce.isIso = kind.iso;
        ce.isParametric = kind.parametric;
        ce.isPariso = kind.pariso;
        ce.isComplex = kind.complexSurface;
        // The name lives on the model node(s).
        if (ce.isIso)                       ce.name = firstName(entry["Iso3D"]);
        else if (ce.isPariso)
        {
            // The GUI lists ParIso entries under the ENTRY-level "Name" —
            // a STRING here (the GUI form; model nodes use arrays), with
            // sub-part names only as fallback.
            if (entry.contains("Name") && entry["Name"].is_string())
                ce.name = entry["Name"].get<std::string>();
            else
                ce.name = firstName(entry);
            if (ce.name.empty())
                for (const nlohmann::json& part : entry["ParIso"])
                {
                    if (!part.is_object())
                        continue;
                    ce.name = firstName(part.contains("Param3D") ? part["Param3D"]
                              : part.contains("Param3D_C") ? part["Param3D_C"]
                              : part.contains("Param4D_C") ? part["Param4D_C"]
                              : part.contains("Iso3D") ? part["Iso3D"]
                              : part);
                    if (!ce.name.empty())
                        break;
                }
        }
        else if (entry.contains("Param3D")   && entry["Param3D"].is_object())
            ce.name = firstName(entry["Param3D"]);
        else if (entry.contains("Param4D")   && entry["Param4D"].is_object())
            ce.name = firstName(entry["Param4D"]);
        else if (entry.contains("Param3D_C") && entry["Param3D_C"].is_object())
            ce.name = firstName(entry["Param3D_C"]);
        else if (entry.contains("Param4D_C") && entry["Param4D_C"].is_object())
            ce.name = firstName(entry["Param4D_C"]);
        models.push_back(std::move(ce));
    }

    // The auxiliary lists are carried through verbatim (the frontend reads
    // them with the same lenient getters as everywhere else).
    if (root.contains("TexturesList") && root["TexturesList"].is_array())
        textures = root["TexturesList"];
    if (root.contains("PigmentsList") && root["PigmentsList"].is_array())
        pigments = root["PigmentsList"];
    if (root.contains("MaterialList") && root["MaterialList"].is_array())
        materials = root["MaterialList"];
    return true;
}

bool Collection::loadFromFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    { m_error = "collection: cannot read " + path; return false; }
    nlohmann::json root;
    try
    {
        root = nlohmann::json::parse(f);
    }
    catch (const std::exception& e)
    {
        m_error = std::string("collection: JSON error in ") + path + ": " + e.what();
        return false;
    }
    return loadFromJson(root);
}

bool Collection::loadFromString(const std::string& text)
{
    nlohmann::json root;
    try
    {
        root = nlohmann::json::parse(text);
    }
    catch (const std::exception& e)
    {
        m_error = std::string("collection: JSON error: ") + e.what();
        return false;
    }
    return loadFromJson(root);
}

const CollectionEntry* Collection::findModel(const std::string& name) const
{
    for (const CollectionEntry& e : models)
        if (e.name == name)
            return &e;
    return nullptr;
}

const nlohmann::json& Collection::findMaterial(const std::string& name) const
{
    static const nlohmann::json kNull = nlohmann::json();
    auto trimmedLower = [](std::string s) {
        size_t a = 0, b = s.size();
        while (a < b && std::isspace((unsigned char)s[a])) ++a;
        while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
        s = s.substr(a, b - a);
        for (auto& c : s) c = (char)std::tolower((unsigned char)c);
        return s;
    };
    const std::string want = trimmedLower(name);
    if (!materials.is_array())
        return kNull;
    for (const nlohmann::json& entry : materials)
    {
        const std::string n = trimmedLower(rtscene::jstr(entry, "Name"));
        if (n == want && entry.contains("Material") && entry["Material"].is_object())
            return entry["Material"];
    }
    return kNull;
}

} // namespace scriptmodel