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

#include "jiso.h"

jiso::jiso() {}
jiso::~jiso() {}
void jiso::read(const QJsonObject &jason)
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
    if (jason["Xmin"].isArray())
    {
        array = jason["Xmin"].toArray();
        for (int i = 0; i < array.size(); i++)
            Xmin.push_back(array[i].toString().toStdString());
    }
    if (jason["Xmax"].isArray())
    {
        array = jason["Xmax"].toArray();
        for (int i = 0; i < array.size(); i++)
            Xmax.push_back(array[i].toString().toStdString());
    }
    if (jason["Ymin"].isArray())
    {
        array = jason["Ymin"].toArray();
        for (int i = 0; i < array.size(); i++)
            Ymin.push_back(array[i].toString().toStdString());
    }
    if (jason["Ymax"].isArray())
    {
        array = jason["Ymax"].toArray();
        for (int i = 0; i < array.size(); i++)
            Ymax.push_back(array[i].toString().toStdString());
    }
    if (jason["Zmin"].isArray())
    {
        array = jason["Zmin"].toArray();
        for (int i = 0; i < array.size(); i++)
            Zmin.push_back(array[i].toString().toStdString());
    }
    if (jason["Zmax"].isArray())
    {
        array = jason["Zmax"].toArray();
        for (int i = 0; i < array.size(); i++)
            Zmax.push_back(array[i].toString().toStdString());
    }
    if (jason["Component"].isArray())
    {
        array = jason["Component"].toArray();
        for (int i = 0; i < array.size(); i++)
            Component.push_back(array[i].toString().toStdString());
    }
    if (jason["Fxyz"].isArray())
    {
        array = jason["Fxyz"].toArray();
        for (int i = 0; i < array.size(); i++)
            Fxyz.push_back(array[i].toString().toStdString());
    }
    if (jason["Cnd"].isArray())
    {
        array = jason["Cnd"].toArray();
        for (int i = 0; i < array.size(); i++)
            Cnd.push_back(array[i].toString().toStdString());
    }
}
