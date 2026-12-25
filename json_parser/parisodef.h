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

// NOTE (Qt-containment): the Qt-typed GUI view-model (jcollection — the
// model/texture/pigment/material lists the widgets manage) LIVES IN THE
// GUI: ui_modules/collectionview.h. This header is 100% Qt-free, so the
// whole engine side (parser, pariso, raytracer, rtscene, scriptmodel,
// collection) can be linked into any frontend without Qt.
#endif // PARISODEF_H
