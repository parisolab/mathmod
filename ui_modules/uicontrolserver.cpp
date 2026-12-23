/***************************************************************************
 *   Copyright (C) 2027 by Abderrahman Taha                                *
 *                                                                         *
 *   This program is free software: you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation, either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                          *
 *   Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,       *
 *   Boston, MA 02110-1301 USA.                                            *
 ***************************************************************************/

#include "uicontrolserver.h"
#include "drawingoptions.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QProgressBar>
#include <QScrollBar>
#include <QTextEdit>

#include "../json_parser/nlohmann/json.hpp"

#include <cstdlib>
#include <string>

namespace
{
const int kDefaultPort = 61234;
const int kMaxPendingBytes = 1024 * 1024; // 1 MiB request cap

quint16 resolvePort()
{
    // qgetenv keeps this portable across Qt 5 / Qt 6 (the
    // qEnvironmentVariableIntValue signature changed between versions).
    const QByteArray v = qgetenv("MATHMOD_UI_PORT");
    if (!v.isEmpty())
    {
        bool ok = false;
        const int p = v.toInt(&ok);
        if (ok && p > 0 && p < 65536)
            return quint16(p);
    }
    return kDefaultPort;
}

// Error result. The control protocol is hand-written / driven by external
// scripts, so JSON params may carry numeric strings; QJson's toInt()/toDouble()
// silently returned 0 for those. The lenient getters below keep that forgiving
// spirit (see MIGRATION.md: nlohmann's get<T>() throws on a type mismatch).
nlohmann::json errJson(const std::string &msg)
{
    nlohmann::json o = nlohmann::json::object();
    o["status"] = "error";
    o["error"] = msg;
    return o;
}

std::string jstr(const nlohmann::json &j, const char *k)
{
    return (j.is_object() && j.contains(k) && j[k].is_string())
           ? j[k].get<std::string>() : std::string();
}

bool jnum(const nlohmann::json &j, const char *k, double &out)
{
    if (!(j.is_object() && j.contains(k)))
        return false;
    const nlohmann::json &v = j[k];
    if (v.is_number()) { out = v.get<double>(); return true; }
    if (v.is_string())
    {
        const std::string &s = v.get<std::string>();
        char *end = nullptr;
        const double d = std::strtod(s.c_str(), &end);
        if (end && end != s.c_str()) { out = d; return true; }
    }
    return false;
}

bool jint(const nlohmann::json &j, const char *k, int &out)
{
    double d;
    if (jnum(j, k, d)) { out = int(d); return true; }
    return false;
}

std::string jlower(const std::string &s)
{
    std::string o = s;
    for (auto &ch : o) ch = (char)std::tolower((unsigned char)ch);
    return o;
}

// Parse a std::string as a whole integer (the combo-by-number actions).
bool jparseInt(const std::string &s, int &out)
{
    if (s.empty()) return false;
    char *end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (end && end != s.c_str() && *end == '\0') { out = int(v); return true; }
    return false;
}

// GUI-state QJsonObject -> nlohmann (converted once at the boundary).
nlohmann::json qj(const QJsonObject &o)
{
    return nlohmann::json::parse(QJsonDocument(o).toJson(QJsonDocument::Compact));
}
} // namespace

UiControlServer::UiControlServer(DrawingOptions *win, QObject *parent)
    : QObject(parent), m_win(win)
{
    m_port = resolvePort();
    m_server.listen(QHostAddress::LocalHost, m_port);
    if (m_server.isListening())
    {
        qInfo().noquote()
            << "[MathMod UI control] API listening on http://127.0.0.1:"
            << m_port;
        connect(&m_server, &QTcpServer::newConnection,
                this, &UiControlServer::onNewConnection);
    }
    else
    {
        qWarning().noquote()
            << "[MathMod UI control] could not listen on 127.0.0.1:"
            << m_port << "->" << m_server.errorString()
            << "(control API disabled; set MATHMOD_UI_PORT to another port)";
    }
}

UiControlServer::~UiControlServer()
{
    m_server.close();
}

void UiControlServer::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection())
    {
        m_pending.insert(socket, QByteArray());
        connect(socket, &QTcpSocket::readyRead,
                this, &UiControlServer::onSocketReadyRead);
        connect(socket, &QTcpSocket::disconnected,
                this, &UiControlServer::onSocketDisconnected);
    }
}

