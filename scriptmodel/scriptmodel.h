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

#ifndef SCRIPTMODEL_H
#define SCRIPTMODEL_H

// ===========================================================================
// ScriptModel — the Qt-free model facade (migration step 3b).
//
// One object that knows everything a frontend needs to know about a loaded
// MathMod script model, WITHOUT any GUI state:
//
//   - the model kind (Iso3D / Param3D / Param3D_C / Param4D / ParIso) and
//     its validity,
//   - registration into a raytracer::RayTracer: the model's constants,
//     sliders (frozen at value), user-defined internal functions and the
//     resolved "Import" built-ins (pariso's InternalFunctions table),
//   - the model's global texture/pigment/noise as ray-tracer shading,
//   - evaluation of the model's expression strings (bounds, domains) with
//     its constants + sliders,
//   - full ray-tracer scene assembly (the old mathmodbridge::buildScene).
//
// Two construction modes:
//   ScriptModel(script, iso, par)  — MASTER-THREAD mode (the Qt app):
//       wraps the viewer's already-built pariso objects; constants,
//       functions and imports come from the pariso master thread (the
//       single source of truth the mesher also uses).
//   ScriptModel::fromJson(script)  — JSON mode (frontends without pariso,
//       e.g. mm_native): parses the script's "Const"/"Funct"/"Import"
//       lists directly (the same "name=expr", ';'-separated format pariso
//       uses) with mathmodparser. Registration only — buildScene requires
//       master-thread mode.
// ===========================================================================

#include "json_parser/nlohmann/json.hpp"
#include "raytracer/raytracer.h"
#include "rtscene/rscene.h"

#include <string>
#include <vector>

class Iso3D;
class Par3D;
class MasterThread;
class IsoMasterThread;
class ParMasterThread;

namespace scriptmodel {

class ScriptModel
{
public:
    ScriptModel();
    // Master-thread mode when iso/par are given (one is used, depending on
    // the model kind); JSON mode when both are null.
    ScriptModel(const nlohmann::json& script, Iso3D* iso, Par3D* par);

    // JSON-mode factory (frontends without pariso).
    static ScriptModel fromJson(const nlohmann::json& script);

    bool valid() const { return m_valid; }
    const std::string& error() const { return m_error; }
    bool isIso() const { return m_isIso; }
    bool isPariso() const { return m_isPariso; }
    bool isComplex() const { return m_isComplex; }
    // The parser variable list for this model kind: "x,y,z,t" (implicit)
    // or "u,v,t" / "u,v,t,Z" (parametric, complex).
    const std::string& funVariableList() const { return m_fvars; }

    MasterThread* masterThread() const { return m_mt; }

    // ---- model -> ray tracer ---------------------------------------------
    // Register the model's constants (pi/ThreadId are the tracer's own),
    // sliders (frozen at their current value), user-defined internal
    // functions and the resolved import built-ins. Call BEFORE adding the
    // surfaces that use them.
    void registerInto(raytracer::RayTracer& rt) const;

    // The model's global texture/pigment/noise as tracer shading (the
    // bridge's block). Master-thread mode only; JSON mode returns the
    // neutral flat default (frontends with their own texture flow, e.g.
    // mm_native's Texture.Colors, do not use it).
    raytracer::Shading globalShading() const;

    // Evaluate one of the model's expression strings (e.g. "-4", "pi/2",
    // "L") with the model's constants and sliders; "pi" is supplied as a
    // variable. Sets ok=false on failure.
    double evalScalar(const std::string& expr, bool& ok) const;

    // Coarse-grid sample of the model's parametric formulas over their
    // evaluated domains — the Qt app's NS-samples-per-axis last-resort
    // bounds path. Frontends without mesh bounds use it for camera
    // framing: the model's functions/constants/sliders are compiled once
    // and linked into per-channel parsers (MPParser::AddFunction).
    // Returns false when the model is implicit or nothing finite was
    // sampled (the caller keeps its fallback box); `out` is only
    // modified when samples land.
    bool sampleParametricBounds(rtscene::Bounds& out, std::string& error,
                                int NS = 48) const;

    // Fill an implicit MESHER's master-thread input strings from the
    // script's Iso3D node — the setup the GUI's field loader performs
    // (arrays ';'-joined with whitespace stripped, componentsNumber =
    // the Fxyz count, Const/Funct flagged when present). The caller then
    // runs IsoMasterThread::ParserIso() + the mesher. Iso3D models only
    // (parametric mesher inputs are a follow-up).
    bool fillIsoMesherInputs(IsoMasterThread& mt, std::string& error) const;

    // The parametric twin: fills a ParMasterThread's inputs from the
    // script's Param3D/Param3D_C/Param4D/Param4D_C node (Fx/Fy/Fz [+Fw],
    // Umin..Vmax, Const/Funct, the 4D/complex flags). The caller then
    // runs parse_expression() + the mesher.
    bool fillParMesherInputs(ParMasterThread& mt, std::string& error) const;

