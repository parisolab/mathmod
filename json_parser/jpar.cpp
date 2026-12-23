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

#include "jpar.h"

jpar::jpar() {}
jpar::~jpar() {}
void jpar::read(const QJsonObject &jason)
{
    QJsonArray array;
    if (jason["Name"].isArray())
    {
        array = jason["Name"].toArray();
        for (int i = 0; i < array.size(); i++)
            Name.push_back(array[i].toString().toStdString());
    }
    if (jason["Const"].isArray())
    {
        array = jason["Const"].toArray();
        for (int i = 0; i < array.size(); i++)
            Csts.push_back(array[i].toString().toStdString());
    }
    if (jason["Funct"].isArray())
    {
        array = jason["Funct"].toArray();
        for (int i = 0; i < array.size(); i++)
            Funct.push_back(array[i].toString().toStdString());
    }
    if (jason["Grid"].isArray())
    {
        array = jason["Grid"].toArray();
        for (int i = 0; i < array.size(); i++)
            Grid.push_back(array[i].toString().toStdString());
    }
    if (jason["Umin"].isArray())
    {
        array = jason["Umin"].toArray();
        for (int i = 0; i < array.size(); i++)
            Umin.push_back(array[i].toString().toStdString());
    }
    if (jason["Umax"].isArray())
    {
        array = jason["Umax"].toArray();
        for (int i = 0; i < array.size(); i++)
            Umax.push_back(array[i].toString().toStdString());
    }
    if (jason["Vmin"].isArray())
    {
        array = jason["Vmin"].toArray();
        for (int i = 0; i < array.size(); i++)
            Vmin.push_back(array[i].toString().toStdString());
    }
    if (jason["Vmax"].isArray())
    {
        array = jason["Vmax"].toArray();
        for (int i = 0; i < array.size(); i++)
            Vmax.push_back(array[i].toString().toStdString());
    }
    if (jason["Component"].isArray())
    {
        array = jason["Component"].toArray();
        for (int i = 0; i < array.size(); i++)
            Component.push_back(array[i].toString().toStdString());
    }
    if (jason["Fx"].isArray())
    {
        array = jason["Fx"].toArray();
        for (int i = 0; i < array.size(); i++)
            Fx.push_back(array[i].toString().toStdString());
    }
    if (jason["Fy"].isArray())
    {
        array = jason["Fy"].toArray();
        for (int i = 0; i < array.size(); i++)
            Fy.push_back(array[i].toString().toStdString());
    }
    if (jason["Fz"].isArray())
    {
        array = jason["Fz"].toArray();
        for (int i = 0; i < array.size(); i++)
            Fz.push_back(array[i].toString().toStdString());
    }
}
