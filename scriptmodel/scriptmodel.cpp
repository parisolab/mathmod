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

// ScriptModel — Qt-free model facade (step 3b). The scene-assembly body is
// the old mathmodbridge::buildScene, moved here; the model-registration,
// global-shading and expression-evaluation blocks became members shared by
// both construction modes (master-thread and JSON).

#include "scriptmodel/scriptmodel.h"

#include "../pariso/parisoobject.h"
#include "../pariso/parametric/Model3D.h"
#include "../pariso/isosurface/Iso3D.h"
#include "../pariso/commun.h"   // InternalFuncDefinition + the import table

#include "../rtscene/rscene.h"
#include "../json_parser/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace scriptmodel {

using namespace raytracer;
using namespace rtscene;

static const double kPi = 3.14159265358979323846;

ScriptModel::ScriptModel() {}

ScriptModel::ScriptModel(const nlohmann::json& script, Iso3D* iso, Par3D* par)
{
    m_script = script;
    m_iso = iso;
    m_par = par;
    classifyAndFill(script);
}

ScriptModel ScriptModel::fromJson(const nlohmann::json& script)
{
    return ScriptModel(script, nullptr, nullptr);
}

//============================================================================
// Construction: classification + normalized registration data
//============================================================================

void ScriptModel::classifyAndFill(const nlohmann::json& script)
{
    const ModelKind kind = classifyModel(script);
    m_isIso = kind.iso;
    m_isPariso = kind.pariso;
    m_isComplex = kind.complexSurface;

    if (m_isPariso)
    { m_error = "ParIso (mixed implicit+parametric) models are not supported by the ray tracer yet."; return; }
    if (!m_isIso && !kind.parametric)
    { m_error = "The current model is not a supported Iso3D / Param3D formula."; return; }

    if (m_iso || m_par)
    {
        // ---- master-thread mode (the Qt app) ----
        if (m_isIso)
        {
            if (!m_iso || !m_iso->masterthread) { m_error = "No implicit model is loaded."; return; }
            m_mt = m_iso->masterthread;
        }
        else
        {
            if (!m_par || !m_par->masterthread) { m_error = "No parametric model is loaded."; return; }
            m_mt = m_par->masterthread;
        }
        // Complex parametric models (Param3D_C / Param4D_C): fx/fy/fz and
        // texture formulas are complex; internal functions use "u,v,t,Z".
        if (!m_isIso && m_par && m_par->masterthread
            && (m_par->masterthread->param3d_C || m_par->masterthread->param4d_C))
            m_isComplex = true;
        fillFromMasterThread();
    }
    else
    {
        // ---- JSON mode (frontends without pariso, e.g. mm_native) ----
        fillFromJson(script);
    }
    m_fvars = m_isIso ? "x,y,z,t" : (m_isComplex ? "u,v,t,Z" : "u,v,t");
    m_valid = true;
}

// Master-thread mode: copy the pariso master thread's registration data.
// The master thread is the single source of truth the mesher also uses, so
// the ray tracer and the viewer can never disagree about the model.
void ScriptModel::fillFromMasterThread()
{
    MasterThread* mt = m_mt;
    // ---- constants (skip pi / ThreadId, the tracer provides them) --------
    for (size_t j = 0; j < mt->ConstNames.size() && j < mt->ConstValues.size(); ++j)
    {
        const std::string& nm = mt->ConstNames[j];
        if (nm == "pi" || nm == "ThreadId")
            continue;
        m_consts.push_back({nm, mt->ConstValues[j]});
    }
    // ---- sliders (frozen at their current value) -------------------------
    for (size_t k = 0; k < mt->SliderNames.size() && k < mt->SliderValues.size(); ++k)
        m_sliders.push_back({mt->SliderNames[k], mt->SliderValues[k]});
    // ---- user-defined internal functions (definition order) --------------
    // Recursive eval() helpers are registered like any other function:
    // mathmodparser implements eval() as a built-in (cEval opcode, recursive
    // re-run of the owning parser), and each render thread compiles private
    // parser copies, so the recursion is thread-safe.
    for (unsigned j = 0; j < mt->FunctSize && j < mt->Functs.size()
                   && j < mt->FunctNames.size(); ++j)
    {
        if (mt->Functs[j].empty())
            continue;
        m_functs.push_back({mt->FunctNames[j], mt->Functs[j]});
    }
    // ---- imported internal functions (MathMod built-ins, e.g. NoiseW) ----
    // The GUI already resolved the model's "Import" list against pariso's
    // InternalFunctions table; carry the resolved definitions over.
    for (size_t j = 0; j < mt->ImportedInternalFunctions.size(); ++j)
    {
        const InternalFuncDefinition& def = mt->ImportedInternalFunctions[j];
        m_imports.push_back({def.name, def.ptr, def.param});
    }
}