    // Freeze the model's sliders into a mesher master thread (the GUI
    // freezes them at their default Position the same way).
    void fillMesherSliders(MasterThread& mt) const;
    // Fill the per-component mesh grid from the script's "Grid" (implicit:
    // one value per component; parametric: (u,v) pairs).
    void fillMesherGrid(const nlohmann::json& node, MasterThread& mt) const;

    // The script's "Grid" resolution hint for frontends that build ONE
    // mesher at a single resolution: the maximum listed value (the mesher
    // objects size their worker grids from the constructor, and the
    // per-component grid path needs worker sync the headless frontends do
    // not perform). `fallback` when the script has no Grid.
    unsigned mesherGridHint(unsigned fallback) const;
    // Carry the model's resolved "Import" built-ins into the master thread.
    void fillMesherImports(MasterThread& mt) const;

    // The model's CND conditions (IMPLICIT only: mt.Condition + cndnotnull
    // are IsoMasterThread members; the per-component "condition empty"
    // flags go to `cndEmpty` — the GUI fills
    // componentsinfos.ParisoCondition with exactly those).
    void fillMesherCnd(const nlohmann::json& node, IsoMasterThread& mt,
                       std::vector<bool>& cndEmpty) const;

    // The parametric twin (expression_CND + the same per-component
    // "condition empty" flags).
    void fillMesherParCnd(const nlohmann::json& node, ParMasterThread& mt,
                          std::vector<bool>& cndEmpty) const;

    // The per-component CND "condition empty" flags captured by
    // fillIsoMesherInputs (frontends assign them to
    // componentsinfos.ParisoCondition before running the mesher).
    const std::vector<bool>& mesherCndEmpty() const { return m_cndEmpty; }

    // The model's "Vect": the psh()/get() stack-slot count the
    // vectorized evaluations need (vectnotnull -> nbvariables ->
    // AllocateStackMemory). Without it, models whose functions use
    // psh/get evaluate to nothing (empty field -> "no surface").
    void fillMesherVect(const nlohmann::json& node, MasterThread& mt) const;

    // The ENTRY-level "Texture" (Colors + Noise) — the mesher's
    // vertex-color channels (RgbtParser knows the mesher variables:
    // ColorFunctParameters). The GUI feeds the same strings from the
    // entry-level Texture object (LoadTexture). Pigments are not covered
    // yet (gradient-stop format; documented gap).
    void fillMesherTexture(MasterThread& mt) const;

    // The ENTRY-level "Pigment" (gradient-stop colors): flattens
    // Colors[].Color.Vrgba into VRGBT_STR (the GUI's LoadPigment — the
    // VRgbt parse is gated on VRgbtSize % 5 == 0), carries Gradient /
    // Noise verbatim (stripped), and sets VRgbtSize — which sizes the
    // VRgbtParser array in AllocateMasterParsers. Call AFTER
    // fillMesherTexture: the pigment's Noise overrides the texture's,
    // matching the GUI's ShowJsonModel order.
    void fillMesherPigment(MasterThread& mt) const;

    // ---- scene assembly (master-thread mode) ------------------------------
    // The old mathmodbridge::buildScene: surfaces (from the pariso master
    // thread) + rtscene options/materials/bounds + camera + lights.
    // `viewer` carries the GUI's appearance snapshot (rtscene::ViewerState);
    // mesh bounds (when known) take precedence over the JSON domains.
    bool buildScene(raytracer::RayTracer& rt, std::string& error,
                    const rtscene::ViewerState* viewer = nullptr,
                    bool hasMeshBounds = false,
                    const raytracer::Vec3& meshMin = raytracer::Vec3(),
                    const raytracer::Vec3& meshMax = raytracer::Vec3()) const;

private:
    struct Constant { std::string name; double value = 0.0; };
    struct Funct    { std::string name; std::string expr; };
    struct Import   { std::string name; double (*fn)(const double*); unsigned param; };

    void classifyAndFill(const nlohmann::json& script);
    void fillFromMasterThread();
    void fillFromJson(const nlohmann::json& script);

    nlohmann::json m_script;
    Iso3D* m_iso = nullptr;
    Par3D* m_par = nullptr;
    MasterThread* m_mt = nullptr;

    bool m_valid = false;
    std::string m_error;
    bool m_isIso = false;
    bool m_isPariso = false;
    bool m_isComplex = false;
    std::string m_fvars;

    // Normalized registration data — BOTH construction modes fill these,
    // so registerInto() is one code path for every frontend.
    std::vector<Constant> m_consts;    // user constants (pi/ThreadId excluded)
    std::vector<Constant> m_sliders;   // sliders frozen at their value
    std::vector<Funct>    m_functs;    // user-defined internal functions
    std::vector<Import>   m_imports;   // resolved "Import" built-ins
    mutable std::vector<bool> m_cndEmpty;  // CND "empty" flags (fill output)
};

} // namespace scriptmodel

#endif // SCRIPTMODEL_H