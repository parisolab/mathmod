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
#include <cstdio>   // TEMP: render-camera logging
#include "mathmod.h"
#include "raytracerbridge.h"
#include "../raytracer/raytracer.h"

#include <QCoreApplication>
#include <QDialog>
#include <QHBoxLayout>
#include <QPointer>
#include <QProgressBar>
#include <QElapsedTimer>
#include <QPushButton>
#include <QVBoxLayout>

/*
#ifndef GLERROR_H
#define GLERROR_H

void _check_gl_error(const char *file, int line);

///
/// Usage
/// [... some opengl calls]
/// glCheckError();
///
#define check_gl_error() _check_gl_error(__FILE__,__LINE__)

#endif // GLERROR_H
*/
using namespace std;
/*
void _check_gl_error(const char *file, int line) {
    GLenum err (glGetError());

    while(err!=GL_NO_ERROR) {
        string error;

        switch(err) {
        case GL_INVALID_OPERATION:      error="INVALID_OPERATION";      break;
        case GL_INVALID_ENUM:           error="INVALID_ENUM";           break;
        case GL_INVALID_VALUE:          error="INVALID_VALUE";          break;
        case GL_OUT_OF_MEMORY:          error="OUT_OF_MEMORY";          break;
        case GL_INVALID_FRAMEBUFFER_OPERATION:  error="INVALID_FRAMEBUFFER_OPERATION";  break;
        default: error="UNKNOWN_ERROR";  break;
        }

        cerr << "GL_" << error.c_str() <<" - "<<file<<":"<<line<<endl;
        err=glGetError();
    }
}

*/

namespace
{
// ------------------------------------------------------------------------------
// Per-component procedural Texture/Pigment slots (applied in
// CalculateTexturePoints / CalculatePigmentPoints). A slot holds the raw
// Texture/Pigment block JSON of a preset; it is compiled locally per
// component and applied to that component's vertices only.
// ------------------------------------------------------------------------------
struct ComponentTextureProgram
{
    bool valid = false;
    bool isPigment = false;
    bool hasNoise = false;
    std::vector<MPParser> channels;   // texture: one parser per channel
    MPParser gradientParser;           // pigment: gradient
    std::vector<MPParser> vrgbts;      // pigment: one parser per Vrgba value
    MPParser noiseParser;
};

// Splits a joined "name=expr;name=expr;..." string into the part after the
// first '=' (the same logic as HowManyVariables for type 3/4).
QStringList joinedChannelExpressions(const QString &joined)
{
    QStringList out;
    int start = 0;
    for (;;)
    {
        int p = joined.indexOf(';', start);
        QString tok;
        if (p == -1)
        {
            tok = joined.mid(start);
            start = joined.size();
        }
        else
        {
            tok = joined.mid(start, p - start);
            start = p + 1;
        }
        int eq = tok.indexOf('=');
        if (eq >= 0)
        {
            QString expr = tok.mid(eq + 1).trimmed();
            if (!expr.isEmpty())
                out.append(expr);
        }
        if (p == -1)
            break;
    }
    return out;
}

// Compiles one per-component Texture/Pigment block into local parsers.
// Mirrors the masterthread recipe: "pi" + imported functions + constants +
// sliders (+ "Lacunarity"/"Gain"/"Octaves" for the noise) + user-defined
// functions. The parsers are stack-local (owned by the returned struct).
// Returns an invalid program on failure (the caller then leaves the
// component's vertices untouched).
ComponentTextureProgram CompileComponentTexture(const QJsonObject &block,
                                                bool isPigment,
                                                const std::vector<std::string> &constNames,
                                                const std::vector<double> &constValues,
                                                const std::vector<std::string> &sliderNames,
                                                const std::vector<double> &sliderValues,
                                                const std::vector<InternalFuncDefinition> &imported,
                                                const std::vector<std::pair<std::string, MPParser *>> &userDefined,
                                                double lacunarity, double gain, double octaves,
                                                const std::string &colorFunctParameters)
{
    ComponentTextureProgram prog;
    prog.isPigment = isPigment;
    const QJsonArray colors = block["Colors"].toArray();
    if (colors.isEmpty())
        return prog;

    auto addCommon = [&](MPParser &p) {
        p.AddConstant("pi", PI);
        for (const auto &f : imported)
            p.AddFunction(f.name, f.ptr, f.param);
        for (uint j = 0; j < constNames.size(); j++)
            p.AddConstant(constNames[j], constValues[j]);
        p.AddConstant("Lacunarity", lacunarity);
        p.AddConstant("Gain", gain);
        p.AddConstant("Octaves", octaves);
        for (uint k = 0; k < sliderNames.size(); k++)
            p.AddConstant(sliderNames[k], sliderValues[k]);
        for (const auto &ud : userDefined)
            p.AddFunction(ud.first, *ud.second);
    };

    QString noiseStr = block["Noise"].toString();
    noiseStr.replace("\n", "").replace("\t", "").replace(" ", "");

    if (!isPigment)
    {
        // Texture: one channel expression per "Colors" entry.
        QStringList joined;
        for (const auto &c : colors)
            joined.append(c.toString());
        const QStringList exprs = joinedChannelExpressions(joined.join(";"));
        if (exprs.isEmpty())
            return prog;
        prog.channels.resize(exprs.size());
        for (uint i = 0; i < exprs.size(); i++)
        {
            addCommon(prog.channels[i]);
            if (prog.channels[i].Parse(exprs[i].toStdString(), colorFunctParameters) >= 0)
                return prog;
        }
    }
    else
    {
        // Pigment: join all Vrgba strings with ";" (same logic as LoadPigment).
        QString joined;
        for (const auto &c : colors)
        {
            const QJsonObject colorObj = c.toObject()["Color"].toObject();
            const QJsonArray vrgba = colorObj["Vrgba"].toArray();
            for (const auto &v : vrgba)
            {
                if (!joined.isEmpty())
                    joined += ";";
                joined += v.toString();
            }
        }
        const QStringList exprs = joinedChannelExpressions(joined);
        if (exprs.isEmpty())
            return prog;
        // Gradient
        QString gradientStr = block["Gradient"].toString();
        gradientStr.replace("\n", "").replace("\t", "").replace(" ", "");
        addCommon(prog.gradientParser);
        if (prog.gradientParser.Parse(gradientStr.toStdString(), colorFunctParameters) >= 0)
            return prog;
        prog.vrgbts.resize(exprs.size());
        for (uint i = 0; i < exprs.size(); i++)
        {
            addCommon(prog.vrgbts[i]);
            if (prog.vrgbts[i].Parse(exprs[i].toStdString(), colorFunctParameters) >= 0)
                return prog;
        }
    }

    // Noise (optional). A failing noise is dropped rather than failing the
    // whole slot. The constants are added in the same order as the global
    // flow (pi + imported + constants + noise-constants + sliders).
    if (!noiseStr.isEmpty())
    {
        addCommon(prog.noiseParser);
        if (prog.noiseParser.Parse(noiseStr.toStdString(), colorFunctParameters) < 0)
            prog.hasNoise = true;
    }
    prog.valid = true;
    return prog;
}

// Applies the per-component procedural texture/pigment slots for one kind
// (texture: isPigment == false; pigment: isPigment == true). Vertices beyond
// the last component's end (CND clipping vertices) fall back to the last
// component's slot, matching the render-path cmpId behavior.
void ApplyComponentTextureSlots(MathMod *self, int type, bool isPigment)
{
    const auto &pv = self->LocalScene.componentsinfos.ParisoVertex;
    const uint totalComponents = uint(pv.size() / 2);
    if (totalComponents == 0)
        return;
    // Keep the slots in sync with the scene (drop/grow as needed).
    self->ResizeComponentTextures(totalComponents);

    const MasterThread *mt = nullptr;
    std::vector<std::pair<std::string, MPParser *>> userDefined;
    std::string colorFunctParameters;
    double lacunarity = 0.0, gain = 0.0, octaves = 0.0;
    if (type == 1)
    {
        if (self->IsoObjet == nullptr || self->IsoObjet->masterthread == nullptr)
            return;
        mt = self->IsoObjet->masterthread;
        for (uint j = 0; j < mt->FunctSize; j++)
            userDefined.push_back({mt->FunctNames[j], self->IsoObjet->masterthread->Fct + j});
        colorFunctParameters = self->IsoObjet->masterthread->IsoParametersList.ColorFunctParameters;
        lacunarity = mt->Lacunarity;
        gain = mt->Gain;
        octaves = mt->Octaves;
    }
    else
    {
        if (self->ParObjet == nullptr || self->ParObjet->masterthread == nullptr)
            return;
        mt = self->ParObjet->masterthread;
        for (uint j = 0; j < mt->FunctSize; j++)
            userDefined.push_back({mt->FunctNames[j], self->ParObjet->masterthread->Fct + j});
        colorFunctParameters = self->ParObjet->masterthread->ParParametersList.ColorFunctParameters;
        lacunarity = mt->Lacunarity;
        gain = mt->Gain;
        octaves = mt->Octaves;
    }

    const uint vertxNumber = self->LocalScene.VertxNumber;
    const uint maxComponent = uint(self->m_componentTextures.size());
    for (uint c = 0; c < totalComponents; c++)
    {
        if (c >= maxComponent)
            break;
        const auto &slot = self->m_componentTextures[c];
        if (slot.json.isEmpty() || slot.isPigment != isPigment)
            continue;

        ComponentTextureProgram prog = CompileComponentTexture(
            slot.json, isPigment,
            mt->ConstNames, mt->ConstValues,
            mt->SliderNames, mt->SliderValues,
            mt->ImportedInternalFunctions,
            userDefined,
            lacunarity, gain, octaves,
            colorFunctParameters);
        if (!prog.valid)
            continue;

        uint start = pv[2 * c];
        uint end = pv[2 * c + 1];
        // Vertices beyond the last component's end (CND clipping vertices)
        // fall back to the last component's slot.
        if (c == totalComponents - 1)
            end = vertxNumber - 1;
        if (end >= vertxNumber)
            end = vertxNumber - 1;

        double val[16] = {0};
        double tmp = 1.0;
        for (uint i = start; i <= end; i++)
        {
            val[0] = self->difMaximum *
                     double(self->LocalScene.ArrayNorVer_localPt[i * 10 + 7]) /
                     self->hauteur_fenetre - self->decalage_xo;
            val[1] = self->difMaximum *
                     double(self->LocalScene.ArrayNorVer_localPt[i * 10 + 8]) /
                     self->hauteur_fenetre - self->decalage_yo;
            val[2] = self->difMaximum *
                     double(self->LocalScene.ArrayNorVer_localPt[i * 10 + 9]) /
                     self->hauteur_fenetre - self->decalage_zo;
            if (type != 1)
            {
                uint Jprime = (i) % (self->ParObjet->Vgrid);
                val[3] = double(Jprime) / double(self->ParObjet->Vgrid);
                val[3] = val[3] * self->ParObjet->masterthread->dif_u[0] +
                         self->ParObjet->masterthread->u_inf[0];
                Jprime = (i) / (self->ParObjet->Ugrid);
                val[4] = double(Jprime) / double(self->ParObjet->Ugrid);
                val[4] = val[4] * self->ParObjet->masterthread->dif_v[0] +
                         self->ParObjet->masterthread->v_inf[0];
                // cmpId (global component index)
                val[10] = double(c);
            }
            else
            {
                // cmpId (global component index)
                val[4] = double(c);
            }
            if (prog.hasNoise)
                tmp = prog.noiseParser.Eval(val);
            else
                tmp = 1.0;
            val[0] *= tmp;
            val[1] *= tmp;
            val[2] *= tmp;
            if (type != 1)
            {
                val[3] *= tmp;
                val[4] *= tmp;
            }
            if (!prog.isPigment)
            {
                for (uint k = 0; k < prog.channels.size() && k < 4; k++)
                    self->LocalScene.ArrayNorVer_localPt[i * 10 + k] =
                        float(prog.channels[k].Eval(val));
            }
            else
            {
                tmp = prog.gradientParser.Eval(val);
                int c0 = int(tmp);
                tmp = std::abs(tmp - double(c0));
                for (uint j = 0; j < prog.vrgbts.size() && j < 95; j += 5)
                {
                    if (j + 4 >= prog.vrgbts.size())
                        break;
                    if (tmp <= prog.vrgbts[j].Eval(val))
                    {
                        self->LocalScene.ArrayNorVer_localPt[i * 10] =
                            float(prog.vrgbts[j + 1].Eval(val));
                        self->LocalScene.ArrayNorVer_localPt[i * 10 + 1] =
                            float(prog.vrgbts[j + 2].Eval(val));
                        self->LocalScene.ArrayNorVer_localPt[i * 10 + 2] =
                            float(prog.vrgbts[j + 3].Eval(val));
                        self->LocalScene.ArrayNorVer_localPt[i * 10 + 3] =
                            float(prog.vrgbts[j + 4].Eval(val));
                        j = 100; // break out of the loop
                    }
                }
            }
        }
        // Per-component vertex colors were just computed: turn on the
        // shader's vertex-color path, exactly like the global texture flow
        // does. Without this flag the computed colors are ignored and the
        // object falls back to its flat component color (which is why the
        // surface appeared in a single default color regardless of the
        // chosen Texture/Pigment).
        if (self->LocalScene.componentsinfos.ThereisRGBA.size() > 0)
            self->LocalScene.componentsinfos.ThereisRGBA[0] = true;
        // The vertex buffer must be re-uploaded even when no mesh fit is
        // pending (the colors changed on an already-fitted mesh).
        self->m_recolorPendingUpload = true;
    }
}
} // namespace

void MathMod::CalculateTexturePoints(int type)
{
    double tmp, val[16] = {0};
    uint Jprime;
    // The global flow only runs when the model carries a global texture
    // (>= 4 channels). Otherwise the global parsers are invalid and the
    // coloring is left to the per-component slots (applied at the end).
    const bool globalActive = (type == 1)
        ? (IsoObjet != nullptr && IsoObjet->masterthread != nullptr &&
           IsoObjet->masterthread->RgbtSize >= 4)
        : (ParObjet != nullptr && ParObjet->masterthread != nullptr &&
           ParObjet->masterthread->RgbtSize >= 4);
    if (globalActive)
    {
        LocalScene.componentsinfos.ThereisRGBA[0] = true;
        LocalScene.componentsinfos.NoiseParam[0].NoiseType = 1;
        if (type == 1)
        {
            LocalScene.componentsinfos.NoiseParam[0].RgbtParser =
                IsoObjet->masterthread->RgbtParser;
            LocalScene.componentsinfos.NoiseParam[0].NoiseParser =
                IsoObjet->masterthread->NoiseParser;
            IsoObjet->masterthread->NOISE_STR == ""
            ? LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 0
                    : LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 1;
        }
        else // (type == 0)
        {
            LocalScene.componentsinfos.NoiseParam[0].RgbtParser =
                ParObjet->masterthread->RgbtParser;
            LocalScene.componentsinfos.NoiseParam[0].NoiseParser =
                ParObjet->masterthread->NoiseParser;
            ParObjet->masterthread->NOISE_STR == ""
            ? LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 0
                    : LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 1;
        }
        // Same detection as DrawingOptions::LoadTexture ("H=" in the texture).
        const bool hsvTexture =
            (type == 1 && IsoObjet != nullptr && IsoObjet->masterthread != nullptr &&
             IsoObjet->masterthread->RGBT_STR.find("H=") != std::string::npos) ||
            (type == 0 && ParObjet != nullptr && ParObjet->masterthread != nullptr &&
             ParObjet->masterthread->RGBT_STR.find("H=") != std::string::npos);
        for (uint i = 0; i < LocalScene.VertxNumber; i++)
        {
            val[0] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 7]) /
                     hauteur_fenetre -
                     decalage_xo;
            val[1] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 8]) /
                     hauteur_fenetre -
                     decalage_yo;
            val[2] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 9]) /
                     hauteur_fenetre -
                     decalage_zo;
            if (type != 1)
            {
                Jprime = (i) % (ParObjet->Vgrid);
                val[3] = double(Jprime) / double(ParObjet->Vgrid);
                val[3] = val[3] * ParObjet->masterthread->dif_u[0] +
                         ParObjet->masterthread->u_inf[0];
                Jprime = (i) / (ParObjet->Ugrid);
                val[4] = double(Jprime) / double(ParObjet->Ugrid);
                val[4] = val[4] * ParObjet->masterthread->dif_v[0] +
                         ParObjet->masterthread->v_inf[0];
            }
            if (LocalScene.componentsinfos.NoiseParam[0].NoiseShape != 0)
            {
                tmp = LocalScene.componentsinfos.NoiseParam[0].NoiseParser->Eval(val);
            }
            else
            {
                tmp = 1.0;
            }
            val[0] *= tmp;
            val[1] *= tmp;
            val[2] *= tmp;
            val[3] *= tmp;
            val[4] *= tmp;
            LocalScene.ArrayNorVer_localPt[i * 10] =
                float(LocalScene.componentsinfos.NoiseParam[0].RgbtParser[0].Eval(val));
            LocalScene.ArrayNorVer_localPt[i * 10 + 1] =
                float(LocalScene.componentsinfos.NoiseParam[0].RgbtParser[1].Eval(val));
            LocalScene.ArrayNorVer_localPt[i * 10 + 2] =
                float(LocalScene.componentsinfos.NoiseParam[0].RgbtParser[2].Eval(val));
            LocalScene.ArrayNorVer_localPt[i * 10 + 3] =
                float(LocalScene.componentsinfos.NoiseParam[0].RgbtParser[3].Eval(val));
            // HSV textures: convert to RGB per-vertex (the shader-side
            // per-fragment hsv2rgb is disabled — see MathMod::draw).
            if (hsvTexture)
                HsvChannelsToRgb(&LocalScene.ArrayNorVer_localPt[i * 10]);
        }
    }
    ApplyComponentTextureSlots(this, type, false);
}

void MathMod::CalculatePigmentPoints(int type)
{
    double tmp, val[16] = {0};
    // The global flow only runs when the model carries a global pigment.
    // Otherwise the global parsers are invalid and the coloring is left to
    // the per-component slots (applied at the end).
    const bool globalActive = (type == 1)
        ? (IsoObjet != nullptr && IsoObjet->masterthread != nullptr &&
           IsoObjet->masterthread->VRgbtSize > 0)
        : (ParObjet != nullptr && ParObjet->masterthread != nullptr &&
           ParObjet->masterthread->VRgbtSize > 0);
    if (globalActive)
    {
        LocalScene.componentsinfos.ThereisRGBA[0] = true;
        LocalScene.componentsinfos.NoiseParam[0].NoiseType = 0; // Pigments
        if (type == 1)
        {
            LocalScene.componentsinfos.NoiseParam[0].VRgbtParser =
                IsoObjet->masterthread->VRgbtParser;
            LocalScene.componentsinfos.NoiseParam[0].GradientParser =
                IsoObjet->masterthread->GradientParser;
            LocalScene.componentsinfos.NoiseParam[0].Nb_vrgbts =
                IsoObjet->masterthread->VRgbtSize;
            LocalScene.componentsinfos.NoiseParam[0].NoiseParser =
                IsoObjet->masterthread->NoiseParser;
            IsoObjet->masterthread->NOISE_STR == ""
            ? LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 0
                    : LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 1;
        }
        else // (type == 0)
        {
            LocalScene.componentsinfos.NoiseParam[0].VRgbtParser =
                ParObjet->masterthread->VRgbtParser;
            LocalScene.componentsinfos.NoiseParam[0].GradientParser =
                ParObjet->masterthread->GradientParser;
            LocalScene.componentsinfos.NoiseParam[0].Nb_vrgbts =
                ParObjet->masterthread->VRgbtSize;
            LocalScene.componentsinfos.NoiseParam[0].NoiseParser =
                ParObjet->masterthread->NoiseParser;
            ParObjet->masterthread->NOISE_STR == ""
            ? LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 0
                    : LocalScene.componentsinfos.NoiseParam[0].NoiseShape = 1;
        }
        for (uint i = 0; i < LocalScene.VertxNumber; i++)
        {
            val[0] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 7]) /
                     hauteur_fenetre -
                     decalage_xo;
            val[1] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 8]) /
                     hauteur_fenetre -
                     decalage_yo;
            val[2] = difMaximum *
                     double(LocalScene.ArrayNorVer_localPt[i * 10 + 9]) /
                     hauteur_fenetre -
                     decalage_zo;
            if (LocalScene.componentsinfos.NoiseParam[0].NoiseShape != 0)
                tmp = LocalScene.componentsinfos.NoiseParam[0].NoiseParser->Eval(val);
            else
                tmp = 1.0;
            val[0] *= tmp;
            val[1] *= tmp;
            val[2] *= tmp;
            tmp = LocalScene.componentsinfos.NoiseParam[0].GradientParser->Eval(val);
            int c = int(tmp);
            tmp = std::abs(tmp - double(c));
            for (uint j = 0;
                    j < LocalScene.componentsinfos.NoiseParam[0].Nb_vrgbts && j < 95;
                    j += 5)
                if (tmp <= LocalScene.componentsinfos.NoiseParam[0].VRgbtParser[j].Eval(val))
                {
                    LocalScene.ArrayNorVer_localPt[i*10  ] = float(LocalScene.componentsinfos.NoiseParam[0].VRgbtParser[j+1].Eval(val));
                    LocalScene.ArrayNorVer_localPt[i*10+1] = float(LocalScene.componentsinfos.NoiseParam[0].VRgbtParser[j+2].Eval(val));
                    LocalScene.ArrayNorVer_localPt[i*10+2] = float(LocalScene.componentsinfos.NoiseParam[0].VRgbtParser[j+3].Eval(val));
                    LocalScene.ArrayNorVer_localPt[i*10+3] = float(LocalScene.componentsinfos.NoiseParam[0].VRgbtParser[j+4].Eval(val));
                    j = 100;
                }
        }
    }
    ApplyComponentTextureSlots(this, type, true);
}

int MathMod::memoryallocation(uint nbthreads, uint initparGrid, uint initisoGrid, int *pt)
{
    try
    {
        IsoObjet = new Iso3D(nbthreads, initisoGrid, pt);
        ParObjet = new Par3D(nbthreads, initparGrid, pt);
        return 1;
    }
    catch (const std::bad_alloc&)
    {
        message.setText(tr("Not enough memory available to complete this operation"));
        message.adjustSize();
        message.exec();
        return -1;
    }
}

