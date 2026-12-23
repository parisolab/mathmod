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

// Lenient string getter: scripts sometimes write numeric fields (e.g.
// "Umin": [1]); nlohmann's get<std::string>() throws on a number.
static std::string jgetstr(const nlohmann::json& v)
{
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return std::to_string(v.get<double>());
    return std::string();
}

jiso::jiso() {}
jiso::~jiso() {}
void jiso::read(const nlohmann::json &jason)
{
    if (jason.contains("Name") && jason["Name"].is_array())
    {
        for (const auto& v : jason["Name"])
            Name.push_back(jgetstr(v));
    }
    if (jason.contains("Const") && jason["Const"].is_array())
    {
        for (const auto& v : jason["Const"])
            Csts.push_back(jgetstr(v));
    }
    if (jason.contains("Funct") && jason["Funct"].is_array())
    {
        for (const auto& v : jason["Funct"])
            Funct.push_back(jgetstr(v));
    }
    if (jason.contains("Grid") && jason["Grid"].is_array())
    {
        for (const auto& v : jason["Grid"])
            Grid.push_back(jgetstr(v));
    }
    if (jason.contains("Xmin") && jason["Xmin"].is_array())
    {
        for (const auto& v : jason["Xmin"])
            Xmin.push_back(jgetstr(v));
    }
    if (jason.contains("Xmax") && jason["Xmax"].is_array())
    {
        for (const auto& v : jason["Xmax"])
            Xmax.push_back(jgetstr(v));
    }
    if (jason.contains("Ymin") && jason["Ymin"].is_array())
    {
        for (const auto& v : jason["Ymin"])
            Ymin.push_back(jgetstr(v));
    }
    if (jason.contains("Ymax") && jason["Ymax"].is_array())
    {
        for (const auto& v : jason["Ymax"])
            Ymax.push_back(jgetstr(v));
    }
    if (jason.contains("Zmin") && jason["Zmin"].is_array())
    {
        for (const auto& v : jason["Zmin"])
            Zmin.push_back(jgetstr(v));
    }
    if (jason.contains("Zmax") && jason["Zmax"].is_array())
    {
        for (const auto& v : jason["Zmax"])
            Zmax.push_back(jgetstr(v));
    }
    if (jason.contains("Component") && jason["Component"].is_array())
    {
        for (const auto& v : jason["Component"])
            Component.push_back(jgetstr(v));
    }
    if (jason.contains("Fxyz") && jason["Fxyz"].is_array())
    {
        for (const auto& v : jason["Fxyz"])
            Fxyz.push_back(jgetstr(v));
    }
    if (jason.contains("Cnd") && jason["Cnd"].is_array())
    {
        for (const auto& v : jason["Cnd"])
            Cnd.push_back(jgetstr(v));
    }
}