// JSON mode: parse the script's "Const"/"Funct"/"Import" lists directly.
// The format is pariso's: ';'-separated "name=expr" entries inside the
// model node (Iso3D / Param3D / ...). Constants are evaluated in order
// with the preceding constants + pi (mathmodparser); functions keep the
// model's fixed variable list (the same choice the master-thread path
// makes). Imports match pariso's InternalFunctions table with the GUI's
// semantics (whitespace-stripped exact name, or "All" for everything).
void ScriptModel::fillFromJson(const nlohmann::json& script)
{
    // The model node carries the lists (the node jiso/jpar read).
    static const nlohmann::json kEmptyNode = nlohmann::json::object();
    const nlohmann::json* node = &kEmptyNode;
    for (const char* key : {"Iso3D", "Param3D", "Param3D_C", "Param4D", "Param4D_C"})
        if (script.is_object() && script.contains(key) && script[key].is_object())
        { node = &script[key]; break; }

    auto stripWs = [](const std::string& s) {
        std::string o;
        for (char c : s)
            if (c != '\n' && c != '\t' && c != ' ' && c != '\r') o += c;
        return o;
    };

    // ---- constants: "name=expr", evaluated sequentially ------------------
    {
        MPParser p;
        std::string all;
        for (const nlohmann::json& v : jarr(*node, "Const"))
            if (v.is_string()) { all += v.get<std::string>(); all += ";"; }
        while (!all.empty())
        {
            const size_t semi = all.find(';');
            const std::string entry = semi == std::string::npos
                                      ? all : all.substr(0, semi);
            all = semi == std::string::npos ? "" : all.substr(semi + 1);
            const size_t eq = entry.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string name = trim(entry.substr(0, eq));
            const std::string expr = entry.substr(eq + 1);
            if (name.empty() || name == "pi" || name == "ThreadId")
                continue;
            if (p.Parse(expr, "pi") >= 0)
                continue;   // unparseable constant: dropped
            double vals[1] = {kPi};
            const double v = p.Eval(vals);
            if (!std::isfinite(v))
                continue;
            m_consts.push_back({name, v});
            p.AddConstant(name, v);   // later constants may reference it
        }
    }
    // ---- functions: "name=expr" ------------------------------------------
    {
        std::string all;
        for (const nlohmann::json& v : jarr(*node, "Funct"))
            if (v.is_string()) { all += v.get<std::string>(); all += ";"; }
        while (!all.empty())
        {
            const size_t semi = all.find(';');
            const std::string entry = semi == std::string::npos
                                      ? all : all.substr(0, semi);
            all = semi == std::string::npos ? "" : all.substr(semi + 1);
            const size_t eq = entry.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string name = trim(entry.substr(0, eq));
            const std::string expr = entry.substr(eq + 1);
            if (name.empty() || expr.empty())
                continue;
            m_functs.push_back({name, expr});
        }
    }
    // ---- sliders: frozen at their default position ------------------------
    // "Sliders" carries parallel Name/Position arrays (Position = the
    // slider's initial value — the value the GUI freezes into the tracer;
    // a frontend without GUI state has no "current" position, so the
    // default IS the value). The node may live at the entry level (next
    // to the model) or inside the model node.
    {
        const nlohmann::json* sliders = nullptr;
        if (script.is_object() && script.contains("Sliders"))
            sliders = &script["Sliders"];
        else if (node->contains("Sliders"))
            sliders = &(*node)["Sliders"];
        if (sliders && sliders->is_object())
        {
            const std::vector<nlohmann::json> names = sliders->contains("Name")
                && (*sliders)["Name"].is_array() ? (*sliders)["Name"].get<std::vector<nlohmann::json>>()
                : std::vector<nlohmann::json>();
            const std::vector<nlohmann::json> pos = sliders->contains("Position")
                && (*sliders)["Position"].is_array() ? (*sliders)["Position"].get<std::vector<nlohmann::json>>()
                : std::vector<nlohmann::json>();
            const size_t n = std::min(names.size(), pos.size());
            for (size_t i = 0; i < n; ++i)
            {
                std::string nm;
                if (names[i].is_string()) nm = names[i].get<std::string>();
                else if (names[i].is_number()) nm = std::to_string(names[i].get<double>());
                double v = 0.0;
                if (pos[i].is_string())
                {
                    char* end = nullptr;
                    v = std::strtod(pos[i].get<std::string>().c_str(), &end);
                    if (!end || end == pos[i].get<std::string>().c_str()) continue;
                }
                else if (pos[i].is_number()) v = pos[i].get<double>();
                else continue;
                if (nm.empty() || nm == "pi" || nm == "ThreadId")
                    continue;
                m_sliders.push_back({nm, v});
            }
        }
    }
    // ---- imports: resolved against pariso's InternalFunctions table ------
    for (const nlohmann::json& v : jarr(*node, "Import"))
    {
        if (!v.is_string())
            continue;
        const std::string key = stripWs(v.get<std::string>());
        if (key.empty())
            continue;
        if (key == "All")
        {
            for (const InternalFuncDefinition& def : InternalFunctions)
                m_imports.push_back({def.name, def.ptr, def.param});
            continue;
        }
        for (const InternalFuncDefinition& def : InternalFunctions)
            if (key == def.name)
            {
                m_imports.push_back({def.name, def.ptr, def.param});
                break;
            }
        // unknown names are silently skipped (the GUI's behaviour)
    }
}

//============================================================================
// Model -> ray tracer
//============================================================================

void ScriptModel::registerInto(raytracer::RayTracer& rt) const
{
    for (const Constant& c : m_consts)
        rt.addConstant(c.name, c.value);
    for (const Constant& s : m_sliders)
        rt.addConstant(s.name, s.value);
    for (const Funct& f : m_functs)
    {
        if (m_isComplex)
            rt.addInternalFunctionC(f.name, f.expr);
        else
            rt.addInternalFunction(f.name, m_fvars, f.expr);
    }
    for (const Import& im : m_imports)
        rt.addInternalFunctionPtr(im.name, im.fn, im.param);
}

Shading ScriptModel::globalShading() const
{
    Shading shading;
    shading.flatColor = Rgba{0.72, 0.74, 0.78, 1.0};
    MasterThread* mt = m_mt;
    if (!mt)
        return shading;   // JSON mode: the caller has its own texture flow
    if (mt->RgbtSize >= 3 && mt->Rgbts.size() >= 3)
    {
        shading.mode = Shading::Texture;
        for (unsigned c = 0; c < mt->RgbtSize && c < mt->Rgbts.size() && c < 4; ++c)
            if (!mt->Rgbts[c].empty())
                shading.texture.push_back(mt->Rgbts[c]);
    }
    else if (mt->VRgbtSize > 0 && mt->VRgbts.size() >= 5 && !mt->GRADIENT_STR.empty())
    {
        shading.mode = Shading::Pigment;
        shading.gradient = mt->GRADIENT_STR;
        for (size_t c = 0; c < mt->VRgbts.size(); ++c)
            shading.stops.push_back(mt->VRgbts[c]);
    }
    // HSV detection mirrors DrawingOptions::LoadTexture ("H=" in the joined
    // texture string) and is computed from the CURRENT model — the viewer's
    // componentsinfos.hsv vector accumulates across loads and would leak
    // the HSV flag to models without HSV textures.
    if (!mt->RGBT_STR.empty() && mt->RGBT_STR.find("H=") != std::string::npos)
        shading.hsv = true;
    if (!mt->NOISE_STR.empty())
        shading.noise = mt->NOISE_STR;
    return shading;
}