void MathMod::SaveSceneAsObjPoly(int type)
{
    int startpl = 0;
    uint actualpointindice;
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save OBJ file"), "",
                       tr("OBJ Files (*.obj)"));
    QFile data(fileName);
    if (data.open(QFile::ReadWrite | QFile::Truncate))
    {
        QTextStream stream(&data);
        stream.setRealNumberNotation(QTextStream::FixedNotation);
        stream.setRealNumberPrecision(3);
        // save vertices:
        if (type == 1)
        {
            for (uint i = 0; i < LocalScene.VertxNumber; i++)
            {
                (stream) << "v "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 7]) *
                                  (difMaximum*factx/ hauteur_fenetre) - decalage_xo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 8]) *
                                  (difMaximum*facty / hauteur_fenetre) - decalage_yo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 9]) *
                                  (difMaximum*factz / hauteur_fenetre) - decalage_zo)
                         << "  " << LocalScene.ArrayNorVer_localPt[10 * i] << "  "
                         << LocalScene.ArrayNorVer_localPt[10 * i + 1] << "  "
                         << LocalScene.ArrayNorVer_localPt[10 * i + 2] << "\n";
            }
        }
        else
        {
            for (uint i = 0; i < LocalScene.VertxNumber; i++)
            {
                (stream) << "v "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 7]) *
                                  (difMaximum*factx / hauteur_fenetre) - decalage_xo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 8]) *
                                  (difMaximum*facty / hauteur_fenetre) - decalage_yo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 9]) *
                                  (difMaximum*factz / hauteur_fenetre) - decalage_zo)
                         << "\n";
            }
        }
        // save faces:
        uint paramcomp= LocalScene.componentsinfos.ParametricGrid.size();
        if(LocalScene.typedrawing == 1)
        {
            startpl = LocalScene.PolyNumber;
            for (uint i = 0; i < LocalScene.NbPolygnNbVertexPtMin; i++)
            {
                uint polysize = LocalScene.PolyIndices_localPtMin[i];
                (stream) << "f";
                for (uint j = 0; j < polysize; j++)
                {
                    actualpointindice = LocalScene.PolyIndices_localPt[startpl++]+1;
                    (stream) << "  " << actualpointindice;
                }
                (stream) << "\n";
            }
        }
        else if(LocalScene.typedrawing == -1)
        {
            //**** Parametric components ***/
            uint ugrid=0;
            uint vgrid =0;
            uint index=0;
           for (uint p = 0; p < paramcomp; p += 2)
           {
                ugrid=LocalScene.componentsinfos.ParametricGrid[p];
                vgrid=LocalScene.componentsinfos.ParametricGrid[p+1];
                for (uint i = 0; i < ugrid-1; i ++)
                    for (uint j = 0; j < vgrid-1; j ++)
                {
                    (stream) << "f "
                             << "  " << (i*vgrid + j+index) +1<< "  "
                             << ((i+1)*vgrid + j+index) +1<< "  "
                             << ((i+1)*vgrid + (j+1)+index) +1<< "  "
                             << (i*vgrid + (j+1)+index) +1<< "\n";
                }
                index += ugrid*vgrid;
           }
        }
        else
        {
            //**** Parametric components ***/

            uint ugrid=0;
            uint vgrid =0;
            uint index=0;
            for (uint p = 0; p < paramcomp; p += 2)
            {
                 ugrid=LocalScene.componentsinfos.ParametricGrid[p];
                 vgrid=LocalScene.componentsinfos.ParametricGrid[p+1];
                 for (uint i = 0; i < ugrid-1; i ++)
                     for (uint j = 0; j < vgrid-1; j ++)
                 {
                     (stream) << "f "
                              << "  " << (i*vgrid + j+index) +1<< "  "
                              << ((i+1)*vgrid + j +index) +1<< "  "
                              << ((i+1)*vgrid + (j+1)+index) +1<< "  "
                              << (i*vgrid + (j+1)+index) +1<< "\n";
                 }
                 index += ugrid*vgrid;
            }
           // Isosurface components
           startpl = LocalScene.PolyNumber+LocalScene.componentsinfos.MinParametricMeshLines;
           uint kl=  LocalScene.componentsinfos.NbParametricMeshLines;
           for (uint i = kl; i < LocalScene.NbPolygnNbVertexPtMin; i++)
           {
               uint polysize = LocalScene.PolyIndices_localPtMin[i];
               (stream) << "f";
               for (uint j = 0; j < polysize; j++)
               {
                   actualpointindice = LocalScene.PolyIndices_localPt[startpl++]+1;
                   (stream) << "  " << actualpointindice;
               }
               (stream) << "\n";
           }
        }
    }
}

void MathMod::SaveSceneAsObjTrian(int type)
{
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save OBJ file"), "",
                       tr("OBJ Files (*.obj)"));
    QFile data(fileName);
    if (data.open(QFile::ReadWrite | QFile::Truncate))
    {
        uint i;
        QTextStream stream(&data);
        stream.setRealNumberNotation(QTextStream::FixedNotation);
        stream.setRealNumberPrecision(3);
        // save vertices:
        if (type == 1)
        {
            for (i = 0; i < LocalScene.VertxNumber; i++)
            {
                (stream) << "v "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 7]) *
                                  (difMaximum*factx / hauteur_fenetre) - decalage_xo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 8]) *
                                  (difMaximum*facty / hauteur_fenetre) - decalage_yo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 9]) *
                                  (difMaximum*factz / hauteur_fenetre) - decalage_zo)
                         << "  " << LocalScene.ArrayNorVer_localPt[10 * i] << "  "
                         << LocalScene.ArrayNorVer_localPt[10 * i + 1] << "  "
                         << LocalScene.ArrayNorVer_localPt[10 * i + 2] << "\n";
            }
        }
        else
        {
            for (i = 0; i < LocalScene.VertxNumber; i++)
            {
                (stream) << "v "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 7]) *
                                  (difMaximum*factx / hauteur_fenetre) - decalage_xo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 8]) *
                                  (difMaximum*facty / hauteur_fenetre) - decalage_yo)
                         << "  "
                         << float(double(LocalScene.ArrayNorVer_localPt[10 * i + 9]) *
                                  (difMaximum*factz / hauteur_fenetre) - decalage_zo)
                         << "\n";
            }
        }
        for (i = 0; i < LocalScene.PolyNumber; i += 3)
        {
            (stream) << "f "
                     << "  " << LocalScene.PolyIndices_localPt[i] + 1 << "  "
                     << LocalScene.PolyIndices_localPt[i + 1] + 1 << "  "
                     << LocalScene.PolyIndices_localPt[i + 2] + 1 << "\n";
        }
    }
}

MathMod::~MathMod()
{
    delete (timer);
    delete ParObjet;
    delete IsoObjet;
}

void MathMod::PutObjectInsideCube()
{
    BoxMinX = 999999999.0;
    BoxMinY = 999999999.0;
    BoxMinZ = 999999999.0;
    BoxMaxX = -999999999.0;
    BoxMaxY = -999999999.0;
    BoxMaxZ = -999999999.0;
    if ((LocalScene.morph != 1 ||
            (LocalScene.morph == 1 && FistTimecalibrate == 1)) &&
            LocalScene.slider != 1)
    {
        for (uint i = 0; i < LocalScene.VertxNumber; i++)
        {
            if (BoxMinX > LocalScene.ArrayNorVer_localPt[10 * i + 3 + 4])
                BoxMinX = LocalScene.ArrayNorVer_localPt[10 * i + 3 + 4];
            if (BoxMinY > LocalScene.ArrayNorVer_localPt[10 * i + 4 + 4])
                BoxMinY = LocalScene.ArrayNorVer_localPt[10 * i + 4 + 4];
            if (BoxMinZ > LocalScene.ArrayNorVer_localPt[10 * i + 5 + 4])
                BoxMinZ = LocalScene.ArrayNorVer_localPt[10 * i + 5 + 4];

            if (BoxMaxX < LocalScene.ArrayNorVer_localPt[10 * i + 3 + 4])
                BoxMaxX = LocalScene.ArrayNorVer_localPt[10 * i + 3 + 4];
            if (BoxMaxY < LocalScene.ArrayNorVer_localPt[10 * i + 4 + 4])
                BoxMaxY = LocalScene.ArrayNorVer_localPt[10 * i + 4 + 4];
            if (BoxMaxZ < LocalScene.ArrayNorVer_localPt[10 * i + 5 + 4])
                BoxMaxZ = LocalScene.ArrayNorVer_localPt[10 * i + 5 + 4];
        }
        FistTimecalibrate = -1;
        oldminx = BoxMinX; oldminy = BoxMinY; oldminz=BoxMinZ;
        oldmaxx = BoxMaxX; oldmaxy = BoxMaxY; oldmaxz=BoxMaxZ;
        difX = BoxMaxX - BoxMinX;
        difY = BoxMaxY - BoxMinY;
        difZ = BoxMaxZ - BoxMinZ;
        // Recherche du maximum :
        difMaximum = double(difX);
        if (difY > float(difMaximum))
        {
            difMaximum = double(difY);
        }
        if (difZ > float(difMaximum))
        {
            difMaximum = double(difZ);
        }
        /// On va inclure cet objet dans un cube de langueur maximum
        /// egale a "hauteur_fenetre"
        decalage_xo = -double(BoxMinX + BoxMaxX) / 2;
        decalage_yo = -double(BoxMinY + BoxMaxY) / 2;
        decalage_zo = -double(BoxMinZ + BoxMaxZ) / 2;
    }
    for (uint i = 0; i < LocalScene.VertxNumber; i++)
    {
        LocalScene.ArrayNorVer_localPt[10 * i + 7] = float(
                    hauteur_fenetre *
                    (double(LocalScene.ArrayNorVer_localPt[10 * i + 7]) + decalage_xo) /
                    difMaximum);
        LocalScene.ArrayNorVer_localPt[10 * i + 8] = float(
                    hauteur_fenetre *
                    (double(LocalScene.ArrayNorVer_localPt[10 * i + 8]) + decalage_yo) /
                    difMaximum);
        LocalScene.ArrayNorVer_localPt[10 * i + 9] = float(
                    hauteur_fenetre *
                    (double(LocalScene.ArrayNorVer_localPt[10 * i + 9]) + decalage_zo) /
                    difMaximum);
    }
    // The vertices are now fitted: flag the VBO so draw() re-uploads them if
    // it had copied the unfitted ones before this fit ran (repaint racing in
    // between the mesh write and Winitialize_GL()).
    m_fitPendingUpload = true;
    // Cube vertices and indexes
    float longX = wh * float(difX / float(difMaximum)),
          longY = wh * (difY / float(difMaximum)),
          longZ = wh * (difZ / float(difMaximum));
    uint NbVert = LocalScene.VertxNumber;
    CubeStartIndex=NbVert;
    for(uint id=0; id<12; id++)
    {
        LocalScene.ArrayNorVer_localPt[10 * (NbVert+id) + 0] = 0.8f;
        LocalScene.ArrayNorVer_localPt[10 * (NbVert+id) + 1] = 0.8f;
        LocalScene.ArrayNorVer_localPt[10 * (NbVert+id) + 2] = 0.8f;
        LocalScene.ArrayNorVer_localPt[10 * (NbVert+id) + 3] = 1.0f;
    }
    LocalScene.ArrayNorVer_localPt[10 * NbVert + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * NbVert + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * NbVert + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+1) + 7] =  longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+1) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+1) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+2) + 7] =  longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+2) + 8] =  longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+2) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+3) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+3) + 8] =  longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+3) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+4) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+4) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+4) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+5) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+5) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+5) + 9] =  longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+6) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+6) + 8] =  longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+6) + 9] =  longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+7) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+7) + 8] =  longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+7) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+8) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+8) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+8) + 9] = -longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+9) + 7] = -longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+9) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+9) + 9] =  longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+10) + 7] =  longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+10) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+10) + 9] =  longZ;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+11) + 7] =  longX;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+11) + 8] = -longY;
    LocalScene.ArrayNorVer_localPt[10 * (NbVert+11) + 9] = -longZ;
    // Plan vertices and indexes
    PlanStartIndex=NbVert+12;
    for(uint id=0; id<60; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+0] = 0.6f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+1] = 0.6f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+2] = 0.6f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+7] = PlanArray[3*id  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+8] = PlanArray[3*id+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+id)+9] = PlanArray[3*id+2];
    }
    // Axes vertices and indexes
    AxesStartIndex = NbVert+12+60;
    for(uint id=0; id<6; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+0] = (id<2)?2.0f:0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+1] = (id>1)&&(id<4)?2.0f:0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+2] = (id>3)?2.0f:0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+7] = AxeArray[3*id  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+8] = AxeArray[3*id+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+id)+9] = AxeArray[3*id+2];
    }
    // Head of the X Axe
    XStartIndex = NbVert+12+60+6;
    for(uint id=0; id<6; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+0] = (id<2)?2.0f:0.3;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+1] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+2] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+7] = AxeArray[3*(id+6)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+8] = AxeArray[3*(id+6)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+6+id)+9] = AxeArray[3*(id+6)+2];
    }
    // Head of the Y Axe
    YStartIndex = NbVert+12+60+12;
    for(uint id=0; id<6; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+0] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+1] = (id<2)?2.0f:0.3;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+2] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+7] = AxeArray[3*(id+12)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+8] = AxeArray[3*(id+12)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+12+id)+9] = AxeArray[3*(id+12)+2];
    }
    // Head of the Z Axe
    ZStartIndex = NbVert+12+60+18;
    for(uint id=0; id<6; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+0] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+1] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+2] = (id<2)?2.0f:0.3;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+7] = AxeArray[3*(id+18)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+8] = AxeArray[3*(id+18)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+18+id)+9] = AxeArray[3*(id+18)+2];
    }
    // Letter X Axe
    XletterIndex = NbVert+12+60+24;
    for(uint id=0; id<4; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+0] = 2.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+1] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+2] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+7] = AxeArray[3*(id+24)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+8] = AxeArray[3*(id+24)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+24+id)+9] = AxeArray[3*(id+24)+2];
    }
    // Letter Y Axe
    YletterIndex = NbVert+12+60+28;
    for(uint id=0; id<4; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+0] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+1] = 2.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+2] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+7] = AxeArray[3*(id+28)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+8] = AxeArray[3*(id+28)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+28+id)+9] = AxeArray[3*(id+28)+2];
    }
    // Letter Y Axe
    ZletterIndex = NbVert+12+60+32;
    for(uint id=0; id<4; id++)
    {
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+0] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+1] = 0.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+2] = 2.0;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+3] = 1.0f;
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+7] = AxeArray[3*(id+32)  ];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+8] = AxeArray[3*(id+32)+1];
        LocalScene.ArrayNorVer_localPt[10*(NbVert+12+60+32+id)+9] = AxeArray[3*(id+32)+2];
    }
    uint polynb=0;
    uint grid=0;
    if(LocalScene.typedrawing == -1)
    {
        uint sz = LocalScene.componentsinfos.ParametricGrid.size();

        for (uint p = 0; p < sz; p += 2)
        {
            grid= (LocalScene.componentsinfos.ParametricGrid[p]*LocalScene.componentsinfos.ParametricGrid[p+1]);
            if(grid!=0)
                polynb += (LocalScene.componentsinfos.ParametricGrid[p]-1) *
                            (LocalScene.componentsinfos.ParametricGrid[p+1]-1);
            else
                polynb +=0;
        }
    }
    else
        polynb = LocalScene.NbPolygnNbVertexPtMin;
  labelinfos = "";
  if((LocalScene.typedrawing == 1) || (LocalScene.typedrawing == -1))
  {
    // Report the grid actually used to build the mesh, per component: the
    // script "Grid" value when defined in the script, otherwise the global
    // grid slider. Reading the slider mirrors (Xgrid/Ugrid/...) directly gave
    // stale values when the grid came from the script.
    labelinfos = "Grid[";
    bool firstGrid = true;
    if (LocalScene.typedrawing == 1)
    {
        IsoMasterThread *mt = IsoObjet->masterthread;
        for (uint c = 0; c < mt->componentsNumber; c++)
        {
            const uint g = (mt->gridnotnull && c < mt->grid.size())
                               ? mt->grid[c] : mt->XYZgrid;
            if (!firstGrid)
                labelinfos += ",";
            firstGrid = false;
            labelinfos += QString::number(int(g) - CutX) + "x" +
                          QString::number(int(g) - CutY) + "x" +
                          QString::number(int(g) - CutZ);
        }
        if (firstGrid) // no component built yet: fall back to the global grid
            labelinfos += QString::number(Xgrid - CutX) + "x" +
                          QString::number(Ygrid - CutY) + "x" +
                          QString::number(Zgrid - CutZ);
    }
    else
    {
        // Parametric: the (u,v) grid actually used per component (filled by
        // ParamBuild from the script "Grid" or the u/v sliders).
        const std::vector<uint> &pg = LocalScene.componentsinfos.ParametricGrid;
        for (size_t p = 0; p + 1 < pg.size(); p += 2)
        {
            if (!firstGrid)
                labelinfos += ",";
            firstGrid = false;
            labelinfos += QString::number(pg[p]) + "x" +
                          QString::number(pg[p + 1]);
        }
        if (firstGrid) // no component built yet: fall back to the u/v sliders
            labelinfos += QString::number(Ugrid - CutU) + "x" +
                          QString::number(Vgrid - CutV);
    }
    labelinfos += "]";
  }
  labelinfos+=" Vertices["+QString::number(LocalScene.VertxNumber)+"]"+
                           " Triangls["+QString::number(LocalScene.PolyNumber/3)+"]"+
                           " Polygons["+QString::number(polynb)+"]";
  if(LocalScene.morph==-1)
       labelinfos+=" X["+QString::number(BoxMinX,'g',3)+","+QString::number(BoxMaxX,'g',3)+"]\
 Y["+QString::number(BoxMinY,'g',3)+","+QString::number(BoxMaxY,'g',3)+"]\
 Z["+QString::number(BoxMinZ,'g',3)+","+QString::number(BoxMaxZ,'g',3)+"]";
else
       labelinfos+=" X["+QString::number(oldminx,'g',3)+","+QString::number(oldmaxx,'g',3)+"]\
 Y["+QString::number(oldminy,'g',3)+","+QString::number(oldmaxy,'g',3)+"]\
 Z["+QString::number(oldminz,'g',3)+","+QString::number(oldmaxz,'g',3)+"]";

   if(LocalScene.typedrawing == 1)
   {
       IsoObjet->message = (labelinfos + QString::fromStdString(IsoObjet->message)).toStdString();
       IsoObjet->emitUpdateMessageSignal();
       IsoObjet->message = "";
   }
   else if(LocalScene.typedrawing == -1)
        {
           ParObjet->message = (labelinfos + QString::fromStdString(ParObjet->message)).toStdString();
           ParObjet->emitUpdateMessageSignal();
           ParObjet->message = "";
        }
       else
       {
           IsoObjet->message = (labelinfos + " ISO:" + QString::fromStdString(IsoObjet->message) + " PAR:" + QString::fromStdString(ParObjet->message)).toStdString();
           IsoObjet->emitUpdateMessageSignal();
           IsoObjet->message = "";
           ParObjet->message = "";
       }
}

void MathMod::png()
{
    LocalScene.png_ok *= -1;
}

void MathMod::jpg()
{
    LocalScene.jpg_ok *= -1;
}

void MathMod::bmp()
{
    LocalScene.bmp_ok *= -1;
}

void MathMod::quality(int c)
{
    LocalScene.quality_image = c;
}

void MathMod::colorstype(int c)
{
    LocalScene.colortype = c;
}

void MathMod::colorstypeParIso(int c)
{
    LocalScene.colortype = LocalScene.colortypeParam = c;
}

void MathMod::colorstypeParam(int c)
{
    LocalScene.colortypeParam = c;
}

void MathMod::redSpec(int cl)
{
    lightSpecular[0] = (cl/ 100.0f);
    LocalScene.ShininessValUpdated=true;
    update();
}

void MathMod::greenSpec(int cl)
{
    lightSpecular[1] = (cl/ 100.0f);
    LocalScene.ShininessValUpdated=true;
    update();
}

void MathMod::blueSpec(int cl)
{
    lightSpecular[2] = (cl/ 100.0f);
    LocalScene.ShininessValUpdated=true;
    update();
}

void MathMod::redAmb(int cl)
{
    lightAmbient[0] = (cl/ 100.0f);
    LocalScene.AmbientValUpdated=true;
    update();
}

void MathMod::greenAmb(int cl)
{
    lightAmbient[1] = (cl/ 100.0f);
    LocalScene.AmbientValUpdated=true;
    update();
}

void MathMod::blueAmb(int cl)
{
    lightAmbient[2] = (cl/100.0f);
    LocalScene.AmbientValUpdated=true;
    update();
}

void MathMod::transAmb(int cl)
{
    lightAmbient[3] = (cl/100.0f);
    LocalScene.AmbientValUpdated=true;
    update();
}

void MathMod::redDiff(int cl)
{
    lightDiffuse[0] = (cl/100.0f);
    LocalScene.DiffuseValUpdated=true;
    update();
}

void MathMod::greenDiff(int cl)
{
    lightDiffuse[1] = (cl/100.0f);
    LocalScene.DiffuseValUpdated=true;
    update();
}

void MathMod::blueDiff(int cl)
{
    lightDiffuse[2] = (cl/100.0f);
    LocalScene.DiffuseValUpdated=true;
    update();
}

void MathMod::transDiff(int cl)
{
    lightDiffuse[3] = (cl/ 100.0f);
    LocalScene.DiffuseValUpdated=true;
    update();
}

void MathMod::glfrontfacesupp(int val)
{
    LocalScene.glFrontFacingSupport = val;
    LocalScene.FrontSurfValUpdated=true;
    update();
}

void MathMod::drawCube()
{
    glLineWidth(1.0);
    glUniform1i(uniformThereisRGBA, 0);
    glDrawArrays(GL_LINE_STRIP,CubeStartIndex, 12);
    glUniform1i(uniformThereisRGBA, 1);
}

void MathMod::DrawPariso(ObjectProperties *scene, uint ParisoTypeIndex,
                         bool opaqueOnly, bool transparentOnly)
{
    if (opaqueOnly && transparentOnly)
        return;
    uint idx = 0;
    for (uint i = 0; i < ParisoTypeIndex; i++)
        idx += scene->componentsinfos.NbComponentsType[i];
    int start_triangle = scene->componentsinfos.ParisoTriangle[2 * idx];
    float frontcl[4], backcl[4];
    // Shared empty vector used as a fallback for per-component counts when
    // the recording was not done (keeps the guarded bindings valid).
    static const std::vector<uint> emptyPerCompCounts;
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(scene->polyfactor, scene->polyunits);
    // The fill never uses the grid color: set it explicitly instead of relying
    // on the wireframe draw functions to leave it at 0 (a stale 1 here would
    // tint the whole surface with gridcol, alpha 0.08).
    glUniform1i(uniformdrawgridColor, 0);
    if (!scene->componentsinfos.ThereisRGBA[ParisoTypeIndex])
    {
        for (uint j = 0; j < 4; j++)
        {
            frontcl[j] = scene->frontcols[j];
            backcl[j] = scene->backcols[j];
        }
        glUniform1i(uniformThereisRGBA, 1);
        glUniform1i(uniformHSVactive, 0);
        glUniform4fv(uniformFrontColor, 1, frontcl);
        glUniform4fv(uniformBackColor, 1, backcl);
    }
    else
    {
        // HSV textures are converted to RGB per-vertex on the CPU (see
        // HsvChannelsToRgb): interpolating the raw hue across an arg()
        // branch cut tears the surface, the converted color does not.
        // All vertex-color producers now emit RGB, so the shader-side
        // per-fragment hsv2rgb stays disabled.
        glUniform1i(uniformHSVactive, 0);
        glUniform1i(uniformThereisRGBA, 0);
    }

    if (scene->componentsinfos.ThereisCND[ParisoTypeIndex])
    {
        // CND path: the object is drawn as 3 triangle blocks (the blocks span
        // all of the object's components), but each component is drawn with its
        // own colors/texture. The per-component triangle ranges inside each
        // block are recorded during CNDCalculation (per-component counts).
        // The uniform is reset at the end of this call so that the
        // wireframe/axes/plan draws that follow keep the existing coloring.
        const uint nbCmp = scene->componentsinfos.NbComponentsType[ParisoTypeIndex];
        const uint nNo  = scene->componentsinfos.NbTrianglesNoCND[ParisoTypeIndex];
        const uint nVer = scene->componentsinfos.NbTrianglesVerifyCND[ParisoTypeIndex];
        // Per-component triangle counts for each block (guarded: empty when
        // the per-component recording was not done).
        const std::vector<uint> &perNo  = (ParisoTypeIndex < scene->componentsinfos.NbTrianglesNoCND_perComp.size())
                                          ? scene->componentsinfos.NbTrianglesNoCND_perComp[ParisoTypeIndex] : emptyPerCompCounts;
        const std::vector<uint> &perVer = (ParisoTypeIndex < scene->componentsinfos.NbTrianglesVerifyCND_perComp.size())
                                          ? scene->componentsinfos.NbTrianglesVerifyCND_perComp[ParisoTypeIndex] : emptyPerCompCounts;
        const std::vector<uint> &perNot = (ParisoTypeIndex < scene->componentsinfos.NbTrianglesNotVerifyCND_perComp.size())
                                          ? scene->componentsinfos.NbTrianglesNotVerifyCND_perComp[ParisoTypeIndex] : emptyPerCompCounts;
        const size_t block0 = size_t(start_triangle);
        const size_t block1 = block0 + size_t(3 * nNo);
        const size_t block2 = block1 + size_t(3 * nVer);
        uint accNo = 0, accVer = 0, accNot = 0;
        for (uint c = 0; c < nbCmp; c++)
        {
            uint cmpIndex = idx + c;
            if (!scene->componentsinfos.ShowParIsoCmp[cmpIndex])
            {
                accNo += (c < perNo.size() ? perNo[c] : 0);
                accVer += (c < perVer.size() ? perVer[c] : 0);
                accNot += (c < perNot.size() ? perNot[c] : 0);
                continue;
            }
            // Two-pass transparency: each pass only draws its subset of
            // components (opaque compounds keep depth occlusion).
            const bool isTransp = ComponentIsTransparent(scene, cmpIndex);
            if ((opaqueOnly && isTransp) || (transparentOnly && !isTransp))
            {
                accNo += (c < perNo.size() ? perNo[c] : 0);
                accVer += (c < perVer.size() ? perVer[c] : 0);
                accNot += (c < perNot.size() ? perNot[c] : 0);
                continue;
            }
            uint nNo_c  = (c < perNo.size() ? perNo[c] : 0);
            uint nVer_c = (c < perVer.size() ? perVer[c] : 0);
            uint nNot_c = (c < perNot.size() ? perNot[c] : 0);
            // Per-component uniforms + image texture (same pattern as the
            // non-CND path).
            if (!ComponentUsesVertexColors(cmpIndex, ParisoTypeIndex))
            {
                for (uint j = 0; j < 4; j++)
                {
                    frontcl[j] = scene->frontcols[4 * cmpIndex + j];
                    backcl[j] = scene->backcols[4 * cmpIndex + j];
                }
                glUniform1i(uniformThereisRGBA, 1);
                glUniform4fv(uniformFrontColor, 1, frontcl);
                glUniform4fv(uniformBackColor, 1, backcl);
            }
            else
            {
                glUniform1i(uniformThereisRGBA, 0);
            }
            BindImageTextureForComponent(cmpIndex);
            if (nNo_c > 0)
            {
                size_t Offset0 = (block0 + 3 * size_t(accNo))*sizeof( GL_FLOAT);
                glDrawElements(
                    GL_TRIANGLES,
                    int(3 * nNo_c),
                    GL_UNSIGNED_INT, (void *)(Offset0));
            }
            if (scene->cndoptions[0] && nVer_c > 0)
            {
                size_t Offset1 = (block1 + 3 * size_t(accVer))*sizeof( GL_FLOAT);
                glDrawElements(
                    GL_TRIANGLES,
                    int(3 * nVer_c),
                    GL_UNSIGNED_INT, (void *)(Offset1));
            }
            if (scene->cndoptions[1] && nNot_c > 0)
            {
                size_t Offset2 = (block2 + 3 * size_t(accNot))*sizeof( GL_FLOAT);
                glDrawElements(
                    GL_TRIANGLES,
                    int(3 * nNot_c),
                    GL_UNSIGNED_INT,
                    (void *)(Offset2));
            }
            accNo += nNo_c;
            accVer += nVer_c;
            accNot += nNot_c;
        }
    }
    else
    {
        for (uint i = 0; i < scene->componentsinfos.NbComponentsType[ParisoTypeIndex]; i++)
        {
            uint cmpIndex = idx + i;
            if (scene->componentsinfos.ShowParIsoCmp[cmpIndex])
            {
                // Two-pass transparency: each pass only draws its subset of
                // components (opaque compounds keep depth occlusion).
                if ((opaqueOnly && ComponentIsTransparent(scene, cmpIndex)) ||
                    (transparentOnly && !ComponentIsTransparent(scene, cmpIndex)))
                    continue;
                if (!ComponentUsesVertexColors(cmpIndex, ParisoTypeIndex))
                {
                    for (uint j = 0; j < 4; j++)
                    {
                        frontcl[j] = scene->frontcols[4 * cmpIndex + j];
                        backcl[j] = scene->backcols[4 * cmpIndex + j];
                    }
                    glUniform1i(uniformThereisRGBA, 1);
                    glUniform4fv(uniformFrontColor, 1, frontcl);
                    glUniform4fv(uniformBackColor, 1, backcl);
                }
                else
                {
                    glUniform1i(uniformThereisRGBA, 0);
                }
                // Per-component image texture (one image per component).
                BindImageTextureForComponent(cmpIndex);
                size_t Offset = scene->componentsinfos.ParisoTriangle[2*(i+idx)]*sizeof( GL_FLOAT);
                glDrawElements(
                    GL_TRIANGLES,
                    int(3 * scene->componentsinfos.ParisoTriangle[2 * (i + idx) + 1]),GL_UNSIGNED_INT,(void *)(Offset));
            }
        }
    }
    // Reset the image texture uniform so the wireframe/axes/plan draws that
    // follow this call keep the existing coloring.
    glUniform1i(uniformUseImageTexture, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_POLYGON_OFFSET_FILL);
}