void UiControlServer::onSocketReadyRead()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket || !m_pending.contains(socket))
        return;

    QByteArray &buf = m_pending[socket];
    buf += socket->readAll();

    if (buf.size() > kMaxPendingBytes)
    {
        writeResponse(socket, 413,
                      QByteArray::fromStdString(errJson("request too large").dump()));
        m_pending.remove(socket);
        socket->disconnectFromHost();
        return;
    }

    const int headerEnd = buf.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return; // headers not complete yet

    int contentLength = 0;
    const QList<QByteArray> headerLines = buf.left(headerEnd).split('\n');
    for (int i = 1; i < headerLines.size(); ++i)
    {
        const QByteArray line = headerLines[i].trimmed(); // drops the '\r'
        const int colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        if (line.left(colon).compare("Content-Length", Qt::CaseInsensitive) == 0)
        {
            contentLength = line.mid(colon + 1).trimmed().toInt();
            break;
        }
    }
    if (contentLength < 0)
        contentLength = 0;

    const int bodyStart = headerEnd + 4;
    if (buf.size() < bodyStart + contentLength)
        return; // body not complete yet

    const QByteArray request = buf.left(bodyStart + contentLength);
    buf.remove(0, bodyStart + contentLength);

    handleRequest(socket, request);
    // One request per connection: close after the response.
    socket->disconnectFromHost();
}

void UiControlServer::onSocketDisconnected()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket)
        return;
    m_pending.remove(socket);
    socket->deleteLater();
}

void UiControlServer::writeResponse(QTcpSocket *socket, int code,
                                    const QByteArray &body)
{
    static const QByteArray kStatusTexts[] = {
        "", "Bad Request", "Unauthorized", "Forbidden", "Not Found",
        "Method Not Allowed", "Internal Server Error", "No Content"};
    QByteArray resp;
    resp += "HTTP/1.1 ";
    resp += QByteArray::number(code);
    resp += " ";
    if (code >= 1 && code < int(sizeof(kStatusTexts) / sizeof(kStatusTexts[0]))
            && !kStatusTexts[code].isEmpty())
        resp += kStatusTexts[code];
    resp += "\r\nContent-Type: application/json\r\n";
    resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    resp += "Connection: close\r\n\r\n";
    resp += body;
    socket->write(resp);
}

void UiControlServer::handleRequest(QTcpSocket *socket,
                                    const QByteArray &request)
{
    const QList<QByteArray> lines = request.split('\n');
    if (lines.isEmpty())
        return;
    const QList<QByteArray> parts = lines.first().trimmed().split(' ');
    const QByteArray method = parts.value(0);
    const QByteArray rawPath = parts.value(1);
    const QString path = QString::fromUtf8(rawPath).section('?', 0, 0);
    const int bodyStart = request.indexOf("\r\n\r\n") + 4;
    const QByteArray body = request.mid(bodyStart);

    if (method == "GET" && (path == "/" || path == "/health"))
    {
        nlohmann::json info = nlohmann::json::object();
        info["app"] = "MathMod";
        info["ok"] = true;
        info["port"] = int(m_port);
        writeResponse(socket, 200, QByteArray::fromStdString(info.dump()));
        return;
    }

    if (method == "GET" && path == "/state")
    {
        writeResponse(socket, 200,
                      QByteArray::fromStdString(stateSnapshot().dump()));
        return;
    }

    if (method == "POST" && path == "/action")
    {
        // Non-throwing parse: a malformed body yields a discarded value.
        const nlohmann::json req = nlohmann::json::parse(
            body.constData(), body.constData() + body.size(), nullptr, false);
        if (req.is_discarded())
        {
            writeResponse(socket, 400,
                          QByteArray::fromStdString(
                              errJson("invalid JSON body").dump()));
            return;
        }
        const std::string action = jstr(req, "action");
        if (action.empty())
        {
            writeResponse(socket, 400,
                          QByteArray::fromStdString(
                              errJson("missing \"action\" field").dump()));
            return;
        }
        const nlohmann::json params =
            (req.is_object() && req.contains("params") && req["params"].is_object())
            ? req["params"] : nlohmann::json::object();
        const nlohmann::json result = dispatchAction(action, params);
        const bool ok = !(result.is_object() && result.contains("status")
                          && result["status"].is_string()
                          && result["status"].get<std::string>() == "error");
        writeResponse(socket, ok ? 200 : 400,
                      QByteArray::fromStdString(result.dump()));
        return;
    }

    writeResponse(socket, 404,
                  QByteArray::fromStdString(
                      errJson("unknown endpoint or method").dump()));
}

// ---------------------------------------------------------------------------
// /state
// ---------------------------------------------------------------------------