double ScriptModel::evalScalar(const std::string& expr, bool& ok) const
{
    ok = false;
    if (expr.empty())
        return 0.0;
    // Fast path: a plain number.
    {
        const char* c = expr.c_str();
        char* end = nullptr;
        double v = std::strtod(c, &end);
        if (end && end != c && *end == '\0') { ok = true; return v; }
    }
    MPParser p;
    for (const Constant& cst : m_consts)
        if (cst.name != "pi")
            p.AddConstant(cst.name, cst.value);
    for (const Constant& s : m_sliders)
        p.AddConstant(s.name, s.value);
    p.Parse(expr, "pi");
    if (p.GetParseErrorType() != mmp::FP_NO_ERROR)
        return 0.0;
    double vals[1] = {kPi};
    double v = p.Eval(vals);
    if (!std::isfinite(v))
        return 0.0;
    ok = true;
    return v;
}

//============================================================================
// Mesher inputs (pariso master-thread setup)
//============================================================================

// The mesher needs the model's SLIDERS frozen at their default position
// (the GUI freezes them the same way): domain expressions like
// "3/10+umin/100" reference them, and the parsers reject unknown names.
void ScriptModel::fillMesherSliders(MasterThread& mt) const
{
    for (const Constant& sl : m_sliders)
    {
        mt.SliderNames.push_back(sl.name);
        mt.SliderValues.push_back(sl.value);
    }
    mt.Nb_Sliders = uint(mt.SliderNames.size());
}

// The GUI's ObjArrayToString: ';'-joined, whitespace/newlines/tabs
// stripped, no trailing separator.
static std::string joinedArray(const nlohmann::json& node, const char* key)
{
    std::string out;
    const nlohmann::json& arr = jarr(node, key);
    for (size_t i = 0; i < arr.size(); ++i)
    {
        std::string s;
        if (arr[i].is_string()) s = arr[i].get<std::string>();
        else if (arr[i].is_number()) s = std::to_string(arr[i].get<double>());
        for (char c : s)
            if (c != '\n' && c != '\t' && c != ' ') out += c;
        if (i + 1 < arr.size()) out += ";";
    }
    return out;
}

void ScriptModel::fillMesherCnd(const nlohmann::json& node, IsoMasterThread& mt,
                                std::vector<bool>& cndEmpty) const
{
    // The GUI's ISO_CND case: the joined Cnd expressions become
    // mt.Condition (cndnotnull gates the parse), and each component's
    // "condition is empty after stripping" flag goes to
    // componentsinfos.ParisoCondition (CNDCalculation skips clipping for
    // those components).
    const nlohmann::json& arr = jarr(node, "Cnd");
    if (arr.size() == 0)
        return;
    mt.Condition = joinedArray(node, "Cnd");
    mt.cndnotnull = true;
    for (const nlohmann::json& v : arr)
    {
        std::string s;
        if (v.is_string()) s = v.get<std::string>();
        std::string stripped;
        for (char c : s)
            if (c != ' ' && c != '\n' && c != '\t') stripped += c;
        cndEmpty.push_back(stripped.empty());
    }
}

void ScriptModel::fillMesherParCnd(const nlohmann::json& node,
                                   ParMasterThread& mt,
                                   std::vector<bool>& cndEmpty) const
{
    // The GUI's PAR_CND case: the joined Cnd expressions become
    // mt.expression_CND (cndnotnull gates HowManyParamSurface type 8 +
    // the ParamBuild clipping path), and each component's "condition
    // empty after stripping" flag goes to componentsinfos.ParisoCondition.
    const nlohmann::json& arr = jarr(node, "Cnd");
    if (arr.size() == 0)
        return;
    mt.expression_CND = joinedArray(node, "Cnd");
    mt.cndnotnull = true;
    for (const nlohmann::json& v : arr)
    {
        std::string s;
        if (v.is_string()) s = v.get<std::string>();
        std::string stripped;
        for (char c : s)
            if (c != ' ' && c != '\n' && c != '\t') stripped += c;
        cndEmpty.push_back(stripped.empty());
    }
}

void ScriptModel::fillMesherVect(const nlohmann::json& node, MasterThread& mt) const
{
    // The GUI's ISO_VECT/PAR_VECT cases: the joined values become
    // mt.Vect, and vect[0] becomes nbvariables (the psh()/get() slot
    // count AllocateStackMemory reserves per parser). Without it, models
    // whose functions use psh/get (13 in the default collection, e.g.
    // MandelbrotIsoSpheres) evaluate to nothing.
    const nlohmann::json& arr = jarr(node, "Vect");
    if (arr.size() == 0)
        return;
    mt.vectnotnull = true;
    for (const nlohmann::json& v : arr)
    {
        unsigned g = 0;
        if (v.is_number()) g = unsigned(v.get<double>());
        else if (v.is_string())
            g = unsigned(std::strtoul(v.get<std::string>().c_str(), nullptr, 10));
        mt.vect.push_back(g);
    }
    mt.Vect = joinedArray(node, "Vect");
}