void MathMod::normOk()
{
    LocalScene.norm *= -1;
    update();
}

void MathMod::boundingboxOk()
{
    LocalScene.boundingbox *= -1;
}

void MathMod::run() {
    update();
}

bool MathMod::timeractif()
{
    return (LocalScene.anim == 1);
}

void MathMod::stoptimer()
{
    timer->stop();
    update();
}

void MathMod::starttimer()
{
    timer->start(latence,this);
}

void MathMod::restarttimer(int newlatence)
{
    latence = newlatence;
    if (LocalScene.anim == 1)
    {
        timer->stop();
        timer->start(latence, this);
    }
}
#include <vector>
#include <algorithm>
#include <cstdint>
#include <limits>

// Call this whenever the model/view rotation changes while transparency is active.
// Sorts one contiguous range of triangle indices back-to-front (farthest from
// the camera first) so that alpha blending produces correct occlusion. The CPU-
// side index array is sorted in place (it stays the source of truth for the next
// sort and for CopyData re-uploads) and only the sorted range is re-uploaded to
// the element VBO at bufferByteOffset.
void MathMod::SortTransparentIndices(
    const float* vertices,           // Pointer to interleaved vertex array (color/normal/position)
    size_t vertexStrideFloats,       // Number of floats per vertex (10 for interleaved color/normal/position)
    size_t positionOffsetFloats,     // Float offset of the position within a vertex (7 for this layout)
    uint* indices,                   // CPU-side index array (sorted in place)
    size_t startIndex,               // First index of the range (index offset, multiple of 3)
    size_t rangeTriangles,           // Number of triangles in the range
    const float* modelViewMatrix,    // Column-major 4x4 matrix (standard OpenGL layout)
    GLuint indexBufferId,            // GL_ELEMENT_ARRAY_BUFFER VBO
    size_t bufferByteOffset)         // Byte offset of the range in the VBO (= startIndex * sizeof(GLuint))
{
    if (rangeTriangles == 0 || indices == nullptr || vertices == nullptr)
        return;

    // Extract the 3rd row (Z-axis in view space) from the column-major ModelView matrix
    // Column-major indices for row 2 are: [2], [6], [10]
    const float m2  = modelViewMatrix[2];
    const float m6  = modelViewMatrix[6];
    const float m10 = modelViewMatrix[10];
    // Note: translation (m14) is constant for all vertices, so we can omit it for sorting!

    // Pass 1: centroid view-space depth into a reusable scratch buffer (no
    // per-call allocation), tracking the min/max for the histogram.
    if (sortTriBuf.size() < rangeTriangles)
        sortTriBuf.resize(rangeTriangles);
    float zmin =  1e30f, zmax = -1e30f;
    for (size_t t = 0; t < rangeTriangles; ++t) {
        TriangleDepth& tr = sortTriBuf[t];
        tr.i0 = indices[startIndex + t * 3 + 0];
        tr.i1 = indices[startIndex + t * 3 + 1];
        tr.i2 = indices[startIndex + t * 3 + 2];

        const float* v0 = vertices + tr.i0 * vertexStrideFloats + positionOffsetFloats;
        const float* v1 = vertices + tr.i1 * vertexStrideFloats + positionOffsetFloats;
        const float* v2 = vertices + tr.i2 * vertexStrideFloats + positionOffsetFloats;

        // Sum of vertex positions (no need to divide by 3; scalar factor preserves order)
        float sumX = v0[0] + v1[0] + v2[0];
        float sumY = v0[1] + v1[1] + v2[1];
        float sumZ = v0[2] + v1[2] + v2[2];

        // View-space Z proportional to centroid depth
        tr.depthZ = m2 * sumX + m6 * sumY + m10 * sumZ;
        if (tr.depthZ < zmin) zmin = tr.depthZ;
        if (tr.depthZ > zmax) zmax = tr.depthZ;
    }

    // Degenerate range (a single depth level, or non-finite data): the current
    // order is already "correct enough" — skip the sort and the re-upload.
    if (!(zmax > zmin) || (zmax - zmin) < 1e-6f)
        return;

    // Histogram (bucket) sort in O(n): 1024 depth buckets instead of the
    // O(n log n) comparison sort — much cheaper per rotation frame on large
    // meshes. Ties inside a bucket keep their previous relative order, which
    // is visually identical to an exact sort (they carry no meaningful depth
    // difference).
    static const uint32_t NBuckets = 1024;
    if (sortBucketCursor.size() < NBuckets)
        sortBucketCursor.resize(NBuckets);
    uint32_t* cursor = sortBucketCursor.data();
    std::fill_n(cursor, NBuckets, 0u);
    const float scale = (float)(NBuckets - 1) / (zmax - zmin);
    auto binOf = [zmin, scale](float d) -> uint32_t {
        if (!(d >= zmin)) d = zmin;   // NaN / out-of-range guard
        uint32_t b = (uint32_t)((d - zmin) * scale);
        return (b < NBuckets) ? b : (NBuckets - 1);
    };
    for (size_t t = 0; t < rangeTriangles; ++t)
        cursor[binOf(sortTriBuf[t].depthZ)]++;
    uint32_t acc = 0;
    for (uint32_t b = 0; b < NBuckets; ++b) {
        uint32_t c = cursor[b];
        cursor[b] = acc;
        acc += c;
    }

    // Scatter: write the triangles directly into the index range in depth
    // order (farthest first). Reads come from the scratch buffer, so writing
    // into the (aliased) range is safe; whole triangles move as units, so
    // every 3-index group still forms a valid triangle / line loop.
    uint* range = indices + startIndex;
    for (size_t t = 0; t < rangeTriangles; ++t) {
        uint* dst = range + (size_t)cursor[binOf(sortTriBuf[t].depthZ)]++ * 3;
        dst[0] = sortTriBuf[t].i0;
        dst[1] = sortTriBuf[t].i1;
        dst[2] = sortTriBuf[t].i2;
    }

    // Upload the reordered range to the GPU
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBufferId);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)bufferByteOffset,
                    (GLsizeiptr)(rangeTriangles * 3 * sizeof(uint32_t)),
                    range);
}

void MathMod::BuildWireframeBuffers(ObjectProperties *scene, bool buildWire, bool buildMin)
{
    // The mesh counts/pointers (PolyNumber, PolyIndices_localPt,
    // PolyIndices_localPtMin, ...) can be mid-update or dangling while a
    // computation thread is writing the scene arrays: bail out instead of
    // reading them. The buffers are rebuilt once the computation finishes
    // (finished() -> UpdateGL() -> update() -> draw()).
    if ((ParObjet != nullptr && ParObjet->isRunning())
            || (IsoObjet != nullptr && IsoObjet->isRunning()))
        return;
    if (buildWire)
    {
        // Every triangle loop (a,b,c) becomes the three independent line
        // segments (a,b), (b,c), (c,a) stored as index pairs for GL_LINES:
        // one contiguous buffer, one draw call, and no connector segments
        // between triangles (a single GL_LINE_STRIP would join consecutive
        // triangles with a spurious chord).
        const uint ntri = scene->PolyNumber / 3;
        wireBuf.clear();
        wireBuf.reserve((size_t)ntri * 6);
        const uint* src = scene->PolyIndices_localPt;
        for (uint t = 0; t < ntri; t++)
        {
            wireBuf.push_back(src[3 * t + 0]);
            wireBuf.push_back(src[3 * t + 1]);
            wireBuf.push_back(src[3 * t + 1]);
            wireBuf.push_back(src[3 * t + 2]);
            wireBuf.push_back(src[3 * t + 2]);
            wireBuf.push_back(src[3 * t + 0]);
        }
        if (wireBuf.empty())
            wireCount = 0;
        else
        {
            if (wireVbo == 0)
                glGenBuffers(1, &wireVbo);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)wireBuf.size() * sizeof(uint),
                         wireBuf.data(), GL_DYNAMIC_DRAW);
            wireCount = (uint)wireBuf.size();
        }
    }
    if (buildMin)
    {
        // Minimal topology polygons live after the triangle indices in the same
        // CPU array. Each polygon becomes independent GL_LINES index pairs:
        // a loop (p0..pk-1) gives the pairs (p0,p1)..(pk-2,pk-1),(pk-1,p0);
        // a strip line gives (p0,p1)..(pk-2,pk-1). Pairs (instead of one long
        // strip) keep polygons disconnected - no spurious chords between them.
        const uint* mt = scene->PolyIndices_localPt + scene->PolyNumber;
        const uint kl = scene->componentsinfos.NbParametricMeshLines;
        const int td = scene->typedrawing;
        minTopoBuf.clear();
        minTopoBuf.reserve(2 * ((size_t)scene->NbPolygnNbVertexPtMinSize + scene->NbPolygnNbVertexPtMin));
        uint off = 0;
        for (uint i = 0; i < scene->NbPolygnNbVertexPtMin; i++)
        {
            const uint s = scene->PolyIndices_localPtMin[i];
            const bool isLoop = (td == 1) || (td != -1 && i >= kl);
            const uint npairs = isLoop ? s : (s > 1 ? s - 1 : 0);
            for (uint j = 0; j < npairs; j++)
            {
                const uint next = (j + 1 < s) ? j + 1 : 0;
                minTopoBuf.push_back(mt[off + j]);
                minTopoBuf.push_back(mt[off + next]);
            }
            off += s;
        }
        if (minTopoBuf.empty())
            minTopoCount = 0;
        else
        {
            if (minTopoVbo == 0)
                glGenBuffers(1, &minTopoVbo);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, minTopoVbo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)minTopoBuf.size() * sizeof(uint),
                         minTopoBuf.data(), GL_DYNAMIC_DRAW);
            minTopoCount = (uint)minTopoBuf.size();
            minTopoTypeDrawing = td;
        }
    }
    // Restore the main element buffer binding for the rest of the frame.
    if (vbo[1] != 0)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
}

void MathMod::EnsureWireframeBuffers(ObjectProperties *scene, bool force)
{
    // Does this scene have CND triangles drawn as line loops?
    bool cndDrawn = false;
    if (scene->activarecnd && (scene->cndoptions[2] || scene->cndoptions[3] || scene->cndoptions[4]))
        for (size_t i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
            if (scene->componentsinfos.ThereisCND[i])
            {
                cndDrawn = true;
                break;
            }
    // The wire buffer is also built when compounds are selected: their
    // yellowish mesh lines are drawn even with the triangles grid deactivated
    // (the selected compounds are the visual indication of the selection).
    bool anySelected = false;
    for (const auto &b : m_selectedComponents)
        if (b)
        {
            anySelected = true;
            break;
        }
    const bool wireActive = (scene->triangles == 1) || cndDrawn || anySelected;
    const bool minActive  = (scene->mesh == 1);
    if (!wireActive && !minActive)
        return;
    // A buffer is fresh when we were not forced to rebuild it, it exists, and
    // (for the minimal-topology buffer) it was built for the current draw type.
    const bool wireFresh = !force && wireCount != 0;
    const bool minFresh  = !force && minTopoCount != 0 && minTopoTypeDrawing == scene->typedrawing;
    if (wireFresh && minFresh)
        return;
    BuildWireframeBuffers(scene, wireActive && !wireFresh, minActive && !minFresh);
}

void MathMod::CreateShaderProgram()
{
    int IsCompiled_VS, IsCompiled_FS;
    GLuint vertexshader, fragmentshader;
    char *vertexInfoLog;
    char *fragmentInfoLog;
    char *shaderProgramInfoLog;
    int IsLinked;
    int maxLength;
    const int MAX_LENGTH = 2048;
    char log[MAX_LENGTH];
    int logLength = 0;
    bool shaderValid;

    shaderprogramId = glCreateProgram();
    //+++++++++++++++++++++++++++++++//
    //++++++++ Vertex shader ++++++++//
    //+++++++++++++++++++++++++++++++//
    vertexshader = glCreateShader(GL_VERTEX_SHADER);
    shaderValid = glIsShader(vertexshader);
    if (!shaderValid)
    {
        std::cout << "Could not create Vertex Shader!";
    }
    static const char *c_str_vertex =

            R"(
            #ifdef GL_ES
            precision mediump float;
            precision mediump int;
            #endif
            // uniforms
            uniform mat4 matrixModelView;
            uniform mat4 matrixNormal;
            uniform mat4 matrixModelViewProjection;
            uniform int glFrontFacing_1;
            // vertex attribs (input)
            attribute vec3 vertexPosition;
            attribute vec3 vertexNormal;
            attribute vec4 vertexColor;
            attribute vec2 vertexUV;
            // varyings (output)
            varying vec3 esVertex, esNormal;
            varying vec4 color;
            varying vec4 v_position;
            varying vec2 v_uv;
            varying vec3 v_objectPos;
            void main()
            {
                // One model-view transform per vertex: reused for the varying and
                // for the back-facing position term (negating the result instead
                // of a second multiply with -matrixModelView).
                vec4 mvPosition = matrixModelView * vec4(vertexPosition, 1.0);
                esVertex = mvPosition.xyz;
                esNormal = vec3(matrixNormal * vec4(vertexNormal, 1.0));
//esNormal = vec3(matrixNormal * vec4(vertexNormal, 0.0));
                color = vertexColor;
                v_uv = vertexUV;
                v_objectPos = vertexPosition;
                if(glFrontFacing_1 == 0)
                {
                    v_position = -mvPosition;
                }
                gl_Position =  matrixModelViewProjection * vec4(vertexPosition, 1.0);
            }
            )";

/*
            R"(#version 300 es
            #ifdef GL_ES
            // Set default precision to medium
            precision mediump int;
            precision mediump float;
            #endif
            // uniforms
            uniform mat4 matrixModelView;
            uniform mat4 matrixNormal;
            uniform mat4 matrixModelViewProjection;
            uniform int glFrontFacing_1;
            // vertex attribs (input)
            in vec3 vertexPosition;
            in vec3 vertexNormal;
            in vec4 vertexColor;
            // varyings (output)
            out vec3 esVertex, esNormal;
            out vec4 color;
            out vec4 v_position;
            void main()
            {
                esVertex = vec3(matrixModelView * vec4(vertexPosition, 1.0));
                esNormal = vec3(matrixNormal * vec4(vertexNormal, 1.0));
                color = vertexColor;
                if(glFrontFacing_1 == 0)
                {
                    v_position = -matrixModelView * vec4 (vertexPosition, 1.0);
                }
                gl_Position =  matrixModelViewProjection * vec4(vertexPosition, 1.0);
            }
            )";
*/
    glShaderSource(vertexshader, 1, &c_str_vertex, NULL);
    glCompileShader(vertexshader);
    glGetShaderiv(vertexshader, GL_COMPILE_STATUS, &IsCompiled_VS);
    if(IsCompiled_VS==GL_FALSE)
    {
       QMessageBox msgBox;
       glGetShaderiv(vertexshader, GL_INFO_LOG_LENGTH, &maxLength);
       vertexInfoLog = (char *)malloc(maxLength);
       glGetShaderInfoLog(vertexshader, maxLength, &maxLength, vertexInfoLog);
       std::string vertexInfoLogString = std::string(vertexInfoLog);
       msgBox.setText(tr("Error : ") + QString::fromStdString(std::string(vertexInfoLog)));
       msgBox.adjustSize();
       msgBox.exec();
    }

    //++++++++++++++++++++++++++//
    //++++++ Fragment shader +++//
    //++++++++++++++++++++++++++//
    fragmentshader = glCreateShader(GL_FRAGMENT_SHADER);
    shaderValid = glIsShader(fragmentshader);
    if (!shaderValid)
    {
        std::cout << "Could not create Fragment Shader!";
    }
    static const char *c_str_fragment =

            R"(
            #ifdef GL_ES
            precision mediump float;
            precision mediump int;
            #endif
            // uniforms
            uniform vec4 frontColor;
            uniform vec4 backColor;
            uniform vec4 gridColor;
            uniform vec4 lightPosition;
            uniform vec4 lightAmbient;
            uniform vec4 lightDiffuse;
            uniform vec4 lightSpecular;
            uniform int hsvactive;
            uniform int thereisRGBA;
            uniform int drawgridColor;
            uniform float shininess;
            uniform int glFrontFacing_2;
            uniform sampler2D imageTexture;
            uniform int useImageTexture;
            uniform int imageTextureProjection;
            uniform int useMaterialColor;
            uniform vec4 materialColor;
            uniform float materialSpecTint;
            uniform vec2 materialReflect; // { min, max } reflection amounts
            // varyings
            varying vec3 esVertex, esNormal;
            varying vec4 color;
            varying vec4 v_position;
            varying vec2 v_uv;
            varying vec3 v_objectPos;

            // All components are in the range [0…1], including hue.
            vec3 hsv2rgb(vec3 c)
            {
                vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
                vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
                return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
            }

            void main()
            {
                vec4 color1=color;
                vec3 normal = normalize(esNormal);
                if(glFrontFacing_2 == 1)
                {
                    if(gl_FrontFacing == false)
                    {
                        normal *= -1.0;
                        if(thereisRGBA ==1)
                        {
                            color1=backColor;
                        }

                    }
                    else
                    {
                        if(thereisRGBA ==1)
                        {
                            color1=frontColor;
                        }
                    }
                }
                else
                {
                    if(dot(normal, v_position.xyz) <= 0.0)
                    {
                        normal *= -1.0;
                        if(thereisRGBA ==1)
                        {
                            color1=backColor;
                        }
                    }
                    else
                    {
                        if(thereisRGBA ==1)
                        {
                            color1=frontColor;
                        }
                    }
                }
                if(drawgridColor == 1)
                {
                    color1=gridColor;
                }
                vec3 light;
                if(lightPosition.w == 0.0)
                {
                    light = normalize(lightPosition.xyz);
                }
                else
                {
                    light = normalize(lightPosition.xyz - esVertex);
                }
                if(hsvactive == 1)
                    color1 = vec4(hsv2rgb(color1.xyz), color1.w);
                // Image-as-texture: sample the image. Grid-color draws
                // (wireframes) keep the grid color instead of the image.
                if(useImageTexture == 1 && drawgridColor == 0)
                {
                    vec2 texUV = v_uv;
                    if(imageTextureProjection == 1)
                    {
                        // Spherical projection: equirectangular mapping of the
                        // object-space position (object is centered at the origin).
                        float len = length(v_objectPos);
                        if(len > 1e-6)
                        {
                            vec3 p = v_objectPos / len;
                            float theta = atan(p.y, p.x);           // longitude: -pi..pi
                            float phi = acos(clamp(p.z, -1.0, 1.0)); // latitude: 0..pi
                            texUV = vec2(theta / (2.0 * 3.141592653589793) + 0.5, phi / 3.141592653589793);
                        }
                    }
                    color1 = texture2D(imageTexture, texUV);
                }
                // Material preset (synced with the ray tracer): override the
                // surface color with the material pigment. The wireframe/grid
                // color keeps its own color (drawgridColor == 1).
                if(useMaterialColor == 1 && drawgridColor == 0)
                {
                    color1 = vec4(materialColor.rgb, color1.a);
                }
                vec3 view = normalize(-esVertex);
                vec3 halfv = normalize(light + view);





                vec4 fragColor = lightAmbient * color1;
                float dotNL = max(dot(normal, light), 0.0);
                fragColor += lightDiffuse* color1 * dotNL;          // add diffuse
                float dotNH = max(dot(normal, halfv), 0.0);
                // Specular highlight: tinted by the surface color by default;
                // with a material preset it follows materialSpecTint (white
                // for dielectrics, pigment-tinted for metals).
                vec4 specCol = color1;
                if(useMaterialColor == 1 && drawgridColor == 0)
                    specCol = vec4(mix(vec3(1.0), color1.rgb, materialSpecTint), color1.a);
                fragColor += (pow(dotNH, shininess) * lightSpecular) * specCol; // add specular
                // Reflection compensation: the GL viewer has no reflection
                // pass, and metals (Gold, Brass, ...) get their luminosity
                // from reflections — without this term they would render
                // almost black. Approximate the mirror reflection with a
                // fresnel-weighted mix of the material's min/max amounts,
                // tinted by the pigment (metallic reflections).
                if(useMaterialColor == 1 && drawgridColor == 0 &&
                   (materialReflect.x > 0.0 || materialReflect.y > 0.0))
                {
                    float rfres = pow(1.0 - max(dot(normal, view), 0.0), 5.0);
                    float reflAmt = mix(materialReflect.x, materialReflect.y, rfres);
                    fragColor += vec4(materialColor.rgb * reflAmt, 0.0);
                }
                // set frag color
                //gl_FragColor = (hsvactive == 1)? vec4(hsv2rgb(fragColor.xyz), fragColor.w) : fragColor;
                gl_FragColor = fragColor;

                /*
                vec3 litRGB = lightAmbient.rgb * color1.rgb;
                float dotNL = max(dot(normal, light), 0.0);
                litRGB += lightDiffuse.rgb * color1.rgb * dotNL;
                float dotNH = max(dot(normal, halfv), 0.0);
                litRGB += (pow(dotNH, shininess) * lightSpecular.rgb) * color1.rgb;
                gl_FragColor = vec4(litRGB, color1.a);
                */
            }
            )";

