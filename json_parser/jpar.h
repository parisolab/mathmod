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
#ifndef JPAR_H
#define JPAR_H

#include <QJsonArray>
#include <QJsonObject>
#include <string>
#include <vector>
#include <math.h>
#include <stdlib.h>

class jpar
{
public:
    jpar();
    ~jpar();
    void read(const QJsonObject &json);

public:
    std::vector<std::string> Name;
    std::vector<std::string> Csts;
    std::vector<std::string> Funct;
    std::vector<std::string> Grid;
    std::vector<std::string> Fx;
    std::vector<std::string> Fy;
    std::vector<std::string> Fz;
    std::vector<std::string> Fw;
    std::vector<std::string> Umin;
    std::vector<std::string> Umax;
    std::vector<std::string> Vmin;
    std::vector<std::string> Vmax;
    std::vector<std::string> Component;
};

#endif // JPAR_H