void ScriptModel::fillMesherTexture(MasterThread& mt) const
{
    // The entry-level "Texture" — Colors (the vertex-color channels) and
    // Noise. Same strings the GUI's LoadTexture feeds the master thread
    // from the entry-level Texture object.
    const nlohmann::json& tex = jobj(m_script, "Texture");
    if (!tex.is_object())
        return;
    const std::string colors = joinedArray(tex, "Colors");
    if (!colors.empty())
        mt.RGBT_STR = colors;
    if (tex.contains("Noise") && tex["Noise"].is_string())
    {
        std::string n;
        for (char c : tex["Noise"].get<std::string>())
            if (c != ' ' && c != '\n' && c != '\t') n += c;
        mt.NOISE_STR = n;
    }
}

void ScriptModel::fillMesherPigment(MasterThread& mt) const
{
    const nlohmann::json& pig = jobj(m_script, "Pigment");
    if (!pig.is_object())
        return;

    // The GUI's flattening: every Vrgba entry becomes "expr;" (the
    // trailing separator included — HowManyVariables tolerates it), then
    // ALL whitespace is stripped; VRgbtSize counts the entries.
    std::string flat;
    uint count = 0;
    for (const nlohmann::json& c : jarr(pig, "Colors"))
        for (const nlohmann::json& v : jarr(jobj(c, "Color"), "Vrgba"))
        {
            std::string s;
            if (v.is_string()) s = v.get<std::string>();
            for (char ch : s)
                if (ch != ' ' && ch != '\n' && ch != '\t') flat += ch;
            flat += ";";
            ++count;
        }
    if (count > 0)
    {
        mt.VRGBT_STR = flat;
        mt.VRgbtSize = count;
    }
    auto strippedString = [](const nlohmann::json& o, const char* key)
    {
        std::string out;
        if (o.contains(key) && o[key].is_string())
            for (char ch : o[key].get<std::string>())
                if (ch != ' ' && ch != '\n' && ch != '\t') out += ch;
        return out;
    };
    mt.GRADIENT_STR = strippedString(pig, "Gradient");
    // The GUI assigns the (possibly empty) stripped Noise string here,
    // overriding whatever fillMesherTexture set from the entry Texture.
    mt.NOISE_STR = strippedString(pig, "Noise");
}

unsigned ScriptModel::mesherGridHint(unsigned fallback) const
{
    // The model node's "Grid" (whichever kind node is present).
    static const nlohmann::json kEmptyNode = nlohmann::json::object();
    const nlohmann::json* node = &kEmptyNode;
    for (const char* key : {"Iso3D", "Param3D", "Param3D_C", "Param4D",
                            "Param4D_C"})
        if (m_script.is_object() && m_script.contains(key)
            && m_script[key].is_object())
        { node = &m_script[key]; break; }
    if (node == &kEmptyNode)
        return fallback;
    unsigned best = 0;
    for (const nlohmann::json& v : jarr(*node, "Grid"))
    {
        unsigned g = 0;
        if (v.is_number()) g = unsigned(v.get<double>());
        else if (v.is_string())
            g = unsigned(std::strtoul(v.get<std::string>().c_str(), nullptr, 10));
        if (g > best) best = g;
    }
    return best ? best : fallback;
}

// The script's per-component "Grid" (the GUI fills mt->grid from it:
// implicit = one value per component, parametric = (u,v) pairs; the
// mesher then uses grid[c] instead of the constructor grid). Numbers or
// numeric strings; an empty/absent list leaves the caller's grid.
void ScriptModel::fillMesherGrid(const nlohmann::json& node, MasterThread& mt) const
{
    const nlohmann::json& arr = jarr(node, "Grid");
    if (arr.size() == 0)
        return;
    mt.gridnotnull = true;
    for (const nlohmann::json& v : arr)
    {
        unsigned g = 0;
        if (v.is_number()) g = unsigned(v.get<double>());
        else if (v.is_string())
            g = unsigned(std::strtoul(v.get<std::string>().c_str(), nullptr, 10));
        mt.grid.push_back(g);
    }
    mt.Grid = joinedArray(node, "Grid");
}

// The model's resolved "Import" built-ins (pariso's InternalFunctions —
// MandelFractal, NoiseW, ...): the GUI resolves the list once into the
// master thread; the JSON mode resolves it in fillFromJson, so carry the
// same definitions over (InitMasterParsers/initparser link them into the
// noise/gradient parsers, and the surface parsers link them too).
void ScriptModel::fillMesherImports(MasterThread& mt) const
{
    for (const Import& im : m_imports)
    {
        InternalFuncDefinition def;
        def.name = im.name;
        def.ptr = im.fn;
        def.param = im.param;
        mt.ImportedInternalFunctions.push_back(def);
    }
}

bool ScriptModel::fillIsoMesherInputs(IsoMasterThread& mt,
                                      std::string& error) const
{
    if (!m_valid) { error = m_error; return false; }
    if (!m_isIso)
    { error = "mesher inputs: only Iso3D models are supported (yet)";
      return false; }
    const nlohmann::json& iso = jobj(m_script, "Iso3D");

    const std::string fx = joinedArray(iso, "Fxyz");
    if (fx.empty())
    { error = "mesher inputs: the model has no Fxyz"; return false; }
    mt.ImplicitFunction = fx;
    mt.componentsNumber = uint(jarr(iso, "Fxyz").size());

    // Domains: only override the mesher defaults when the script has them.
    const std::string xs = joinedArray(iso, "Xmax"), xi = joinedArray(iso, "Xmin");
    const std::string ys = joinedArray(iso, "Ymax"), yi = joinedArray(iso, "Ymin");
    const std::string zs = joinedArray(iso, "Zmax"), zi = joinedArray(iso, "Zmin");
    if (!xs.empty()) mt.XlimitSup = xs;
    if (!xi.empty()) mt.XlimitInf = xi;
    if (!ys.empty()) mt.YlimitSup = ys;
    if (!yi.empty()) mt.YlimitInf = yi;
    if (!zs.empty()) mt.ZlimitSup = zs;
    if (!zi.empty()) mt.ZlimitInf = zi;

    const std::string cst = joinedArray(iso, "Const");
    if (!cst.empty()) { mt.Const = cst; mt.constnotnull = true; }
    const std::string fn = joinedArray(iso, "Funct");
    if (!fn.empty()) { mt.Funct = fn; mt.functnotnull = true; }
    // Per-component grid: frontends build the mesher at mesherGridHint()
    // (the script's max Grid — constructor grid == max keeps XYZgrid and
    // GridVal consistent), and the gridnotnull vector lets ParseExpression
    // apply the PER-COMPONENT limits (buffers are sized at the max via
    // initgrid(); ThreadParsersCopy syncs the workers to it).
    fillMesherGrid(iso, mt);
    m_cndEmpty.clear();
    fillMesherCnd(iso, mt, m_cndEmpty);
    fillMesherImports(mt);
    fillMesherVect(iso, mt);
    fillMesherTexture(mt);
    fillMesherPigment(mt);
    fillMesherSliders(mt);
    return true;
}