/*
            R"(#version 300 es
            #ifdef GL_ES
            // Set default precision to medium
            precision mediump int;
            precision mediump float;
            #endif
            // uniforms
            uniform vec4 frontColor;
            uniform vec4 backColor;
            uniform vec4 gridColor;
            uniform vec4 lightPosition;
            uniform vec4 lightAmbient;
            uniform vec4 lightDiffuse;
            uniform vec4 lightSpecular;
            uniform int hsvactive;
            uniform int thereisRGBA;
            uniform int drawgridColor;
            uniform float shininess;
            uniform int glFrontFacing_2;
            // varyings
            //layout(location=0) out vec3 esVertex;
            //layout(location=1) out vec3 esNormal;
            //layout(location=2) out vec4 color;
            //layout(location=3) out vec4 v_position;

            in vec3 esVertex, esNormal;
            in vec4 color, v_position;
            layout(location = 0) out vec4 fragColor;

            // All components are in the range [0…1], including hue.
            vec3 hsv2rgb(vec3 c)
            {
                vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
                vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
                return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
            }

            void main()
            {
                vec4 color1=color;
                vec3 normal = normalize(esNormal);
                if(glFrontFacing_2 == 1)
                {
                    if(gl_FrontFacing == false)
                    {
                        normal *= -1.0;
                        if(thereisRGBA ==1)
                        {
                            color1=backColor;
                        }

                    }
                    else
                    {
                        if(thereisRGBA ==1)
                        {
                            color1=frontColor;
                        }
                    }
                }
                else
                {
                    if(dot(normal, v_position.xyz) <= 0.0)
                    {
                        normal *= -1.0;
                        if(thereisRGBA ==1)
                        {
                            color1=backColor;
                        }
                    }
                    else
                    {
                        if(thereisRGBA ==1)
                        {
                            color1=frontColor;
                        }
                    }
                }
                if(drawgridColor == 1)
                {
                    color1=gridColor;
                }
                vec3 light;
                if(lightPosition.w == 0.0)
                {
                    light = normalize(lightPosition.xyz);
                }
                else
                {
                    light = normalize(lightPosition.xyz - esVertex);
                }
                if(hsvactive == 1)
                    color1 = vec4(hsv2rgb(color1.xyz), color1.w);
                vec3 view = normalize(-esVertex);
                vec3 halfv = normalize(light + view);
                fragColor = lightAmbient * color1;
                float dotNL = max(dot(normal, light), 0.0);
                fragColor += lightDiffuse* color1 * dotNL;          // add diffuse
                float dotNH = max(dot(normal, halfv), 0.0);
                fragColor += (pow(dotNH, shininess) * lightSpecular) * color1; // add specular
                // set frag color
                //gl_FragColor = (hsvactive == 1)? vec4(hsv2rgb(fragColor.xyz), fragColor.w) : fragColor;
                //gl_FragColor = fragColor;
            }
            )";
            */
    glShaderSource(fragmentshader, 1, &c_str_fragment, NULL);
    glCompileShader(fragmentshader);
    glGetShaderiv(fragmentshader, GL_COMPILE_STATUS, &IsCompiled_FS);
    if(IsCompiled_FS==GL_FALSE)
    {
        QMessageBox msgBox;
       glGetShaderiv(fragmentshader, GL_INFO_LOG_LENGTH, &maxLength);
       fragmentInfoLog = (char *)malloc(maxLength);
       glGetShaderInfoLog(fragmentshader, maxLength, &maxLength, fragmentInfoLog);
       std::string vertexInfoLogString = std::string(fragmentInfoLog);
       msgBox.setText(tr("Error : ") + QString::fromStdString(std::string(fragmentInfoLog)));
       msgBox.adjustSize();
       msgBox.exec();
    }
    glAttachShader(shaderprogramId, vertexshader);
    glAttachShader(shaderprogramId, fragmentshader);
    glBindAttribLocation(shaderprogramId, 0, "in_Position");
    glBindAttribLocation(shaderprogramId, 1, "in_Color");
    glLinkProgram(shaderprogramId);
    glGetProgramiv(shaderprogramId, GL_LINK_STATUS, (int *)&IsLinked);
    if(!IsLinked)
    {
       glGetProgramiv(shaderprogramId, GL_INFO_LOG_LENGTH, &maxLength);
       shaderProgramInfoLog = (char *)malloc(maxLength);
       glGetProgramInfoLog(shaderprogramId, maxLength, &maxLength, shaderProgramInfoLog);
    }
    glUseProgram(shaderprogramId);
    uniformMatrixModelView           = glGetUniformLocation(shaderprogramId, "matrixModelView");
    uniformMatrixModelViewProjection = glGetUniformLocation(shaderprogramId, "matrixModelViewProjection");
    uniformMatrixNormal              = glGetUniformLocation(shaderprogramId, "matrixNormal");
    uniformLightPosition             = glGetUniformLocation(shaderprogramId, "lightPosition");
    uniformLightAmbient              = glGetUniformLocation(shaderprogramId, "lightAmbient");
    uniformLightDiffuse              = glGetUniformLocation(shaderprogramId, "lightDiffuse");
    uniformLightSpecular             = glGetUniformLocation(shaderprogramId, "lightSpecular");
    uniformFrontColor                = glGetUniformLocation(shaderprogramId, "frontColor");
    uniformBackColor                 = glGetUniformLocation(shaderprogramId, "backColor");
    uniformGridColor                 = glGetUniformLocation(shaderprogramId, "gridColor");
    uniformThereisRGBA               = glGetUniformLocation(shaderprogramId, "thereisRGBA");
    uniformHSVactive                 = glGetUniformLocation(shaderprogramId, "hsvactive");
    uniformShininess                 = glGetUniformLocation(shaderprogramId, "shininess");
    uniformUseMaterialColor          = glGetUniformLocation(shaderprogramId, "useMaterialColor");
    uniformMaterialColor             = glGetUniformLocation(shaderprogramId, "materialColor");
    uniformMaterialSpecTint          = glGetUniformLocation(shaderprogramId, "materialSpecTint");
    uniformMaterialReflect           = glGetUniformLocation(shaderprogramId, "materialReflect");
    uniformglFrontFacing_1           = glGetUniformLocation(shaderprogramId, "glFrontFacing_1");
    uniformglFrontFacing_2           = glGetUniformLocation(shaderprogramId, "glFrontFacing_2");
    uniformdrawgridColor             = glGetUniformLocation(shaderprogramId, "drawgridColor");
    attribVertexPosition             = glGetAttribLocation(shaderprogramId, "vertexPosition");
    attribVertexNormal               = glGetAttribLocation(shaderprogramId, "vertexNormal");
    attribVertexColor                = glGetAttribLocation(shaderprogramId, "vertexColor");
    attribVertexUV                   = glGetAttribLocation(shaderprogramId, "vertexUV");
    uniformImageTexture              = glGetUniformLocation(shaderprogramId, "imageTexture");
    uniformUseImageTexture           = glGetUniformLocation(shaderprogramId, "useImageTexture");
    uniformImageTextureProjection    = glGetUniformLocation(shaderprogramId, "imageTextureProjection");
    glUniform1i(uniformUseImageTexture, 0);
    glUniform4fv(uniformLightPosition, 1, lightPosition);
    // Initial light upload honors the active material preset's finish scales
    // (all scales are 1.0 when no material is selected).
    {
        const float la[4] = {lightAmbient[0] * matAmbScale, lightAmbient[1] * matAmbScale,
                             lightAmbient[2] * matAmbScale, lightAmbient[3]};
        const float ld[4] = {lightDiffuse[0] * matDifScale, lightDiffuse[1] * matDifScale,
                             lightDiffuse[2] * matDifScale, lightDiffuse[3]};
        const float ls[4] = {lightSpecular[0] * matSpeScale, lightSpecular[1] * matSpeScale,
                             lightSpecular[2] * matSpeScale, lightSpecular[3]};
        glUniform4fv(uniformLightAmbient, 1, la);
        glUniform4fv(uniformLightDiffuse, 1, ld);
        glUniform4fv(uniformLightSpecular, 1, ls);
    }
    glUniform4fv(uniformFrontColor, 1, frontColor);
    glUniform4fv(uniformBackColor, 1, backColor);
    glUniform4fv(uniformGridColor, 1, gridcol);
    glUniform1f(uniformShininess, matShininess >= 0.0f ? matShininess : float(shininessVal));
    glUniform1i(uniformUseMaterialColor, viewerMaterialActive ? 1 : 0);
    glUniform4f(uniformMaterialColor, matColorRgb[0], matColorRgb[1], matColorRgb[2], 1.0f);
    glUniform1f(uniformMaterialSpecTint, matSpecTint);
    glUniform2f(uniformMaterialReflect, matReflMin, matReflMax);
    glUniform1i(uniformglFrontFacing_1, LocalScene.glFrontFacingSupport);
    glUniform1i(uniformglFrontFacing_2, LocalScene.glFrontFacingSupport);
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    glUniform1i(uniformdrawgridColor, 0);
    int linkStatus;
    glGetProgramiv(shaderprogramId, GL_LINK_STATUS, &linkStatus);
    if(linkStatus == GL_FALSE)
    {
        glGetProgramiv(shaderprogramId, GL_INFO_LOG_LENGTH, &logLength);
        glGetProgramInfoLog(shaderprogramId, MAX_LENGTH, &logLength, log);
        std::cout << "===== GLSL Program Log =====\n" << log << std::endl;
        return;
    }
    else
    {
        return;
    }
}

void MathMod::proj()
{
    qreal aspect = qreal(screenWidth) / qreal(screenHeight ? screenHeight : 1);
    const qreal zNear = 0.01, zFar = 15, fov = 60.0;
    matrixProjectionx.setToIdentity();
    matrixProjectionx.perspective(fov, aspect, zNear, zFar);
}

void MathMod::LoadShadersFiles()
{
    CreateShaderProgram();
}

void MathMod::initializeGL()
{
    initializeOpenGLFunctions();
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glFrontFace(GL_CCW);
    glClearColor(0, 0, 0, 0);
    proj();
}

void MathMod::resizeGL(int newwidth, int newheight)
{
    screenWidth = newwidth;
    screenHeight = newheight;
    proj();
}

void MathMod::anim()
{
    LocalScene.anim *= -1;
    if (LocalScene.anim == 1)
    {
        timer->start(latence, this);
    }
    else
    {
        oldRotation = rotation;
        if (LocalScene.morph == -1)
        {
            stoptimer();
        }
    }
}

void MathMod::morph()
{
    LocalScene.morph *= -1;
    FistTimecalibrate *= -1;
    if (LocalScene.typedrawing == 1)
    {
        // Isosurfaces:
        IsoObjet->masterthread->activeMorph = LocalScene.morph;
        for (uint nbthreads = 0; nbthreads < IsoObjet->WorkerThreadsNumber - 1;
                nbthreads++)
            IsoObjet->workerthreads[nbthreads].activeMorph = LocalScene.morph;
        IsoObjet->IsoMorph();
    }
    else if (LocalScene.typedrawing == -1)
    {
        // Parametric surfaces:
        ParObjet->masterthread->activeMorph = LocalScene.morph;
        for (uint nbthreads = 0; nbthreads < ParObjet->WorkerThreadsNumber - 1;
                nbthreads++)
            ParObjet->workerthreads[nbthreads].activeMorph = LocalScene.morph;
        ParObjet->ParMorph();
    }
    else   // Pariso objects
    {
        // Parametric surfaces:
        ParObjet->masterthread->activeMorph = LocalScene.morph;
        for (uint nbthreads = 0; nbthreads < ParObjet->WorkerThreadsNumber - 1;
                nbthreads++)
            ParObjet->workerthreads[nbthreads].activeMorph = LocalScene.morph;
        ParObjet->ParMorph();
        // Isosurfaces:
        IsoObjet->masterthread->activeMorph = LocalScene.morph;
        for (uint nbthreads = 0; nbthreads < IsoObjet->WorkerThreadsNumber - 1;
                nbthreads++)
            IsoObjet->workerthreads[nbthreads].activeMorph = LocalScene.morph;
        IsoObjet->IsoMorph();
    }
    if (LocalScene.morph == 1)
    {
        timer->start(latence, this);
    }
    else
    {
        if (LocalScene.anim == -1)
        {
            stoptimer();
        }
    }
}

void MathMod::keyPressEvent(QKeyEvent *e)
{
    int key = e->key();
    switch (key)
    {
    case Qt::CTRL|Qt::Key_A:
        anim();
        break;
    case Qt::CTRL|Qt::Key_P:
        morph();
        break;
    case Qt::Key_T:
        // Ctrl+Alt+T launches the ray tracer (plain T is left free).
        if (e->modifiers().testFlag(Qt::ControlModifier) && e->modifiers().testFlag(Qt::AltModifier))
            rayTraceCurrentModel();
        break;
    }
    update();
}

// Apply a POV-Ray style material preset (mathmodcollection.js "MaterialList")
// to the ray tracer:
//   pigment { rgb <r,g,b> }  -> flat color override (replaces model colors)
//   finish { ambient/diffuse/specular } -> scale the light weights;
//            brilliance sharpens the diffuse falloff; roughness tightens
//            (small values) or broadens (large) the specular highlight;
//            metallic tints the specular highlight with the albedo.
//   finish { reflection { min, max, metallic, falloff, fresnel } }
//   interior { ior }         -> the reflection block.
static void applyRayTracerMaterial(raytracer::RayTracer& rt, const QJsonObject& mat)
{
    if (mat.isEmpty())
        return;
    // pigment { rgb <r, g, b> }
    const QJsonArray rgb = mat["Pigment"].toObject()["Rgb"].toArray();
    if (rgb.size() >= 3)
        rt.setColorOverride(raytracer::Rgba{rgb[0].toDouble(), rgb[1].toDouble(),
                                            rgb[2].toDouble(), 1.0});
    // finish { ... }
    const QJsonObject finish = mat["Finish"].toObject();
    raytracer::Light L = rt.light();
    const double fAmb = finish["Ambient"].toDouble(1.0);
    const double fDif = finish["Diffuse"].toDouble(1.0);
    const double fSpe = finish["Specular"].toDouble(1.0);
    L.ambient  = raytracer::Rgba{L.ambient.r * fAmb, L.ambient.g * fAmb,
                                 L.ambient.b * fAmb, L.ambient.a};
    L.diffuse  = raytracer::Rgba{L.diffuse.r * fDif, L.diffuse.g * fDif,
                                 L.diffuse.b * fDif, L.diffuse.a};
    L.specular = raytracer::Rgba{L.specular.r * fSpe, L.specular.g * fSpe,
                                 L.specular.b * fSpe, L.specular.a};
    L.brilliance = finish["Brilliance"].toDouble(0.0);
    L.specularTinted = finish["Metallic"].toDouble(1.0) >= 0.5;
    // Roughness: lower = tighter, shinier highlight (inverse shininess scale).
    const double rough = finish["Roughness"].toDouble(0.0);
    if (rough > 0.0)
        L.shininess = qBound(1.0, L.shininess * (0.05 / rough), 1000.0);
    rt.setLight(L);
    // reflection { ... } + interior { ior }
    raytracer::Reflection R = rt.reflection();
    bool changed = false;
    const QJsonObject refl = finish["Reflection"].toObject();
    if (!refl.isEmpty())
    {
        if (refl.contains("Min")) R.amountMin = refl["Min"].toDouble();
        if (refl.contains("Max")) R.amountMax = refl["Max"].toDouble();
        R.metallic = refl["Metallic"].toDouble(0.0) >= 0.5;
        if (refl.contains("Falloff")) R.falloff = refl["Falloff"].toDouble();
        if (refl.contains("Fresnel")) R.fresnel = refl["Fresnel"].toBool();
        changed = true;
    }
    const double ior = mat["Interior"].toObject()["Ior"].toDouble(0.0);
    if (ior > 0.0) { R.ior = ior; changed = true; }
    if (changed)
        rt.setReflection(R);
}

// Parses the MaterialList preset selected in the Appearance -> Ray Tracer
// tab and caches the viewer-side coefficients (pigment color, finish light
// scales, roughness-derived shininess, metallic specular tint) so the OpenGL
// viewer stays synchronized with the ray tracer. Index 0 (or an unknown
// index) clears the material and restores the plain viewer appearance.
void MathMod::setViewerMaterial(int index)
{
    viewerMaterialActive = false;
    matAmbScale = matDifScale = matSpeScale = 1.0f;
    matShininess = -1.0f;
    matSpecTint = 0.0f;
    matReflMin = matReflMax = 0.0f;
    matColorRgb[0] = matColorRgb[1] = matColorRgb[2] = 1.0f;
    if (index >= 1 && index <= collection.JMaterials.size())
    {
        const QJsonObject mat = collection.JMaterials[index - 1]
                                    .toObject()["Material"].toObject();
        if (!mat.isEmpty())
        {
            // pigment { rgb <r, g, b> }
            const QJsonArray rgb = mat["Pigment"].toObject()["Rgb"].toArray();
            if (rgb.size() >= 3)
            {
                matColorRgb[0] = float(rgb[0].toDouble());
                matColorRgb[1] = float(rgb[1].toDouble());
                matColorRgb[2] = float(rgb[2].toDouble());
            }
            // finish { ... } — same mapping as applyRayTracerMaterial.
            const QJsonObject finish = mat["Finish"].toObject();
            matAmbScale = float(finish["Ambient"].toDouble(1.0));
            matDifScale = float(finish["Diffuse"].toDouble(1.0));
            matSpeScale = float(finish["Specular"].toDouble(1.0));
            matSpecTint = finish["Metallic"].toDouble(1.0) >= 0.5 ? 1.0f : 0.0f;
            // reflection { min, max } — viewer-side compensation (no GL
            // reflection pass; see the fragment shader's material block).
            const QJsonObject refl = finish["Reflection"].toObject();
            matReflMin = float(refl["Min"].toDouble(0.0));
            matReflMax = float(refl["Max"].toDouble(0.0));
            const double rough = finish["Roughness"].toDouble(0.0);
            if (rough > 0.0)
                matShininess = float(qBound(1.0, shininessVal * (0.05 / rough), 1000.0));
            viewerMaterialActive = true;
        }
    }
    // Force the affected uniforms to be re-uploaded on the next draw.
    LocalScene.ShininessValUpdated = true;
    LocalScene.AmbientValUpdated = true;
    LocalScene.DiffuseValUpdated = true;
    update();
}

