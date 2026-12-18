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

#ifndef APPI18N_H
#define APPI18N_H

#include <QString>

class QApplication;

// UI-language (i18n) helpers — the Qt Linguist pipeline:
//   lupdate extracts tr() + .ui strings into translations/mathmod_<code>.ts,
//   lrelease compiles them to .qm, which are embedded in the app resources
//   under :/i18n/. The chosen language persists in QSettings and is applied
//   before any widget is built (so setupUi() translates at creation time).
namespace appi18n
{
    // Stored language code ("en" default; "fr", "ar", ...).
    QString storedCode();

    // Startup: install the stored translation + the layout direction
    // (RightToLeft for RTL languages such as Arabic). Call BEFORE any
    // widget is constructed.
    void loadAtStartup(QApplication& app);

    // Runtime switch: persist the code, swap the QTranslator, set the
    // layout direction. Callers then retranslate their windows
    // (ui.retranslateUi(this)) so already-built widgets follow.
    void apply(QApplication& app, const QString& code);

    // True when the UI should be laid out right-to-left for this code.
    bool isRtl(const QString& code);
}

#endif // APPI18N_H
