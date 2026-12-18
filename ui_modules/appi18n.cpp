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

#include "appi18n.h"

#include <QApplication>
#include <QSettings>
#include <QTranslator>

namespace appi18n
{

static QTranslator* gTranslator = nullptr;

bool isRtl(const QString& code)
{
    return code == "ar" || code == "fa" || code == "he" || code == "ur";
}

QString storedCode()
{
    QSettings s;
    return s.value("i18n/language", QString("en")).toString();
}

static void install(QApplication& app, const QString& code)
{
    if (gTranslator != nullptr)
    {
        app.removeTranslator(gTranslator);
        delete gTranslator;
        gTranslator = nullptr;
    }
    if (code != "en" && !code.isEmpty())
    {
        QTranslator* t = new QTranslator(&app);
        if (t->load(QString(":/i18n/mathmod_") + code + ".qm"))
        {
            app.installTranslator(t);
            gTranslator = t;
        }
        else
        {
            delete t;   // no compiled translation for this language yet
        }
    }
    // RTL languages mirror the whole UI; widgets with an explicit direction
    // (script editor, model lists) keep theirs.
    app.setLayoutDirection(isRtl(code) ? Qt::RightToLeft : Qt::LeftToRight);
}

void loadAtStartup(QApplication& app)
{
    install(app, storedCode());
}

void apply(QApplication& app, const QString& code)
{
    QSettings s;
    s.setValue("i18n/language", code);
    install(app, code);
}

} // namespace appi18n
