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

#ifndef PARAMETERSOPTIONS_H
#define PARAMETERSOPTIONS_H

#include "../scriptmodel/collection.h"
#include "../json_parser/parisodef.h"
#include "collectionview.h"   // jcollection (Qt view-model)
#include <QFileDialog>
#include <QJsonObject>
#include <QMainWindow>
#include <QMessageBox>
#include <QStyleFactory>
#include <QApplication>
#include <iostream>
struct ListeModelTexture
{
    QStringList listeModels;
    QStringList listeTextures;
    QStringList listePigments;
    QStringList listeMaterials;
};

class Parametersoptions
{
public:
    Parametersoptions();
    QString dotsymbol = ".";
    QString model = "CloseIso_2";
    QString JsCollectionFile = "";
    QString JsConfigFile = "";
    QString docpartialpath = "/documentation/index.html";
    QString docabsolutepath = "";
    QString version = "13.0";
    qreal scripteditorfontsize=14;
    QJsonObject JConfig, InitParameters;
    QPalette mypalette, mypalette2, darkpalette;
    int Specular[4]={50,50,50,100};
    int Ambient[4]={50,50,50,100};
    int Diffuse[4]={80,80,80,100};
    int Shininess=110;
    bool glFrontFacingSupport=true;
    int IsoMaxGrid = 305;
    int ParMaxGrid = 505;
public slots:
    //void ReadConfigFile(QString, QJsonObject &);
    void ReadJsonFile(QString, QJsonObject &);
    void maxisogri_valueChanged(int);
    void maxpargri_valueChanged(int);
    void LoadConfig(int argc, char *argv[]);
    // GUI-convergence: reads the collection ONCE, through the engine-side
    // scriptmodel::Collection (the old Qt QJsonDocument parse is gone).
    ListeModelTexture LoadCollectionModels(jcollection &,
                                           scriptmodel::Collection &core);
    bool isFloat(std::string);
};

#endif
