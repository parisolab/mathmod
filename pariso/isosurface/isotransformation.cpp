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
 *   51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA            *
 ***************************************************************************/
#include "isotransformation.h"

void IsoTransformation::Twist()
{
    scalex = scaley = scalez=1;
    twistx = twisty = twistz = 0;
    translx = transly = translz=1;
}
std::string IsoTransformation::Twistx(const std::string& ImplicitFunction)
{
    return ImplicitFunction;
}
std::string IsoTransformation::Twisty(const std::string& ImplicitFunction)
{
    return ImplicitFunction;
}
std::string IsoTransformation::Twistz(const std::string& ImplicitFunction)
{
    return ImplicitFunction;
}
