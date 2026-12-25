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

#ifndef COLLECTIONVIEW_H
#define COLLECTIONVIEW_H

// ===========================================================================
// collectionview — the GUI-convergence glue between the engine-side
// scriptmodel::Collection (the core reader that owns a loaded collection
// file) and the Qt view-model (jcollection + the widget lists).
//
// THE single implementation of "core entries -> widget structs"; the
// startup flow (Parametersoptions::LoadCollectionModels) and the file-load
// flow (DrawingOptions::PopulateCollection) both call populateModels().
// Also hosts the nlohmann -> QJson bridge the material/texture flows use.
// ===========================================================================

#include "../json_parser/parisodef.h"    // jpar/jiso/jpariso (Qt-free readers)
#include <QJsonArray>
#include <QList>
#include "../scriptmodel/collection.h"   // engine-side reader
#include "../json_parser/nlohmann/json.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

// ===========================================================================
// jcollection — the Qt GUI VIEW-MODEL for a loaded collection (the model /
// texture / pigment / material lists the widgets manage). It lives HERE,
// in the GUI modules: json_parser/parisodef.h (the engine-side readers
// jiso/jpar/jpariso) is deliberately 100% Qt-free, so every frontend can
// link the engine without Qt. The widget-facing QJsonArray members feed
// the texture/material loaders directly; populateModels() maps the
// engine-side scriptmodel::Collection onto these structs.
// ===========================================================================

class jcollection
{
public:
    jcollection();
    ~jcollection();

    QList<jpar> JPar;
    QList<jiso> JIso;
    QList<jpariso> JParIso;
    QJsonArray JTextures;
    QJsonArray JPigments;
    QJsonArray JMaterials;
};

namespace collectionview {

// Map core entries onto the GUI view-model (JIso/JPar/JParIso) and append
// the model names to `lst`, in file order. The entry set, kinds and names
// come from the core — nothing is re-derived here.
void populateModels(jcollection& pariso, const scriptmodel::Collection& core,
                    QStringList& lst);

// The texture/pigment/material combo names (an entry's inner
// "Texture"/"Pigment"/"Material" object's "Name"), in file order, without
// the flow-specific header rows.
void fillAuxLists(const scriptmodel::Collection& core,
                  QStringList& textures, QStringList& pigments,
                  QStringList& materials);

// nlohmann -> QJson bridge (recursive; the engine reads plain nlohmann,
// the widget flows consume QJson).
QJsonObject qobjFromNlohmann(const nlohmann::json& j);
QJsonArray qarrayFromNlohmann(const nlohmann::json& j);
QJsonValue qvalueFromNlohmann(const nlohmann::json& j);

} // namespace collectionview

#endif // COLLECTIONVIEW_H