bool ScriptModel::fillParMesherInputs(ParMasterThread& mt,
                                      std::string& error) const
{
    if (!m_valid) { error = m_error; return false; }
    // The parametric model node (4D/complex variants included).
    static const nlohmann::json kEmptyNode = nlohmann::json::object();
    const nlohmann::json* node = &kEmptyNode;
    std::string key;
    for (const char* k : {"Param3D", "Param3D_C", "Param4D", "Param4D_C"})
        if (m_script.is_object() && m_script.contains(k)
            && m_script[k].is_object())
        { node = &m_script[k]; key = k; break; }
    if (node == &kEmptyNode)
    { error = "mesher inputs: the model has no Param3D/Param4D node";
      return false; }

    const std::string fx = joinedArray(*node, "Fx");
    if (fx.empty())
    { error = "mesher inputs: the model has no Fx"; return false; }
    mt.expression_X = fx;
    mt.componentsNumber = uint(jarr(*node, "Fx").size());
    mt.expression_Y = joinedArray(*node, "Fy");
    mt.expression_YSize = int(jarr(*node, "Fy").size());
    mt.expression_Z = joinedArray(*node, "Fz");
    mt.expression_ZSize = int(jarr(*node, "Fz").size());
    // 4D W (optional).
    const std::string fw = joinedArray(*node, "Fw");
    if (!fw.empty()) mt.expression_W = fw;

    // Domains (only override the mesher defaults when present).
    const std::string u0 = joinedArray(*node, "Umin"), u1 = joinedArray(*node, "Umax");
    const std::string v0 = joinedArray(*node, "Vmin"), v1 = joinedArray(*node, "Vmax");
    if (!u0.empty()) mt.inf_u = u0;
    if (!u1.empty()) mt.sup_u = u1;
    if (!v0.empty()) mt.inf_v = v0;
    if (!v1.empty()) mt.sup_v = v1;

    // Kind flags — ASSIGNED (not only set-true): the Par3D constructor
    // leaves param4D at -1 (truthy!), which would send the parsers down
    // the 4D/W path with an empty expression_W. The GUI resets all three
    // before loading; mirror that.
    mt.param3d_C = (key == "Param3D_C");
    mt.param4d_C = (key == "Param4D_C");
    mt.param4D   = (key == "Param4D");

    const std::string cst = joinedArray(*node, "Const");
    if (!cst.empty()) { mt.Const = cst; mt.constnotnull = true; }
    const std::string fn = joinedArray(*node, "Funct");
    if (!fn.empty()) { mt.Funct = fn; mt.functnotnull = true; }
    fillMesherGrid(*node, mt);
    m_cndEmpty.clear();
    fillMesherParCnd(*node, mt, m_cndEmpty);
    fillMesherImports(mt);
    fillMesherVect(*node, mt);
    fillMesherTexture(mt);
    fillMesherPigment(mt);
    fillMesherSliders(mt);
    return true;
}

//============================================================================
// Parametric bounds sampling (frontends without mesh bounds)
//============================================================================

// The raw domain string ("Umin" etc.) of component i; "" when absent.
static std::string domainExpr(const nlohmann::json& node, const char* key,
                              size_t i)
{
    const nlohmann::json& arr = jarr(node, key);
    if (i >= arr.size())
        return std::string();
    if (arr[i].is_string())
        return arr[i].get<std::string>();
    if (arr[i].is_number())
        return std::to_string(arr[i].get<double>());
    return std::string();
}

