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
#ifndef PARISODEF_H
#define PARISODEF_H

#include <string>
#include <vector>

#include <QJsonArray>
#include <QList>

#include "jiso.h"
#include "jpar.h"

class jpariso
{
public:
    jpariso();
    ~jpariso();

    jpar JPar;
    jiso JIso;
public:
    std::string Name;
    int Nbcomponent;
    int index;
};

// GUI-side collection (the model/texture/pigment/material lists managed by
// the script editor). The jcollection struct itself is Qt-typed ON PURPOSE:
// its QJsonArray members feed the GUI's texture/material loaders directly.
// The engine-facing structs above (jiso/jpar/jpariso) are Qt-free.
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

#endif // PARISODEF_H