// Renders the current model directly from its mathematical functions with
// the standalone ray tracer (no mesh). The scene is built synchronously from
// the loaded model, then traced on a worker thread so the UI stays alive;
// the result appears in a dialog with Save / Close buttons.
void MathMod::rayTraceCurrentModel(const QJsonObject* jsonOverride)
{
    raytracer::RayTracer *rt = new raytracer::RayTracer();
    QString error;

    // Appearance -> Ray Tracer realism defaults (shadows, soft shadows,
    // depth of field, fog, batch size). Applied BEFORE buildScene so the
    // model's "RayTrace" JSON object overrides them per script.
    rt->setShadows(rayTracerShadows);
    rt->setSoftShadows(rayTracerSoftShadows / 100.0);
    if (rayTracerAperture > 0)
        rt->setDepthOfField(rayTracerAperture / 100.0, 0.0);
    if (rayTracerFog > 0)
        rt->setFog(raytracer::Rgba{0.62, 0.66, 0.72, 1.0},
                   rayTracerFog / 100.0);
    if (rayTracerBatch > 0)
        rt->setBatchSize(unsigned(rayTracerBatch));
    if (rayTracerAO > 0)
        rt->setAmbientOcclusion(rayTracerAO / 100.0, 1.0, 8);
    rt->setAntiAliasing(qMax(1, rayTracerSamples) * qMax(1, rayTracerSamples));
    // The viewer's fragment shader outputs linear colors (no gamma); match
    // it so the ambient/diffuse/specular settings respond identically.
    rt->setGamma(1.0);

    // POV-Ray style mirror reflection (Appearance -> Ray Tracer tab). The
    // script's "RayTrace".Reflection block (read by buildScene below)
    // overrides these values per model.
    {
        raytracer::Reflection refl;
        refl.amountMax = rayTracerReflMax / 100.0;
        refl.amountMin = rayTracerReflMin / 100.0;
        refl.fresnel   = rayTracerFresnel;
        refl.ior       = rayTracerIor / 100.0;
        refl.falloff   = rayTracerFalloff / 10.0;
        refl.metallic  = rayTracerMetallic;
        refl.exponent  = rayTracerReflExp / 10.0;
        refl.maxDepth  = rayTracerReflDepth;
        rt->setReflection(refl);
    }
    // Test-render override (Appearance -> Ray Tracer -> Generate "RayTrace"
    // > Apply): a merged script JSON that never touches the stored model.
    const QJsonObject& modelJson = jsonOverride ? *jsonOverride
                                                : RootObjet.CurrentJsonObject;
    // The viewer's fitted mesh bounds (model space, BoxMin/Max members) are
    // the real surface extent — prefer them over the JSON Xmin..Zmax for the
    // ray tracer's bounding spheres (see buildScene).
    const bool haveMeshBounds = PutObjectInsideCubeOk
        && BoxMinX < BoxMaxX && BoxMinY < BoxMaxY && BoxMinZ < BoxMaxZ
        && BoxMaxX < 1e8f && BoxMaxY < 1e8f && BoxMaxZ < 1e8f;
    if (!mathmodbridge::buildScene(modelJson, IsoObjet, ParObjet, *rt, error,
                                   haveMeshBounds,
                                   raytracer::Vec3(double(BoxMinX), double(BoxMinY), double(BoxMinZ)),
                                   raytracer::Vec3(double(BoxMaxX), double(BoxMaxY), double(BoxMaxZ)),
                                   this))
    {
        delete rt;
        QMessageBox::warning(this, tr("Ray tracer"), error);
        return;
    }

    // Material preset: the script's "RayTrace"."Material" takes precedence
    // over the Appearance -> Ray Tracer selection. It accepts a NAME string
    // (a "MaterialList" entry of the loaded collection) or an inline material
    // object. Index 0 = "None (model colors)" keeps everything above.
    {
        QJsonObject mat;
        const QJsonValue mv = modelJson["RayTrace"].toObject()["Material"];
        if (mv.isString())
        {
            const QString want = mv.toString().trimmed().toLower();
            for (int i = 0; i < collection.JMaterials.size(); ++i)
            {
                const QJsonObject m = collection.JMaterials[i]
                                          .toObject()["Material"].toObject();
                if (m["Name"].toString().trimmed().toLower() == want)
                { mat = m; break; }
            }
        }
        else if (mv.isObject())
            mat = mv.toObject();
        if (mat.isEmpty() && rayTracerMaterialIndex >= 1 &&
            rayTracerMaterialIndex <= collection.JMaterials.size())
            mat = collection.JMaterials[rayTracerMaterialIndex - 1]
                      .toObject()["Material"].toObject();
        applyRayTracerMaterial(*rt, mat);
    }

    // Optional checker floor (Appearance -> Ray Tracer tab): a large plane
    // below the model AS SEEN IN THE VIEWER — the plane normal follows the
    // viewer's screen-up direction (the same rotation the RT camera reuses),
    // so the checker rotates with the object and always reads as a floor
    // instead of a wall when the view is tilted. It is emissive (stays
    // bright even under dark materials like Mirror/Glass), non-reflective
    // (the checker stays visible instead of mirroring) and immune to the
    // material color override — it gives mirrors something to reflect
    // instead of the dark background.
    // The script's "RayTrace"."Floor" (bool, or {"Checker": bool}) overrides
    // the UI toggle in both directions when present.
    bool floorOn = rayTracerFloor;
    // Optional checker tone + cell size: "Floor": { "Checker": true,
    // "Low": 0.55, "High": 0.85, "Cells": 8 }. Low-contrast tones keep the
    // lens image seen through glass smooth, like POV-Ray's hexagon floor.
    double floorLow = 0.35, floorHigh = 0.90;
    int floorCells = 8;
    QString floorPattern;   // ""/"checker" | "hex" (POV hexagon floor)
    // Radial darkening of the floor away from the model: tones are scaled
    // by 1/(1 + DistanceFade * r^2) in plane coordinates — the reference
    // render's dark far-floor band without global fog washing the objects.
    double floorFade = 0.0;
    {
        const QJsonValue fv = modelJson["RayTrace"].toObject()["Floor"];
        if (fv.isBool())                 floorOn = fv.toBool();
        else if (fv.isObject())
        {
            const QJsonObject fo = fv.toObject();
            floorOn = fo["Checker"].toBool(true);
            if (fo["Low"].isDouble())   floorLow  = qBound(0.0, fo["Low"].toDouble(),  1.0);
            if (fo["High"].isDouble())  floorHigh = qBound(0.0, fo["High"].toDouble(), 1.0);
            if (fo["Cells"].isDouble()) floorCells = qBound(2, int(fo["Cells"].toDouble()), 512);
            floorPattern = fo["Pattern"].toString().toLower();
            if (fo["DistanceFade"].isDouble())
                floorFade = qMax(0.0, fo["DistanceFade"].toDouble());
        }
    }
    if (floorOn)
    {
        const double ex = BoxMaxX - BoxMinX, ey = BoxMaxY - BoxMinY, ez = BoxMaxZ - BoxMinZ;
        const double E = qMax(ex, qMax(ey, ez));
        if (E > 1e-9)
        {
            // Viewer's screen-up in model space (inverse of the viewer
            // rotation — the same mapping the RT camera uses below).
            const QQuaternion invRot = rotation.conjugated();
            raytracer::Vec3 up;
            {
                const QVector3D v = invRot.rotatedVector(QVector3D(0.0f, 1.0f, 0.0f));
                raytracer::Vec3 tmp(v.x(), v.y(), v.z());
                up = tmp.length() < 1e-6 ? raytracer::Vec3(0.0, 0.0, 1.0) : tmp.normalized();
            }
            // When the script pins a camera ("RayTrace"."Camera"), its Up
            // frame defines the floor plane — the viewer rotation is
            // irrelevant to a pinned composition, and mixing the two
            // tilts the horizon diagonally across the render.
            {
                const QJsonObject pcm =
                    modelJson["RayTrace"].toObject()["Camera"].toObject();
                const QJsonArray pp = pcm["Position"].toArray();
                const QJsonArray pt = pcm["Target"].toArray();
                const auto ok3c = [](const QJsonArray& a) {
                    return a.size() >= 3 && a[0].isDouble() && a[1].isDouble() && a[2].isDouble(); };
                if (ok3c(pp) && ok3c(pt))
                {
                    const QJsonArray pu = pcm["Up"].toArray();
                    up = ok3c(pu) ? raytracer::Vec3(pu[0].toDouble(), pu[1].toDouble(),
                                                    pu[2].toDouble())
                                  : raytracer::Vec3(0.0, 0.0, 1.0);
                    if (up.length() < 1e-6) up = raytracer::Vec3(0.0, 0.0, 1.0);
                    else up = up.normalized();
                }
            }

            const raytracer::Vec3 cen(double((BoxMinX + BoxMaxX) / 2),
                                      double((BoxMinY + BoxMaxY) / 2),
                                      double((BoxMinZ + BoxMaxZ) / 2));
            // HALF extent of the model box projected on the floor normal
            // (half of each axis extent, summed by absolute value), then a
            // small margin so the plane sits just under the model.
            const double halfUp = 0.5 * (std::fabs(ex * up.x) + std::fabs(ey * up.y) + std::fabs(ez * up.z));
            const double margin = qMax(0.02 * halfUp, 0.005 * E);
            const raytracer::Vec3 org = cen - up * (halfUp + margin);

            // Two orthonormal in-plane axes for the checker grid.
            const raytracer::Vec3 ref = std::fabs(up.z) < 0.9
                                ? raytracer::Vec3(0.0, 0.0, 1.0) : raytracer::Vec3(1.0, 0.0, 0.0);
            const raytracer::Vec3 axT = up.cross(ref).normalized();
            const raytracer::Vec3 axB = up.cross(axT).normalized();
            const double cell = E / double(floorCells);

            raytracer::Surface floor;
            floor.kind = raytracer::Surface::Implicit;
            // Signed distance to the tilted plane: (p - org) . up.
            floor.implicitExpr =
                ("((x-(" + QString::number(org.x, 'f', 6) + "))*(" + QString::number(up.x, 'f', 6)
               + ")+(y-("  + QString::number(org.y, 'f', 6) + "))*(" + QString::number(up.y, 'f', 6)
               + ")+(z-("  + QString::number(org.z, 'f', 6) + "))*(" + QString::number(up.z, 'f', 6) + "))").toStdString();
            floor.hasBound = true;
            floor.boundCenter = org;
            floor.boundRadius = float(8.5 * E);
            // No hasBox: the plane is tilted, a thin axis-aligned slab does
            // not contain it — the bounding sphere clips the scan instead.
            // Build by concatenation, NOT QString::arg: the formula ends with
            // the literal modulo operator "%2", and arg() would replace every
            // "%2" placeholder (all instances of the lowest marker) — which
            // destroyed the operator and made the texture fail to parse.
            const QString cellS = QString::number(cell, 'f', 6);
            auto proj = [&](const raytracer::Vec3& a)
            {
                return "((x-(" + QString::number(org.x, 'f', 6) + "))*(" + QString::number(a.x, 'f', 6)
                     + ")+(y-("  + QString::number(org.y, 'f', 6) + "))*(" + QString::number(a.y, 'f', 6)
                     + ")+(z-("  + QString::number(org.z, 'f', 6) + "))*(" + QString::number(a.z, 'f', 6) + "))";
            };
            std::string chan;
            if (floorPattern == "hex")
            {
                // POV-style 3-tone hexagon tiling via the hexId() builtin:
                // the cell colour id 0..2 of the nearest unit hex cell
                // (neighbours always differ), scaled by the cell size.
                const std::string cexp =
                    "(hexId((" + proj(axT).toStdString() + ")/(" + cellS.toStdString() + "),"
                    +        "(" + proj(axB).toStdString() + ")/(" + cellS.toStdString() + ")))";
                // tone selector: c in {0,1,2} -> Low / mid / High. Kept in
                // step-function form so hexId() is evaluated only TWICE per
                // channel (the naive a0/a1/a2 selector repeated it 4x — the
                // floor is the busiest surface in glass scenes).
                const double mid = 0.5 * (floorLow + floorHigh);
                const std::string t0 = QString::number(floorLow, 'f', 6).toStdString();
                const std::string dt1 = QString::number(mid - floorLow, 'f', 6).toStdString();
                const std::string dt2 = QString::number(floorHigh - mid, 'f', 6).toStdString();
                chan = "(" + t0 + "+((" + dt1 + ")*(" + cexp + ">0.5))"
                     + "+((" + dt2 + ")*(" + cexp + ">1.5)))";
            }
            else
            {
                const std::string chk =
                    ("(int(abs(" + proj(axT).toStdString() + ")/(" + cellS.toStdString() + "))"
                     "+int(abs(" + proj(axB).toStdString() + ")/(" + cellS.toStdString() + ")))" + "%2");
                // Matte-white / gray checker: the parity expression returns 0/1,
                // so map it linearly per channel — 0 -> gray square, 1 -> matte
                // white square — instead of pure black/white.
                chan =
                    ("(" + QString::number(floorLow, 'f', 6).toStdString()
                   + "+((" + QString::number(floorHigh - floorLow, 'f', 6).toStdString()
                   + "*(" + chk + ")))");
            }
            // Radial distance fade (optional): darken the far floor.
            if (floorFade > 0.0)
            {
                const std::string pu = proj(axT).toStdString();
                const std::string pv = proj(axB).toStdString();
                chan = "((" + chan + ")/(1+" + QString::number(floorFade, 'f', 6).toStdString()
                     + "*(" + pu + "*" + pu + "+" + pv + "*" + pv + ")))";
            }
            // NOT emissive: the floor receives the lights so shadows —
            // including the glass-tinted coloured shadows — land on it.
            // (noReflection still keeps it out of the reflection passes.)
            floor.shading.mode = raytracer::Shading::Texture;
            floor.shading.texture = { chan, chan, chan };
            floor.emissive = false;
            floor.noReflection = true;
            floor.ignoreColorOverride = true;
            rt->addSurface(floor);
        }
    }

    // Reuse the viewer's camera instead of the bridge's automatic one.
    // The viewer view matrix is T(panX, panY, -cameraDistance) * R(rotation)
    // with a 60-degree vertical FOV (see proj() and draw()). The mesh is
    // drawn fit-normalized as x_norm = hauteur_fenetre*(x_model + decalage)/
    // difMaximum (PutObjectInsideCube), so the camera derived in normalized
    // space is mapped back to the ray tracer's model space here.
    if (difMaximum > 0.0)
    {
        const QQuaternion inv = rotation.conjugated();         // R inverse
        const QVector3D pan(panX, panY, -cameraDistance);
        const QVector3D posNorm = inv.rotatedVector(-pan);      // eye position, normalized space
        const QVector3D dir = inv.rotatedVector(QVector3D(0.0f, 0.0f, -1.0f));
        const QVector3D up = inv.rotatedVector(QVector3D(0.0f, 1.0f, 0.0f));
        const float s = float(hauteur_fenetre / difMaximum);
        raytracer::Camera cam;
        const QVector3D eyePos = posNorm / s
                                - QVector3D(float(decalage_xo), float(decalage_yo), float(decalage_zo));
        cam.position = raytracer::Vec3(eyePos.x(), eyePos.y(), eyePos.z());
        const raytracer::Vec3 camDir(dir.x(), dir.y(), dir.z());
        cam.target = cam.position + camDir;   // any point along the viewing direction
        cam.up = raytracer::Vec3(up.x(), up.y(), up.z());
        cam.fovDegrees = 60.0;             // same vertical FOV as the viewer
        rt->setCamera(cam);

        // A script camera overrides the viewer camera when set:
        //   "RayTrace"."Camera": { "Position": [x,y,z], "Target": [x,y,z],
        //                          "Up": [x,y,z], "FOV": degrees }
        // (model space; lets a scene pin an exact composition, e.g. a POV
        // port, instead of inheriting the viewer angle).
        {
            const QJsonObject sc =
                modelJson["RayTrace"].toObject()["Camera"].toObject();
            const QJsonArray pos = sc["Position"].toArray();
            const QJsonArray tgt = sc["Target"].toArray();
            const auto ok3 = [](const QJsonArray& a) {
                return a.size() >= 3 && a[0].isDouble() && a[1].isDouble() && a[2].isDouble(); };
            if (ok3(pos) && ok3(tgt))
            {
                raytracer::Camera sc2;
                sc2.position = raytracer::Vec3(pos[0].toDouble(), pos[1].toDouble(),
                                               pos[2].toDouble());
                sc2.target   = raytracer::Vec3(tgt[0].toDouble(), tgt[1].toDouble(),
                                               tgt[2].toDouble());
                const QJsonArray upv = sc["Up"].toArray();
                sc2.up = ok3(upv) ? raytracer::Vec3(upv[0].toDouble(), upv[1].toDouble(),
                                                    upv[2].toDouble())
                                  : raytracer::Vec3(0.0, 0.0, 1.0);
                sc2.fovDegrees = sc["FOV"].toDouble(60.0);
                rt->setCamera(sc2);
            }
        }

        // Script-driven multi-light rig ("RayTrace"."Lighting"."Lights"):
        // the bridge already installed those lights; the viewer-driven light
        // below is skipped so the rig is not replaced.
        const QJsonArray scriptLights =
            modelJson["RayTrace"].toObject()["Lighting"].toObject()["Lights"].toArray();
        if (scriptLights.isEmpty())
        {
        // Match the viewer's shading: the Appearance panel's ambient /
        // diffuse / specular colors and shininess drive the ray tracer's
        // Blinn-Phong light — the same model as the viewer's fragment
        // shader (ambient + Lambert N.L diffuse + Phong (N.H)^shininess).
        raytracer::Light light;
        // The Trans sliders (lightAmbient[3]/lightDiffuse[3]/lightSpecular[3])
        // carry the viewer's fragment alpha — pass them through so the ray
        // tracer composites translucency like the GL blend does.
        light.ambient   = raytracer::Rgba{double(lightAmbient[0]),  double(lightAmbient[1]),  double(lightAmbient[2]),  double(lightAmbient[3])};
        light.diffuse   = raytracer::Rgba{double(lightDiffuse[0]),  double(lightDiffuse[1]),  double(lightDiffuse[2]),  double(lightDiffuse[3])};
        light.specular  = raytracer::Rgba{double(lightSpecular[0]), double(lightSpecular[1]), double(lightSpecular[2]), double(lightSpecular[3])};
        light.shininess = double(shininessVal);
        if (lightPosition[3] == 0.0f)
        {
            // Directional headlight (the viewer's default): the ray tracer
            // has no distance falloff, so a point light far behind the eye
            // along the viewing axis reproduces it.
            light.position = cam.position - camDir * 1000.0;
        }
        else
        {
            // Point light given in eye space: world = R^-1 (q - pan).
            {
                const QVector3D wp = inv.rotatedVector(
                    QVector3D(lightPosition[0], lightPosition[1], lightPosition[2]) - pan);
                light.position = raytracer::Vec3(wp.x(), wp.y(), wp.z());
            }
        }
        // "RayTrace"."Lighting"."AreaRadius" widens the (viewer-driven)
        // light into an area light — applied here because setLight replaces
        // the whole Light struct (the bridge's earlier radius would be lost).
        {
            const QJsonValue rar = modelJson["RayTrace"].toObject()["Lighting"].toObject()["AreaRadius"];
            if (rar.isDouble() && rar.toDouble() > 0.0)
                light.radius = rar.toDouble();
        }
        rt->setLight(light);
        } // scriptLights.isEmpty()
    }

    // Shared progress counter: render() (worker thread) stores the percent
    // done into it; the dialog polls it on a timer. The shared_ptr keeps the
    // counter alive independently of the RayTracer's own lifetime.
    std::shared_ptr<std::atomic<int> > progress = std::make_shared<std::atomic<int>>(0);
    rt->setProgressCounter(progress);

    // Cancellation flag: when the dialog is destroyed (closed mid-render),
    // the render worker sees it and aborts promptly instead of running to
    // completion with the CPU busy.
    std::shared_ptr<std::atomic<bool> > cancel = std::make_shared<std::atomic<bool>>(false);
    rt->setCancelFlag(cancel);

    // Progressive preview sink: render() copies each finished scanline
    // into it; the dialog's poll timer shows the render building up.
    auto preview = std::make_shared<raytracer::RayTracer::RTPreview>();
    rt->setPreview(preview);

    QDialog *dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(tr("Ray tracer"));
    dlg->resize(820, 640);
    // The lambda only touches the shared flag, never the dialog, so it stays
    // valid through the dialog's own destruction.
    connect(dlg, &QObject::destroyed, [cancel]() { cancel->store(true); });

    QVBoxLayout *layout = new QVBoxLayout(dlg);
    QLabel *info = new QLabel(tr("Rendering the model from its mathematical functions...\nThis can take a while."), dlg);
    info->setAlignment(Qt::AlignCenter);
    layout->addWidget(info);
    // Live preview: the partially rendered image, refreshed by the poll
    // timer as scanlines complete.
    QLabel *pvLabel = new QLabel(dlg);
    pvLabel->setAlignment(Qt::AlignCenter);
    pvLabel->setMinimumHeight(120);
    layout->addWidget(pvLabel);
    QProgressBar *bar = new QProgressBar(dlg);
    bar->setRange(0, 100);
    bar->setValue(0);
    layout->addWidget(bar);

    // Poll the progress counter every 100 ms. The timer is a child of the
    // dialog, so it dies (and stops firing) with it.
    QTimer *ptimer = new QTimer(dlg);
    int pvLast = -1;   // last preview version shown (dies with the dialog)
    connect(ptimer, &QTimer::timeout, [this, progress, bar, info, preview, pvLabel, &pvLast]()
    {
        const int p = progress->load();
        bar->setValue(p);
        info->setText(tr("Rendering the model from its mathematical functions...\n%1% done").arg(p));
        const int v = preview->version.load();
        if (v != pvLast)
        {
            pvLast = v;
            raytracer::MmImage snap;
            { std::lock_guard<std::mutex> lk(preview->mutex); snap = preview->img; }
            if (!snap.isNull())
            {
                QImage qim(snap.width, snap.height, QImage::Format_RGB32);
                std::memcpy(qim.bits(), snap.pixels.data(),
                            std::size_t(snap.width) * std::size_t(snap.height) * 4u);
                QPixmap pm = QPixmap::fromImage(qim).scaled(
                    QSize(760, 560), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                pvLabel->setPixmap(pm);
            }
        }
    });
    ptimer->start(100);
    dlg->show();

    const int renderWidth  = qBound(256, rayTracerWidth,  4096);
    const int renderHeight = qBound(256, rayTracerHeight, 4096);

    // QPointer guards: if the dialog is closed while rendering, the pointers
    // go null and the completion lambda below does nothing. They are only
    // dereferenced back on the GUI thread (inside invokeMethod).
    QPointer<QDialog> guard(dlg);
    QPointer<QLabel> infoGuard(info);
    QPointer<QProgressBar> barGuard(bar);
    QPointer<QVBoxLayout> layoutGuard(layout);
    QPointer<QTimer> ptimerGuard(ptimer);
    QPointer<QLabel> pvGuard(pvLabel);

    // Model name for the result info line (same source as the model list).
    const QString modelName = RootObjet.CurrentTreestruct.name.isEmpty()
        ? QString() : RootObjet.CurrentTreestruct.name.first();

    QThread *worker = QThread::create([rt, guard, infoGuard, barGuard, layoutGuard, ptimerGuard, pvGuard, renderWidth, renderHeight, modelName]()
    {
        QElapsedTimer timer;
        timer.start();
        raytracer::MmImage mm = rt->render(renderWidth, renderHeight);
        QImage image;
        if (!mm.isNull())
        {
            image = QImage(mm.width, mm.height, QImage::Format_RGB32);
            std::memcpy(image.bits(), mm.pixels.data(),
                        std::size_t(mm.width) * std::size_t(mm.height) * 4u);
        }
        const double elapsedSec = double(timer.elapsed()) / 1000.0;
        const unsigned threads = rt->threadCount();
        delete rt;
        QMetaObject::invokeMethod(QCoreApplication::instance(),
            [guard, infoGuard, barGuard, layoutGuard, ptimerGuard, pvGuard, image, modelName, elapsedSec, threads, renderWidth, renderHeight]()
        {
            if (!guard)                     // dialog closed meanwhile
                return;
            guard->setWindowTitle(QObject::tr("Ray tracer — result"));
            if (ptimerGuard)
                ptimerGuard->stop();
            if (pvGuard)                   // the final image replaces the preview
                pvGuard->hide();
            if (barGuard)
            {
                barGuard->setValue(100);
                barGuard->hide();
            }
            if (infoGuard)
                infoGuard->setText(image.isNull() ? QObject::tr("Rendering failed.") : QString());
            if (!image.isNull() && infoGuard && layoutGuard)
            {
                QLabel *view = new QLabel(guard);
                // Fit large renders inside the dialog; the saved file keeps
                // the full resolution.
                QPixmap pm = QPixmap::fromImage(image);
                pm = pm.scaled(QSize(900, 700), Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
                view->setPixmap(pm);
                view->setAlignment(Qt::AlignCenter);
                layoutGuard->insertWidget(0, view);

                // Info line at the bottom of the image: model name,
                // resolution, worker threads and render time.
                if (infoGuard)
                    infoGuard->hide();
                QLabel *resInfo = new QLabel(guard);
                resInfo->setAlignment(Qt::AlignCenter);
                resInfo->setText(QString("%1   |   %2 x %3   |   %4 %5   |   %6 s")
                    .arg(modelName.isEmpty() ? QObject::tr("(unnamed model)") : modelName)
                    .arg(renderWidth).arg(renderHeight)
                    .arg(threads)
                    .arg(threads == 1 ? QObject::tr("thread") : QObject::tr("threads"))
                    .arg(QString::number(elapsedSec, 'f', 2)));
                layoutGuard->insertWidget(1, resInfo);

                QHBoxLayout *buttons = new QHBoxLayout();
                QPushButton *save = new QPushButton(QObject::tr("Save..."), guard);
                QPushButton *close = new QPushButton(QObject::tr("Close"), guard);
                buttons->addStretch();
                buttons->addWidget(save);
                buttons->addWidget(close);
                layoutGuard->addLayout(buttons);

                QObject::connect(save, &QPushButton::clicked, [guard, image]()
                {
                    QString path = QFileDialog::getSaveFileName(guard, QObject::tr("Save render"),
                                                                QStringLiteral("raytrace.png"),
                                                                QStringLiteral("PNG (*.png);;JPEG (*.jpg)"));
                    if (!path.isEmpty())
                        image.save(path);
                });
                QObject::connect(close, &QPushButton::clicked, guard, &QDialog::close);
            }
        });
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void MathMod::FillOk()
{
    LocalScene.fill *= -1;
    update();
}

void MathMod::DrawAxe()
{
    glLineWidth(1.0);
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    // Draw the three axes (lines without head)
    glDrawArrays(GL_LINES,AxesStartIndex,6);
    // Head of the X Axe:
    glDrawArrays(GL_TRIANGLE_FAN,XStartIndex,6);
    // Head of the Y Axe:
    glDrawArrays(GL_TRIANGLE_FAN,YStartIndex,6);
    // Head of the Z Axe:
    glDrawArrays(GL_TRIANGLE_FAN,ZStartIndex,6);
    glLineWidth(3.0);
    // Draw the X axe
    glDrawArrays(GL_LINES,XletterIndex,4);
    // Draw the Y axe
    glDrawArrays(GL_LINES,YletterIndex,4);
    // Draw the Z axe
    glDrawArrays(GL_LINE_STRIP,ZletterIndex,4);
    glUniform1i(uniformThereisRGBA, 1);
}

void MathMod::DrawNormals(ObjectProperties *)
{
}

void MathMod::Winitialize_GL()
{
    if (LocalScene.componentsinfos.updateviewer)
    {
        PutObjectInsideCube();
        PutObjectInsideCubeOk=true;
    }
}

void MathMod::UpdateGL()
{
    if (LocalScene.updategl)
    {
        Winitialize_GL();
        update();
    }
    else
        LocalScene.updategl = true;
}

void MathMod::DrawParisoCND(ObjectProperties *scene, uint compindex)
{
    uint idx = 0;
    for (uint i = 0; i < compindex; i++)
        idx += scene->componentsinfos.NbComponentsType[i];
    int start_triangle = scene->componentsinfos.ParisoTriangle[2 * idx];
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    if (scene->cndoptions[3])
    {
        glLineWidth(0.3);
        if (wireCount > 0)
        {
            // Batched: in the wireframe buffer each triangle loop a,b,c is the
            // six GL_LINES index pairs a,b / b,c / c,a, so index offset I (a
            // multiple of 3) maps to element offset 2*I and N triangles to
            // 6*N elements.
            const uint s = 2 * (3 * scene->componentsinfos.NbTrianglesNoCND[compindex]
                                + start_triangle);
            const uint n = 6 * scene->componentsinfos.NbTrianglesVerifyCND[compindex];
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
            glDrawElements(GL_LINES, n, GL_UNSIGNED_INT, (void*)(s * sizeof(uint)));
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        }
        else
        {
            size_t Offset0 = (3 * scene->componentsinfos.NbTrianglesNoCND[compindex] + start_triangle)*sizeof( GL_FLOAT);
            for (uint i = 0; i < (3 * scene->componentsinfos.NbTrianglesVerifyCND[compindex]); i += 3)
            {
                glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_INT, (void *)(Offset0));
                Offset0+=(3*sizeof( GL_FLOAT));
            }
        }
    }

    if (scene->cndoptions[4])
    {
        glLineWidth(0.3);
        if (wireCount > 0)
        {
            const uint s = 2 * (3 * scene->componentsinfos.NbTrianglesNoCND[compindex]
                                + 3 * scene->componentsinfos.NbTrianglesVerifyCND[compindex]
                                + start_triangle);
            const uint n = 6 * scene->componentsinfos.NbTrianglesNotVerifyCND[compindex];
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
            glDrawElements(GL_LINES, n, GL_UNSIGNED_INT, (void*)(s * sizeof(uint)));
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        }
        else
        {
            size_t Offset1 = (3 * scene->componentsinfos
                              .NbTrianglesNoCND[compindex] + 3 * scene->componentsinfos
                                                     .NbTrianglesVerifyCND[compindex] +
                                                     start_triangle)*sizeof(GL_FLOAT);
            for (uint i = 0; i < (3 * scene->componentsinfos.NbTrianglesNotVerifyCND[compindex]); i += 3)
            {
                glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_INT, (void *)(Offset1));
                Offset1+=(3*sizeof( GL_FLOAT));
            }
        }
    }
    if (scene->cndoptions[2])
    {
        glLineWidth(4.0);
        if (wireCount > 0)
        {
            const uint s = 2 * (3 * scene->componentsinfos.NbTrianglesNoCND[compindex]
                                + 3 * scene->componentsinfos.NbTrianglesVerifyCND[compindex]
                                + 3 * scene->componentsinfos.NbTrianglesNotVerifyCND[compindex]
                                + start_triangle);
            const uint n = 6 * scene->componentsinfos.NbTrianglesBorderCND[compindex];
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
            glDrawElements(GL_LINES, n, GL_UNSIGNED_INT, (void*)(s * sizeof(uint)));
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        }
        else
        {
            size_t Offset2 = (3*scene->componentsinfos.NbTrianglesNoCND[compindex]+3*(scene->componentsinfos.NbTrianglesVerifyCND[compindex] +
                          scene->componentsinfos.NbTrianglesNotVerifyCND[compindex])+start_triangle)*sizeof( GL_FLOAT);
            for (uint i = 0; i < (3 * scene->componentsinfos.NbTrianglesBorderCND[compindex]); i += 3)
            {
                glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_INT, (void *)(Offset2));
                Offset2+=(3*sizeof( GL_FLOAT));
            }
        }
    }
    glUniform1i(uniformThereisRGBA, 1);
}

// Double-sided ray-triangle intersection (Möller–Trumbore). Returns the
// distance along the ray to the hit triangle, or -1.0f when there is no hit.
static float RayTriangleHit(const QVector3D &origin, const QVector3D &dir,
                            const float *p0, const float *p1, const float *p2)
{
    const QVector3D v0(p0[0], p0[1], p0[2]);
    const QVector3D v1(p1[0], p1[1], p1[2]);
    const QVector3D v2(p2[0], p2[1], p2[2]);
    const QVector3D edge1 = v1 - v0;
    const QVector3D edge2 = v2 - v0;
    const QVector3D h = QVector3D::crossProduct(dir, edge2);
    const float a = QVector3D::dotProduct(edge1, h);
    if (fabsf(a) < 1e-8f)
        return -1.0f;
    const float f = 1.0f / a;
    const QVector3D s = origin - v0;
    const float u = f * QVector3D::dotProduct(s, h);
    if (u < 0.0f || u > 1.0f)
        return -1.0f;
    const QVector3D q = QVector3D::crossProduct(s, edge1);
    const float v = f * QVector3D::dotProduct(dir, q);
    if (v < 0.0f || u + v > 1.0f)
        return -1.0f;
    const float t = f * QVector3D::dotProduct(edge2, q);
    if (t < 0.0f)
        return -1.0f;
    return t;
}

// Shared empty vector used as a fallback for per-component counts when the
// recording was not done (keeps the guarded lookups valid).
static const std::vector<uint> kEmptyPerCompCounts;

std::vector<std::pair<uint,uint>> MathMod::selectedComponentTriangleRanges(const ObjectProperties *scene, uint g) const
{
    std::vector<std::pair<uint,uint>> out;
    const auto &ci = scene->componentsinfos;
    // Find the type containing g and the global/local indexes.
    uint typeStart = 0, type = 0;
    for (uint i = 0; i < ci.NbComponentsType.size(); i++)
    {
        if (g < typeStart + ci.NbComponentsType[i]) { type = i; break; }
        typeStart += ci.NbComponentsType[i];
    }
    if (g >= typeStart + ci.NbComponentsType[type])
        return out; // stale/out-of-range selection
    uint local = g - typeStart;
    if (!ci.ThereisCND[type])
    {
        uint triStart = ci.ParisoTriangle[2 * g] / 3;
        uint triCount = ci.ParisoTriangle[2 * g + 1];
        if (triCount > 0)
            out.emplace_back(triStart, triCount);
        return out;
    }
    // CND: three sub-blocks (NoCND / Verify / NotVerify) per type. The border
    // block (line loops) is excluded from picking.
    uint start = ci.ParisoTriangle[2 * typeStart] / 3;
    const std::vector<uint> &perNo  = (type < ci.NbTrianglesNoCND_perComp.size())
                                      ? ci.NbTrianglesNoCND_perComp[type] : kEmptyPerCompCounts;
    const std::vector<uint> &perVer = (type < ci.NbTrianglesVerifyCND_perComp.size())
                                      ? ci.NbTrianglesVerifyCND_perComp[type] : kEmptyPerCompCounts;
    const std::vector<uint> &perNot = (type < ci.NbTrianglesNotVerifyCND_perComp.size())
                                      ? ci.NbTrianglesNotVerifyCND_perComp[type] : kEmptyPerCompCounts;
    uint nNo = 0, nVer = 0;
    for (uint c : perNo)  nNo  += c;
    for (uint c : perVer) nVer += c;
    uint accNo = 0, accVer = 0, accNot = 0;
    for (uint j = 0; j < local; j++)
    {
        accNo  += (j < perNo.size()  ? perNo[j]  : 0);
        accVer += (j < perVer.size() ? perVer[j] : 0);
        accNot += (j < perNot.size() ? perNot[j] : 0);
    }
    uint cntNo  = (local < perNo.size()  ? perNo[local]  : 0);
    uint cntVer = (local < perVer.size() ? perVer[local] : 0);
    uint cntNot = (local < perNot.size() ? perNot[local] : 0);
    if (cntNo > 0)  out.emplace_back(start + accNo, cntNo);
    if (cntVer > 0) out.emplace_back(start + nNo + accVer, cntVer);
    if (cntNot > 0) out.emplace_back(start + nNo + nVer + accNot, cntNot);
    return out;
}

uint MathMod::pickComponentAt(QPoint pos) const
{
    if (!PutObjectInsideCubeOk || LocalScene.PolyNumber == 0)
        return UINT_MAX;
    if (screenWidth <= 0 || screenHeight <= 0)
        return UINT_MAX;
    // Build the ray from the click position through the current view matrix
    // (identical to the matrix the surface was rendered with).
    const QMatrix4x4 invVP = matrixModelViewProjectionx.inverted();
    const float xNdc = 2.0f * pos.x() / screenWidth - 1.0f;
    const float yNdc = 1.0f - 2.0f * pos.y() / screenHeight;
    QVector4D near = invVP * QVector4D(xNdc, yNdc, -1.0f, 1.0f);
    QVector4D far  = invVP * QVector4D(xNdc, yNdc,  1.0f, 1.0f);
    if (qAbs(near.w()) < 1e-12f || qAbs(far.w()) < 1e-12f)
        return UINT_MAX;
    near /= near.w();
    far  /= far.w();
    const QVector3D origin(near.x(), near.y(), near.z());
    QVector3D dir(far.x() - near.x(), far.y() - near.y(), far.z() - near.z());
    if (dir.lengthSquared() < 1e-12f)
        return UINT_MAX;
    dir.normalize();

    const auto &ci = LocalScene.componentsinfos;
    uint totalComponents = 0;
    for (uint n : ci.NbComponentsType)
        totalComponents += n;
    const float *verts = LocalScene.ArrayNorVer_localPt;
    const uint *indices = LocalScene.PolyIndices_localPt;
    float bestT = std::numeric_limits<float>::max();
    uint bestG = UINT_MAX;
    for (uint g = 0; g < totalComponents; g++)
    {
        if (g >= ci.ShowParIsoCmp.size() || !ci.ShowParIsoCmp[g])
            continue;
        const auto ranges = selectedComponentTriangleRanges(&LocalScene, g);
        for (const auto &r : ranges)
        {
            for (uint t = r.first; t < r.first + r.second; t++)
            {
                const uint e = 3 * t;
                const uint i0 = indices[e + 0];
                const uint i1 = indices[e + 1];
                const uint i2 = indices[e + 2];
                const float *p0 = &verts[10 * i0 + 7];
                const float *p1 = &verts[10 * i1 + 7];
                const float *p2 = &verts[10 * i2 + 7];
                const float tHit = RayTriangleHit(origin, dir, p0, p1, p2);
                if (tHit > 1e-4f && tHit < bestT)
                {
                    bestT = tHit;
                    bestG = g;
                }
            }
        }
    }
    return bestG;
}

void MathMod::setSelectedComponent(uint g)
{
    // Snapshot the old state for the redundant-update check.
    bool anySelected = false;
    uint oldCount = 0;
    for (const auto &b : m_selectedComponents)
    {
        if (b)
        {
            anySelected = true;
            oldCount++;
        }
    }
    const uint oldPrimary = m_selectedComponent;

    if (g == UINT_MAX)
    {
        if (!anySelected && oldPrimary == UINT_MAX)
            return;   // nothing changed
        for (auto &b : m_selectedComponents)
            b = 0;
        m_selectedComponent = UINT_MAX;
        update();
        return;
    }
    // Skip a redundant update when the selection already was exactly {g}.
    const bool sameSet = (oldPrimary == g && oldCount == 1 && isComponentSelected(g));
    if (sameSet)
        return;
    if (g >= m_selectedComponents.size())
        m_selectedComponents.resize(g + 1, 0);
    std::fill(m_selectedComponents.begin(), m_selectedComponents.end(), 0);
    m_selectedComponents[g] = 1;
    m_selectedComponent = g;
    update();
}

void MathMod::toggleSelectedComponent(uint g)
{
    if (g == UINT_MAX)
    {
        clearSelection();
        return;
    }
    if (g >= m_selectedComponents.size())
        m_selectedComponents.resize(g + 1, 0);
    m_selectedComponents[g] = (m_selectedComponents[g] == 0) ? 1 : 0;
    if (m_selectedComponents[g])
    {
        // Just added: this component becomes the primary.
        m_selectedComponent = g;
    }
    else if (m_selectedComponent == g)
    {
        // The primary was removed: fall back to the highest remaining
        // selected component (deterministic), or clear the primary.
        m_selectedComponent = UINT_MAX;
        for (uint i = 0; i < m_selectedComponents.size(); i++)
            if (m_selectedComponents[i])
                m_selectedComponent = i;
    }
    update();
}

void MathMod::clearSelection()
{
    bool anySelected = false;
    for (const auto &b : m_selectedComponents)
        if (b)
        {
            anySelected = true;
            break;
        }
    if (!anySelected && m_selectedComponent == UINT_MAX)
        return;   // nothing changed
    for (auto &b : m_selectedComponents)
        b = 0;
    m_selectedComponent = UINT_MAX;
    update();
}

uint MathMod::selectedComponent() const
{
    return m_selectedComponent;
}

bool MathMod::isComponentSelected(uint g) const
{
    return g < m_selectedComponents.size() && m_selectedComponents[g] != 0;
}

void MathMod::ResizeSelectedComponents(uint count)
{
    if (m_selectedComponents.size() < count)
        m_selectedComponents.resize(count, 0);
    else if (m_selectedComponents.size() > count)
        m_selectedComponents.resize(count);
}

void MathMod::drawSelectedComponentLines(ObjectProperties *scene)
{
    const auto &ci = scene->componentsinfos;
    uint totalComponents = 0;
    for (uint n : ci.NbComponentsType)
        totalComponents += n;
    // Collect the visible selected components (skip hidden or empty ones).
    std::vector<std::pair<uint, std::vector<std::pair<uint,uint>>> > selected;
    for (uint g = 0; g < m_selectedComponents.size(); g++)
    {
        if (!m_selectedComponents[g])
            continue;
        if (g >= totalComponents)
            continue;
        if (g >= ci.ShowParIsoCmp.size() || !ci.ShowParIsoCmp[g])
            continue;
        const auto ranges = selectedComponentTriangleRanges(scene, g);
        if (ranges.empty())
            continue;
        selected.emplace_back(g, ranges);
    }
    if (selected.empty() || wireCount == 0)
        return;
    // Yellowish colour: draw the selected components' triangle-mesh edges on
    // top of the normal grid lines (GL_LEQUAL so the lines at the same depth
    // as the grid lines still win).
    static const float kSelectedCol[4] = {1.0f, 0.82f, 0.15f, 1.0f};
    glDepthFunc(GL_LEQUAL);
    glUniform4fv(uniformGridColor, 1, kSelectedCol);
    glUniform1i(uniformdrawgridColor, 1);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
    for (const auto &kv : selected)
        for (const auto &r : kv.second)
            glDrawElements(GL_LINES, 6 * r.second, GL_UNSIGNED_INT, (void *)(6 * r.first * sizeof(uint)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
    glDepthFunc(GL_LESS);
    // Restore the normal grid colour for anything drawn after this call.
    glUniform4fv(uniformGridColor, 1, scene->gridcol);
    glUniform1i(uniformdrawgridColor, 0);
}

void MathMod::DrawTrianglMesh(ObjectProperties *scene)
{
    size_t Offset = 0;
    uint st = 0;
    glUniform4fv(uniformGridColor, 1, scene->gridcol);
    glUniform1i(uniformdrawgridColor, 1);
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    glLineWidth(0.3);
    if (wireCount > 0)
    {
        // All triangle edges expanded into one contiguous GL_LINES index
        // buffer (each loop a,b,c becomes the pairs a,b / b,c / c,a): one
        // draw call instead of one per triangle.
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wireVbo);
        glDrawElements(GL_LINES, wireCount, GL_UNSIGNED_INT, (void*)0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
    }
    else
    {
        for (uint i = 0; i < scene->PolyNumber; i += 3)
        {
            Offset = st*sizeof( GL_FLOAT);
            glDrawElements(GL_LINE_LOOP, 3, GL_UNSIGNED_INT, (void *)(Offset));
            st+=3;
        }
    }
    glUniform1i(uniformdrawgridColor, 0);
    glUniform1i(uniformThereisRGBA, 1);
}

void MathMod::DrawMinimalTopology(ObjectProperties *scene)
{
    glUniform4fv(uniformGridColor, 1,scene->gridcol);
    glUniform1i(uniformdrawgridColor, 1);
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    glLineWidth(0.4);
    if (minTopoCount > 0)
    {
        // All polygons expanded into one contiguous GL_LINES index buffer:
        // one draw call instead of one per polygon.
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, minTopoVbo);
        glDrawElements(GL_LINES, minTopoCount, GL_UNSIGNED_INT, (void*)0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        glUniform1i(uniformdrawgridColor, 0);
        glUniform1i(uniformThereisRGBA, 1);
        return;
    }
    uint st = scene->PolyNumber;
    uint polysize=0;
    size_t Offset;
    if(scene->typedrawing == -1)
    for (uint i = 0; i < (scene->NbPolygnNbVertexPtMin); i++)
    {
        polysize = scene->PolyIndices_localPtMin[i];
        Offset = st*sizeof( GL_FLOAT);
            glDrawElements(
                GL_LINE_STRIP,
                polysize,
                GL_UNSIGNED_INT,
                (void *)(Offset));
        st+=(polysize);
    }
    else
    if(scene->typedrawing == 1)
        for (uint i = 0; i < (scene->NbPolygnNbVertexPtMin); i++)
        {
            polysize = scene->PolyIndices_localPtMin[i];
            Offset = st*sizeof( GL_FLOAT);
                glDrawElements(
                    GL_LINE_LOOP,
                    polysize,
                    GL_UNSIGNED_INT,
                    (void *)(Offset));
            st+=(polysize);
        }
    else
    {
        uint kl=  scene->componentsinfos.NbParametricMeshLines;
        for (uint i = 0; i < (scene->NbPolygnNbVertexPtMin); i++)
        {
            polysize = scene->PolyIndices_localPtMin[i];
            Offset = st*sizeof( GL_FLOAT);
                glDrawElements(
                    (i<kl)? GL_LINE_STRIP:GL_LINE_LOOP,
                    polysize,
                    GL_UNSIGNED_INT,
                    (void *)(Offset));
            st+=(polysize);
        }
    }
    glUniform1i(uniformdrawgridColor, 0);
    glUniform1i(uniformThereisRGBA, 1);
}

void MathMod::plan()
{
    glUniform1i(uniformThereisRGBA, 0);
    glUniform1i(uniformHSVactive, 0);
    glLineWidth(0.3);
    glDrawArrays(GL_LINES,PlanStartIndex,60);
    glUniform1i(uniformThereisRGBA, 1);
}

void MathMod::RebuildImageTextureUVs(ObjectProperties *scene)
{
    uvCoords.clear();
    if (scene == nullptr)
        return;
    const uint meshVerts = scene->VertxNumber;
    // The UV array must always be in-bounds for the full vertex array (the
    // vertexUV attribute is enabled for every draw). Parametric surfaces copy
    // their per-vertex UVs; isosurfaces use a flat planar projection of the
    // (object-space) vertex positions, normalized to [0,1] by the vertex
    // bounding box (orthographic projection onto the XY plane).
    const bool isParametric = (scene->typedrawing == -1);
    const float *src = (isParametric && ParObjet != nullptr) ? ParObjet->uvCoords.data() : nullptr;
    const size_t srcCount = (isParametric && ParObjet != nullptr) ? ParObjet->uvCoords.size() : 0;
    uvCoords.reserve(2 * size_t(meshVerts) + 2 * (12 + 60 + 36));
    if (isParametric)
    {
        for (uint i = 0; i < meshVerts; i++)
        {
            if (2 * size_t(i) + 1 < srcCount)
            {
                uvCoords.push_back(src[2 * i]);
                uvCoords.push_back(src[2 * i + 1]);
            }
            else
            {
                uvCoords.push_back(0.0f);
                uvCoords.push_back(0.0f);
            }
        }
    }
    else
    {
        float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        for (uint i = 0; i < meshVerts; i++)
        {
            const float x = scene->ArrayNorVer_localPt[10 * i + 7];
            const float y = scene->ArrayNorVer_localPt[10 * i + 8];
            if (x < minX) minX = x;
            if (y < minY) minY = y;
            if (x > maxX) maxX = x;
            if (y > maxY) maxY = y;
        }
        const float rangeX = maxX - minX;
        const float rangeY = maxY - minY;
        for (uint i = 0; i < meshVerts; i++)
        {
            const float x = scene->ArrayNorVer_localPt[10 * i + 7];
            const float y = scene->ArrayNorVer_localPt[10 * i + 8];
            const float u = (rangeX > 1e-6f) ? (x - minX) / rangeX : 0.5f;
            const float v = (rangeY > 1e-6f) ? (y - minY) / rangeY : 0.5f;
            uvCoords.push_back(u);
            uvCoords.push_back(v);
        }
    }
    // Reserve space for the cube/axes vertices (UVs are unused for those
    // draws but the GL buffer must be in-bounds for the full vertex array).
    for (int k = 0; k < (12 + 60 + 36) * 2; k++)
        uvCoords.push_back(0.0f);
}

void MathMod::CopyData(ObjectProperties *scene)
{
    static int firstaction=0;
    static uint previousVertxNumber=0;
    static uint previousPolyNumberNbPolygnNbVertexPtMin=0;
    static uint previousUVVertxNumber=0;
    RebuildImageTextureUVs(scene);
    if(firstaction==0)
    {
        vbo[0]=vbo[1]=0;
        glGenBuffers(2, vbo);
        /* Bind our first VBO as being the active buffer and storing vertex attributes (coordinates) */
        glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
        glBufferData(GL_ARRAY_BUFFER, sizeof(GL_FLOAT)*10*(scene->VertxNumber+(12+60+36)),scene->ArrayNorVer_localPt, GL_STATIC_DRAW);
        //glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
        /* Bind our first VBO as being the active buffer and storing vertex attributes (coordinates) */
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(GLuint)*(scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize), scene->PolyIndices_localPt, GL_STATIC_DRAW);
        size_t cOffset = 0;
        size_t nOffset = cOffset + 4*sizeof( GL_FLOAT);
        size_t vOffset = nOffset + 3*sizeof (GL_FLOAT);
        // activate attribs
        glEnableVertexAttribArray(attribVertexColor);
        glEnableVertexAttribArray(attribVertexNormal);
        glEnableVertexAttribArray(attribVertexPosition);
        // set attrib arrays using glVertexAttribPointer()
        glVertexAttribPointer(attribVertexPosition, 3, GL_FLOAT, false, 10*sizeof( GL_FLOAT), (void*)vOffset);
        glVertexAttribPointer(attribVertexColor,4, GL_FLOAT, false, 10*sizeof( GL_FLOAT), (void*)cOffset);
        glVertexAttribPointer(attribVertexNormal, 3, GL_FLOAT, false, 10*sizeof( GL_FLOAT), (void*)nOffset);
        // Image-as-texture UV attribute (one (u,v) pair per vertex)
        glGenBuffers(1, &m_uvVbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_uvVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(GL_FLOAT)*(int)uvCoords.size(), uvCoords.empty()?nullptr:uvCoords.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(attribVertexUV);
        glVertexAttribPointer(attribVertexUV, 2, GL_FLOAT, false, 2*sizeof(GL_FLOAT), (void*)0);
        glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
        previousUVVertxNumber = scene->VertxNumber;
        previousVertxNumber = scene->VertxNumber;
        previousPolyNumberNbPolygnNbVertexPtMin = (scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize);
        firstaction++;
    }
    else
    {
        glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbo[1]);
        if((scene->VertxNumber>previousVertxNumber) && (scene->VertxNumber>0))
        {
            glBufferData(GL_ARRAY_BUFFER, sizeof(GL_FLOAT)*10*(scene->VertxNumber+(12+60+36)), scene->ArrayNorVer_localPt, GL_STATIC_DRAW);
            previousVertxNumber = scene->VertxNumber;
        }
        else
        {
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(GL_FLOAT)*10*(scene->VertxNumber+(12+60+36)), (void *)scene->ArrayNorVer_localPt);
            previousVertxNumber = scene->VertxNumber;
        }

        if(((scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize)>previousPolyNumberNbPolygnNbVertexPtMin) &&
            ((scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize)>0))
        {
            glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(GLuint)*(scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize), scene->PolyIndices_localPt, GL_STATIC_DRAW);
            previousPolyNumberNbPolygnNbVertexPtMin =  (scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize);
        }
        else
        {
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER,0, sizeof(GLuint)*(scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize), scene->PolyIndices_localPt);
            previousPolyNumberNbPolygnNbVertexPtMin =  (scene->PolyNumber + scene->NbPolygnNbVertexPtMinSize);
        }

        // Image-as-texture UV buffer: re-allocate when the mesh grew,
        // otherwise update in place (same pattern as the vertex buffer).
        glBindBuffer(GL_ARRAY_BUFFER, m_uvVbo);
        if ((scene->VertxNumber > previousUVVertxNumber) && (scene->VertxNumber > 0))
        {
            glBufferData(GL_ARRAY_BUFFER, sizeof(GL_FLOAT)*(int)uvCoords.size(), uvCoords.empty()?nullptr:uvCoords.data(), GL_STATIC_DRAW);
        }
        else
        {
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(GL_FLOAT)*(int)uvCoords.size(), uvCoords.empty()?nullptr:uvCoords.data());
        }
        glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
        previousUVVertxNumber = scene->VertxNumber;
    }
}

