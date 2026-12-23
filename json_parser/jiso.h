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
#ifndef JISO_H
#define JISO_H

#include <QJsonArray>
#include <QJsonObject>
#include <string>
#include <vector>
#include <math.h>
#include <stdlib.h>

class jiso
{
public:
    jiso();
    ~jiso();
    void read(const QJsonObject &);

public:
    std::vector<std::string> Name;
    std::vector<std::string> Csts;
    std::vector<std::string> Funct;
    std::vector<std::string> Grid;
    std::vector<std::string> Fxyz;
    std::vector<std::string> Xmin;
    std::vector<std::string> Xmax;
    std::vector<std::string> Ymin;
    std::vector<std::string> Ymax;
    std::vector<std::string> Zmin;
    std::vector<std::string> Zmax;
    std::vector<std::string> Cnd;
    std::vector<std::string> Component;
};

#endif // JISO_H