bool ScriptModel::sampleParametricBounds(rtscene::Bounds& out,
                                         std::string& error, int NS) const
{
    error.clear();
    if (!m_valid) { error = m_error; return false; }
    if (m_isIso)
        return false;   // implicit models take the domain-box path

    // The parametric model node (Param4D included: its fx/fy/fz use u,v,t).
    static const nlohmann::json kEmptyNode = nlohmann::json::object();
    const nlohmann::json* node = &kEmptyNode;
    for (const char* key : {"Param3D", "Param3D_C", "Param4D", "Param4D_C"})
        if (m_script.is_object() && m_script.contains(key)
            && m_script[key].is_object())
        { node = &m_script[key]; break; }
    if (node == &kEmptyNode)
        return false;

    const std::string fvars = m_isComplex ? "u,v,t,Z" : "u,v,t";

    // ---- compile the model's internal functions once --------------------
    // (constants + sliders + pi; pi joins the constants because fvars has
    // no pi slot — the same data the tracer's registration uses)
    std::vector<MPParser>  fctR;
    std::vector<MPParserC> fctC;
    for (const Funct& f : m_functs)
    {
        if (m_isComplex)
        {
            MPParserC fp;
            for (const Constant& c : m_consts)   fp.AddConstant(c.name, c.value);
            for (const Constant& sl : m_sliders) fp.AddConstant(sl.name, sl.value);
            fp.AddConstant("pi", kPi);
            if (fp.Parse(f.expr, fvars.c_str()) < 0)
                fctC.push_back(fp);
        }
        else
        {
            MPParser fp;
            for (const Constant& c : m_consts)   fp.AddConstant(c.name, c.value);
            for (const Constant& sl : m_sliders) fp.AddConstant(sl.name, sl.value);
            fp.AddConstant("pi", kPi);
            if (fp.Parse(f.expr, fvars.c_str()) < 0)
                fctR.push_back(fp);
        }
    }

    // ---- sample every component's three channels over its domain --------
    const nlohmann::json& fxs = jarr(*node, "Fx");
    const nlohmann::json& fys = jarr(*node, "Fy");
    const nlohmann::json& fzs = jarr(*node, "Fz");
    const size_t n = std::max(fxs.size(), std::max(fys.size(), fzs.size()));
    bool sampled = false;
    for (size_t i = 0; i < n && !sampled; ++i)
    {
        if (i >= fxs.size() || i >= fys.size() || i >= fzs.size())
            continue;
        if (!fxs[i].is_string() || !fys[i].is_string() || !fzs[i].is_string())
            continue;

        // Domains: evaluated with the model's constants + sliders; the
        // Surface default ("0"/"1") applies when a pair does not evaluate.
        double u0 = 0.0, u1 = 1.0, v0 = 0.0, v1 = 1.0;
        {
            bool okA = false, okB = false;
            const double a = evalScalar(domainExpr(*node, "Umin", i), okA);
            const double b = evalScalar(domainExpr(*node, "Umax", i), okB);
            if (okA && okB) { u0 = a; u1 = b; }
            bool okC = false, okD = false;
            const double c = evalScalar(domainExpr(*node, "Vmin", i), okC);
            const double d = evalScalar(domainExpr(*node, "Vmax", i), okD);
            if (okC && okD) { v0 = c; v1 = d; }
        }
        if (u1 < u0) std::swap(u0, u1);
        if (v1 < v0) std::swap(v0, v1);

        // Channel parsers with the functions linked in.
        std::vector<MPParser>  prec(3);
        std::vector<MPParserC> pccx(3);
        bool compileOk = true;
        for (int ch = 0; ch < 3 && compileOk; ++ch)
        {
            const std::string& e = ch == 0 ? fxs[i].get<std::string>()
                                 : ch == 1 ? fys[i].get<std::string>()
                                           : fzs[i].get<std::string>();
            if (m_isComplex)
            {
                pccx[ch] = MPParserC();
                for (size_t j = 0; j < fctC.size(); ++j)
                    pccx[ch].AddFunction(m_functs[j].name, fctC[j]);
                if (pccx[ch].Parse(e, fvars.c_str()) >= 0)
                    compileOk = false;
            }
            else
            {
                prec[ch] = MPParser();
                for (size_t j = 0; j < fctR.size(); ++j)
                    prec[ch].AddFunction(m_functs[j].name, fctR[j]);
                if (prec[ch].Parse(e, fvars.c_str()) >= 0)
                    compileOk = false;
            }
        }
        if (!compileOk)
            continue;

        for (int gi = 0; gi <= NS; ++gi)
        {
            const double u = u0 + (u1 - u0) * double(gi) / NS;
            for (int gj = 0; gj <= NS; ++gj)
            {
                const double v = v0 + (v1 - v0) * double(gj) / NS;
                double x, y, z;
                if (m_isComplex)
                {
                    MPParserC::Cplx cv[4] = { MPParserC::Cplx(u, 0.0),
                        MPParserC::Cplx(v, 0.0), MPParserC::Cplx(0.0, 0.0),
                        MPParserC::Cplx(u, v) };
                    x = pccx[0].Eval(cv).real();
                    y = pccx[1].Eval(cv).real();
                    z = pccx[2].Eval(cv).real();
                }
                else
                {
                    double var[3] = { u, v, 0.0 };
                    x = prec[0].Eval(var);
                    y = prec[1].Eval(var);
                    z = prec[2].Eval(var);
                }
                if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
                    out.absorb(x, y, z, x, y, z);
            }
        }
        sampled = out.valid();   // the first sampled component frames the box
    }
    return sampled;
}

//============================================================================
// Scene assembly (the old mathmodbridge::buildScene body)
//============================================================================