bool MathMod::LoadImageTexture(const QString &path, uint component)
{
    if (component >= m_imageTextureComponents.size())
        return false;
    QImage img(path);
    if (img.isNull())
        return false;   // file not loadable: keep the previous image
    auto &slot = m_imageTextureComponents[component];
    slot.image = img.convertToFormat(QImage::Format_RGBA8888);
    slot.path = path;
    slot.dirty = true;
    // The old GL texture handle is reused on upload; reset the dirty flag only
    // once the image is uploaded.
    imageTextureEnabled = true;
    // Detect whether the image carries transparent pixels so the surface is
    // treated as transparent (back-to-front sorted) when it does.
    slot.hasAlpha = false;
    const int width = slot.image.width();
    const int height = slot.image.height();
    if (width > 0 && height > 0)
    {
        const int stride = slot.image.bytesPerLine();
        const uchar *bits = slot.image.constBits();
        for (int y = 0; y < height && !slot.hasAlpha; y++)
        {
            const uchar *row = bits + size_t(y) * stride;
            for (int x = 0; x < width; x++)
            {
                if (row[x * 4 + 3] < 255)
                {
                    slot.hasAlpha = true;
                    break;
                }
            }
        }
    }
    update();
    return true;
}

void MathMod::ClearImageTexture(uint component)
{
    if (component >= m_imageTextureComponents.size())
        return;
    auto &slot = m_imageTextureComponents[component];
    // The GL texture handle is intentionally kept (it is deleted lazily in
    // EnsureImageTextureUploaded(), which runs with a current GL context).
    slot.dirty = false;
    slot.hasAlpha = false;
    slot.path.clear();
    slot.image = QImage();
    update();
}