nlohmann::json UiControlServer::stateSnapshot() const
{
    DrawingOptions *win = m_win;
    nlohmann::json st = nlohmann::json::object();
    st["app"] = "MathMod";
    st["window_title"] = win->windowTitle().toStdString();

    // Model combo ("choice"): item 0 is the "Examples (N)" header row.
    nlohmann::json models = nlohmann::json::array();
    for (int i = 0; i < win->ui.choice->count(); ++i)
        models.push_back(win->ui.choice->itemText(i).toStdString());
    st["models"] = models;
    st["current_model"] = win->ui.choice->currentText().toStdString();

    st["script_editor"] = win->ui.ScriptEditor->toPlainText().toStdString();

    // Model sliders (C1..C20 groups that are active, i.e. not explicitly
    // hidden by HideSliders()). isHidden() rather than isVisible() because
    // the group boxes live inside a tab page that may not be the current
    // one (isVisible() would then report false even for active sliders).
    nlohmann::json sliders = nlohmann::json::array();
    const int nb = win->MathmodRef->IsoObjet->masterthread->Nb_Sliders;
    for (int i = 0; i < 20 && i < int(nb); ++i)
    {
        if (win->SliderArray[i].SliderGroupeBox->isHidden())
            continue;
        nlohmann::json s = nlohmann::json::object();
        s["name"] = win->MathmodRef->IsoObjet->masterthread->SliderNames[i];
        s["value"] = win->SliderArray[i].SliderScrollBar->value();
        s["min"] = win->SliderArray[i].SliderScrollBar->minimum();
        s["max"] = win->SliderArray[i].SliderScrollBar->maximum();
        sliders.push_back(s);
    }
    st["sliders"] = sliders;

    // Parameters list box (item 0 is the header row).
    nlohmann::json parameters = nlohmann::json::array();
    for (int i = 1; i < win->ui.ParametersList->count(); ++i)
        parameters.push_back(win->ui.ParametersList->itemText(i).toStdString());
    st["parameters"] = parameters;

    st["message"] = win->MathmodRef->infoText().toStdString();
    st["iso_message"] = win->MathmodRef->IsoObjet->message;
    st["par_message"] = win->MathmodRef->ParObjet->message;
    st["computing_iso"] = win->MathmodRef->IsoObjet->isRunning();
    st["computing_par"] = win->MathmodRef->ParObjet->isRunning();
    st["progress"] = win->ui.progressBar->value();

    st["t"] = win->ui.TimeStepScrollBar->value();
    st["t_min"] = win->ui.TimeStepScrollBar->minimum();
    st["t_max"] = win->ui.TimeStepScrollBar->maximum();

    nlohmann::json threads = nlohmann::json::object();
    threads["value"] = win->ui.ThreadNumberScrollBar->value();
    threads["min"] = win->ui.ThreadNumberScrollBar->minimum();
    threads["max"] = win->ui.ThreadNumberScrollBar->maximum();
    st["threads"] = threads;

    nlohmann::json viewport = nlohmann::json::object();
    viewport["xgrid"] = int(win->MathmodRef->Xgrid);
    viewport["ygrid"] = int(win->MathmodRef->Ygrid);
    viewport["zgrid"] = int(win->MathmodRef->Zgrid);
    viewport["ugrid"] = int(win->MathmodRef->Ugrid);
    viewport["vgrid"] = int(win->MathmodRef->Vgrid);
    viewport["box_min"] = nlohmann::json::array(
        {double(win->MathmodRef->BoxMinX), double(win->MathmodRef->BoxMinY),
         double(win->MathmodRef->BoxMinZ)});
    viewport["box_max"] = nlohmann::json::array(
        {double(win->MathmodRef->BoxMaxX), double(win->MathmodRef->BoxMaxY),
         double(win->MathmodRef->BoxMaxZ)});
    // Middle-button camera pan (screen-space, rotation-independent).
    viewport["pan_x"] = win->MathmodRef->panX;
    viewport["pan_y"] = win->MathmodRef->panY;
    viewport["camera_distance"] = win->MathmodRef->cameraDistance;
    st["viewport"] = viewport;

    // Component combo boxes and the current model's component names.
    st["iso_component"] = win->ui.IsoComponent->currentText().toStdString();
    st["param_component"] = win->ui.ParamComponent->currentText().toStdString();
    nlohmann::json components = nlohmann::json::array();
    const nlohmann::json cur = qj(win->MathmodRef->RootObjet.CurrentJsonObject);
    const nlohmann::json surf =
        cur.contains("Iso3D") && cur["Iso3D"].is_object() ? cur["Iso3D"]
        : cur.contains("Param3D") && cur["Param3D"].is_object() ? cur["Param3D"]
        : cur.contains("Param4D") && cur["Param4D"].is_object() ? cur["Param4D"]
        : cur.contains("Param3D_C") && cur["Param3D_C"].is_object() ? cur["Param3D_C"]
        : cur.contains("Param4D_C") && cur["Param4D_C"].is_object() ? cur["Param4D_C"]
        : nlohmann::json::object();
    const nlohmann::json compArray =
        surf.contains("Component") && surf["Component"].is_array()
        ? surf["Component"] : nlohmann::json::array();
    for (const nlohmann::json &v : compArray)
        if (v.is_string())
            components.push_back(v.get<std::string>());
    st["components"] = components;

    // Multi-component selection (names, in global order).
    nlohmann::json selectedNames = nlohmann::json::array();
    const auto &sel = win->MathmodRef->selectedComponents();
    for (uint g = 0; g < sel.size(); g++)
    {
        if (!sel[g]) continue;
        const std::string n = win->componentNameForGlobalIndex(g).toStdString();
        if (!n.empty()) selectedNames.push_back(n);
    }
    st["selected_components"] = selectedNames;

    // The shared Colors/Textures Component combo target ("All", "Selected"
    // or a component name).
    st["color_component_target"] =
        win->ui.comboBoxColorComponent->currentText().toStdString();

    // Predefined slider sets (item 0 is the "Predefined Sets (N)" header).
    nlohmann::json sets = nlohmann::json::array();
    for (int i = 1; i < win->ui.PredefinedSets->count(); ++i)
        sets.push_back(win->ui.PredefinedSets->itemText(i).toStdString());
    st["predefined_sets"] = sets;

    // View toggles (1 = on, -1 = off).
    st["axes_on"] = win->MathmodRef->LocalScene.axe > 0;
    st["planes_on"] = win->MathmodRef->LocalScene.plan > 0;
    st["boundingbox_on"] = win->MathmodRef->LocalScene.boundingbox > 0;

    // Grid resolution sliders.
    st["iso_grid"] = win->ui.xyzg->value();
    st["iso_grid_min"] = win->ui.xyzg->minimum();
    st["iso_grid_max"] = win->ui.xyzg->maximum();
    st["param_grid"] = win->ui.linecolumn_2->value();
    st["param_grid_min"] = win->ui.linecolumn_2->minimum();
    st["param_grid_max"] = win->ui.linecolumn_2->maximum();

    st["scale"] = nlohmann::json::array(
        {double(win->MathmodRef->factx), double(win->MathmodRef->facty),
         double(win->MathmodRef->factz)});

    // Undo/redo history of model states.
    nlohmann::json history = nlohmann::json::object();
    history["index"] = win->MathmodRef->RootObjet.IndexCurrentJsonObject;
    history["size"] = win->MathmodRef->RootObjet.PreviousJsonObject.size();
    st["undo_history"] = history;

    // Visible top-level windows (main window + dialogs).
    nlohmann::json windows = nlohmann::json::array();
    const QList<QWidget *> topLevel = qApp->topLevelWidgets();
    for (QWidget *w : topLevel)
    {
        if (!w->isVisible())
            continue;
        windows.push_back(w->objectName().isEmpty()
                          ? std::string(w->metaObject()->className())
                          : w->objectName().toStdString());
    }
    st["windows"] = windows;

    return st;
}

