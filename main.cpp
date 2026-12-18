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

#include "json_parser/parisodef.h"
#include "ui_modules/appi18n.h"
#include "ui_modules/drawingoptions.h"
#include "ui_modules/mathmod.h"
#include "ui_modules/parametersoptions.h"
#include "ui_modules/uicontrolserver.h"
#include <QApplication>
#include <QTextStream>
#include <QGuiApplication>
#include <QSurfaceFormat>
#include <QOpenGLContext>
#ifdef Q_WS_X11
#include <X11/Xlib.h>
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    // UI language: install the stored translation and the layout direction
    // (RTL for Arabic etc.) BEFORE any widget is built, so setupUi()
    // translates at creation time.
    appi18n::loadAtStartup(app);
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    QSurfaceFormat::setDefaultFormat(format);
    Parametersoptions Parameters;
    Parameters.LoadConfig(argc, argv);
    app.setStyle(QStyleFactory::create("Fusion"));
    app.setPalette(Parameters.darkpalette);
    QList<Qt::GestureType> gestures;
    gestures << Qt::PinchGesture;
    DrawingOptions drawingopt;
    drawingopt.grabGestures(gestures);
    // save references:
    drawingopt.Parameters = &Parameters;
    drawingopt.MathmodRef = drawingopt.ui.openGLWidget;
    // Viewer Alt+Left-Click compound picking: route the hit global component
    // index through the same selection flow as the combos.
    QObject::connect(drawingopt.MathmodRef, &MathMod::componentPicked,
                     &drawingopt, &DrawingOptions::on_viewerPicked);
    // (Ctrl held => the hit is toggled in the multi-selection instead of the
    //  selection being replaced.)
    drawingopt.ui.openGLWidget->Xgrid = drawingopt.ui.openGLWidget->Ygrid = drawingopt.ui.openGLWidget->Zgrid=uint(InitIsoGrid);
    drawingopt.ui.openGLWidget->Ugrid = drawingopt.ui.openGLWidget->Vgrid = uint(InitParGrid);
    // GUI update:
    drawingopt.show();
    drawingopt.UpdateGui();
    if (drawingopt.IsolistItemRef != nullptr)
        drawingopt.ui.ObjectClasse->expandItem(drawingopt.IsolistItemRef);
    QObject::connect(drawingopt.MathmodRef->IsoObjet->masterthread,
                     SIGNAL(mySignal(int)), drawingopt.ui.progressBar,
                     SLOT(setValue(int)));
    QObject::connect(drawingopt.MathmodRef->ParObjet->masterthread,
                     SIGNAL(mySignal(int)), drawingopt.ui.progressBar,
                     SLOT(setValue(int)));
    QObject::connect(drawingopt.MathmodRef->IsoObjet,
                     SIGNAL(ErrorSignal(int)), &drawingopt,
                     SLOT(MemoryErrorMsg(int)));
    QObject::connect(drawingopt.MathmodRef->ParObjet,
                     SIGNAL(ErrorSignal(int)), &drawingopt,
                     SLOT(MemoryErrorMsg(int)));
    QObject::connect(drawingopt.MathmodRef->IsoObjet,
                     SIGNAL(UpdateMessageSignal(QString)),
                     drawingopt.MathmodRef, SLOT(setInfoText(QString)));
    QObject::connect(drawingopt.MathmodRef->ParObjet,
                     SIGNAL(UpdateMessageSignal(QString)),
                     drawingopt.MathmodRef, SLOT(setInfoText(QString)));
    QObject::connect(drawingopt.MathmodRef->ParObjet,
                     SIGNAL(finished()), drawingopt.MathmodRef,
                     SLOT(UpdateGL()), Qt::UniqueConnection);
    QObject::connect(drawingopt.MathmodRef->IsoObjet,
                     SIGNAL(finished()), drawingopt.MathmodRef,
                     SLOT(UpdateGL()), Qt::UniqueConnection);
    drawingopt.ui.openGLWidget->LoadShadersFiles();
    drawingopt.on_choice_activated(Parameters.model);
    // Loopback HTTP control API (127.0.0.1:61234 by default, override with
    // the MATHMOD_UI_PORT environment variable) so external tools such as
    // the AI-agent MCP server (mcp_server/mathmod_ui_mcp.py) can inspect
    // and drive the UI. See ui_modules/uicontrolserver.h.
    UiControlServer uiControlServer(&drawingopt);
    return app.exec();
}
