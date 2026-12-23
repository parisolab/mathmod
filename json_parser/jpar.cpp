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

// Lenient string getter: scripts sometimes write numeric fields (e.g.
// "Umin": [1]); nlohmann's get<std::string>() throws on a number.
static std::string jgetstr(const nlohmann::json& v)
{
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return std::to_string(v.get<double>());
    return std::string();
}

jpar::jpar() {}
jpar::~jpar() {}
void jpar::read(const nlohmann::json &jason)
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
    if (jason.contains("Umin") && jason["Umin"].is_array())
    {
        for (const auto& v : jason["Umin"])
            Umin.push_back(jgetstr(v));
    }
    if (jason.contains("Umax") && jason["Umax"].is_array())
    {
        for (const auto& v : jason["Umax"])
            Umax.push_back(jgetstr(v));
    }
    if (jason.contains("Vmin") && jason["Vmin"].is_array())
    {
        for (const auto& v : jason["Vmin"])
            Vmin.push_back(jgetstr(v));
    }
    if (jason.contains("Vmax") && jason["Vmax"].is_array())
    {
        for (const auto& v : jason["Vmax"])
            Vmax.push_back(jgetstr(v));
    }
    if (jason.contains("Component") && jason["Component"].is_array())
    {
        for (const auto& v : jason["Component"])
            Component.push_back(jgetstr(v));
    }
    if (jason.contains("Fx") && jason["Fx"].is_array())
    {
        for (const auto& v : jason["Fx"])
            Fx.push_back(jgetstr(v));
    }
    if (jason.contains("Fy") && jason["Fy"].is_array())
    {
        for (const auto& v : jason["Fy"])
            Fy.push_back(jgetstr(v));
    }
    if (jason.contains("Fz") && jason["Fz"].is_array())
    {
        for (const auto& v : jason["Fz"])
            Fz.push_back(jgetstr(v));
    }
}