// ---------------------------------------------------------------------------
// /action
// ---------------------------------------------------------------------------

int UiControlServer::findSliderIndex(const std::string &name) const
{
    const int nb = m_win->MathmodRef->IsoObjet->masterthread->Nb_Sliders;
    for (int i = 0; i < nb && i < 20; ++i)
    {
        if (m_win->MathmodRef->IsoObjet->masterthread->SliderNames[i] == name)
            return i;
    }
    return -1;
}

nlohmann::json UiControlServer::dispatchAction(const std::string &action,
                                               const nlohmann::json &params)
{
    DrawingOptions *win = m_win;
    nlohmann::json out = nlohmann::json::object();

    if (action == "select_model")
    {
        const std::string wanted = jstr(params, "name");
        if (wanted.empty())
            return errJson("params.name is required");
        QComboBox *cb = win->ui.choice;
        int idx = cb->findText(QString::fromStdString(wanted));
        if (idx < 0)
        {
            for (int i = 0; i < cb->count(); ++i)
                if (cb->itemText(i).compare(QString::fromStdString(wanted), Qt::CaseInsensitive) == 0)
                {
                    idx = i;
                    break;
                }
        }
        if (idx < 0)
        {
            nlohmann::json e = errJson("model not found: " + wanted);
            nlohmann::json avail = nlohmann::json::array();
            for (int i = 0; i < cb->count(); ++i)
                avail.push_back(cb->itemText(i).toStdString());
            e["models"] = avail;
            return e;
        }
        cb->setCurrentIndex(idx);
        win->on_choice_activated(cb->itemText(idx));
        out["status"] = "ok";
        out["selected"] = cb->itemText(idx).toStdString();
        return out;
    }

    if (action == "run")
    {
        win->on_calculate_clicked();
        out["status"] = "ok";
        out["message"] = "calculation started; poll GET /state for progress";
        return out;
    }

    if (action == "stop")
    {
        win->on_StopCalculationsButton_clicked();
        out["status"] = "ok";
        return out;
    }

    if (action == "set_slider")
    {
        const std::string name = jstr(params, "name");
        if (name.empty() || !params.contains("value"))
            return errJson("params.name and params.value are required");
        int iv = 0;
        jint(params, "value", iv);
        const int idx = findSliderIndex(name);
        if (idx < 0)
        {
            nlohmann::json e = errJson("slider not found: " + name);
            nlohmann::json names = nlohmann::json::array();
            const int nb = win->MathmodRef->IsoObjet->masterthread->Nb_Sliders;
            for (int i = 0; i < nb && i < 20; ++i)
                names.push_back(win->MathmodRef->IsoObjet->masterthread->SliderNames[i]);
            e["sliders"] = names;
            return e;
        }
        win->SliderArray[idx].SliderScrollBar->setValue(iv);
        out["status"] = "ok";
        out["name"] = name;
        out["value"] = win->SliderArray[idx].SliderScrollBar->value();
        return out;
    }

    if (action == "set_t")
    {
        if (!params.contains("value"))
            return errJson("params.value is required");
        int iv = 0; jint(params, "value", iv);
        win->ui.TimeStepScrollBar->setValue(iv);
        out["status"] = "ok";
        out["t"] = win->ui.TimeStepScrollBar->value();
        return out;
    }

    if (action == "set_threads")
    {
        if (!params.contains("value"))
            return errJson("params.value is required");
        int iv = 0; jint(params, "value", iv);
        win->ui.ThreadNumberScrollBar->setValue(iv);
        out["status"] = "ok";
        out["threads"] = win->ui.ThreadNumberScrollBar->value();
        return out;
    }

    if (action == "fill_editor")
    {
        const QString text = QString::fromStdString(jstr(params, "text"));
        if (text.isEmpty())
            return errJson("params.text is required");
        win->ui.ScriptEditor->setPlainText(text);
        out["status"] = "ok";
        out["chars"] = int(text.size());
        return out;
    }

    if (action == "load_file")
    {
        const QString path = QString::fromStdString(jstr(params, "path"));
        if (path.isEmpty() || !QFile::exists(path))
            return errJson("params.path is required and the file must exist");
        if (!win->LoadCollectionFileDirect(path))
            return errJson(("failed to load collection file: " + path).toStdString());
        out["status"] = "ok";
        out["file"] = path.toStdString();
        out["model_count"] = win->ui.choice->count() - 1; // minus "Examples" row
        return out;
    }

    if (action == "screenshot")
    {
        QString path = QString::fromStdString(jstr(params, "path"));
        if (path.isEmpty())
            path = QDir::tempPath() + "/mathmod_ui_screenshot.png";
        const QImage img = win->MathmodRef->Copyscreenshot();
        if (img.isNull())
            return errJson("screenshot failed (GL framebuffer unavailable)");
        if (!img.save(path, "PNG"))
            return errJson(("failed to write screenshot to: " + path).toStdString());
        out["status"] = "ok";
        out["path"] = path.toStdString();
        out["width"] = img.width();
        out["height"] = img.height();
        return out;
    }

    if (action == "open_dialog")
    {
        const std::string which = jstr(params, "which");
        if (which == "editor")
            win->editorwin();
        else if (which == "select_options")
            win->select.show();
        else if (which == "add_param")
            win->on_AddParam_clicked();
        else if (which == "about")
            win->ab.show();
        else
            return errJson("params.which must be one of: editor, select_options, "
                           "add_param, about");
        out["status"] = "ok";
        out["dialog"] = which;
        return out;
    }

    if (action == "toggle_object_tree")
    {
        win->on_TreeViewButton_clicked();
        out["status"] = "ok";
        return out;
    }

    if (action == "animate")
    {
        win->MathmodRef->anim();
        out["status"] = "ok";
        return out;
    }

    if (action == "morph")
    {
        win->MathmodRef->morph();
        out["status"] = "ok";
        return out;
    }

    if (action == "toggle_axes")
    {
        win->on_actionAxe_triggered();
        out["status"] = "ok";
        out["axes_on"] = win->MathmodRef->LocalScene.axe > 0;
        return out;
    }

    if (action == "toggle_planes")
    {
        win->on_actionPlan_triggered();
        out["status"] = "ok";
        out["planes_on"] = win->MathmodRef->LocalScene.plan > 0;
        return out;
    }

    if (action == "toggle_bounding_box")
    {
        // The slot is private; triggering the menu QAction is equivalent.
        win->ui.actionbox->trigger();
        out["status"] = "ok";
        out["boundingbox_on"] = win->MathmodRef->LocalScene.boundingbox > 0;
        return out;
    }

    if (action == "render_mode")
    {
        const std::string mode = jlower(jstr(params, "mode"));
        if (mode == "triangles")
            win->MathmodRef->slot_triangles_clicked();
        else if (mode == "normals")
            win->MathmodRef->draw_norm_clicked();
        else if (mode == "fill")
            win->MathmodRef->fill();
        else if (mode == "mesh")
            win->MathmodRef->Mesh();
        else
            return errJson("params.mode must be one of: triangles, normals, fill, mesh");
        out["status"] = "ok";
        out["mode"] = mode;
        return out;
    }

    if (action == "toggle_uv")
    {
        win->on_uv_clicked();
        out["status"] = "ok";
        return out;
    }

    if (action == "toggle_uv4d")
    {
        win->on_uv4D_clicked();
        out["status"] = "ok";
        return out;
    }

    if (action == "undo")
    {
        if (win->MathmodRef->RootObjet.IndexCurrentJsonObject <= 0)
            return errJson("nothing to undo (history is empty)");
        win->ui.actionUndo->trigger(); // private slot; menu action equivalent
        out["status"] = "ok";
        out["history_index"] = win->MathmodRef->RootObjet.IndexCurrentJsonObject;
        out["history_size"] = win->MathmodRef->RootObjet.PreviousJsonObject.size();
        return out;
    }

    if (action == "redo")
    {
        const int idx = win->MathmodRef->RootObjet.IndexCurrentJsonObject;
        if (idx >= win->MathmodRef->RootObjet.PreviousJsonObject.size() - 1)
            return errJson("nothing to redo (already at newest state)");
        win->ui.actionRedo->trigger(); // private slot; menu action equivalent
        out["status"] = "ok";
        out["history_index"] = win->MathmodRef->RootObjet.IndexCurrentJsonObject;
        out["history_size"] = win->MathmodRef->RootObjet.PreviousJsonObject.size();
        return out;
    }

    if (action == "clear_history")
    {
        win->ui.actionClear->trigger(); // private slot; menu action equivalent
        out["status"] = "ok";
        return out;
    }

    if (action == "select_component")
    {
        const std::string wanted = jstr(params, "name");
        const std::string side = jlower(jstr(params, "side")); // "" | "iso" | "param"
        const std::string modeRaw = jlower(jstr(params, "mode")); // "" | "replace" | "add" | "toggle"
        const std::string mode = modeRaw.empty() ? "replace" : modeRaw;
        if (wanted.empty())
            return errJson("params.name (component name or index) is required");
        if (mode != "replace" && mode != "add" && mode != "toggle")
            return errJson("params.mode must be 'replace', 'add' or 'toggle'");
        QComboBox *isoCb = win->ui.IsoComponent;
        QComboBox *parCb = win->ui.ParamComponent;
        auto findByText = [](QComboBox *cb, const std::string &t) -> int {
            const QString qs = QString::fromStdString(t);
            int i = cb->findText(qs);
            if (i < 0)
                for (int k = 0; k < cb->count(); ++k)
                    if (cb->itemText(k).compare(qs, Qt::CaseInsensitive) == 0)
                    {
                        i = k;
                        break;
                    }
            return i;
        };
        int idx = -1;
        bool isoSide = false;
        // 1) by name (exact, then case-insensitive)
        if (side != "param")
        {
            idx = findByText(isoCb, wanted);
            if (idx >= 0)
                isoSide = true;
        }
        if (idx < 0 && side != "iso")
        {
            idx = findByText(parCb, wanted);
            if (idx >= 0)
                isoSide = false;
        }
        // 2) by numeric index
        if (idx < 0)
        {
            int iv = 0;
            const bool okNum = jparseInt(wanted, iv);
            if (okNum)
            {
                if (side == "param" && iv >= 0 && iv < parCb->count())
                {
                    idx = iv;
                    isoSide = false;
                }
                else if (side == "iso" && iv >= 0 && iv < isoCb->count())
                {
                    idx = iv;
                    isoSide = true;
                }
                else if (isoCb->count() > 0 && iv < isoCb->count())
                {
                    idx = iv;
                    isoSide = true;
                }
                else if (parCb->count() > 0 && iv < parCb->count())
                {
                    idx = iv;
                    isoSide = false;
                }
            }
        }
        if (idx < 0)
        {
            nlohmann::json e = errJson("component not found: " + wanted);
            nlohmann::json avail = nlohmann::json::array();
            for (int i = 0; i < isoCb->count(); ++i)
                avail.push_back(("iso:" + isoCb->itemText(i)).toStdString());
            for (int i = 0; i < parCb->count(); ++i)
                avail.push_back(("param:" + parCb->itemText(i)).toStdString());
            e["components"] = avail;
            return e;
        }
        const auto &ci = win->MathmodRef->LocalScene.componentsinfos;
        const nlohmann::json curJ = qj(win->MathmodRef->RootObjet.CurrentJsonObject);
        const bool pariso = curJ.contains("ParIso") && curJ["ParIso"].is_array();
        const uint globalIndex = isoSide
            ? (pariso ? (uint(ci.NbComponentsType[0]) + uint(idx)) : uint(idx))
            : uint(idx);
        if (mode == "replace")
        {
            // Replace through the combo flow (current behavior).
            if (isoSide)
                win->on_IsoComponent_activated(idx);
            else
                win->on_ParamComponent_activated(idx);
        }
        else
        {
            win->selectCompoundWithMode(globalIndex, QString::fromStdString(mode));
        }
        out["status"] = "ok";
        out["side"] = isoSide ? "iso" : "param";
        out["index"] = idx;
        out["component"] = (isoSide ? isoCb : parCb)->itemText(idx).toStdString();
        out["mode"] = mode;
        return out;
    }

    if (action == "deselect_component")
    {
        // Clear the compound selection: the yellow mesh lines disappear and
        // the colors/image-texture compound combos revert to the default.
        win->deselectCompoundSelection();
        out["status"] = "ok";
        return out;
    }

    if (action == "toggle_component_visibility")
    {
        // A model's top-level object carries exactly one surface block
        // (ParIso models wrap theirs in a "ParIso" array and use the iso side).
        const nlohmann::json cur = qj(win->MathmodRef->RootObjet.CurrentJsonObject);
        const bool parSide = (cur.contains("Param3D") && cur["Param3D"].is_object())
                          || (cur.contains("Param4D") && cur["Param4D"].is_object())
                          || (cur.contains("Param3D_C") && cur["Param3D_C"].is_object())
                          || (cur.contains("Param4D_C") && cur["Param4D_C"].is_object());
        if (parSide)
            win->on_ShowParComp_clicked();
        else
            win->on_ShowIsoComp_clicked();
        out["status"] = "ok";
        // Button text is "Hide" while the component is visible.
        out["iso_button"] = win->ui.ShowIsoComp->text().toStdString();
        out["param_button"] = win->ui.ShowParComp->text().toStdString();
        return out;
    }

    if (action == "apply_slider_set")
    {
        const std::string wanted = jstr(params, "name");
        QComboBox *cb = win->ui.PredefinedSets;
        int idx = -1;
        if (!wanted.empty())
        {
            idx = cb->findText(QString::fromStdString(wanted));
            if (idx < 0)
                for (int i = 0; i < cb->count(); ++i)
                    if (cb->itemText(i).compare(QString::fromStdString(wanted), Qt::CaseInsensitive) == 0)
                    {
                        idx = i;
                        break;
                    }
            if (idx < 0) // maybe a 1-based set number
            {
                int n = 0;
                const bool okNum = jparseInt(wanted, n);
                if (okNum && n >= 1 && n < cb->count())
                    idx = n;
            }
        }
        if (idx <= 0)
        {
            nlohmann::json e = errJson("slider set not found: " + wanted +
                                    " (combo index 0 is the list header)");
            nlohmann::json avail = nlohmann::json::array();
            for (int i = 1; i < cb->count(); ++i)
                avail.push_back(cb->itemText(i).toStdString());
            e["sets"] = avail;
            return e;
        }
        win->on_PredefinedSets_activated(idx);
        out["status"] = "ok";
        out["set"] = cb->itemText(idx).toStdString();
        return out;
    }

    if (action == "set_iso_grid")
    {
        if (!params.contains("value"))
            return errJson("params.value is required");
        int iv = 0; jint(params, "value", iv);
        win->ui.xyzg->setValue(iv); // triggers on_xyzg_valueChanged
        out["status"] = "ok";
        out["iso_grid"] = win->ui.xyzg->value();
        out["note"] = win->MathmodRef->IsoObjet->isRunning()
                          ? "iso computation is running; value may be discarded by the app until it finishes"
                          : "applied (triggers recomputation)";
        return out;
    }

    if (action == "set_param_grid")
    {
        if (!params.contains("value"))
            return errJson("params.value is required");
        int iv = 0; jint(params, "value", iv);
        win->ui.linecolumn_2->setValue(iv); // sets both u and v resolution
        out["status"] = "ok";
        out["param_grid"] = win->ui.linecolumn_2->value();
        out["note"] = win->MathmodRef->ParObjet->isRunning()
                          ? "param computation is running; value may be discarded by the app until it finishes"
                          : "applied (triggers recomputation)";
        return out;
    }

    if (action == "reset_t")
    {
        win->ui.TimeStepScrollBar->setValue(win->ui.TimeStepScrollBar->minimum());
        out["status"] = "ok";
        out["t"] = win->ui.TimeStepScrollBar->value();
        return out;
    }

    if (action == "set_scale")
    {
        if (!params.contains("x") || !params.contains("y") || !params.contains("z"))
            return errJson("params.x, params.y and params.z are required");
        double fx = 0.0, fy = 0.0, fz = 0.0;
        jnum(params, "x", fx);
        jnum(params, "y", fy);
        jnum(params, "z", fz);
        win->ui.lineEditSx->setText(QString::number(fx));
        win->ui.lineEditSy->setText(QString::number(fy));
        win->ui.lineEditSz->setText(QString::number(fz));
        win->on_ScaleButton_clicked();
        out["status"] = "ok";
        out["scale"] = nlohmann::json::array({win->MathmodRef->factx,
                                    win->MathmodRef->facty,
                                    win->MathmodRef->factz});
        return out;
    }

    if (action == "init_matrix")
    {
        // Resets the 4D rotation matrix and restarts the calculation.
        win->on_InitMatrix_clicked();
        out["status"] = "ok";
        out["message"] = "4D matrix reset; calculation restarted";
        return out;
    }

    if (action == "reset_camera")
    {
        // Re-center the view on the mathematical object's center (same as
        // double-pressing the middle mouse button): clear the camera pan.
        // The surface stays placed at the axis center and the rotation stays
        // relative to the object center.
        MathMod *mm = win->MathmodRef;
        mm->panX = 0.0f;
        mm->panY = 0.0f;
        mm->panStartX = 0.0f;
        mm->panStartY = 0.0f;
        mm->lastMiddlePress = false;
        mm->lastMiddlePressTime = 0;
        mm->update();
        out["status"] = "ok";
        out["pan_x"] = 0.0f;
        out["pan_y"] = 0.0f;
        return out;
    }

    if (action == "set_camera_pan")
    {
        if (!params.contains("x") || !params.contains("y"))
            return errJson("params.x and params.y are required");
        double px = 0.0, py = 0.0;
        jnum(params, "x", px);
        jnum(params, "y", py);
        MathMod *mm = win->MathmodRef;
        mm->panX = float(px);
        mm->panY = float(py);
        // Make a subsequent middle-button drag start from this pan.
        mm->panStartX = float(px);
        mm->panStartY = float(py);
        mm->update();
        out["status"] = "ok";
        out["pan_x"] = float(px);
        out["pan_y"] = float(py);
        return out;
    }

    nlohmann::json e = errJson("unknown action: " + action);
    e["actions"] = nlohmann::json::array({"select_model", "run", "stop", "set_slider",
                               "set_t", "set_threads", "fill_editor",
                               "load_file", "screenshot", "open_dialog",
                               "toggle_object_tree", "animate", "morph",
                               "toggle_axes", "toggle_planes",
                               "toggle_bounding_box", "render_mode",
                               "toggle_uv", "toggle_uv4d", "undo", "redo",
                               "clear_history", "select_component",
                               "deselect_component",
                               "toggle_component_visibility",
                               "apply_slider_set", "set_iso_grid",
                               "set_param_grid", "reset_t", "set_scale",
                               "init_matrix", "reset_camera",
                               "set_camera_pan"});
    return e;
}