bool ScriptModel::buildScene(raytracer::RayTracer& rt, std::string& error,
                             const ViewerState* viewer,
                             bool hasMeshBounds,
                             const raytracer::Vec3& meshMin,
                             const raytracer::Vec3& meshMax) const
{
    if (!m_valid)
    { error = m_error; return false; }
    const nlohmann::json& J = m_script;
    MasterThread* mt = m_mt;
    static const ViewerState kEmptyViewer;   // no GUI state: default shading
    const ViewerState& vs = viewer ? *viewer : kEmptyViewer;

    // Model registration (constants, sliders, internal functions, imports)
    // and the global shading — the old bridge did these inline; they are
    // now the shared ScriptModel members.
    registerInto(rt);
    const Shading shading = globalShading();

    ScriptOptions opts;
    parseScriptOptions(J, opts);
    applyScriptOptions(rt, opts);

    // ---- surfaces + bounding volume --------------------------------------
    Bounds scene;
    unsigned surfaceCount = 0;

    if (m_isIso)
    {
        IsoMasterThread* imt = m_iso->masterthread;
        unsigned n = imt->componentsNumber;
        for (unsigned i = 0; i < n && i < imt->ImplicitStructs.size(); ++i)
        {
            const ImplicitStructure& is = imt->ImplicitStructs[i];
            if (is.fxyz.empty())
                continue;

            Surface s;
            s.kind = Surface::Implicit;
            s.implicitExpr = is.fxyz;
            s.condition = is.cnd;
            s.shading = componentShading(vs, int(i), shading, true,
                                         hasMeshBounds, meshMin, meshMax);
            s.colorComponent = int(i);
            // DE-aware sphere tracing opt-in (shared resolution:
            // RayTrace.Tracing.SphereTrace + legacy RTSphereTrace).
            s.sphereTrace = opts.sphereTraceFor(int(i));
            // Mirror the viewer's CND triangle-block toggles (both blocks
            // are drawn by default; the ViewerState snapshot carries them).
            s.cndAccept = static_cast<unsigned char>((vs.cndVerify ? 1 : 0)
                                       | (vs.cndNotVerify ? 2 : 0));

            if (hasMeshBounds)
            {
                // The viewer's mesh bounds are the real surface extent in
                // model space — tighter and more reliable than the JSON
                // Xmin..Zmax (which may be missing, oversized, or fail to
                // evaluate). Inflate 5% so sheets the mesher may have missed
                // are still covered.
                const raytracer::Vec3 c = (meshMin + meshMax) * 0.5;
                s.hasBound = true;
                s.boundCenter = c;
                // (meshMax - c) is already the center-to-corner half-diagonal;
                // no extra 0.5 factor here (that halved the sphere and clipped
                // asymmetric/large models to their center).
                s.boundRadius = float((meshMax - c).length() * 1.05f);
                // Domain box: the mesher's coverage — implicit tracing is
                // clipped to it so the render matches the viewer.
                s.hasBox = true;
                // Inflate by 3% per axis: mesher vertices stop up to about
                // one grid cell short of the analytic surface's extrema, so
                // an exact box clips rays grazing those poke-through regions
                // (holes at lobe tips / bounding-box limits).
                {
                    const raytracer::Vec3 ext = (meshMax - meshMin) * 0.03;
                    s.boxMin = meshMin - ext;
                    s.boxMax = meshMax + ext;
                }
                // Per-component JSON sampling domain: the mesher meshes each
                // component inside its own Xmin..Zmax. Periodic formulas
                // (e.g. CheckerTexture's Schwarz/Sinus sheets) must not be
                // traced outside it or they smear lattices across the whole
                // scene ("components mixed"). Clip to the tighter of the
                // mesh-bounds box and the component domain, and tighten the
                // bounding sphere to match. Falls back to the mesh-bounds
                // box when a domain is missing or fails to evaluate.
                {
                    bool dokx, doky, dokz;
                    const double dx0 = evalScalar(is.xmin, dokx), dx1 = evalScalar(is.xmax, dokx);
                    const double dy0 = evalScalar(is.ymin, doky), dy1 = evalScalar(is.ymax, doky);
                    const double dz0 = evalScalar(is.zmin, dokz), dz1 = evalScalar(is.zmax, dokz);
                    if (dokx && doky && dokz && dx0 < dx1 && dy0 < dy1 && dz0 < dz1)
                    {
                        const raytracer::Vec3 ib(std::max(s.boxMin.x, dx0),
                                           std::max(s.boxMin.y, dy0),
                                           std::max(s.boxMin.z, dz0));
                        const raytracer::Vec3 iX(std::min(s.boxMax.x, dx1),
                                           std::min(s.boxMax.y, dy1),
                                           std::min(s.boxMax.z, dz1));
                        if (ib.x < iX.x && ib.y < iX.y && ib.z < iX.z)
                        {
                            s.boxMin = ib;
                            s.boxMax = iX;
                            const raytracer::Vec3 c2 = (ib + iX) * 0.5;
                            s.boundCenter = c2;
                            s.boundRadius = float((iX - c2).length() * 1.02f);
                        }
                    }
                }
                scene.absorb(meshMin.x, meshMin.y, meshMin.z,
                             meshMax.x, meshMax.y, meshMax.z);
            }
            else
            {
                // Shared domain-bounds path (bounding sphere = half the
                // domain diagonal + 3%-inflated domain box) — the same code
                // the native viewer runs.
                bool okx, oky, okz;
                const double x0 = evalScalar(is.xmin, okx), x1 = evalScalar(is.xmax, okx);
                const double y0 = evalScalar(is.ymin, oky), y1 = evalScalar(is.ymax, oky);
                const double z0 = evalScalar(is.zmin, okz), z1 = evalScalar(is.zmax, okz);
                if (okx && oky && okz)
                    applyDomainBounds(s, scene, x0, y0, z0, x1, y1, z1);
            }
            // Glass + the component's script material (shared).
            decorateSurface(s, int(i), opts);
            rt.addSurface(s);
            ++surfaceCount;
        }
    }
    else
    {
        ParMasterThread* pmt = m_par->masterthread;
        unsigned n = pmt->componentsNumber;
        for (unsigned i = 0; i < n && i < pmt->ParamStructs.size(); ++i)
        {
            const ParStruct& ps = pmt->ParamStructs[i];
            if (ps.fx.empty() || ps.fy.empty() || ps.fz.empty())
                continue;

            Surface s;
            s.kind = Surface::Parametric;
            s.complexSurface = m_isComplex;
            s.fx = ps.fx; s.fy = ps.fy; s.fz = ps.fz;
            s.uMin = ps.umin; s.uMax = ps.umax;
            s.vMin = ps.vmin; s.vMax = ps.vmax;
            s.condition = ps.cnd;
            s.shading = componentShading(vs, int(i), shading, false,
                                         false, raytracer::Vec3(), raytracer::Vec3());
            s.colorComponent = int(i);
            // Mirror the viewer's CND triangle-block toggles (both blocks
            // are drawn by default; the ViewerState snapshot carries them).
            s.cndAccept = static_cast<unsigned char>((vs.cndVerify ? 1 : 0)
                                       | (vs.cndNotVerify ? 2 : 0));
            // Glass + the component's script material (shared).
            decorateSurface(s, int(i), opts);
            rt.addSurface(s);
            ++surfaceCount;
        }
        // Bounds chain. Par3D computes native mesh bounds ONLY in the
        // 4D-rotation path (boite_englobante4D), so ordinary models leave
        // MINX.. at their initial values; without a valid bound the
        // unit-cube fallback puts the camera INSIDE the geometry — rays
        // then graze at extreme angles and tunnel through steep/thin
        // regions (the black sliver artifacts).
        //  1) the viewer's fitted model-space bounds (PutObjectInsideCube);
        //  2) Par3D's native bounds (4D path);
        //  3) a coarse-grid sample of the surface formulas (last resort).
        if (hasMeshBounds)
        {
            scene.replace(meshMin.x, meshMin.y, meshMin.z,
                          meshMax.x, meshMax.y, meshMax.z);
        }
        else if (m_par->MINX < m_par->MAXX && m_par->MINX < 1e11
              && m_par->MINY < m_par->MAXY && m_par->MINZ < m_par->MAXZ)
        {
            scene.replace(m_par->MINX, m_par->MINY, m_par->MINZ,
                          m_par->MAXX, m_par->MAXY, m_par->MAXZ);
        }
        else
        {
            const int NS = 48;   // samples per axis
            Bounds sample;
            const std::string fvars = m_isComplex ? "u,v,t,Z" : "u,v,t";
            for (unsigned i = 0; i < n && i < pmt->ParamStructs.size(); ++i)
            {
                const ParStruct& ps = pmt->ParamStructs[i];
                if (ps.fx.empty() || ps.fy.empty() || ps.fz.empty())
                    continue;
                bool ok = false;
                double u0 = evalScalar(ps.umin, ok); if (!ok) u0 = -1.0;
                double u1 = evalScalar(ps.umax, ok); if (!ok) u1 = u0 + 1.0;
                double v0 = evalScalar(ps.vmin, ok); if (!ok) v0 = -1.0;
                double v1 = evalScalar(ps.vmax, ok); if (!ok) v1 = v0 + 1.0;

                // Parse the model's functions once, then the three channels.
                // (mmp Parse returns a NEGATIVE value on success.)
                std::vector<MPParser>  fctR, prec(3);
                std::vector<MPParserC> fctC, pccx(3);
                for (unsigned j = 0; j < mt->FunctSize && j < mt->FunctNames.size(); ++j)
                {
                    if (mt->Functs[j].empty())
                        continue;
                    if (m_isComplex)
                    {
                        MPParserC f;
                        for (unsigned cj = 0; cj < mt->ConstNames.size() && cj < mt->ConstValues.size(); ++cj)
                            f.AddConstant(mt->ConstNames[cj], mt->ConstValues[cj]);
                        if (f.Parse(mt->Functs[j], fvars.c_str()) >= 0)
                            continue;
                        fctC.push_back(f);
                    }
                    else
                    {
                        MPParser f;
                        for (unsigned cj = 0; cj < mt->ConstNames.size() && cj < mt->ConstValues.size(); ++cj)
                            f.AddConstant(mt->ConstNames[cj], mt->ConstValues[cj]);
                        if (f.Parse(mt->Functs[j], fvars.c_str()) >= 0)
                            continue;
                        fctR.push_back(f);
                    }
                }
                bool compileOk = true;
                for (int ch = 0; ch < 3 && compileOk; ++ch)
                {
                    const std::string& e = ch == 0 ? ps.fx : (ch == 1 ? ps.fy : ps.fz);
                    if (m_isComplex)
                    {
                        pccx[ch] = MPParserC();
                        for (size_t j = 0; j < fctC.size(); ++j)
                            pccx[ch].AddFunction(mt->FunctNames[j], fctC[j]);
                        if (pccx[ch].Parse(e, fvars.c_str()) >= 0)
                            compileOk = false;
                    }
                    else
                    {
                        prec[ch] = MPParser();
                        for (size_t j = 0; j < fctR.size(); ++j)
                            prec[ch].AddFunction(mt->FunctNames[j], fctR[j]);
                        if (prec[ch].Parse(e, fvars.c_str()) >= 0)
                            compileOk = false;
                    }
                }
                if (!compileOk)
                    continue;

                for (int gi = 0; gi <= NS; ++gi)
                {
                    const double u = u0 + (u1 - u0) * double(gi) / NS;
                    for (int gj = 0; gj <= NS; ++gj)
                    {
                        const double v = v0 + (v1 - v0) * double(gj) / NS;
                        double x, y, z;
                        if (m_isComplex)
                        {
                            MPParserC::Cplx cv[4] = { MPParserC::Cplx(u, 0.0),
                                MPParserC::Cplx(v, 0.0), MPParserC::Cplx(0.0, 0.0),
                                MPParserC::Cplx(u, v) };
                            x = pccx[0].Eval(cv).real();
                            y = pccx[1].Eval(cv).real();
                            z = pccx[2].Eval(cv).real();
                        }
                        else
                        {
                            double var[3] = { u, v, 0.0 };
                            x = prec[0].Eval(var);
                            y = prec[1].Eval(var);
                            z = prec[2].Eval(var);
                        }
                        if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
                            sample.absorb(x, y, z, x, y, z);
                    }
                }
            }
            if (sample.valid())
                scene = sample;
        }
    }

    if (surfaceCount == 0)
    { error = "The model produced no ray-traceable surface."; return false; }

    scene.fallbackUnitBox();

    // ---- camera + light placed from the bounding volume (shared) ---------
    const raytracer::Vec3 center = scene.center();
    const double radius = scene.radius();
    rt.setCamera(autoCamera(center, radius));
    placeLights(rt, opts, center, radius);

    return true;

}

} // namespace scriptmodel