void MathMod::EnableImageTexture(bool enabled)
{
    imageTextureEnabled = enabled && HasImageTexture();
    update();
}

void MathMod::ResizeImageTextureComponents(uint count)
{
    if (count < m_imageTextureComponents.size())
    {
        // Drop the excess slots. Their GL textures are kept alive until the
        // next EnsureImageTextureUploaded() call (GL context available there).
        for (uint i = count; i < m_imageTextureComponents.size(); i++)
        {
            if (m_imageTextureComponents[i].glTexture != 0)
                m_imageTexturePendingDeletes.push_back(m_imageTextureComponents[i].glTexture);
        }
        m_imageTextureComponents.resize(count);
        return;
    }
    while (m_imageTextureComponents.size() < count)
        m_imageTextureComponents.push_back(ImageTextureComponent());
}

void MathMod::ResizeComponentTextures(uint count)
{
    if (count < m_componentTextures.size())
    {
        m_componentTextures.resize(count);
        return;
    }
    while (m_componentTextures.size() < count)
        m_componentTextures.push_back(ComponentTextureSlot());
}

void MathMod::SetComponentTexture(uint component, const QJsonObject &texture, bool isPigment)
{
    if (component >= m_componentTextures.size())
        m_componentTextures.resize(component + 1);
    m_componentTextures[component].json = texture;
    m_componentTextures[component].isPigment = isPigment;
}

void MathMod::ClearComponentTexture(uint component)
{
    if (component >= m_componentTextures.size())
        return;
    m_componentTextures[component].json = QJsonObject();
    m_componentTextures[component].isPigment = false;
}

bool MathMod::ComponentUsesVertexColors(uint cmpIndex, uint typeIndex) const
{
    // When the global flow is active (the model carries a global texture or
    // pigment), the whole scene is colored with vertex colors. Otherwise a
    // component renders with vertex colors only when it carries a slot.
    if (typeIndex < LocalScene.componentsinfos.ThereisRGBA.size() &&
        LocalScene.componentsinfos.ThereisRGBA[typeIndex])
        return true;
    return cmpIndex < m_componentTextures.size() &&
           !m_componentTextures[cmpIndex].json.isEmpty();
}

void MathMod::BindImageTextureForComponent(uint component)
{
    if (imageTextureEnabled && component < m_imageTextureComponents.size())
    {
        const auto &slot = m_imageTextureComponents[component];
        if (!slot.image.isNull() && slot.glTexture != 0)
        {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, slot.glTexture);
            glUniform1i(uniformImageTexture, 0);
            glUniform1i(uniformUseImageTexture, 1);
            glUniform1i(uniformImageTextureProjection, imageTextureProjection);
            return;
        }
    }
    glUniform1i(uniformUseImageTexture, 0);
}

bool MathMod::HasImageTexture() const
{
    for (const auto &slot : m_imageTextureComponents)
        if (!slot.image.isNull())
            return true;
    return false;
}

bool MathMod::AnyImageTextureHasAlpha() const
{
    for (const auto &slot : m_imageTextureComponents)
        if (slot.hasAlpha)
            return true;
    return false;
}

bool MathMod::ComponentIsTransparent(const ObjectProperties *scene, uint component) const
{
    if (scene->transparency == 1)
        return true;
    if (component < 100)
    {
        if (scene->frontcols[4 * component + 3] < 1.0f)
            return true;
        if (scene->backcols[4 * component + 3] < 1.0f)
            return true;
    }
    if (imageTextureEnabled && component < m_imageTextureComponents.size() &&
        m_imageTextureComponents[component].hasAlpha)
        return true;
    return false;
}

bool MathMod::AnyComponentTransparent(const ObjectProperties *scene) const
{
    uint total = 0;
    for (uint n : scene->componentsinfos.NbComponentsType)
        total += n;
    for (uint g = 0; g < total; g++)
        if (ComponentIsTransparent(scene, g))
            return true;
    return false;
}

bool MathMod::IsComponentTextured(uint component) const
{
    if (!imageTextureEnabled || component >= m_imageTextureComponents.size())
        return false;
    const auto &slot = m_imageTextureComponents[component];
    return !slot.image.isNull() && slot.glTexture != 0;
}

QString MathMod::ImageTexturePathForComponent(uint component) const
{
    if (component >= m_imageTextureComponents.size())
        return QString();
    return m_imageTextureComponents[component].path;
}

void MathMod::SetImageTextureProjection(int projection)
{
    imageTextureProjection = (projection == 1) ? 1 : 0;
    update();
}

void MathMod::EnsureImageTextureUploaded()
{
    // Upload the images to the GPU lazily so the upload happens with a current
    // GL context (draw() is called from paintGL()). Each image is re-uploaded
    // only when it changed (dirty flag).
    for (GLuint pending : m_imageTexturePendingDeletes)
        glDeleteTextures(1, &pending);
    m_imageTexturePendingDeletes.clear();
    for (auto &slot : m_imageTextureComponents)
    {
        if (slot.image.isNull())
        {
            if (slot.glTexture != 0)
            {
                glDeleteTextures(1, &slot.glTexture);
                slot.glTexture = 0;
            }
            continue;
        }
        if (!slot.dirty && slot.glTexture != 0)
            continue;
        if (slot.glTexture == 0)
            glGenTextures(1, &slot.glTexture);
        glBindTexture(GL_TEXTURE_2D, slot.glTexture);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, slot.image.bytesPerLine() / 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, slot.image.width(), slot.image.height(),
                     0, GL_RGBA, GL_UNSIGNED_BYTE, slot.image.bits());
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D, 0);
        slot.dirty = false;
    }
}

