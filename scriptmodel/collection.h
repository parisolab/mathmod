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

#ifndef COLLECTION_H
#define COLLECTION_H

// ===========================================================================
// Collection — the Qt-free collection reader (migration step 3c).
//
// A MathMod collection file is JSON:
//   { "MathModels":   [ { "Iso3D": {...} } | { "Param3D": {...} } | ...
//                       | { "ParIso": [ {...}, {...} ] }, ... ],
//     "TexturesList": [ { "Name": ..., "Texture": {...} }, ... ],
//     "MaterialList": [ { "Name": ..., "Material": {...} }, ... ],
//     "PigmentsList": [ { "Name": ..., "Pigment": {...} }, ... ] }
//
// This is the ENGINE-side representation: plain nlohmann data any frontend
// can use (mm_native lists/loads models from it; ScriptModel consumes the
// entries). The GUI's jcollection (json_parser/parisodef.h) stays Qt-typed
// ON PURPOSE — its QJsonArray members feed the widget loaders directly —
// and remains the GUI's view-model; this struct is its engine counterpart,
// not a replacement of it.
// ===========================================================================

#include "json_parser/nlohmann/json.hpp"
#include "scriptmodel/scriptmodel.h"   // for rtscene::ModelKind reuse

#include <string>
#include <vector>

namespace scriptmodel {

struct CollectionEntry
{
    std::string name;        // the model node's Name[0] ("" when absent)
    nlohmann::json script;   // the entry's raw JSON ({"Iso3D": ...} etc.)
    // Kind flags (rtscene::classifyModel on `script`):
    bool isIso = false;
    bool isParametric = false;
    bool isPariso = false;
    bool isComplex = false;
};

class Collection
{
public:
    std::vector<CollectionEntry> models;
    nlohmann::json textures;    // "TexturesList" (array; empty when absent)
    nlohmann::json pigments;    // "PigmentsList"
    nlohmann::json materials;   // "MaterialList"

    // Parse a collection root. Returns false (and sets error()) on a
    // malformed file; unknown/foreign entries are skipped, mirroring the
    // GUI loader's accepted set (Iso3D / Param3D / Param4D / Param3D_C /
    // Param4D_C / ParIso).
    bool loadFromJson(const nlohmann::json& root);
    // Read + parse a collection file.
    bool loadFromFile(const std::string& path);
    // Parse collection JSON from a string (Qt-resource loads etc.).
    bool loadFromString(const std::string& text);

    const std::string& error() const { return m_error; }

    // Exact-name lookup (first entry wins, matching the GUI's list order).
    const CollectionEntry* findModel(const std::string& name) const;

    // Material-preset lookup for the ray tracer's "RayTrace"."Material"
    // flow: case-insensitive, trimmed name against each MaterialList
    // entry's "Name"; returns the entry's "Material" object (null when
    // not found) — the same value the GUI's flow passes to the tracer.
    const nlohmann::json& findMaterial(const std::string& name) const;

private:
    std::string m_error;
};

} // namespace scriptmodel

#endif // COLLECTION_H