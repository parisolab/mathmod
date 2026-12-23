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

#ifndef RAYTRACERBRIDGE_H
#define RAYTRACERBRIDGE_H

#include <QJsonObject>
#include <QVector3D>
#include <QString>

class Iso3D;
class Par3D;
class MathMod;
#include "../raytracer/raytracer.h"

namespace raytracer { class RayTracer; }

/***************************************************************************
 *  Bridge between a loaded MathMod model and the standalone ray tracer.
 *
 *  It reads the current model definition (the same JSON the viewer holds),
 *  pulls the expressions, constants, sliders, user-defined internal
 *  functions, colors (texture / pigment / noise) and the CND clipping
 *  conditions out of the model's master thread, and feeds them to a
 *  raytracer::RayTracer so the model can be re-rendered directly from its
 *  mathematical functions (no mesh involved). A camera and a light are
 *  placed automatically from the model's bounding volume.
 ***************************************************************************/
namespace mathmodbridge {

// Build a ray-tracer scene (surfaces + shading + camera + light) from the
// current MathMod model. `modelJson` is RootObjet.CurrentJsonObject; `iso`
// and `par` are the viewer's implicit/parametric objects (one is used,
// depending on the model type). When the viewer's mesh bounds are known
// (hasMeshBounds), they take precedence over the JSON Xmin..Zmax bounds for
// the bounding spheres: they are the real surface extent in model space, so
// the scan step stays fine even when the JSON bounds are missing, too large
// or fail to evaluate. `viewer` (optional) supplies the per-component
// shading the viewer applies: image-as-texture, per-component procedural
// texture/pigment slots, and component colors — with the same precedence
// (image > component slot > global texture > global pigment > component
// color). Returns true on success; on failure returns false and
// sets `error` to a user-readable reason.
bool buildScene(const QJsonObject& modelJson, Iso3D* iso, Par3D* par,
                raytracer::RayTracer& rt, QString& error,
                bool hasMeshBounds = false,
                const raytracer::Vec3& meshMin = raytracer::Vec3(),
                const raytracer::Vec3& meshMax = raytracer::Vec3(),
                MathMod* viewer = nullptr);

} // namespace mathmodbridge

#endif // RAYTRACERBRIDGE_H