void MathMod::draw(ObjectProperties *scene)
{
    if(!PutObjectInsideCubeOk)
        return;

    // Keep the per-component image-texture slots in sync with the scene:
    // grow with empty slots, or drop slots (and their images) when the
    // script now has fewer components.
    uint totalComponents = 0;
    for (uint i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
        totalComponents += scene->componentsinfos.NbComponentsType[i];
    ResizeImageTextureComponents(totalComponents);
    ResizeComponentTextures(totalComponents);
    // Keep the multi-component selection set in sync with the scene.
    ResizeSelectedComponents(totalComponents);
    // The primary may have been dropped by the resize: keep it a valid index.
    if (m_selectedComponent >= totalComponents)
        m_selectedComponent = UINT_MAX;

    // Ensure the images are uploaded (GL context available here). The
    // useImageTexture uniform is reset after glUseProgram below.
    EnsureImageTextureUploaded();

    // Never touch the mesh while a computation thread is writing it: the
    // scene arrays (ArrayNorVer_localPt / PolyIndices_localPt / ...) are raw
    // pointers into the workers' vectors and can be mid-update or dangling.
    // Uploading them (or rebuilding the wireframe index buffers from them) in
    // that state reads freed/inconsistent memory and crashes. The mesh is
    // (re)uploaded when the computation finishes (finished() -> UpdateGL()
    // -> update()), so skipping it here only delays the update by one frame.
    const bool computing = (ParObjet != nullptr && ParObjet->isRunning())
                        || (IsoObjet != nullptr && IsoObjet->isRunning());
    const bool meshNew = scene->componentsinfos.Interleave && !computing;
    // Upload the mesh only once it has been fitted into the camera cube
    // (m_fitPendingUpload is set by PutObjectInsideCube). The fit runs in the
    // queued finished() -> UpdateGL(), which can be delayed behind repaints
    // triggered by the info overlay; uploading before the fit would flash the
    // object out of focus. Until the new mesh is fitted, keep drawing the
    // previously fitted mesh (no flicker).
    bool meshUploaded = false;
    if (meshNew && m_fitPendingUpload)
    {
        // New mesh, already fitted: upload it.
        CopyData(scene);
        scene->componentsinfos.Interleave = false;
        m_fitPendingUpload = false;
        m_recolorPendingUpload = false;
        meshUploaded = true;
        // The mesh was replaced: the batched wireframe index buffers now hold
        // indices for the previous mesh. Invalidate them so they are rebuilt
        // the next time a wireframe display mode (triangles grid, minimal
        // topology, CND line loops) is active - the mode may have been off at
        // the moment of the mesh change, in which case the force-rebuild in
        // EnsureWireframeBuffers() returns early and the buffers would stay
        // stale.
        wireCount = 0;
        minTopoCount = 0;
        minTopoTypeDrawing = 0;
    }
    else if (meshNew && m_recolorPendingUpload)
    {
        // Vertex colors changed on an already-fitted mesh (a Texture/Pigment
        // was applied). The positions are already fitted, so re-uploading is
        // safe and cheap enough. Without this branch the recolor was skipped
        // (the gate only uploaded after a mesh fit), and the viewer kept
        // showing the stale vertex colors while the ray tracer — which
        // evaluates the slots directly — looked correct.
        CopyData(scene);
        scene->componentsinfos.Interleave = false;
        m_recolorPendingUpload = false;
        meshUploaded = true;
    }
    else if (m_fitPendingUpload && !meshNew)
    {
        // Safety net: the mesh was copied into the VBO before the fit ran (an
        // older code path), and the fit only updates the vertex array in
        // memory. Re-upload the fitted vertices here so the object does not
        // stay rendered out of the camera focus. The wireframe index buffers
        // stay valid (the fit does not change the indices).
        CopyData(scene);
        m_fitPendingUpload = false;
    }
    // meshNew && !m_fitPendingUpload && !m_recolorPendingUpload: the new mesh
    // is not fitted yet - skip the upload and keep drawing the previously
    // fitted mesh.
    glUseProgram(shaderprogramId);
    // The image texture uniform starts disabled for the frame; DrawPariso
    // enables it per component (per image) for the surface fill.
    glUniform1i(uniformUseImageTexture, 0);
    // clear buffer
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // set modelview matrix
    matrixViewx.setToIdentity();
    matrixViewx.translate(0.0, 0.0, -cameraDistance);
    matrixViewx.rotate(rotation);
    // Pan the camera in screen space: set the translation column directly so
    // the pan is applied in the final screen space, independent of the object
    // rotation (the surface stays placed at the axis center and the rotation
    // stays relative to the object center).
    QVector4D panTrans = matrixViewx.column(3);
    panTrans.setX(panX);
    panTrans.setY(panY);
    panTrans.setZ(-cameraDistance);
    matrixViewx.setColumn(3, panTrans);
    matrixModelViewProjectionx = matrixProjectionx * matrixViewx;
    matrixNormalx=matrixViewx;
    matrixNormalx.setColumn(3, QVector4D(0,0,0,1));
    glUniformMatrix4fv(uniformMatrixModelView, 1, false, matrixViewx.data());
    glUniformMatrix4fv(uniformMatrixModelViewProjection, 1, false, matrixModelViewProjectionx.data());
    glUniformMatrix4fv(uniformMatrixNormal, 1, false, matrixNormalx.data());
    // Light uploads apply the active material preset's finish scales
    // (all scales are 1.0 when no material is selected; the alpha channel is
    // preserved so transparency keeps working).
    if(LocalScene.ShininessValUpdated)
    {
        glUniform1f(uniformShininess, matShininess >= 0.0f ? matShininess : float(shininessVal));
        const float ls[4] = {lightSpecular[0] * matSpeScale, lightSpecular[1] * matSpeScale,
                             lightSpecular[2] * matSpeScale, lightSpecular[3]};
        glUniform4fv(uniformLightSpecular, 1, ls);
        LocalScene.ShininessValUpdated =false;
    }
    if(LocalScene.AmbientValUpdated)
    {
        const float la[4] = {lightAmbient[0] * matAmbScale, lightAmbient[1] * matAmbScale,
                             lightAmbient[2] * matAmbScale, lightAmbient[3]};
        glUniform4fv(uniformLightAmbient, 1, la);
        LocalScene.AmbientValUpdated =false;
    }
    if(LocalScene.DiffuseValUpdated)
    {
        const float ld[4] = {lightDiffuse[0] * matDifScale, lightDiffuse[1] * matDifScale,
                             lightDiffuse[2] * matDifScale, lightDiffuse[3]};
        glUniform4fv(uniformLightDiffuse, 1, ld);
        LocalScene.DiffuseValUpdated =false;
    }
    // Material preset uniforms (cheap; kept current every frame).
    glUniform1i(uniformUseMaterialColor, viewerMaterialActive ? 1 : 0);
    glUniform4f(uniformMaterialColor, matColorRgb[0], matColorRgb[1], matColorRgb[2], 1.0f);
    glUniform1f(uniformMaterialSpecTint, matSpecTint);
    glUniform2f(uniformMaterialReflect, matReflMin, matReflMax);
    if(LocalScene.FrontSurfValUpdated)
    {
        glUniform1i(uniformglFrontFacing_1 , LocalScene.glFrontFacingSupport);
        glUniform1i(uniformglFrontFacing_2 , LocalScene.glFrontFacingSupport);
        LocalScene.FrontSurfValUpdated = false;
    }
    // We draw the Plan first because we don't want it to spin around X,Y and Z axes
    if (scene->plan == 1)
        plan();
    if(LocalScene.animx==1)
        matrixViewx.rotate(rotationx);
    if(LocalScene.animy==1)
        matrixViewx.rotate(rotationy);
    if(LocalScene.animz==1)
        matrixViewx.rotate(rotationz);
    if(LocalScene.animx==1 || LocalScene.animy==1 || LocalScene.animz==1)
    {
        matrixModelViewProjectionx = matrixProjectionx * matrixViewx;
        matrixNormalx=matrixViewx;
        matrixNormalx.setColumn(3, QVector4D(0,0,0,1));
        glUniformMatrix4fv(uniformMatrixModelView, 1, false, matrixViewx.data());
        glUniformMatrix4fv(uniformMatrixModelViewProjection, 1, false, matrixModelViewProjectionx.data());
        glUniformMatrix4fv(uniformMatrixNormal, 1, false, matrixNormalx.data());
    }
    // Blend Effect activation:
    // Transparency is tracked per compound (component): a component is
    // transparent when its front/back color alpha < 1, the global
    // transparency flag is set, or its image texture carries transparent
    // pixels (see ComponentIsTransparent). Only the transparent compounds get
    // the depth-mask-off back-to-front pass (order-independent transparency);
    // opaque compounds keep full depth occlusion, so making one compound
    // transparent no longer affects the others.
    const bool anyTransparent = AnyComponentTransparent(scene);
    bool indicesResorted = false;
    if (anyTransparent)
    {
        // Re-sort the transparent compounds' triangles back-to-front whenever
        // the view rotation changes (mouse drag or animated rotations) or the
        // model's triangle count changed. Sorting is done per contiguous index
        // range (per component, or per CND block) so the per-component draw
        // offsets and the line-loop ranges (mesh, borders, minimal topology)
        // stay intact. Opaque components are left in their original order.
        const float* mv = matrixViewx.constData();
        bool rotChanged = !transparentSorted || (scene->PolyNumber != lastSortedPolyNumber);
        if (!rotChanged)
            for (int c = 0; c < 3 && !rotChanged; c++)
                for (int r = 0; r < 3; r++)
                {
                    float d = mv[3 * c + r] - lastSortedViewRot[3 * c + r];
                    if (d > 1e-7f || d < -1e-7f)
                        rotChanged = true;
                }
        if (rotChanged)
        {
            indicesResorted = true;
            for (int c = 0; c < 3; c++)
                for (int r = 0; r < 3; r++)
                    lastSortedViewRot[3 * c + r] = mv[3 * c + r];
            transparentSorted = true;
            lastSortedPolyNumber = scene->PolyNumber;
            const auto& ci = scene->componentsinfos;
            uint idx = 0;
            for (size_t t = 0; t < ci.NbComponentsType.size(); t++)
            {
                if (ci.NbComponentsType[t] == 0)
                    continue;
                if (ci.ThereisCND[t])
                {
                    // CND type: three triangle blocks per type (the border block is
                    // drawn as line loops: leave it untouched). Offsets are index counts.
                    // Sort per component so the per-component draw offsets (and the
                    // per-component colors) stay intact.
                    uint b0 = ci.ParisoTriangle[2 * idx];
                    uint nNo  = ci.NbTrianglesNoCND[t];
                    uint nVer = ci.NbTrianglesVerifyCND[t];
                    uint b1 = b0 + 3 * nNo;
                    uint b2 = b1 + 3 * nVer;
                    uint nbCmp = ci.NbComponentsType[t];
                    static const std::vector<uint> emptyPerCompCounts;
                    const std::vector<uint> &perNo  = (t < ci.NbTrianglesNoCND_perComp.size())
                                                     ? ci.NbTrianglesNoCND_perComp[t] : emptyPerCompCounts;
                    const std::vector<uint> &perVer = (t < ci.NbTrianglesVerifyCND_perComp.size())
                                                     ? ci.NbTrianglesVerifyCND_perComp[t] : emptyPerCompCounts;
                    const std::vector<uint> &perNot = (t < ci.NbTrianglesNotVerifyCND_perComp.size())
                                                     ? ci.NbTrianglesNotVerifyCND_perComp[t] : emptyPerCompCounts;
                    uint accNo = 0, accVer = 0, accNot = 0;
                    for (uint c = 0; c < nbCmp; c++)
                    {
                        uint nNo_c  = (c < perNo.size() ? perNo[c] : 0);
                        uint nVer_c = (c < perVer.size() ? perVer[c] : 0);
                        uint nNot_c = (c < perNot.size() ? perNot[c] : 0);
                        // Only transparent components are re-sorted; opaque
                        // ones keep their original (depth-tested) order.
                        const bool sortCmp = ComponentIsTransparent(scene, idx + c);
                        if (sortCmp && nNo_c > 0)
                            SortTransparentIndices(scene->ArrayNorVer_localPt, 10, 7,
                                                   scene->PolyIndices_localPt, b0 + 3 * accNo,
                                                   nNo_c, mv, vbo[1],
                                                   (b0 + 3 * accNo) * sizeof(GLuint));
                        if (sortCmp && nVer_c > 0)
                            SortTransparentIndices(scene->ArrayNorVer_localPt, 10, 7,
                                                   scene->PolyIndices_localPt, b1 + 3 * accVer,
                                                   nVer_c, mv, vbo[1],
                                                   (b1 + 3 * accVer) * sizeof(GLuint));
                        if (sortCmp && nNot_c > 0)
                            SortTransparentIndices(scene->ArrayNorVer_localPt, 10, 7,
                                                   scene->PolyIndices_localPt, b2 + 3 * accNot,
                                                   nNot_c, mv, vbo[1],
                                                   (b2 + 3 * accNot) * sizeof(GLuint));
                        accNo += nNo_c;
                        accVer += nVer_c;
                        accNot += nNot_c;
                    }
                }
                else
                {
                    for (uint i = 0; i < ci.NbComponentsType[t]; i++)
                    {
                        // Only transparent components are re-sorted; opaque
                        // ones keep their original (depth-tested) order.
                        if (!ComponentIsTransparent(scene, i + idx))
                            continue;
                        // ParisoTriangle[2k] = index offset, [2k+1] = triangle count
                        uint s = ci.ParisoTriangle[2 * (i + idx)];
                        uint n = ci.ParisoTriangle[2 * (i + idx) + 1];
                        SortTransparentIndices(scene->ArrayNorVer_localPt, 10, 7,
                                               scene->PolyIndices_localPt, s,
                                               n, mv, vbo[1],
                                               s * sizeof(GLuint));
                    }
                }
                idx += ci.NbComponentsType[t];
            }
        }
    }

    // (Re)build the batched wireframe index buffers: after the mesh was
    // uploaded, after a transparency sort reordered the indices, or lazily the
    // first time a wireframe display mode is active.
    if (meshUploaded || indicesResorted)
        EnsureWireframeBuffers(scene, true);
    else
        EnsureWireframeBuffers(scene, false);

    // Axe :
    if (scene->axe == 1)
        DrawAxe();

    if (scene->fill == 1 && scene->componentsinfos.updateviewer)
    {
        if (!anyTransparent)
        {
            for (uint i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
                DrawPariso(scene, i);
        }
        else
        {
            // Two-pass fill: opaque compounds first (depth writes keep proper
            // occlusion), then the transparent compounds blended
            // back-to-front without depth writes.
            for (uint i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
                DrawPariso(scene, i, true, false);
            glDepthMask(GL_FALSE);
            for (uint i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
                DrawPariso(scene, i, false, true);
            glDepthMask(GL_TRUE);
        }
    }

    // Draw Mesh Object:
    if (scene->triangles == 1 && scene->componentsinfos.updateviewer)
        DrawTrianglMesh(scene);

    // Selected-component yellowish mesh lines: drawn whenever a compound is
    // selected - even with the triangles grid deactivated - and only for the
    // selected compound. This is the visual indication of the selection.
    // No-op when nothing is selected.
    if (scene->componentsinfos.updateviewer)
        drawSelectedComponentLines(scene);

    // Bounding Box:
    if (scene->boundingbox == 1)
        drawCube();

    // Draw Minimal topology for isosurfaces:
    if (scene->mesh == 1 && scene->componentsinfos.updateviewer)
        DrawMinimalTopology(scene);

    if (scene->activarecnd && scene->componentsinfos.updateviewer)
        for (uint i = 0; i < scene->componentsinfos.NbComponentsType.size(); i++)
            if (scene->componentsinfos.ThereisCND[i])
                DrawParisoCND(scene, i);
    // Draw Normales:
    if (scene->norm == 1 && scene->componentsinfos.updateviewer)
        DrawNormals(scene);
}

void MathMod::paintGL()
{
    if (LocalScene.morph == 1)
    {
        if (LocalScene.typedrawing == -1)
        {
            ParObjet->ParamBuild(
                &(LocalScene.ArrayNorVer_localPt), &(LocalScene.PolyIndices_localPt),
                &LocalScene.PolyNumber, &LocalScene.VertxNumber,
                &(LocalScene.componentsinfos), &(LocalScene.PolyIndices_localPtMin),
                &(LocalScene.NbPolygnNbVertexPtMin),
                &(LocalScene.NbPolygnNbVertexPtMinSize));
        }
        else if (LocalScene.typedrawing == 1)
        {
            IsoObjet->IsoBuild(
                &(LocalScene.ArrayNorVer_localPt), &(LocalScene.PolyIndices_localPt),
                &(LocalScene.PolyNumber), &(LocalScene.VertxNumber),
                &(LocalScene.PolyIndices_localPtMin),
                &(LocalScene.NbPolygnNbVertexPtMin),
                &(LocalScene.NbPolygnNbVertexPtMinSize),
                &(LocalScene.componentsinfos));
        }
        else
        {
            ParObjet->ParamBuild(
                &(LocalScene.ArrayNorVer_localPt), &(LocalScene.PolyIndices_localPt),
                &LocalScene.PolyNumber, &LocalScene.VertxNumber,
                &(LocalScene.componentsinfos), &(LocalScene.PolyIndices_localPtMin),
                &(LocalScene.NbPolygnNbVertexPtMin),
                &(LocalScene.NbPolygnNbVertexPtMinSize));
            IsoObjet->IsoBuild(
                &(LocalScene.ArrayNorVer_localPt), &(LocalScene.PolyIndices_localPt),
                &(LocalScene.PolyNumber), &(LocalScene.VertxNumber),
                &(LocalScene.PolyIndices_localPtMin),
                &(LocalScene.NbPolygnNbVertexPtMin),
                &(LocalScene.NbPolygnNbVertexPtMinSize),
                &(LocalScene.componentsinfos));
        }
        Winitialize_GL();
    }
    draw(&LocalScene);
    if (LocalScene.morph == 1 && LocalScene.frame == 1)
        FramesSave();
}

void MathMod::timerEvent(QTimerEvent *)
{
    if(LocalScene.anim == 1)
    {
        if(LocalScene.animx==1)
        {
            rotationx = rotationx*QQuaternion::fromAxisAndAngle(QVector3D(1.0,0.0,0.0), LocalScene.animxValueStep);
        }
        if(LocalScene.animy==1)
        {
            rotationy = rotationy*QQuaternion::fromAxisAndAngle(QVector3D(0.0,1.0,0.0), LocalScene.animyValueStep);
        }
        if(LocalScene.animz==1)
        {
            rotationz = rotationz*QQuaternion::fromAxisAndAngle(QVector3D(0.0,0.0,1.0), LocalScene.animzValueStep);
        }
        if(LocalScene.animxyz == 1)
            rotation = QQuaternion::fromAxisAndAngle(n, acc/10) * rotation;
        oldRotation = rotation;
    }
    update();
}

void MathMod::mouseReleaseEvent(QMouseEvent *e)
{
    if(LocalScene.anim != 1)
        oldRotation = rotation;
    if (e->button() == Qt::LeftButton)
    {
        mouseLeftDown = false;
        btgauche = 0;
    }
    if (e->button() == Qt::RightButton)
    {
        mouseRightDown = false;
        btdroit = 0;
    }
    if (e->button() == Qt::MiddleButton)
    {
        mouseMiddleDown = false;
        btmilieu = 0;
    }
}

void MathMod::mousePressEvent(QMouseEvent *e)
{
    // Save mouse press position
    mousePressPosition = QVector2D(e->pos());
    if (e->button() == Qt::MiddleButton)
    {
        // Middle button: pan the camera (the surface stays placed at the axis
        // center and the rotation stays relative to the object center).
        btmilieu = 1;
        mouseMiddleDown = true;
        // Ensure no rotation/zoom is active while the middle button is dragged.
        mouseLeftDown = false;
        mouseRightDown = false;
        btgauche = 0;
        btdroit = 0;
        panStartX = panX;
        panStartY = panY;
        // Double-press detection: two consecutive middle-button presses.
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        bool doublePress = lastMiddlePress && (now - lastMiddlePressTime < 350);
        lastMiddlePressTime = now;
        lastMiddlePress = true;
        if (doublePress)
        {
            // Re-center the view on the mathematical object's center.
            panX = 0.0f;
            panY = 0.0f;
            panStartX = 0.0f;
            panStartY = 0.0f;
            // A double-press consumed the pair: reset so the next two presses
            // start a fresh pair.
            lastMiddlePress = false;
            lastMiddlePressTime = 0;
        }
        update();
        return;
    }
    lastMiddlePress = false;
    if(LocalScene.anim != 1)
        rotation = oldRotation;
    if (e->button() == Qt::LeftButton)
    {
        if (e->modifiers() & Qt::AltModifier)
        {
            // Alt+Click: select the compound hit by the ray (no rotation).
            const uint hit = pickComponentAt(e->pos());
            if (hit != UINT_MAX)
                emit componentPicked(hit, (e->modifiers() & Qt::ControlModifier) != 0);
            btgauche = 0;
            mouseLeftDown = false;
            btdroit = 0;
            mouseRightDown = false;
            btmilieu = 0;
            return;
        }
        btgauche = 1;
        mouseLeftDown =true;
    }
    else
    {
        btgauche = 0;
        mouseLeftDown =false;
    }
    if (e->button() == Qt::RightButton)
    {
        btdroit = 1;
        mouseRightDown =true;
    }
    else
    {
        btdroit = 0;
        mouseRightDown =false;
    }
    btmilieu = 0;

    mouseY = e->pos().y()/2;
}

void MathMod::mouseMoveEvent(QMouseEvent *e)
{
    static int oldx=0, oldy=0;
    static QVector3D oldn=QVector3D(0,0,1);
    if(mouseLeftDown)
    {
        QVector2D diff = QVector2D(e->pos()) - mousePressPosition;
        // Rotation axis is perpendicular to the mouse position difference
        n = QVector3D(diff.y(), diff.x(), 0.0).normalized();
        // Accelerate angular speed relative to the length of the mouse sweep
        acc =std::sqrt((diff.y()-oldy)*(diff.y()-oldy)+ float(diff.x()-oldx)*(diff.x()-oldx))/ /*(double)(LocalScene.viewport[2]+1)*/3.0;
        // Calculate new rotation axis
        rotation = QQuaternion::fromAxisAndAngle(n, acc)*oldRotation;
        oldn = n;
    }
    if(mouseRightDown)
    {
        cameraDistance -= (e->pos().y()/2 - mouseY) * 0.02f;
        mouseY = e->pos().y()/2;
    }
    if(mouseMiddleDown)
    {
        // Pan the camera with the mouse drag (1:1 with the pointer). The camera
        // moves up/down and left/right in the same direction as the drag,
        // independent of the object's rotation (the surface stays placed at the
        // axis center).
        QVector2D diff = QVector2D(e->pos()) - mousePressPosition;
        const float fov = 60.0f * 3.14159265358979323846f / 180.0f;
        const float worldPerPixel = 2.0f * cameraDistance * tanf(fov / 2.0f) / (screenHeight ? screenHeight : 1);
        panX = panStartX - diff.x() * worldPerPixel;
        panY = panStartY + diff.y() * worldPerPixel;
    }
    update();
}

bool MathMod::gestureEvent(QGestureEvent *event)
{
    if (QGesture *pinch = event->gesture(Qt::PinchGesture))
        pinchTriggered(static_cast<QPinchGesture *>(pinch));
    return true;
}
qreal scaleFactor = 1;
void MathMod::pinchTriggered(QPinchGesture *gesture)
{
    QPinchGesture::ChangeFlags changeFlags = gesture->changeFlags();
    if (changeFlags & QPinchGesture::ScaleFactorChanged) {
            scaleFactor = gesture->scaleFactor();
            if(scaleFactor != 0.0f)
                cameraDistance /= scaleFactor;
    }
    update();
}
void MathMod::grabGestures(const QList<Qt::GestureType> &gestures)
{
    //! [enable gestures]
    for (Qt::GestureType gesture : gestures)
        grabGesture(gesture);
    //! [enable gestures]
}

//! [event handler]
bool MathMod::event(QEvent *event)
{
    if (event->type() == QEvent::Gesture)
        return gestureEvent(static_cast<QGestureEvent*>(event));
    return QWidget::event(event);
}
// Painter-based text pass for the in-viewer info overlay: paints the same
// text that is shown as the Qt overlay onto a grabbed framebuffer image, so
// screenshots (screenshot()/Copyscreenshot()/FramesSave()) carry the info too.
static QImage paintInfoTextOnImage(const QImage &src, const QString &text)
{
    if (text.trimmed().isEmpty())
        return src;
    QImage image = src.copy();
    const int margin = 14;
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont font = painter.font();
    font.setPointSize(12);
    painter.setFont(font);
    QFontMetrics fm(painter.font());
    const int lineHeight = fm.lineSpacing();
    // Full-width bar pinned to the bottom of the image (matches the overlay).
    const int boxWidth = image.width() - 2 * margin;
    const int textWidthAvail = boxWidth - 2 * margin;  // inner padding
    // Wrap the text (hard-wrap long lines on the last space that fits).
    QStringList lines;
    for (const QString &para : text.split('\n'))
    {
        QString line = para;
        while (fm.horizontalAdvance(line) > textWidthAvail && line.contains(' '))
        {
            int cut = -1;
            for (int i = line.lastIndexOf(' '); i > 0; i = line.lastIndexOf(' ', i - 1))
            {
                if (fm.horizontalAdvance(line.left(i)) <= textWidthAvail)
                {
                    cut = i;
                    break;
                }
            }
            if (cut <= 0)
                break;
            lines << line.left(cut);
            line = line.mid(cut + 1);
        }
        lines << line;
    }
    const int boxHeight = lines.size() * lineHeight + 2 * margin;
    const int boxX = margin;
    const int boxY = image.height() - margin - boxHeight;
    // Semi-transparent backing bar.
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(10, 14, 18, 165));
    painter.drawRoundedRect(boxX, boxY, boxWidth, boxHeight, 8, 8);
    // Text.
    painter.setPen(QColor(235, 246, 246));
    int y = boxY + margin;
    for (const QString &l : lines)
    {
        painter.drawText(QRect(boxX + margin, y, textWidthAvail, lineHeight),
                         Qt::AlignLeft | Qt::AlignTop, l);
        y += lineHeight;
    }
    painter.end();
    return image;
}

void MathMod::repositionInfoOverlay()
{
    if (!m_infoOverlay)
        return;
    const int margin = 8;
    // Full viewer width (minus a small side margin); the wrapped text height is
    // computed for that width (heightForWidth is always fresh - no stale cache).
    const int w = qMax(120, width() - 2 * margin);
    const int h = qMax(1, m_infoOverlay->heightForWidth(w));
    // Pin the bar to the bottom of the viewer.
    m_infoOverlay->setGeometry(margin, height() - margin - h, w, h);
}

void MathMod::setInfoText(QString text)
{
    m_infoText = text;
    if (m_infoOverlay)
    {
        m_infoOverlay->setText(text);
        repositionInfoOverlay();
        m_infoOverlay->setVisible(m_infoVisible && !text.trimmed().isEmpty());
    }
}

void MathMod::setInfoVisible(bool visible)
{
    m_infoVisible = visible;
    if (m_infoOverlay)
    {
        repositionInfoOverlay();
        m_infoOverlay->setVisible(visible && !m_infoText.trimmed().isEmpty());
    }
}

//! [event handler]
void MathMod::screenshot()
{
    QImage image = paintInfoTextOnImage(QOpenGLWidget::grabFramebuffer(), m_infoText);
    if (LocalScene.png_ok == 1)
        image.save("GLscreenshot.png", "PNG", LocalScene.quality_image);
    if (LocalScene.bmp_ok == 1)
        image.save("GLscreenshot.bmp", "BMP", LocalScene.quality_image);
}

void MathMod::FramesShot()
{
    LocalScene.frame *= -1;
    if (LocalScene.frame == 1)
    {
        FramesDir = QFileDialog::getExistingDirectory(
                        this, tr("Choose Or Create Directory"), FramesDir,
                        QFileDialog::DontResolveSymlinks);
        if (FramesDir != "" && !FramesDir.endsWith("/"))
            FramesDir += "/";
    }
}

void MathMod::FramesSave()
{
    static int Index = 0;
    if (LocalScene.frame == 1)
    {
        QImage image = paintInfoTextOnImage(QOpenGLWidget::grabFramebuffer(), m_infoText);
        QString FileName =
            FramesDir + QString("%1").arg(Index, 5, 10, QChar('0')) + ".png";
        Index += 1;
        image.save(FileName, "PNG", 1);
    }
}

QImage MathMod::Copyscreenshot()
{
    return (paintInfoTextOnImage(QOpenGLWidget::grabFramebuffer(), m_infoText));
}

void MathMod::transparency(int cl, int currentposition)
{
    switch (LocalScene.colortype)
    {
    case 0:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.frontcols[currentposition * 4 + 3] = (cl / 255.0f);
        break;
    case 1:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.backcols[currentposition * 4 + 3] = (cl / 255.0f);
        break;
    case 2:
        LocalScene.gridcol[3] = (cl / 255.0f);
        break;
    case 3:
        LocalScene.groundcol[3] = (cl / 255.0f);
        glClearColor(LocalScene.groundcol[0], LocalScene.groundcol[1],
                     LocalScene.groundcol[2], LocalScene.groundcol[3]);
        break;
    }
    update();
}

void MathMod::red(int cl, int currentposition)
{
    switch (LocalScene.colortype)
    {
    case 0:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.frontcols[currentposition * 4 + 0] = (cl / 255.0f);
        break;
    case 1:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.backcols[currentposition * 4 + 0] = (cl / 255.0f);
        break;
    case 2:
        LocalScene.gridcol[0] = (cl / 255.0f);
        break;
    case 3:
        LocalScene.groundcol[0] = (cl / 255.0f);
        glClearColor(LocalScene.groundcol[0], LocalScene.groundcol[1],
                     LocalScene.groundcol[2], LocalScene.groundcol[3]);
        break;
    }
    update();
}

void MathMod::green(int cl, int currentposition)
{
    switch (LocalScene.colortype)
    {
    case 0:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.frontcols[currentposition * 4 + 1] = (cl / 255.0f);
        break;
    case 1:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.backcols[currentposition * 4 + 1] = (cl / 255.0f);
        break;
    case 2:
        LocalScene.gridcol[1] = (cl / 255.0f);
        break;
    case 3:
        LocalScene.groundcol[1] = (cl / 255.0f);
        glClearColor(LocalScene.groundcol[0], LocalScene.groundcol[1],
                     LocalScene.groundcol[2], LocalScene.groundcol[3]);
        break;
    }
    update();
}

void MathMod::blue(int cl, int currentposition)
{
    switch (LocalScene.colortype)
    {
    case 0:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.frontcols[currentposition * 4 + 2] = (cl / 255.0f);
        break;
    case 1:
        if (currentposition >= 0 && currentposition < 100)
            LocalScene.backcols[currentposition * 4 + 2] = (cl / 255.0f);
        break;
    case 2:
        LocalScene.gridcol[2] = (cl / 255.0f);
        break;
    case 3:
        LocalScene.groundcol[2] = (cl / 255.0f);
        glClearColor(LocalScene.groundcol[0], LocalScene.groundcol[1],
                     LocalScene.groundcol[2], LocalScene.groundcol[3]);
        break;
    }
    update();
}

void MathMod::transSpec(int cl)
{
    lightSpecular[3] = (cl/ 100.0f);
    LocalScene.ShininessValUpdated=true;
    update();
}

void MathMod::Shininess(int cl)
{
    shininessVal= GLfloat(cl);
    LocalScene.ShininessValUpdated=true;
    update();
}

void MathMod::InitSpecularParameters()
{
    glEnable(GL_DEPTH_TEST);
    glFrontFace(GL_CCW);
    update();
}

MathMod::MathMod(QWidget *parent, uint nbthreads,
                 uint initparGrid, uint initisoGrid, int * pt) :QOpenGLWidget(parent)
{
    //PerlinNoise = new ImprovedNoise(4., 4., 4.);
    latence = 10;
    Vgrid = Ugrid = 64;
    CutV = CutU = 0;
    Xgrid = Ygrid = Zgrid = 64;
    CutX = CutY = CutZ = 0;
    LocalScene.VertxNumber = 0;
    // Extend the per-component color table past the 10 default pairs (100
    // component slots): give the remaining slots a neutral default with alpha
    // 1.0 so unused components stay opaque.
    for (int i = 40; i < 400; i += 4)
    {
        LocalScene.frontcols[i] = 0.4f;
        LocalScene.frontcols[i + 1] = 0.4f;
        LocalScene.frontcols[i + 2] = 0.9f;
        LocalScene.frontcols[i + 3] = 1.0f;
        LocalScene.backcols[i] = 0.3f;
        LocalScene.backcols[i + 1] = 0.6f;
        LocalScene.backcols[i + 2] = 0.8f;
        LocalScene.backcols[i + 3] = 1.0f;
    }
    FramesDir = "/home";
    hauteur_fenetre = 2*wh;
    timer = new QBasicTimer();
    xyzactivated = uvactivated = uvactivated4D = 1;
    // The viewer must be able to take keyboard focus so shortcuts such as
    // 'T' (ray trace) reach keyPressEvent after a click in the viewer.
    setFocusPolicy(Qt::StrongFocus);
    if (memoryallocation(nbthreads, initparGrid, initisoGrid, pt) != 1)
        exit(0);
    // In-viewer info overlay: a transparent label pinned to the top-left of
    // the GL widget. It is WA_TransparentForMouseEvents so it never blocks
    // viewer interaction (rotation/pan/picking).
    m_infoOverlay = new QLabel(this);
    m_infoOverlay->setWordWrap(true);
    m_infoOverlay->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_infoOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_infoOverlay->setAttribute(Qt::WA_NoSystemBackground);
    m_infoOverlay->setTextFormat(Qt::PlainText);
    m_infoOverlay->setIndent(0);
    m_infoOverlay->setTextInteractionFlags(Qt::NoTextInteraction);
    QFont infoFont = m_infoOverlay->font();
    infoFont.setPointSize(12);
    m_infoOverlay->setFont(infoFont);
    m_infoOverlay->setStyleSheet(
        "QLabel { background: rgba(10, 14, 18, 165); color: #eaf6f6;"
        " padding: 6px 10px; border-radius: 6px; }");
    m_infoOverlay->setVisible(false);
}

void MathMod::fill()
{
    FillOk();
    update();
}

void MathMod::updateGL()
{
    update();
}

void MathMod::draw_norm_clicked()
{
    normOk();
}

void MathMod::frames_clicked()
{
    FramesShot();
}

void MathMod::linecolumn_valueupdate(int cl)
{
    ParObjet->Vgrid = Vgrid = ParObjet->Ugrid = Ugrid = uint(cl);
    ParObjet->masterthread->Ugrid =
        ParObjet->masterthread->Vgrid = uint(cl);

    for (uint nbthreads = 0;
            nbthreads < ParObjet->WorkerThreadsNumber - 1;
            nbthreads++)
    {
        ParObjet->workerthreads[nbthreads].Ugrid =
            ParObjet->workerthreads[nbthreads].Vgrid = uint(cl);
    }
}

void MathMod::line_valueupdate(int cl)
{
    ParObjet->Ugrid = Ugrid = ParObjet->masterthread->Ugrid = uint(cl);
    for (uint nbthreads = 0;
            nbthreads < ParObjet->WorkerThreadsNumber - 1;
            nbthreads++)
    {
        ParObjet->workerthreads[nbthreads].Ugrid = uint(cl);
    }
}

void MathMod::column_valueupdate(int cl)
{
    ParObjet->Vgrid = Vgrid = ParObjet->masterthread->Vgrid = uint(cl);

    for (uint nbthreads = 0;
            nbthreads < ParObjet->WorkerThreadsNumber - 1;
            nbthreads++)
    {
        ParObjet->workerthreads[nbthreads].Vgrid = uint(cl);
    }
}

void MathMod::linecolumn_valueChanged(int cl, ModelType type)
{
    linecolumn_valueupdate(cl);
    if (uvactivated == 1)
        (type == PARISO_TYPE) ? ParisoObjectProcess():ParametricSurfaceProcess(1);
    else
        update();
}

void MathMod::line_valueChanged(int cl)
{
    line_valueupdate(cl);
    if (uvactivated == 1)
        ParametricSurfaceProcess(1);
    else
        update();
}

void MathMod::column_valueChanged(int cl)
{
    column_valueupdate(cl);
    if (uvactivated == 1)
        ParametricSurfaceProcess(1);
    else
        update();
}

void MathMod::linecolumn_valueChanged_2(int cl)
{
    linecolumn_valueupdate(cl);
    if (uvactivated4D == 1)
        ParametricSurfaceProcess(3);
    else
        update();
}

void MathMod::Initparametricpage()
{
    LocalScene.typedrawing = -1;
}

void MathMod::xyzg_valueupdate(int cl)
{
    IsoObjet->masterthread->XYZgrid = uint(cl);
    Xgrid = Ygrid = Zgrid = cl;
}

void MathMod::xyzg_valueChanged(int cl, ModelType type)
{
    xyzg_valueupdate(cl);
    // process the new surface
    if (xyzactivated == 1)
        (type == PARISO_TYPE) ? ParisoObjectProcess() : ProcessNewIsoSurface();
}

void MathMod::ShowErrormessage()
{
    message.setTextFormat(Qt::RichText);
    int before, after;
    QString sortie = QString::fromStdString(stError.strError);
    if (sortie.length() > (stError.iErrorIndex + 20))
        after = 20;
    else
        after = sortie.length() - stError.iErrorIndex;
    sortie.truncate(stError.iErrorIndex + after);
    if (stError.iErrorIndex - 20 > 0)
        before = 20;
    else
        before = 0;
    sortie = sortie.remove(0, stError.iErrorIndex - before);
    sortie.replace("\t", " ");
    sortie.replace("\n", " ");
    sortie.insert(before, " <font color=#FF3300> -> </font>");
    message.setText(tr(" <font color=#FF6600> Error Type: </font>")+QString::fromStdString(stError.ErrorType)
                    +"<br>" + tr("<font color=#FF6600> Error position: </font>") + QString::number(stError.iErrorIndex)
                    + "<br>" + tr("<font color=#FF6600> Error Localization: </font>") + "..." + sortie + "...");
    message.adjustSize();
    message.exec();
    return;
}

int MathMod::ParsePar()
{
    stError = ParObjet->masterthread->parse_expression();
    if (stError.iErrorIndex >= 0)
    {
        ShowErrormessage();
        return -1;
    }
    else
        ParObjet->ThreadParsersCopy();
    return 1;
}
void MathMod::ParametricSurfaceProcess(int type)
{
    if (!ParObjet->isRunning())
    {
        if (type == 3)
        {
            ParObjet->masterthread->param4D = true;
            ParObjet->param4D = true;
            ParObjet->masterthread->param3d_C = false;
        }
        else
        {
            ParObjet->masterthread->param4D = false;
            ParObjet->param4D = false;
            ParObjet->masterthread->param4d_C = false;
        }
        int result = ParsePar();
        if (result == -1)
            return;
        LocalScene.typedrawing = -1;
        ParObjet->localScene = &(LocalScene);
        // A new mesh is about to be computed: drop any pending fit-upload so a
        // stale flag from a previous model cannot upload the new (unfitted)
        // mesh early.
        m_fitPendingUpload = false;
        ParObjet->start();
    }
}

void MathMod::ParisoObjectProcess()
{
    LocalScene.typedrawing = 0;
    LocalScene.updategl = false;
    LocalScene.componentsinfos.pariso = true;

    if (!ParObjet->isRunning())
    {
        ParObjet->masterthread->param4D =
            ParObjet->param4D = false;
        ParObjet->masterthread->param4d_C =
        ParObjet->masterthread->param3d_C = false;
        int result = ParsePar();
        if (result == -1)
            return;
        ParObjet->localScene = &(LocalScene);
        // A new mesh is about to be computed: drop any pending fit-upload so a
        // stale flag from a previous model cannot upload the new (unfitted)
        // mesh early.
        m_fitPendingUpload = false;
        ParObjet->start();
        ParObjet->wait();
    }
    if (!IsoObjet->isRunning())
    {
        int result = ParseIso();
        if (result == -1)
            return;
        IsoObjet->localScene = &(LocalScene);
        IsoObjet->start();
    }
}

int MathMod::ParseIso()
{
    stError = IsoObjet->masterthread->ParserIso();
    if (stError.iErrorIndex >= 0)
    {
        ShowErrormessage();
        return -1;
    }
    else
        IsoObjet->ThreadParsersCopy();
    return 1;
}

void MathMod::ProcessNewIsoSurface()
{
    if (!IsoObjet->isRunning())
    {
        int result = ParseIso();
        if (result == -1)
            return;
        LocalScene.typedrawing = 1;
        IsoObjet->localScene = &(LocalScene);
        // A new mesh is about to be computed: drop any pending fit-upload so a
        // stale flag from a previous model cannot upload the new (unfitted)
        // mesh early.
        m_fitPendingUpload = false;
        IsoObjet->start();
    }
}

void MathMod::slot_checkBox73_clicked(ModelType type)
{
    xyzactivated *= -1;
    // process the new surface
    if (xyzactivated == 1)
        (type == PARISO_TYPE) ? ParisoObjectProcess() : ProcessNewIsoSurface();
}

void MathMod::slot_uv_clicked(ModelType type)
{
    uvactivated *= -1;
    // process the new surface
    if (uvactivated == 1)
        (type == PARISO_TYPE) ? ParisoObjectProcess() : ParametricSurfaceProcess(1);
}

void MathMod::slot_uv4D_clicked()
{
    uvactivated4D *= -1;
    // process the new surface
    if (uvactivated4D == 1)
        ParametricSurfaceProcess(3);
}

void MathMod::slot_triangles_clicked()
{
    LocalScene.triangles *= -1;
    update();
}

void MathMod::Mesh()
{
    LocalScene.mesh *= -1;
    update();
}

int MathMod::TorsionIso()
{
    stError = IsoObjet->IsoTorsion();
    if (stError.iErrorIndex >= 0)
    {
        ShowErrormessage();
        return -1;
    }
    return 1;
}

void MathMod::TorsionIsoSurface()
{
    if (!IsoObjet->isRunning())
    {
        TorsionIso();
        LocalScene.typedrawing = 1;
        IsoObjet->localScene = &(LocalScene);
        IsoObjet->start();
    }
}

int MathMod::ThickIso()
{
    stError = IsoObjet->AddThickness();
    if (stError.iErrorIndex >= 0)
    {
        ShowErrormessage();
        return -1;
    }
    return 1;
}

void MathMod::AddThicknessToIsoSurface()
{
    if (!IsoObjet->isRunning())
    {
        ThickIso();
        LocalScene.typedrawing = 1;
        IsoObjet->localScene = &(LocalScene);
        IsoObjet->start();
    }
}

int MathMod::ScaleIso()
{
    stError = IsoObjet->ScaleIso();
    if (stError.iErrorIndex >= 0)
    {
        ShowErrormessage();
        return -1;
    }
    return 1;
}

void MathMod::ScaleIsoSurface()
{
    if (!IsoObjet->isRunning())
    {
        ScaleIso();
        LocalScene.typedrawing = 1;
        IsoObjet->localScene = &(LocalScene);
        IsoObjet->start();
    }
}

