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
#include "drawingoptions.h"
#include "../scriptmodel/collection.h"
#include "pariso/commun.h"
#include "appi18n.h"
#include <qmessagebox.h>
#include <QFile>
#include <QMenu>
#include <QActionGroup>
#include <QDialog>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>

// QJsonObject -> nlohmann::json (the engine JSON layer no longer uses Qt;
// the GUI converts once at the boundary — script-sized payloads, trivial).
static nlohmann::json mmToJson(const QJsonObject& o)
{
    return nlohmann::json::parse(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

static nlohmann::json mmToJsonA(const QJsonArray& a)
{
    return nlohmann::json::parse(QJsonDocument(a).toJson(QJsonDocument::Compact));
}

// Lenient nlohmann accessors for the model-JSON validators below (the script
// JSON is type-lenient; QJson's toArray()/toString()/toInt() tolerated that,
// nlohmann's accessors must be guarded — see MIGRATION.md).
static const nlohmann::json& jarr(const nlohmann::json& j, const std::string& k)
{
    static const nlohmann::json kEmpty = nlohmann::json::array();
    return (j.is_object() && j.contains(k) && j[k].is_array()) ? j[k] : kEmpty;
}
static const nlohmann::json& jget(const nlohmann::json& j, const std::string& k)
{
    static const nlohmann::json kNull;
    return (j.is_object() && j.contains(k)) ? j[k] : kNull;
}
static bool jvalInt(const nlohmann::json& v, int& out)
{
    if (v.is_number()) { out = v.get<int>(); return true; }
    if (v.is_string())
    {
        const std::string& s = v.get<std::string>();
        char* end = nullptr;
        const long l = std::strtol(s.c_str(), &end, 10);
        if (end && end != s.c_str() && *end == '\0') { out = int(l); return true; }
    }
    return false;
}
static bool jvalUInt(const nlohmann::json& v, unsigned& out)
{
    if (v.is_number()) { out = v.get<unsigned>(); return true; }
    if (v.is_string())
    {
        const std::string& s = v.get<std::string>();
        char* end = nullptr;
        const unsigned long u = std::strtoul(s.c_str(), &end, 10);
        if (end && end != s.c_str() && *end == '\0') { out = unsigned(u); return true; }
    }
    out = 0;
    return false;
}

// Layout of the shared Colors/Textures Component combo (comboBoxColorComponent):
// index 0 = "All", index 1 = "Selected", index >= 2 = component (index - 2).
namespace {
constexpr int ComboAllIndex = 0;
constexpr int ComboSelectedIndex = 1;
}

static int IndexcurrentComponent = -1;
static int indexcurrentSet = 0;
static int CurrentFormulaType = -1; // 0:Pariso; 1:Parametric; 2:Isosurface
static QTreeWidgetItem *MyselectionItemReference;
static QStringList qlstPos, qlstStep, qlstmin, qlstmax, qlstnames;


void DrawingOptions::ErrorMsg() const
{
    MemoryErrorMsg(scriptErrorType);
}

void DrawingOptions::MemoryErrorMsg(int err) const
{
    QMessageBox msgBox;
    if (err != SCRIPT_NO_ERROR)
    {
        msgBox.setText(ScriptErrorMessage[err]);
        msgBox.exec();
    }
}

void DrawingOptions::editorwin()
{
    editor *editorwindow = new editor();
    editorwindow->show();
}

void DrawingOptions::videoplay()
{
    QImage buf = MathmodRef->Copyscreenshot();
    screenimage *player = new screenimage(buf);
    player->connectcontrols();
    player->show();
}

DrawingOptions::~DrawingOptions()
{
    delete[] SliderArray;
}

DrawingOptions::DrawingOptions(QWidget *parent) : QMainWindow(parent)
{
    ui.setupUi(this);

    // ---- Language submenu (Options menu) ---------------------------------
    // Installs the compiled translation at runtime and retranslates the
    // built UI. Choice persists (QSettings) and is re-applied at startup.
    QMenu* langMenu = ui.menu_Options->addMenu(tr("Language"));
    QActionGroup* langGroup = new QActionGroup(this);
    langGroup->setExclusive(true);
    struct LangEntry { const char* code; QString label; };
    const LangEntry kLangs[] = {
        {"en", QString("System default (English)")},
        {"fr", QString::fromUtf8("Fran\u00e7ais")},
        {"ar", QString::fromUtf8("\u0639\u0631\u0628\u064a\u0629")}};
    const QString curLang = appi18n::storedCode();
    for (unsigned li = 0; li < sizeof(kLangs)/sizeof(kLangs[0]); ++li)
    {
        QAction* act = langMenu->addAction(kLangs[li].label);
        act->setCheckable(true);
        act->setChecked(curLang == QString(kLangs[li].code));
        langGroup->addAction(act);
        const QString code(kLangs[li].code);
        connect(act, &QAction::triggered, this, [this, langMenu, code]() {
            appi18n::apply(*qApp, code);
            langMenu->setTitle(tr("Language"));
            ui.retranslateUi(this);
        });
    }
    // Model lists show data (model names/expressions): always left-to-right,
    // even in RTL mode.
    ui.ObjectClasse->setLayoutDirection(Qt::LeftToRight);
    ui.ObjectClasseCurrent->setLayoutDirection(Qt::LeftToRight);

    // Give the GL viewer (last child of the top-level horizontal splitter) a
    // non-zero stretch factor so it fills the space next to the controls column.
    // The viewer's sizeHint is empty (QOpenGLWidget has no content), so with all
    // stretch factors at 0 it would stay tiny and the GL viewport would be wrong.
    if (ui.splitter_9 != nullptr && ui.splitter_9->count() >= 2)
        ui.splitter_9->setStretchFactor(ui.splitter_9->count() - 1, 1);
    // Populate the image-texture projection combo once (Flat = current behavior).
    ui.comboBoxImageProjection->addItem(tr("Flat"));
    ui.comboBoxImageProjection->addItem(tr("Spherical"));
    // Ray tracer settings (Appearance -> Ray Tracer): resolution and AA grid.
    // The .ui defaults match MathMod's rayTracer* members; changes write
    // through (MathmodRef is assigned right after construction in main).
    auto syncRtValueLabels = [this]()
    {
        ui.rtWidthValue->setText(QString::number(ui.rtWidthSlider->value()));
        ui.rtHeightValue->setText(QString::number(ui.rtHeightSlider->value()));
        const int side = ui.rtSamplesSlider->value();
        ui.rtSamplesValue->setText(side == 1 ? QStringLiteral("1")
                                             : QString("%1x%2").arg(side).arg(side));
        ui.rtReflMaxValue->setText(QString::number(ui.rtReflMaxSlider->value() / 100.0, 'f', 2));
        ui.rtReflMinValue->setText(QString::number(ui.rtReflMinSlider->value() / 100.0, 'f', 2));
        ui.rtIorValue->setText(QString::number(ui.rtIorSlider->value() / 100.0, 'f', 2));
        ui.rtFalloffValue->setText(QString::number(ui.rtFalloffSlider->value() / 10.0, 'f', 1));
        ui.rtReflExpValue->setText(QString::number(ui.rtReflExpSlider->value() / 10.0, 'f', 1));
        ui.rtReflDepthValue->setText(QString::number(ui.rtReflDepthSlider->value()));
        ui.rtSoftValue->setText(QString::number(ui.rtSoftSlider->value() / 100.0, 'f', 2));
        ui.rtApertureValue->setText(QString::number(ui.rtApertureSlider->value() / 100.0, 'f', 2));
        ui.rtFogValue->setText(QString::number(ui.rtFogSlider->value() / 100.0, 'f', 2));
        ui.rtBatchValue->setText(QString::number(ui.rtBatchSlider->value()));
        ui.rtAOValue->setText(QString::number(ui.rtAOSlider->value() / 100.0, 'f', 2));
    };
    syncRtValueLabels();
    connect(ui.rtWidthSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerWidth = ui.rtWidthSlider->value(); });
    connect(ui.rtHeightSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerHeight = ui.rtHeightSlider->value(); });
    connect(ui.rtSamplesSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerSamples = ui.rtSamplesSlider->value(); });
    connect(ui.rtReflMaxSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerReflMax = ui.rtReflMaxSlider->value(); });
    connect(ui.rtReflMinSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerReflMin = ui.rtReflMinSlider->value(); });
    connect(ui.rtFresnelCheck, &QCheckBox::toggled, this,
            [this](bool on) { if (MathmodRef) MathmodRef->rayTracerFresnel = on; });
    connect(ui.rtIorSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerIor = ui.rtIorSlider->value(); });
    connect(ui.rtFalloffSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerFalloff = ui.rtFalloffSlider->value(); });
    connect(ui.rtMetallicCheck, &QCheckBox::toggled, this,
            [this](bool on) { if (MathmodRef) MathmodRef->rayTracerMetallic = on; });
    connect(ui.rtReflExpSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerReflExp = ui.rtReflExpSlider->value(); });
    connect(ui.rtReflDepthSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerReflDepth = ui.rtReflDepthSlider->value(); });
    // Material preset selection (index 0 = "None (model colors)").
    // Applies to both the ray tracer and the OpenGL viewer (synchronized).
    connect(ui.comboBoxRayTracerMaterial,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int idx) { if (MathmodRef)
            {
                MathmodRef->rayTracerMaterialIndex = idx;
                MathmodRef->setViewerMaterial(idx);
            } });
    // Optional checker floor (ray tracer only).
    connect(ui.rtFloorCheck, &QCheckBox::toggled, this,
            [this](bool on) { if (MathmodRef) MathmodRef->rayTracerFloor = on; });
    // Ray tracer realism options (Appearance -> Ray Tracer). The model's
    // "RayTrace" JSON object overrides these per script (see raytracerbridge).
    connect(ui.rtShadowsCheck, &QCheckBox::toggled, this,
            [this](bool on) { if (MathmodRef) MathmodRef->rayTracerShadows = on; });
    connect(ui.rtSoftSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerSoftShadows = ui.rtSoftSlider->value(); });
    connect(ui.rtApertureSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerAperture = ui.rtApertureSlider->value(); });
    connect(ui.rtFogSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerFog = ui.rtFogSlider->value(); });
    connect(ui.rtBatchSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerBatch = ui.rtBatchSlider->value(); });
    connect(ui.rtAOSlider, &QSlider::valueChanged, this,
            [this, syncRtValueLabels](int) { syncRtValueLabels();
                if (MathmodRef) MathmodRef->rayTracerAO = ui.rtAOSlider->value(); });
    IndexcurrentComponent = -1;
    IsolistItemRef = nullptr;
    select.selectedoptions.showall = false;
    select.selectedoptions.sensitive = false;
    select.selectedoptions.AND = true;
    select.selectedoptions.parsefunctions = true;
    select.selectedoptions.parsenames = true;
    select.selectedoptions.parsecmpnames = true;
    connect(sliderconf.ui.SaveButton, SIGNAL(clicked()), this,SLOT(update_slider_param()));
    connect(sliderconf.ui.ParametersComboBox, SIGNAL(activated(int)), this,SLOT(update_infos_param(int)));
    connect(addnewparam.ui.SaveButton, SIGNAL(clicked()), this,SLOT(add_new_param()));
    connect(&select, SIGNAL(UpdateSignal()), this, SLOT(SearchListModels()));
    SaveSlidersRef();
    BuildAllVect();
    ui.ObjectClasseCurrent->hide();
    ui.ObjectClasseCurrent->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
}

void DrawingOptions::SaveSlidersRef(int nb)
{
    SliderArray = new SliderStruct[nb];

    SliderArray[0].SliderScrollBar = ui.C1ScrollBar;
    SliderArray[0].SliderLabel = ui.C1label;
    SliderArray[0].SliderLabelMax = ui.C1labelMax;
    SliderArray[0].SliderLabelMin = ui.C1labelMin;
    SliderArray[0].SliderGroupeBox = ui.groupBox_9;

    SliderArray[1].SliderScrollBar = ui.C2ScrollBar;
    SliderArray[1].SliderLabel = ui.C2label;
    SliderArray[1].SliderLabelMax = ui.C2labelMax;
    SliderArray[1].SliderLabelMin = ui.C2labelMin;
    SliderArray[1].SliderGroupeBox = ui.groupBox_10;

    SliderArray[2].SliderScrollBar = ui.C3ScrollBar;
    SliderArray[2].SliderLabel = ui.C3label;
    SliderArray[2].SliderLabelMax = ui.C3labelMax;
    SliderArray[2].SliderLabelMin = ui.C3labelMin;
    SliderArray[2].SliderGroupeBox = ui.groupBox_11;

    SliderArray[3].SliderScrollBar = ui.C4ScrollBar;
    SliderArray[3].SliderLabel = ui.C4label;
    SliderArray[3].SliderLabelMax = ui.C4labelMax;
    SliderArray[3].SliderLabelMin = ui.C4labelMin;
    SliderArray[3].SliderGroupeBox = ui.groupBox_12;

    SliderArray[4].SliderScrollBar = ui.C5ScrollBar;
    SliderArray[4].SliderLabel = ui.C5label;
    SliderArray[4].SliderLabelMax = ui.C5labelMax;
    SliderArray[4].SliderLabelMin = ui.C5labelMin;
    SliderArray[4].SliderGroupeBox = ui.groupBox_13;

    SliderArray[5].SliderScrollBar = ui.C6ScrollBar;
    SliderArray[5].SliderLabel = ui.C6label;
    SliderArray[5].SliderLabelMax = ui.C6labelMax;
    SliderArray[5].SliderLabelMin = ui.C6labelMin;
    SliderArray[5].SliderGroupeBox = ui.groupBox_14;

    SliderArray[6].SliderScrollBar = ui.C7ScrollBar;
    SliderArray[6].SliderLabel = ui.C7label;
    SliderArray[6].SliderLabelMax = ui.C7labelMax;
    SliderArray[6].SliderLabelMin = ui.C7labelMin;
    SliderArray[6].SliderGroupeBox = ui.groupBox_15;

    SliderArray[7].SliderScrollBar = ui.C8ScrollBar;
    SliderArray[7].SliderLabel = ui.C8label;
    SliderArray[7].SliderLabelMax = ui.C8labelMax;
    SliderArray[7].SliderLabelMin = ui.C8labelMin;
    SliderArray[7].SliderGroupeBox = ui.groupBox_16;

    SliderArray[8].SliderScrollBar = ui.C9ScrollBar;
    SliderArray[8].SliderLabel = ui.C9label;
    SliderArray[8].SliderLabelMax = ui.C9labelMax;
    SliderArray[8].SliderLabelMin = ui.C9labelMin;
    SliderArray[8].SliderGroupeBox = ui.groupBox_17;

    SliderArray[9].SliderScrollBar = ui.C10ScrollBar;
    SliderArray[9].SliderLabel = ui.C10label;
    SliderArray[9].SliderLabelMax = ui.C10labelMax;
    SliderArray[9].SliderLabelMin = ui.C10labelMin;
    SliderArray[9].SliderGroupeBox = ui.groupBox_18;

    SliderArray[10].SliderScrollBar = ui.C11ScrollBar;
    SliderArray[10].SliderLabel = ui.C11label;
    SliderArray[10].SliderLabelMax = ui.C11labelMax;
    SliderArray[10].SliderLabelMin = ui.C11labelMin;
    SliderArray[10].SliderGroupeBox = ui.groupBox_19;

    SliderArray[11].SliderScrollBar = ui.C12ScrollBar;
    SliderArray[11].SliderLabel = ui.C12label;
    SliderArray[11].SliderLabelMax = ui.C12labelMax;
    SliderArray[11].SliderLabelMin = ui.C12labelMin;
    SliderArray[11].SliderGroupeBox = ui.groupBox_20;

    SliderArray[12].SliderScrollBar = ui.C13ScrollBar;
    SliderArray[12].SliderLabel = ui.C13label;
    SliderArray[12].SliderLabelMax = ui.C13labelMax;
    SliderArray[12].SliderLabelMin = ui.C13labelMin;
    SliderArray[12].SliderGroupeBox = ui.groupBox_21;

    SliderArray[13].SliderScrollBar = ui.C14ScrollBar;
    SliderArray[13].SliderLabel = ui.C14label;
    SliderArray[13].SliderLabelMax = ui.C14labelMax;
    SliderArray[13].SliderLabelMin = ui.C14labelMin;
    SliderArray[13].SliderGroupeBox = ui.groupBox_22;

    SliderArray[14].SliderScrollBar = ui.C15ScrollBar;
    SliderArray[14].SliderLabel = ui.C15label;
    SliderArray[14].SliderLabelMax = ui.C15labelMax;
    SliderArray[14].SliderLabelMin = ui.C15labelMin;
    SliderArray[14].SliderGroupeBox = ui.groupBox_23;

    SliderArray[15].SliderScrollBar = ui.C16ScrollBar;
    SliderArray[15].SliderLabel = ui.C16label;
    SliderArray[15].SliderLabelMax = ui.C16labelMax;
    SliderArray[15].SliderLabelMin = ui.C16labelMin;
    SliderArray[15].SliderGroupeBox = ui.groupBox_24;

    SliderArray[16].SliderScrollBar = ui.C17ScrollBar;
    SliderArray[16].SliderLabel = ui.C17label;
    SliderArray[16].SliderLabelMax = ui.C17labelMax;
    SliderArray[16].SliderLabelMin = ui.C17labelMin;
    SliderArray[16].SliderGroupeBox = ui.groupBox_25;

    SliderArray[17].SliderScrollBar = ui.C18ScrollBar;
    SliderArray[17].SliderLabel = ui.C18label;
    SliderArray[17].SliderLabelMax = ui.C18labelMax;
    SliderArray[17].SliderLabelMin = ui.C18labelMin;
    SliderArray[17].SliderGroupeBox = ui.groupBox_26;

    SliderArray[18].SliderScrollBar = ui.C19ScrollBar;
    SliderArray[18].SliderLabel = ui.C19label;
    SliderArray[18].SliderLabelMax = ui.C19labelMax;
    SliderArray[18].SliderLabelMin = ui.C19labelMin;
    SliderArray[18].SliderGroupeBox = ui.groupBox_27;

    SliderArray[19].SliderScrollBar = ui.C20ScrollBar;
    SliderArray[19].SliderLabel = ui.C20label;
    SliderArray[19].SliderLabelMax = ui.C20labelMax;
    SliderArray[19].SliderLabelMin = ui.C20labelMin;
    SliderArray[19].SliderGroupeBox = ui.groupBox_28;
}

void DrawingOptions::on_xyzg_valueChanged(int value)
{
    ui.Isogroupbox->setTitle("Grid/MaxGrid = (" +
                             QString::number(ui.xyzg->value()) + " / " +
                             QString::number(Parameters->IsoMaxGrid) + ")");
    if (!MathmodRef->IsoObjet->isRunning())
    {
        (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray()) ?
        MathmodRef->xyzg_valueChanged(value, PARISO_TYPE) : MathmodRef->xyzg_valueChanged(value, ISO_TYPE);
    }
    else
    {
        ui.ChangeGrid->blockSignals(true);
        ui.ChangeGrid->setChecked(false);
        ui.ChangeGrid->blockSignals(false);
        MathmodRef->xyzactivated = -1;
    }
}

void DrawingOptions::on_ChangeGrid_clicked()
{
    (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray()) ?
    MathmodRef->slot_checkBox73_clicked(PARISO_TYPE) : MathmodRef->slot_checkBox73_clicked(ISO_TYPE);
}

void DrawingOptions::AddParObjectToTree(QTreeWidgetItem *paramlistItem,
                                        TreeStruct &currentstruct)
{
    if (!currentstruct.name.empty())
        paramlistItem->setText(0, currentstruct.name[0]);
    QColor greenColor = QColor(0, 255, 0, 50);
    paramlistItem->setBackground(0, greenColor);

    if (currentstruct.Component.size() > 0)
    {
        QTreeWidgetItem *cmpitem = new QTreeWidgetItem(paramlistItem);
        cmpitem->setText(0, "Components (" +QString::number(currentstruct.Component.size()) +"):");

        for (int j = 0; j < currentstruct.Component.size(); j++)
        {
            QTreeWidgetItem *cmpitem2 = new QTreeWidgetItem(cmpitem);
            cmpitem2->setText(0, currentstruct.Component.at(j));
            QTreeWidgetItem *cmpitem3 = new QTreeWidgetItem(cmpitem2);
            cmpitem3->setText(0, "fx(u,v,t) = " + currentstruct.fx.at(j));
            QTreeWidgetItem *cmpitem4 = new QTreeWidgetItem(cmpitem2);
            cmpitem4->setText(0, "fy(u,v,t) = " + currentstruct.fy.at(j));
            QTreeWidgetItem *cmpitem5 = new QTreeWidgetItem(cmpitem2);
            cmpitem5->setText(0, "fz(u,v,t) = " + currentstruct.fz.at(j));
            if (MathmodRef->RootObjet.CurrentJsonObject["Param4D"].isObject())
            {
                QTreeWidgetItem *cmpitem8 = new QTreeWidgetItem(cmpitem2);
                cmpitem8->setText(0, "fw(u,v,t) = " + currentstruct.fw.at(j));
            }
            QTreeWidgetItem *cmpitem6 = new QTreeWidgetItem(cmpitem2);
            cmpitem6->setText(0, "U = [" + currentstruct.umin.at(j) + ", " +currentstruct.umax.at(j) + "]");
            QTreeWidgetItem *cmpitem7 = new QTreeWidgetItem(cmpitem2);
            cmpitem7->setText(0, "V = [" + currentstruct.vmin.at(j) + ", " +currentstruct.vmax.at(j) + "]");
            // Grid resolution:
            if (currentstruct.Grid.size() > 0 &&(2 * j + 1) < currentstruct.Grid.size() &&
                    !MathmodRef->RootObjet.CurrentJsonObject["Param4D"].isObject())
            {
                QTreeWidgetItem *cmpitem7 = new QTreeWidgetItem(cmpitem2);
                cmpitem7->setText(0, "Grid = (" + currentstruct.Grid.at(2 * j) + " , " +currentstruct.Grid.at(2 * j + 1) + ")");
            }
        }
        // Add Global parameters:
        AddParametersToTree(paramlistItem, currentstruct);
    }
}

void DrawingOptions::AddIsoObjectToTree(QTreeWidgetItem *IsolistItem, TreeStruct &currentstruct)
{
    if (!currentstruct.name.empty())
        IsolistItem->setText(0, currentstruct.name[0]);
    QColor greenColor = QColor(0, 255, 0, 50);
    IsolistItem->setBackground(0, greenColor);
    if (currentstruct.Component.size() > 0)
    {
        QTreeWidgetItem *cmpitem = new QTreeWidgetItem(IsolistItem);
        cmpitem->setText(0, "Components (" +
                         QString::number(currentstruct.Component.size()) +
                         "):");
        for (int j = 0; j < currentstruct.Component.size(); j++)
        {
            QTreeWidgetItem *cmpitem2 = new QTreeWidgetItem(cmpitem);
            cmpitem2->setText(0, currentstruct.Component.at(j));
            QTreeWidgetItem *cmpitem3 = new QTreeWidgetItem(cmpitem2);
            cmpitem3->setText(0, "f(x,y,z) = " + currentstruct.fxyz.at(j));
            QTreeWidgetItem *cmpitem4 = new QTreeWidgetItem(cmpitem2);
            cmpitem4->setText(0, "X = [" + currentstruct.xmin.at(j) + ", " +currentstruct.xmax.at(j) + "]");
            QTreeWidgetItem *cmpitem5 = new QTreeWidgetItem(cmpitem2);
            cmpitem5->setText(0, "Y = [" + currentstruct.ymin.at(j) + ", " +currentstruct.ymax.at(j) + "]");
            QTreeWidgetItem *cmpitem6 = new QTreeWidgetItem(cmpitem2);
            cmpitem6->setText(0, "Z = [" + currentstruct.zmin.at(j) + ", " +currentstruct.zmax.at(j) + "]");
            // Grid resolution:
            if (currentstruct.Grid.size() > 0 && j < currentstruct.Grid.size())
            {
                QTreeWidgetItem *cmpitem7 = new QTreeWidgetItem(cmpitem2);
                cmpitem7->setText(0, "Grid = " + currentstruct.Grid.at(j));
            }
        }
        // Add Global parameters:
        AddParametersToTree(IsolistItem, currentstruct);
    }
}

void DrawingOptions::AddParametersToTree(QTreeWidgetItem *parameterslistItem,
        TreeStruct &currentstruct)
{
    QTreeWidgetItem *parameteritem = new QTreeWidgetItem(parameterslistItem);
    parameteritem->setText(0, "Parameters:");
    int size = 0;

    if ((size = currentstruct.Const.size()) > 0)
    {
        QTreeWidgetItem *cstitem = new QTreeWidgetItem(parameteritem);
        cstitem->setText(0, "Constantes:");
        for (int j = 0; j < size; j++)
        {
            QTreeWidgetItem *cstitem2 = new QTreeWidgetItem(cstitem);
            cstitem2->setText(0, currentstruct.Const.at(j));
        }
    }
    if ((size = currentstruct.Funct.size()) > 0)
    {
        QTreeWidgetItem *fctitem = new QTreeWidgetItem(parameteritem);
        fctitem->setText(0, "Functions:");
        for (int j = 0; j < size; j++)
        {
            QTreeWidgetItem *fctitem2 = new QTreeWidgetItem(fctitem);
            fctitem2->setText(0, currentstruct.Funct.at(j));
        }
    }
}

void DrawingOptions::AddObjectToMySelectionTree()
{
    if (MathmodRef->RootObjet.CurrentJsonObject["Iso3D"].isObject())
    {
        QTreeWidgetItem *isolistItem =
            new QTreeWidgetItem(MyselectionItemReference);
        AddIsoObjectToTree(isolistItem, MathmodRef->RootObjet.CurrentTreestruct);
    }
    else if (MathmodRef->RootObjet.CurrentJsonObject["Param3D"].isObject() ||
             MathmodRef->RootObjet.CurrentJsonObject["Param4D"].isObject() ||
             MathmodRef->RootObjet.CurrentJsonObject["Param3D_C"].isObject() ||
             MathmodRef->RootObjet.CurrentJsonObject["Param4D_C"].isObject())
    {
        QTreeWidgetItem *paramlistItem =
            new QTreeWidgetItem(MyselectionItemReference);
        AddParObjectToTree(paramlistItem, MathmodRef->RootObjet.CurrentTreestruct);
    }
}

void DrawingOptions::UpdateTreeObject()
{
    // Update Object Tree
    if (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray()) // isoObject
    {
        ui.ObjectClasseCurrent->model()->removeRows(
            0, ui.ObjectClasseCurrent->model()->rowCount());
        for (uint i = 0; i < MathmodRef->RootObjet.CurrentParisoTreestruct.size();
                i++)
        {
            QTreeWidgetItem *parisochild = new QTreeWidgetItem(ui.ObjectClasseCurrent);
            if (MathmodRef->RootObjet.CurrentParisoTreestruct[i].type == ISO_TYPE)
                AddIsoObjectToTree(parisochild,MathmodRef->RootObjet.CurrentParisoTreestruct[i]);
            else
                AddParObjectToTree(parisochild,MathmodRef->RootObjet.CurrentParisoTreestruct[i]);
        }
    }
    else
    {
        if (MathmodRef->RootObjet.CurrentJsonObject["Iso3D"].isObject()) // isoObject
        {
            ui.ObjectClasseCurrent->model()->removeRows(0, ui.ObjectClasseCurrent->model()->rowCount());
            QTreeWidgetItem *IsolistItem = new QTreeWidgetItem(ui.ObjectClasseCurrent);
            AddIsoObjectToTree(IsolistItem, MathmodRef->RootObjet.CurrentTreestruct);
        }
        else if (MathmodRef->RootObjet.CurrentJsonObject["Param3D"].isObject() ||
                 MathmodRef->RootObjet.CurrentJsonObject["Param4D"].isObject() ||
                 MathmodRef->RootObjet.CurrentJsonObject["Param3D_C"].isObject() ||
                 MathmodRef->RootObjet.CurrentJsonObject["Param4D_C"].isObject() )
        {
            ui.ObjectClasseCurrent->model()->removeRows(0, ui.ObjectClasseCurrent->model()->rowCount());
            QTreeWidgetItem *paramlistItem =new QTreeWidgetItem(ui.ObjectClasseCurrent);
            AddParObjectToTree(paramlistItem,MathmodRef->RootObjet.CurrentTreestruct);
        }
    }
}

void DrawingOptions::UpdatePar4DModelDetailsPage(TreeStruct &currentstruct)
{
    ui.ParamComponent_2->clear();
    if (!currentstruct.name.empty())
        ui.groupBox->setTitle(currentstruct.name.at(0));
    ui.ParamComponent_2->insertItems(0, currentstruct.Component);
    ui.stackedProperties->setCurrentIndex(3);
    UpdateDescription(0, PAR_4D_TYPE, currentstruct);
    UpdateComponentCombo();
}

void DrawingOptions::UpdatePar3DModelDetailsPage(TreeStruct &currentstruct)
{
    ui.ParamComponent->clear();
    if (!currentstruct.name.empty())
        ui.groupBox->setTitle(currentstruct.name.at(0));
    ui.ParamComponent->insertItems(0, currentstruct.Component);
    ui.stackedProperties->setCurrentIndex(2);
    ui.ShowParComp->setChecked(true);
    ui.ShowParComp->setText(tr("Show"));
    UpdateDescription(0, PAR_TYPE, currentstruct);
    UpdateComponentCombo();
}

void DrawingOptions::UpdateIsoModelDetailsPage(TreeStruct &currentstruct)
{
    ui.stackedProperties->setCurrentIndex(1);
    if (!currentstruct.name.empty())
        ui.groupBox->setTitle(currentstruct.name.at(0));
    ui.IsoComponent->clear();
    ui.IsoComponent->insertItems(0, currentstruct.Component);
    ui.ShowIsoComp->setChecked(true);
    ui.ShowIsoComp->setText(tr("Show"));
    UpdateDescription(0, ISO_TYPE, currentstruct);
    UpdateComponentCombo();
}

//*****************************************************************************
// Ray tracer page buttons (Appearance -> Ray Tracer):
//  1) reset every option to its default value (widgets + members);
//  2) generate the "RayTrace" script object from the current UI settings and
//     open a small editor with two actions:
//       Add   — write it into the script JSON shown in the viewer;
//       Apply — test-render with it without saving anywhere.
//******************************************************************************/
void DrawingOptions::on_rtResetButton_clicked()
{
    if (!MathmodRef)
        return;
    // Widgets first: every setValue/setChecked fires its write-through
    // connection (members and value labels stay in sync).
    ui.rtWidthSlider->setValue(1024);
    ui.rtHeightSlider->setValue(768);
    ui.rtSamplesSlider->setValue(2);
    ui.rtReflMaxSlider->setValue(0);
    ui.rtReflMinSlider->setValue(0);
    ui.rtFresnelCheck->setChecked(false);
    ui.rtIorSlider->setValue(150);
    ui.rtFalloffSlider->setValue(10);
    ui.rtMetallicCheck->setChecked(false);
    ui.rtReflExpSlider->setValue(10);
    ui.rtReflDepthSlider->setValue(3);
    ui.comboBoxRayTracerMaterial->setCurrentIndex(0);
    ui.rtFloorCheck->setChecked(false);
    ui.rtShadowsCheck->setChecked(false);
    ui.rtSoftSlider->setValue(0);
    ui.rtApertureSlider->setValue(0);
    ui.rtFogSlider->setValue(0);
    ui.rtBatchSlider->setValue(128);
    ui.rtAOSlider->setValue(0);
    // Members too: widgets already at their default emit no signal, but a
    // member may have drifted (programmatic changes elsewhere).
    MathmodRef->rayTracerWidth = 1024;
    MathmodRef->rayTracerHeight = 768;
    MathmodRef->rayTracerSamples = 2;
    MathmodRef->rayTracerReflMax = 0;
    MathmodRef->rayTracerReflMin = 0;
    MathmodRef->rayTracerFresnel = false;
    MathmodRef->rayTracerIor = 150;
    MathmodRef->rayTracerFalloff = 10;
    MathmodRef->rayTracerMetallic = false;
    MathmodRef->rayTracerReflExp = 10;
    MathmodRef->rayTracerReflDepth = 3;
    MathmodRef->rayTracerMaterialIndex = 0;
    MathmodRef->rayTracerFloor = false;
    MathmodRef->rayTracerShadows = false;
    MathmodRef->rayTracerSoftShadows = 0;
    MathmodRef->rayTracerAperture = 0;
    MathmodRef->rayTracerFog = 0;
    MathmodRef->rayTracerBatch = 128;
    MathmodRef->rayTracerAO = 0;
}

// Pull the current script's "RayTrace" object into the Appearance -> Ray
// Tracer tab so the widgets show what the script will render. Only the
// fields the object carries are touched; a script without "RayTrace" leaves
// the tab as it is. Slider widgets write through to the MathMod members via
// their connections, but the members are set explicitly too: a setValue that
// does not change the widget emits no signal, which would leave a member
// out of sync (same pattern as on_rtResetButton_clicked).
void DrawingOptions::syncRayTracerTabFromScript()
{
    if (!MathmodRef)
        return;
    const QJsonObject rt =
        MathmodRef->RootObjet.CurrentJsonObject["RayTrace"].toObject();
    if (rt.isEmpty())
        return;

    const auto clamp = [](int v, int lo, int hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    };

    // Global: batch size + anti-aliasing samples per side.
    const QJsonObject glob = rt["Global"].toObject();
    if (glob["Batch"].isDouble())
    {
        const int b = clamp(int(glob["Batch"].toDouble() + 0.5), 16, 1024);
        ui.rtBatchSlider->setValue(b);
        MathmodRef->rayTracerBatch = b;
    }
    if (glob["Samples"].isDouble())
    {
        const int s = clamp(int(glob["Samples"].toDouble() + 0.5), 1, 4);
        ui.rtSamplesSlider->setValue(s);
        MathmodRef->rayTracerSamples = s;
    }

    // Reflection block (sliders are scaled: Max/Min/Ior x100, Falloff and
    // Exponent x10 — the same scales the widgets use).
    const QJsonObject refl = rt["Reflection"].toObject();
    if (refl["Max"].isDouble())
    {
        const int v = clamp(int(refl["Max"].toDouble() * 100 + 0.5), 0, 100);
        ui.rtReflMaxSlider->setValue(v); MathmodRef->rayTracerReflMax = v;
    }
    if (refl["Min"].isDouble())
    {
        const int v = clamp(int(refl["Min"].toDouble() * 100 + 0.5), 0, 100);
        ui.rtReflMinSlider->setValue(v); MathmodRef->rayTracerReflMin = v;
    }
    if (refl["Fresnel"].isBool())
    {
        const bool v = refl["Fresnel"].toBool();
        ui.rtFresnelCheck->setChecked(v); MathmodRef->rayTracerFresnel = v;
    }
    if (refl["Ior"].isDouble())
    {
        const int v = clamp(int(refl["Ior"].toDouble() * 100 + 0.5), 100, 250);
        ui.rtIorSlider->setValue(v); MathmodRef->rayTracerIor = v;
    }
    if (refl["Falloff"].isDouble())
    {
        const int v = clamp(int(refl["Falloff"].toDouble() * 10 + 0.5), 1, 80);
        ui.rtFalloffSlider->setValue(v); MathmodRef->rayTracerFalloff = v;
    }
    if (refl["Metallic"].isBool())
    {
        const bool v = refl["Metallic"].toBool();
        ui.rtMetallicCheck->setChecked(v); MathmodRef->rayTracerMetallic = v;
    }
    if (refl["Exponent"].isDouble())
    {
        const int v = clamp(int(refl["Exponent"].toDouble() * 10 + 0.5), 2, 50);
        ui.rtReflExpSlider->setValue(v); MathmodRef->rayTracerReflExp = v;
    }
    if (refl["Depth"].isDouble())
    {
        const int v = clamp(int(refl["Depth"].toDouble() + 0.5), 1, 8);
        ui.rtReflDepthSlider->setValue(v); MathmodRef->rayTracerReflDepth = v;
    }

    // Material preset (a name — the combo holds the MaterialList names).
    const QJsonValue mv = rt["Material"];
    if (mv.isString())
    {
        const QString name = mv.toString().trimmed();
        int idx = ui.comboBoxRayTracerMaterial->findText(name, Qt::MatchExactly);
        if (idx < 0)
            idx = ui.comboBoxRayTracerMaterial->findText(name, Qt::MatchContains);
        if (idx >= 0)
        {
            ui.comboBoxRayTracerMaterial->setCurrentIndex(idx);
            MathmodRef->rayTracerMaterialIndex = idx;
            MathmodRef->setViewerMaterial(idx);
        }
    }

    // Checker floor (bool or {"Checker": bool}).
    const QJsonValue fv = rt["Floor"];
    if (fv.isBool() || fv.isObject())
    {
        const bool v = fv.isBool() ? fv.toBool()
                                   : fv.toObject()["Checker"].toBool(true);
        ui.rtFloorCheck->setChecked(v);
        MathmodRef->rayTracerFloor = v;
    }

    // Lighting: shadows + soft-shadow radius.
    const QJsonObject lighting = rt["Lighting"].toObject();
    if (lighting["Shadows"].isBool())
    {
        const bool v = lighting["Shadows"].toBool();
        ui.rtShadowsCheck->setChecked(v); MathmodRef->rayTracerShadows = v;
    }
    if (lighting["SoftRadius"].isDouble())
    {
        const int v = clamp(int(lighting["SoftRadius"].toDouble() * 100 + 0.5), 0, 100);
        ui.rtSoftSlider->setValue(v); MathmodRef->rayTracerSoftShadows = v;
    }

    // Camera: depth of field aperture.
    if (rt["Camera"].toObject()["Aperture"].isDouble())
    {
        const int v = clamp(int(rt["Camera"].toObject()["Aperture"].toDouble() * 100 + 0.5), 0, 50);
        ui.rtApertureSlider->setValue(v); MathmodRef->rayTracerAperture = v;
    }

    // Atmosphere: fog density.
    const QJsonValue dens = rt["Atmosphere"].toObject()["Fog"].toObject()["Density"];
    if (dens.isDouble())
    {
        const int v = clamp(int(dens.toDouble() * 100 + 0.5), 0, 50);
        ui.rtFogSlider->setValue(v); MathmodRef->rayTracerFog = v;
    }

    // Ambient occlusion (the tab carries the radius only).
    if (rt["AmbientOcclusion"].toObject()["Radius"].isDouble())
    {
        const int v = clamp(int(rt["AmbientOcclusion"].toObject()["Radius"].toDouble() * 100 + 0.5), 0, 50);
        ui.rtAOSlider->setValue(v); MathmodRef->rayTracerAO = v;
    }
}

void DrawingOptions::on_rtGenerateButton_clicked()
{
    if (!MathmodRef)
        return;

    // ---- build the RayTrace object from the non-default UI settings ----
    QJsonObject root;
    QJsonObject glob;
    if (MathmodRef->rayTracerBatch != 128)
        glob["Batch"] = MathmodRef->rayTracerBatch;
    if (MathmodRef->rayTracerSamples != 2)
        glob["Samples"] = MathmodRef->rayTracerSamples;
    if (!glob.isEmpty())
        root["Global"] = glob;
    // Reflection: the full block when any reflection is enabled.
    if (MathmodRef->rayTracerReflMax > 0 || MathmodRef->rayTracerReflMin > 0
        || MathmodRef->rayTracerFresnel || MathmodRef->rayTracerMetallic)
    {
        QJsonObject refl;
        refl["Max"] = MathmodRef->rayTracerReflMax / 100.0;
        refl["Min"] = MathmodRef->rayTracerReflMin / 100.0;
        refl["Fresnel"] = MathmodRef->rayTracerFresnel;
        refl["Ior"] = MathmodRef->rayTracerIor / 100.0;
        refl["Falloff"] = MathmodRef->rayTracerFalloff / 10.0;
        refl["Metallic"] = MathmodRef->rayTracerMetallic;
        refl["Exponent"] = MathmodRef->rayTracerReflExp / 10.0;
        refl["Depth"] = MathmodRef->rayTracerReflDepth;
        root["Reflection"] = refl;
    }
    QJsonObject lighting;
    if (MathmodRef->rayTracerShadows)
        lighting["Shadows"] = true;
    if (MathmodRef->rayTracerSoftShadows > 0)
        lighting["SoftRadius"] = MathmodRef->rayTracerSoftShadows / 100.0;
    if (!lighting.isEmpty())
        root["Lighting"] = lighting;
    if (MathmodRef->rayTracerAperture > 0)
    {
        QJsonObject cam;
        cam["Aperture"] = MathmodRef->rayTracerAperture / 100.0;
        root["Camera"] = cam;
    }
    if (MathmodRef->rayTracerFog > 0)
    {
        QJsonObject fog;
        fog["Density"] = MathmodRef->rayTracerFog / 100.0;
        QJsonObject atmos;
        atmos["Fog"] = fog;
        root["Atmosphere"] = atmos;
    }
    if (MathmodRef->rayTracerAO > 0)
    {
        QJsonObject ao;
        ao["Radius"] = MathmodRef->rayTracerAO / 100.0;
        ao["Intensity"] = 1.0;
        ao["Samples"] = 8;
        root["AmbientOcclusion"] = ao;
    }
    // Checker floor and material preset (both are script-readable keys —
    // see MathMod::rayTraceCurrentModel).
    if (MathmodRef->rayTracerFloor)
        root["Floor"] = true;
    if (MathmodRef->rayTracerMaterialIndex >= 1 &&
        MathmodRef->rayTracerMaterialIndex <= MathmodRef->collection.JMaterials.size())
    {
        const QString matName = MathmodRef->collection.JMaterials[
                MathmodRef->rayTracerMaterialIndex - 1]
                .toObject()["Material"].toObject()["Name"].toString();
        if (!matName.isEmpty())
            root["Material"] = matName;
    }
    if (root.isEmpty())
    {
        // Everything at defaults: emit the object with its default batch so
        // the editor still has something to work with.
        glob["Batch"] = 128;
        root["Global"] = glob;
    }

    // ---- small editor dialog: Add to the script JSON / Apply (test) ----
    QDialog* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(tr("RayTrace script object"));
    dlg->resize(480, 360);
    QVBoxLayout* lay = new QVBoxLayout(dlg);
    QLabel* hint = new QLabel(dlg);
    hint->setWordWrap(true);
    hint->setText(tr("This object is stored under the \"RayTrace\" key of the "
                     "model script. <b>Add</b> writes it into the script JSON "
                     "shown in the viewer (run it normally afterwards); "
                     "<b>Apply</b> test-renders with it without saving "
                     "anything. Editing the text is allowed — the edited "
                     "content is used as-is."));
    lay->addWidget(hint);
    QPlainTextEdit* edit = new QPlainTextEdit(dlg);
    QFont mf = edit->font();
    mf.setStyleHint(QFont::TypeWriter);
    edit->setFont(mf);
    edit->setPlainText(QString::fromUtf8(
        QJsonDocument(root).toJson(QJsonDocument::Indented)));
    lay->addWidget(edit);
    QHBoxLayout* btns = new QHBoxLayout;
    QPushButton* addBtn = new QPushButton(tr("Add to script JSON"), dlg);
    QPushButton* applyBtn = new QPushButton(tr("Apply (test render)"), dlg);
    QPushButton* closeBtn = new QPushButton(tr("Close"), dlg);
    btns->addWidget(addBtn);
    btns->addWidget(applyBtn);
    btns->addWidget(closeBtn);
    lay->addLayout(btns);

    connect(addBtn, &QPushButton::clicked, this, [this, dlg, edit]()
    {
        QJsonParseError err;
        QString text = ui.ScriptEditor->toPlainText().trimmed();
        QJsonDocument cur = QJsonDocument::fromJson(text.toUtf8(), &err);
        if (err.error || !cur.isObject())
        {
            ShowErrorMessage(err, text);
            return;
        }
        QJsonParseError err2;
        QString gtext = edit->toPlainText();
        QJsonDocument gen = QJsonDocument::fromJson(gtext.toUtf8(), &err2);
        if (err2.error || !gen.isObject())
        {
            ShowErrorMessage(err2, gtext);
            return;
        }
        QJsonObject obj = cur.object();
        const QJsonObject g = gen.object();
        // Accept both the bare object and a {"RayTrace": {...}} wrapper.
        obj["RayTrace"] = g.contains("RayTrace")
                        ? g.value("RayTrace").toObject() : g;
        ui.ScriptEditor->setPlainText(QString::fromUtf8(
            QJsonDocument(obj).toJson(QJsonDocument::Indented)));
    });
    connect(applyBtn, &QPushButton::clicked, this, [this, dlg, edit]()
    {
        // Base: the script JSON shown in the viewer (fallback: the stored
        // model). The RayTrace object is inserted/overridden in a COPY —
        // neither the editor text nor the stored model is modified.
        QJsonObject base;
        QJsonParseError err;
        QString text = ui.ScriptEditor->toPlainText().trimmed();
        QJsonDocument cur = QJsonDocument::fromJson(text.toUtf8(), &err);
        if (!err.error && cur.isObject())
            base = cur.object();
        else if (!MathmodRef->RootObjet.CurrentJsonObject.isEmpty())
            base = MathmodRef->RootObjet.CurrentJsonObject;
        else
        {
            ShowErrorMessage(err, text);
            return;
        }
        QJsonParseError err2;
        QString gtext = edit->toPlainText();
        QJsonDocument gen = QJsonDocument::fromJson(gtext.toUtf8(), &err2);
        if (err2.error || !gen.isObject())
        {
            ShowErrorMessage(err2, gtext);
            return;
        }
        const QJsonObject g = gen.object();
        base["RayTrace"] = g.contains("RayTrace")
                         ? g.value("RayTrace").toObject() : g;
        dlg->close();
        MathmodRef->rayTraceCurrentModel(&base);
    });
    connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::close);
    dlg->show();
}

void DrawingOptions::UpdateScriptEditorAndTreeObject()
{
    // A new model was (re)rendered: drop any previous compound selection so
    // the viewer does not keep highlighting a component of the previous mesh.
    MathmodRef->setSelectedComponent(UINT_MAX);
    // Pull the script's "RayTrace" object (when present) into the
    // Appearance -> Ray Tracer tab so the widgets show what will render.
    syncRayTracerTabFromScript();
    // Update the current Tree Object:
    if (ShowCurrentObjectTree)
        UpdateTreeObject();
    // Update the "Script Edit" page
    ui.ScriptEditor->setText(MathmodRef->RootObjet.CurrentTreestruct.text.replace("\"\n", "\"").replace("[\n", "[").replace("[           ", "[").replace("        ]", "]"));
    // Update the "Model Details" page
    if (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray())
    {
        ui.parisocomboBox->clear();
        if (MathmodRef->RootObjet.CurrentParisoTreestruct.size() > 0)
        {
            for (uint i = 0; i < MathmodRef->RootObjet.CurrentParisoTreestruct.size();i++)
                ui.parisocomboBox->insertItem(i, MathmodRef->RootObjet.CurrentParisoTreestruct[i].name[0]);
            if (MathmodRef->RootObjet.CurrentParisoTreestruct[0].fxyz.size() != 0)
                UpdateIsoModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[0]);
            else if (MathmodRef->RootObjet.CurrentParisoTreestruct[0].fw.size() != 0)
                UpdatePar4DModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[0]);
            else if (MathmodRef->RootObjet.CurrentParisoTreestruct[0].fx.size() != 0)
                UpdatePar3DModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[0]);
        }
    }
    else if (MathmodRef->RootObjet.CurrentJsonObject["Iso3D"].isObject())
    {
        UpdateIsoModelDetailsPage(MathmodRef->RootObjet.CurrentTreestruct);
    }
    else if (MathmodRef->RootObjet.CurrentJsonObject["Param3D"].isObject() ||
             MathmodRef->RootObjet.CurrentJsonObject["Param3D_C"].isObject())
        UpdatePar3DModelDetailsPage(MathmodRef->RootObjet.CurrentTreestruct);
    else if (MathmodRef->RootObjet.CurrentJsonObject["Param4D"].isObject() ||
             MathmodRef->RootObjet.CurrentJsonObject["Param4D_C"].isObject())
        UpdatePar4DModelDetailsPage(MathmodRef->RootObjet.CurrentTreestruct);
    else
        ui.stackedProperties->setCurrentIndex(0);
}

void DrawingOptions::HideSliders()
{
    ui.groupBox_9->hide();
    ui.groupBox_10->hide();
    ui.groupBox_11->hide();
    ui.groupBox_12->hide();
    ui.groupBox_13->hide();
    ui.groupBox_14->hide();
    ui.groupBox_15->hide();
    ui.groupBox_16->hide();
    ui.groupBox_17->hide();
    ui.groupBox_18->hide();
    ui.groupBox_19->hide();
    ui.groupBox_20->hide();
    ui.groupBox_21->hide();
    ui.groupBox_22->hide();
    ui.groupBox_23->hide();
    ui.groupBox_24->hide();
    ui.groupBox_25->hide();
    ui.groupBox_26->hide();
    ui.groupBox_27->hide();
    ui.groupBox_28->hide();
    ui.PredefinedSets->clear();
    ui.PredefinedSets->addItem(tr("Predefined Sets"));
    ui.ParametersList->clear();
    ui.ParametersList->addItem(tr("Parameters List"));
    sliderconf.ui.ParametersComboBox->clear();
    sliderconf.ui.ParametersComboBox->addItem(tr("Parameters List"));
}
void DrawingOptions::ObjArrayToString(QJsonArray &lst, QString &str)
{
    str = "";
    for (int j = 0; j < lst.size() - 1; j++)
        str += lst[j].toString() + ";";
    if (lst.size() >= 1)
        str += lst[lst.size() - 1].toString();
    str.replace("\n", "");
    str.replace("\t", "");
    str.replace(" ", "");
}
void DrawingOptions::ObjArrayToInternalFunctEnum(QJsonArray &lst, std::vector<InternalFuncDefinition> &strFunct)
{
    std::string str;
    uint size = InternalFunctions.size();
    uint lstsize =lst.size();
    strFunct.clear();

    if(lst.size()>0)
    {
        if((lst[0].toString().replace("\n", "").replace("\n", "").replace(" ", "").toStdString()) == "All")
        {
            for(uint i=0; i<size; i++)
            {
                strFunct.push_back(InternalFunctions[i]);
            }
        }
        else
        {
            for (uint j = 0; j < lstsize; j++)
            {
                str=lst[j].toString().replace("\n", "").replace("\n", "").replace(" ", "").toStdString();
                for(uint i=0; i<size; i++)
                {
                    if(str == InternalFunctions[i].name)
                    {
                        strFunct.push_back(InternalFunctions[i]);
                        i=size;
                    }
                }
            }
        }
    }
}
void DrawingOptions::ShowSliders(const QJsonObject &Jobj)
{
    QString result;
    QJsonArray lst;
    QJsonObject QObj;
    clear_slider();
    MathmodRef->IsoObjet->masterthread->Nb_Sliders = 0;
    MathmodRef->ParObjet->masterthread->Nb_Sliders = 0;
    if (Jobj["Sliders"].isObject())
    {
        // Hide all sliders
        HideSliders();
        QObj = Jobj["Sliders"].toObject();
        // Min
        lst = QObj["Min"].toArray();
        ObjArrayToString(lst, result);
        qlstmin = result.split(";", Qt::SkipEmptyParts);
        // Max
        lst = QObj["Max"].toArray();
        ObjArrayToString(lst, result);
        qlstmax = result.split(";",Qt::SkipEmptyParts);
        // Position
        lst = QObj["Position"].toArray();
        ObjArrayToString(lst, result);
        qlstPos = result.split(";",Qt::SkipEmptyParts);
        for (int i = 0; i < qlstPos.size(); ++i)
        {
            MathmodRef->IsoObjet->masterthread->SliderValues.push_back(
                qlstPos.at(i).toDouble());
            MathmodRef->ParObjet->masterthread->SliderValues.push_back(
                qlstPos.at(i).toDouble());
        }
        // Name
        lst = QObj["Name"].toArray();
        ObjArrayToString(lst, result);
        qlstnames = result.split(";",Qt::SkipEmptyParts);
        for (int i = 0; i < qlstnames.size(); ++i)
        {
            MathmodRef->IsoObjet->masterthread->SliderNames.push_back(
                qlstnames.at(i).toStdString());
            MathmodRef->ParObjet->masterthread->SliderNames.push_back(
                qlstnames.at(i).toStdString());
        }
        MathmodRef->IsoObjet->masterthread->Nb_Sliders =
            uint(qlstnames.size());
        MathmodRef->ParObjet->masterthread->Nb_Sliders =
            uint(qlstnames.size());
        ui.ParametersList->clear();
        ui.ParametersList->addItem(tr("Parameters List") + "  (" +
                                   QString::number(qlstnames.size()) + ")");
        ui.ParametersList->addItems(qlstnames);
        sliderconf.ui.ParametersComboBox->clear();
        sliderconf.ui.ParametersComboBox->addItem(
            "Parameters List  (" + QString::number(qlstnames.size()) + ")");
        sliderconf.ui.ParametersComboBox->addItems(qlstnames);
        // Step
        lst = QObj["Step"].toArray();
        ObjArrayToString(lst, result);
        qlstStep = result.split(";",Qt::SkipEmptyParts);
        QStringList qlist;
        if (qlstPos.size() >= qlstnames.size())
        {
            ui.PredefinedSets->clear();
            int NbSets = (qlstPos.size() == 0 || qlstnames.size() == 0)
                         ? 0
                         : qlstPos.size() / qlstnames.size();
            qlist += "Predefined Sets (" + QString::number(NbSets) + ")";
            if (QObj["SetNames"].isArray() &&
                    (lst = QObj["SetNames"].toArray()).size())
            {
                ObjArrayToString(lst, result);
                qlist += result.split(";",Qt::SkipEmptyParts);
            }
            else
            {
                for (int i = 1; i < NbSets + 1; i++)
                {
                    qlist += "Set_" + QString::number(i);
                }
            }
            ui.PredefinedSets->addItems(qlist);
        }
        for (int sl = 0; sl < 20; sl++)
        {
            if (qlstnames.size() >= (sl + 1))
            {
                (SliderArray[sl].SliderScrollBar)->blockSignals(true);
                (SliderArray[sl].SliderScrollBar)->setMaximum(qlstmax.at(sl).toInt());
                (SliderArray[sl].SliderScrollBar)->setMinimum(qlstmin.at(sl).toInt());
                (SliderArray[sl].SliderScrollBar)
                ->setSingleStep(qlstStep.at(sl).toInt());
                (SliderArray[sl].SliderScrollBar)->setPageStep(qlstStep.at(sl).toInt());
                (SliderArray[sl].SliderScrollBar)
                ->setSliderPosition(qlstPos.at(sl).toInt());
                (SliderArray[sl].SliderLabel)
                ->setText(qlstnames.at(sl) + " = " + qlstPos.at(sl) + "(" +
                          qlstStep.at(sl) + ")");
                (SliderArray[sl].SliderLabelMin)->setText(qlstmin.at(sl));
                (SliderArray[sl].SliderLabelMax)->setText(qlstmax.at(sl));
                (SliderArray[sl].SliderScrollBar)->blockSignals(false);
                (SliderArray[sl].SliderGroupeBox)->show();
            }
        }
    }
    else
    {
        HideSliders();
    }
}
void DrawingOptions::DrawJsonModel(const QJsonObject &Jobj, int textureIndex,
                                   bool Inspect)
{
    if (!MathmodRef->ParObjet->isRunning() &&
            !MathmodRef->IsoObjet->isRunning())
    {
        if (Inspect & !VerifiedJsonModel(mmToJson(Jobj), Inspect))
            return;
        ShowJsonModel(Jobj, textureIndex);
        UpdateScriptEditorAndTreeObject();
    }
}

QString DrawingOptions::MandatoryParFieldToQString(const MandatoryParField &idx)
{
    QString arg = "";
    switch (idx)
    {
    case PAR_FX:
        arg = "Fx";
        break;
    case PAR_FY:
        arg = "Fy";
        break;
    case PAR_FZ:
        arg = "Fz";
        break;
    case PAR_FW:
        arg = "Fw";
        break;
    case PAR_UMAX:
        arg = "Umax";
        break;
    case PAR_UMIN:
        arg = "Umin";
        break;
    case PAR_VMAX:
        arg = "Vmax";
        break;
    case PAR_VMIN:
        arg = "Vmin";
        break;
    case PAR_NAME:
        arg = "Name";
        break;
    case PAR_COMP:
        arg = "Component";
        break;
    }
    return(arg);
}

QString DrawingOptions::MandatoryIsoFieldToQString(const MandatoryIsoField &idx)
{
    QString arg = "";
    switch (idx)
    {
    case ISO_FXYZ:
        arg = "Fxyz";
        break;
    case ISO_XMAX:
        arg = "Xmax";
        break;
    case ISO_YMAX:
        arg = "Ymax";
        break;
    case ISO_ZMAX:
        arg = "Zmax";
        break;
    case ISO_XMIN:
        arg = "Xmin";
        break;
    case ISO_YMIN:
        arg = "Ymin";
        break;
    case ISO_ZMIN:
        arg = "Zmin";
        break;
    case ISO_NAME:
        arg = "Name";
        break;
    case ISO_COMP:
        arg = "Component";
        break;
    }
    return(arg);
}

bool DrawingOptions::VerifyIsoFieldEmptySpace(const nlohmann::json &QObj, const MandatoryIsoField &idx)
{
    const std::string arg = MandatoryIsoFieldToQString(idx).toStdString();
    const nlohmann::json arr = jarr(QObj, arg);
    if(arr.empty())
        return false;
    for(size_t i=0; i<arr.size(); i++)
    {
        std::string s = arr[i].is_string() ? arr[i].get<std::string>() : std::string();
        std::string t;
        for(char c : s) if(c != ' ') t += c;
        if(t.empty())
            return false;
    }
    return true;
}

bool DrawingOptions::VerifyParFieldEmptySpace(const nlohmann::json &QObj, const MandatoryParField &idx)
{
    const std::string arg = MandatoryParFieldToQString(idx).toStdString();
    const nlohmann::json arr = jarr(QObj, arg);
    if(arr.empty())
        return false;
    for(size_t i=0; i<arr.size(); i++)
    {
        std::string s = arr[i].is_string() ? arr[i].get<std::string>() : std::string();
        std::string t;
        for(char c : s) if(c != ' ') t += c;
        if(t.empty())
            return false;
    }
    return true;
}

bool DrawingOptions::VerifyParEmptySpace(const nlohmann::json& QObj, bool T4D)
{
    for (std::vector<MandatoryParField>::const_iterator it =
                MandParFields.begin();
            it != MandParFields.end(); ++it)
    {
        MandatoryParField Opt = *it;
        if((Opt!= PAR_FW) || (Opt== PAR_FW && T4D))
        {
          if(!VerifyParFieldEmptySpace(QObj, Opt))
            return false;
        }
    }
    return true;
}

bool DrawingOptions::VerifyIsoEmptySpace(const nlohmann::json& QObj)
{
    for (std::vector<MandatoryIsoField>::const_iterator it =
                MandIsoFields.begin();
            it != MandIsoFields.end(); ++it)
    {
        MandatoryIsoField Opt = *it;
        if(!VerifyIsoFieldEmptySpace(QObj, Opt))
            return false;
    }
    return true;
}

bool DrawingOptions::VerifiedIsoJsonModel(const nlohmann::json &QObj)
{
    nlohmann::json lst;
    int NbFxyz;
    if (!VerifyIsoEmptySpace(QObj))
    {
        scriptErrorType = EMPTY_MANDATORY_FIELD;
        ErrorMsg();
        return false;
    }
    // Fxyz
    NbFxyz = int(jarr(QObj, "Fxyz").size());
    if (int(jarr(QObj, "Xmax").size()) != NbFxyz)
    {
        scriptErrorType = XMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Ymax").size()) != NbFxyz)
    {
        scriptErrorType = YMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Zmax").size()) != NbFxyz)
    {
        scriptErrorType = ZMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Xmin").size()) != NbFxyz)
    {
        scriptErrorType = XMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Ymin").size()) != NbFxyz)
    {
        scriptErrorType = YMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Zmin").size()) != NbFxyz)
    {
        scriptErrorType = ZMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Component").size()) != NbFxyz)
    {
        scriptErrorType = COMPONENT_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    lst = jarr(QObj, "Grid");
    if(lst.size() > 0)
    {
        if(int(lst.size()) != NbFxyz)
        {
            scriptErrorType = GRID_NBCOMPONENT_MISMATCH;
            ErrorMsg();
            return false;
        }
        for(int i=0; i<int(lst.size()); i++)
        {
            int val=0;
            if(!jvalInt(lst[size_t(i)], val) || val<0)
            {
                scriptErrorType = INVALID_GRID_VALUE;
                ErrorMsg();
                return false;
            }
        }
    }
    // variables
    lst = jarr(QObj, "Vect");
    if (lst.size() > 1)
    {
        scriptErrorType = VECT_DIMENSION_ERROR;
        ErrorMsg();
        return false;
    }
    if (lst.size() > 0)
    {
        for (int i = 0; i < int(lst.size()); i++)
        {
            unsigned v = 0; jvalUInt(lst[size_t(i)], v);
            if (v >= uint(Parameters->IsoMaxGrid))
            {
                scriptErrorType = GRID_SUPERIOR_TO_GRIDMAX;
                ErrorMsg();
                return false;
            }
        }
    }
    if ((jarr(QObj, "Cnd").size() > 0) &&
            (int(jarr(QObj, "Cnd").size()) != NbFxyz))
    {
        scriptErrorType = CND_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    return true;
}

bool DrawingOptions::VerifiedParJsonModel(const nlohmann::json &QObj, bool T4D)
{
    nlohmann::json lst;
    int NbFx;
    if (!VerifyParEmptySpace(QObj, T4D))
    {
        scriptErrorType = EMPTY_MANDATORY_FIELD;
        ErrorMsg();
        return false;
    }
    // Fx
    NbFx = int(jarr(QObj, "Fx").size());
    // Fy
    if (int(jarr(QObj, "Fy").size()) != NbFx)
    {
        scriptErrorType = FY_FX_MISMATCH;
        ErrorMsg();
        return false;
    }
    // Fz
    if (int(jarr(QObj, "Fz").size()) != NbFx)
    {
        scriptErrorType = FZ_FX_MISMATCH;
        ErrorMsg();
        return false;
    }
    if ((jarr(QObj, "Fw").size() != 0) &&
            (int(jarr(QObj, "Fw").size()) != NbFx))
    {
        scriptErrorType = FW_FX_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Umax").size()) != NbFx)
    {
        scriptErrorType = UMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Vmax").size()) != NbFx)
    {
        scriptErrorType = VMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if ((jarr(QObj, "Wmax").size() > 0) &&
            (int(jarr(QObj, "Wmax").size()) != NbFx))
    {
        scriptErrorType = WMAX_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Umin").size()) != NbFx)
    {
        scriptErrorType = UMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Vmin").size()) != NbFx)
    {
        scriptErrorType = VMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if ((jarr(QObj, "Wmin").size() > 0) &&
            (int(jarr(QObj, "Wmin").size()) != NbFx))
    {
        scriptErrorType = WMIN_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    if (int(jarr(QObj, "Component").size()) != NbFx)
    {
        scriptErrorType = COMPONENT_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    lst = jarr(QObj, "Grid");
    if(lst.size() > 0)
    {
        if(int(lst.size()) != 2 * NbFx)
        {
            scriptErrorType = GRID_NBCOMPONENT_MISMATCH;
            ErrorMsg();
            return false;
        }
        for(int i=0; i<int(lst.size()); i++)
        {
            int val=0;
            if(!jvalInt(lst[size_t(i)], val) || val<0)
            {
                scriptErrorType = INVALID_GRID_VALUE;
                ErrorMsg();
                return false;
            }
        }
    }
    lst = jarr(QObj, "Vect");
    if (lst.size() > 1)
    {
        scriptErrorType = VECT_DIMENSION_ERROR;
        ErrorMsg();
        return false;
    }
    if ((jarr(QObj, "Cnd").size() > 0) &&
            (int(jarr(QObj, "Cnd").size()) != NbFx))
    {
        scriptErrorType = CND_NBCOMPONENT_MISMATCH;
        ErrorMsg();
        return false;
    }
    return true;
}

bool DrawingOptions::VerifiedJsonModel(const nlohmann::json &Jobj, bool Inspect)
{
    nlohmann::json QObj;
    bool verif = false;
    bool T4D=false;
    if (!Inspect)
        return true;
    if (jget(Jobj, "Iso3D").is_object())
    {
        QObj = jget(Jobj, "Iso3D");
        verif = VerifiedIsoJsonModel(QObj);
        if (verif)
        {
            MathmodRef->LocalScene.componentsinfos.pariso = false;
            MathmodRef->LocalScene.componentsinfos.ParisoNbComponents =1;
            MathmodRef->LocalScene.componentsinfos.ParisoCurrentComponentIndex = 0;
        }
        return (verif);
    }
    if (jget(Jobj, "Param3D").is_object() || jget(Jobj, "Param3D_C").is_object() ||
        jget(Jobj, "Param4D").is_object() || jget(Jobj, "Param4D_C").is_object())
    {
        if(jget(Jobj, "Param3D").is_object())
            QObj = jget(Jobj, "Param3D");
        else if(jget(Jobj, "Param4D").is_object())
        {
                QObj = jget(Jobj, "Param4D");
                T4D = true;
        }
        else if(jget(Jobj, "Param3D_C").is_object())
                QObj = jget(Jobj, "Param3D_C");
        else if(jget(Jobj, "Param4D_C").is_object())
                QObj = jget(Jobj, "Param4D_C");
        MathmodRef->LocalScene.componentsinfos.ParisoNbComponents = 1;
        verif = VerifiedParJsonModel(QObj, T4D);
        if (verif)
        {
            MathmodRef->LocalScene.componentsinfos.pariso = false;
            MathmodRef->LocalScene.componentsinfos.ParisoNbComponents = 1;
            MathmodRef->LocalScene.componentsinfos.ParisoCurrentComponentIndex = 0;
        }
        return (verif);
    }
    if (jget(Jobj, "ParIso").is_array())
    {
        nlohmann::json listeObj = jarr(Jobj, "ParIso");
        nlohmann::json listeIsoObj = nlohmann::json::array();
        nlohmann::json listeParObj = nlohmann::json::array();
        for (size_t i = 0; i < listeObj.size(); i++)
            if (jget(listeObj[i], "Iso3D").is_object())
                listeIsoObj.push_back(jget(listeObj[i], "Iso3D"));
            else
                listeParObj.push_back(jget(listeObj[i], "Param3D"));
        MathmodRef->LocalScene.componentsinfos.pariso = true;
        MathmodRef->LocalScene.componentsinfos.ParisoNbComponents = int(listeIsoObj.size() + listeParObj.size());
        MathmodRef->LocalScene.componentsinfos.ParisoCurrentComponentIndex = 0;
        for (size_t i = 0; i < listeIsoObj.size(); i++)
            if (!VerifiedIsoJsonModel(listeIsoObj[i]))
                return (false);
        for (size_t i = 0; i < listeParObj.size(); i++)
            if (!VerifiedParJsonModel(listeParObj[i]))
                return (false);
    }
    return true;
}

void DrawingOptions::LoadTexture(const QJsonObject &QObj,
                                 const ModelType &opt)
{
    QString noise1 = QObj["Noise"].toString();
    QJsonArray lst = QObj["Colors"].toArray();
    bool hsv=false;
    noise1.replace("\n", "");
    noise1.replace("\t", "");
    noise1.replace(" ", "");
    QString result;
    ObjArrayToString(lst, result);

    if (opt == ISO_TYPE)
    {
        MathmodRef->IsoObjet->masterthread->RGBT_STR = result.toStdString();
        MathmodRef->IsoObjet->masterthread->NOISE_STR = noise1.toStdString();
        MathmodRef->IsoObjet->masterthread->RgbtSize = uint(lst.size());
    }
    else if (opt == PAR_TYPE || opt == PAR_4D_TYPE)
    {
        MathmodRef->ParObjet->masterthread->RGBT_STR = result.toStdString();
        MathmodRef->ParObjet->masterthread->NOISE_STR = noise1.toStdString();
        MathmodRef->ParObjet->masterthread->RgbtSize = uint(lst.size());
    }
    if((hsv=result.contains("H=")))
        MathmodRef->LocalScene.componentsinfos.hsv.push_back(hsv);
    MathmodRef->RootObjet.CurrentTreestruct.Noise = noise1;
    MathmodRef->RootObjet.CurrentTreestruct.RGBT = result.split(";",Qt::SkipEmptyParts);
}

void DrawingOptions::LoadPigment(const QJsonObject &QObj,
                                 const ModelType &opt)
{
    QString noise = "";
    QJsonArray tmp;
    bool hsv=false;
    QString strtmp = QObj["Gradient"].toString();
    noise = QObj["Noise"].toString();
    QJsonArray lst = QObj["Colors"].toArray();
    QString result = "";
    int VRgbtSize = 0;
    for (int j = 0; j < lst.size(); j++)
    {
        tmp = (lst[j].toObject())["Color"].toObject()["Vrgba"].toArray();
        for (int k = 0; k < tmp.count(); k++)
        {
            result += tmp[k].toString() + ";";
            VRgbtSize++;
        }
    }
    strtmp.replace("\n", "");
    strtmp.replace("\t", "");
    strtmp.replace(" ", "");
    noise.replace("\n", "");
    noise.replace("\t", "");
    noise.replace(" ", "");
    result.replace("\n", "");
    result.replace("\t", "");
    result.replace(" ", "");
    if (opt == ISO_TYPE)
    {
        MathmodRef->IsoObjet->masterthread->GRADIENT_STR = strtmp.toStdString();
        MathmodRef->IsoObjet->masterthread->VRGBT_STR = result.toStdString();
        MathmodRef->IsoObjet->masterthread->NOISE_STR = noise.toStdString();
        MathmodRef->IsoObjet->masterthread->VRgbtSize = uint(VRgbtSize);
    }
    else if (opt == PAR_TYPE || opt == PAR_4D_TYPE)
    {
        MathmodRef->ParObjet->masterthread->GRADIENT_STR = strtmp.toStdString();
        MathmodRef->ParObjet->masterthread->VRGBT_STR = result.toStdString();
        MathmodRef->ParObjet->masterthread->NOISE_STR = noise.toStdString();
        MathmodRef->ParObjet->masterthread->VRgbtSize = uint(VRgbtSize);
    }
    if((hsv=result.contains("H=")))
        MathmodRef->LocalScene.componentsinfos.hsv.push_back(hsv);
    MathmodRef->RootObjet.CurrentTreestruct.Noise = noise;
    MathmodRef->RootObjet.CurrentTreestruct.VRGBT =
        result.split(";",Qt::SkipEmptyParts);
}

void DrawingOptions::ShowJsonModel(const QJsonObject &Jobj, int textureIndex)
{
    QJsonObject QObj, QIso, QPar;
    QJsonObject QTextureObj, QPigmentObj;
    bool loadtext, loadpigm;
    QJsonDocument document;
    if (textureIndex != -1)
    {
        if (textureIndex < 1000)
            QTextureObj = MathmodRef->collection.JTextures[textureIndex]
                          .toObject()["Texture"]
                          .toObject();
        else
            QPigmentObj = MathmodRef->collection.JPigments[textureIndex - 1000]
                          .toObject()["Pigment"]
                          .toObject();
    }
    else
    {
        if (Jobj["Texture"].isObject())
            QTextureObj = Jobj["Texture"].toObject();

        if (Jobj["Pigment"].isObject())
            QPigmentObj = Jobj["Pigment"].toObject();
    }

    ShowSliders(Jobj);
    updateCurrentTreestruct();
    MathmodRef->LocalScene.componentsinfos.ParisoCondition.clear();
    MathmodRef->LocalScene.componentsinfos.hsv.clear();
    MathmodRef->ParObjet->masterthread->param3d_C=
            MathmodRef->ParObjet->masterthread->param4D=
            MathmodRef->ParObjet->param4D=
            MathmodRef->ParObjet->masterthread->param4d_C=false;
    if (Jobj["ParIso"].isArray())
    {
        QJsonArray listeObj = Jobj["ParIso"].toArray();
        QJsonArray listeIsoObj;
        QJsonArray listeParObj;
        for (int i = 0; i < listeObj.size(); i++)
            if ((listeObj[i].toObject())["Iso3D"].isObject())
                listeIsoObj.append(listeObj[i].toObject());
            else
                listeParObj.append(listeObj[i].toObject());
        // Right now, we only support pariso object with 1 Iso3D and 1 Param3D objects.
        if (listeParObj.size() > 0)
            QPar = listeParObj[0].toObject();
        if (listeIsoObj.size() > 0)
            QIso = listeIsoObj[0].toObject();
        if (QPar["Texture"].isObject())
        {
            QTextureObj = QPar["Texture"].toObject();
        }
        if (QPar["Pigment"].isObject())
            QPigmentObj = QPar["Pigment"].toObject();
        // Colors
        loadtext = MathmodRef->ParObjet->masterthread->rgbtnotnull =
                       (QPar["Texture"].isObject() ||
                        ((textureIndex < 1000) && (textureIndex != -1)));
        // Pigment
        loadpigm = MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                       (QPar["Pigment"].isObject() ||
                ((textureIndex != -1) && (textureIndex > 999)));

        LoadMandatoryAndOptionnalFields(QPar["Param3D"].toObject(), PAR_TYPE,
                                        loadtext, QTextureObj, loadpigm,
                                        QPigmentObj);
        // Save this Current Parametric Tree struct
        MathmodRef->RootObjet.CurrentParisoTreestruct.push_back(
            MathmodRef->RootObjet.CurrentTreestruct);
        if (QIso["Texture"].isObject())
            QTextureObj = QIso["Texture"].toObject();
        if (QIso["Pigment"].isObject())
            QPigmentObj = QIso["Pigment"].toObject();
        // Colors
        loadtext = MathmodRef->IsoObjet->masterthread->rgbtnotnull =
                       (QIso["Texture"].isObject() ||
                        ((textureIndex < 1000) && (textureIndex != -1)));
        // Pigment
        loadpigm = MathmodRef->IsoObjet->masterthread->vrgbtnotnull =
                       (QIso["Pigment"].isObject() ||
                ((textureIndex != -1) && (textureIndex > 999)));

        LoadMandatoryAndOptionnalFields(QIso["Iso3D"].toObject(), ISO_TYPE,
                                        loadtext, QTextureObj, loadpigm,
                                        QPigmentObj);
        // Save this Current Isosurface Tree struct
        MathmodRef->RootObjet.CurrentParisoTreestruct.push_back(
            MathmodRef->RootObjet.CurrentTreestruct);
        document.setObject(Jobj);
        MathmodRef->RootObjet.CurrentTreestruct.text = QString(document.toJson());
        // Update the current pariso struct
        MathmodRef->RootObjet.CurrentJsonObject = Jobj;
        loadOperations(Jobj);
        CurrentFormulaType = 2;
        /// process the new surface
        if (textureIndex == -1)
        {
            MathmodRef->LocalScene.componentsinfos.pariso = true;
            MathmodRef->ParisoObjectProcess();
        }
        ui.parisogroupbox->show();
    }
    else
    {
        ui.parisogroupbox->hide();
        MathmodRef->LocalScene.componentsinfos.pariso = false;
        if (Jobj["Iso3D"].isObject())
        {
            QObj = Jobj["Iso3D"].toObject();

            // Colors
            loadtext = MathmodRef->IsoObjet->masterthread->rgbtnotnull =
                           (Jobj["Texture"].isObject() ||
                            ((textureIndex < 1000) && (textureIndex != -1)));
            // Pigment
            loadpigm = MathmodRef->IsoObjet->masterthread->vrgbtnotnull =
                           (Jobj["Pigment"].isObject() ||
                    ((textureIndex != -1) && (textureIndex > 999)));

            LoadMandatoryAndOptionnalFields(QObj, ISO_TYPE, loadtext, QTextureObj,
                                            loadpigm, QPigmentObj);
            QJsonObject Jobjtmp = Jobj;
            // Some keys cleaning..
            Jobjtmp.remove("ParIso");
            Jobjtmp.remove("Param3D");Jobjtmp.remove("Param3D_C");
            Jobjtmp.remove("Param4D");Jobjtmp.remove("Param4D_C");
            document.setObject(Jobjtmp);
            MathmodRef->RootObjet.CurrentTreestruct.text = QString(document.toJson());
            // Update the current parametric struct
            MathmodRef->RootObjet.CurrentJsonObject = Jobjtmp;
            loadOperations(Jobjtmp);
            CurrentFormulaType = 2;
            /// process the new surface
            if (textureIndex == -1)
            {
                if (MathmodRef->RootObjet.CurrentTreestruct.fxyz.count() > 0)
                    MathmodRef->ProcessNewIsoSurface();
            }
            else
            {
                QJsonArray lst={"All"};
                MathmodRef->IsoObjet->masterthread->ImportedInternalFunctions.clear();
                ObjArrayToInternalFunctEnum(lst, (MathmodRef->IsoObjet->masterthread->ImportedInternalFunctions));
                int result = MathmodRef->ParseIso();  ///?
                if (result == -1)
                    return;
                textureIndex < 1000
                ? MathmodRef->CalculateTexturePoints(1)
                : MathmodRef->CalculatePigmentPoints(1);
                MathmodRef->LocalScene.componentsinfos.Interleave=true;
                MathmodRef->update();
            }
        }
        else if (Jobj["Param3D"].isObject() || (MathmodRef->ParObjet->masterthread->param3d_C=Jobj["Param3D_C"].isObject()))
        {
            if(Jobj["Param3D"].isObject())
                QObj = Jobj["Param3D"].toObject();
            else
                QObj = Jobj["Param3D_C"].toObject();
            // Colors
            loadtext = MathmodRef->ParObjet->masterthread->rgbtnotnull =
                           (Jobj["Texture"].isObject() ||
                            ((textureIndex < 1000) && (textureIndex != -1)));

            // Pigment
            loadpigm = MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                           (Jobj["Pigment"].isObject() ||
                    ((textureIndex != -1) && (textureIndex > 999)));

            LoadMandatoryAndOptionnalFields(QObj, PAR_TYPE, loadtext, QTextureObj,
                                            loadpigm, QPigmentObj);

            QJsonObject Jobjtmp = Jobj;
            // Some keys cleaning..
            if(Jobj["Param3D"].isObject())
                Jobjtmp.remove("Param3D_C");
            else
                Jobjtmp.remove("Param3D");
            Jobjtmp.remove("ParIso");
            Jobjtmp.remove("Iso3D");
            Jobjtmp.remove("Param4D");

            QJsonDocument document;
            document.setObject(Jobjtmp);
            MathmodRef->RootObjet.CurrentTreestruct.text = QString(document.toJson());

            MathmodRef->RootObjet.CurrentJsonObject = Jobjtmp;
            loadOperations(Jobjtmp);
            CurrentFormulaType = 1;
            /// process the new surface
            if (textureIndex == -1)
            {
                MathmodRef->ParametricSurfaceProcess(1);
            }
            else
            {
                QJsonArray lst={"All"};
                MathmodRef->ParObjet->masterthread->ImportedInternalFunctions.clear();
                ObjArrayToInternalFunctEnum(lst, (MathmodRef->ParObjet->masterthread->ImportedInternalFunctions));
                int result = MathmodRef->ParsePar();
                if (result == -1)
                    return;
                textureIndex < 1000
                ? MathmodRef->CalculateTexturePoints(0)
                : MathmodRef->CalculatePigmentPoints(0);
                MathmodRef->LocalScene.componentsinfos.Interleave=true;
                MathmodRef->update();
            }
        }
        else if ( (MathmodRef->ParObjet->masterthread->param4D=MathmodRef->ParObjet->param4D=Jobj["Param4D"].isObject())
                  || (MathmodRef->ParObjet->masterthread->param4d_C=Jobj["Param4D_C"].isObject()))
        {
            if (Jobj["Param4D"].isObject())
                QObj = Jobj["Param4D"].toObject();
            else
                QObj = Jobj["Param4D_C"].toObject();
            // Colors
            loadtext = MathmodRef->ParObjet->masterthread->rgbtnotnull =
                           (Jobj["Texture"].isObject() ||
                            ((textureIndex < 1000) && (textureIndex != -1)));
            // Pigment
            loadpigm = MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                           (Jobj["Pigment"].isObject() ||
                    ((textureIndex != -1) && (textureIndex > 1000)));
            LoadMandatoryAndOptionnalFields(QObj, PAR_4D_TYPE, loadtext, QTextureObj,
                                            loadpigm, QPigmentObj);
            QJsonObject Jobjtmp = Jobj;
            // Some keys cleaning..
            if (Jobj["Param4D"].isObject())
                Jobjtmp.remove("Param4D_C");
            else
                Jobjtmp.remove("Param4D");
            Jobjtmp.remove("Iso3D");
            Jobjtmp.remove("Param3D");
            Jobjtmp.remove("ParIso");

            QJsonDocument document;
            document.setObject(Jobjtmp);
            MathmodRef->RootObjet.CurrentTreestruct.text = QString(document.toJson());
            MathmodRef->RootObjet.CurrentJsonObject = Jobjtmp;
            loadOperations(Jobjtmp);
            CurrentFormulaType = 3;
            /// process the new surface
            if (textureIndex == -1)
            {
                MathmodRef->ParametricSurfaceProcess(3);
            }
            else
            {
                QJsonArray lst={"All"};
                MathmodRef->ParObjet->masterthread->ImportedInternalFunctions.clear();
                ObjArrayToInternalFunctEnum(lst, (MathmodRef->ParObjet->masterthread->ImportedInternalFunctions));
                int result = MathmodRef->ParsePar();
                if (result == -1)
                    return;
                textureIndex < 1000
                ? MathmodRef->CalculateTexturePoints(0)
                : MathmodRef->CalculatePigmentPoints(0);
                MathmodRef->LocalScene.componentsinfos.Interleave=true;
                MathmodRef->update();
            }
        }
    }
}

void DrawingOptions::updateCurrentTreestruct()
{
    // Initialize the current Object struct
    MathmodRef->RootObjet.CurrentTreestruct
    .fw = MathmodRef->RootObjet.CurrentTreestruct
    .fx = MathmodRef->RootObjet.CurrentTreestruct
    .fy = MathmodRef->RootObjet.CurrentTreestruct.fz =
    MathmodRef->RootObjet.CurrentTreestruct
    .Cnd = MathmodRef->RootObjet.CurrentTreestruct
    .RGBT = MathmodRef->RootObjet.CurrentTreestruct.Const =
    MathmodRef->RootObjet.CurrentTreestruct
    .Funct = MathmodRef->RootObjet.CurrentTreestruct.VRGBT =
    MathmodRef->RootObjet.CurrentTreestruct
    .Gradient = MathmodRef->RootObjet.CurrentTreestruct.fxyz =
    MathmodRef->RootObjet.CurrentTreestruct
    .umin = MathmodRef->RootObjet.CurrentTreestruct.umax =
    MathmodRef->RootObjet.CurrentTreestruct
    .vmin = MathmodRef->RootObjet.CurrentTreestruct.vmax =
    MathmodRef->RootObjet.CurrentTreestruct
    .xmin = MathmodRef->RootObjet.CurrentTreestruct
    .xmax = MathmodRef->RootObjet
    .CurrentTreestruct.ymin =
    MathmodRef->RootObjet.CurrentTreestruct.ymax =
    MathmodRef->RootObjet.CurrentTreestruct.zmin = MathmodRef->RootObjet
    .CurrentTreestruct.zmax = MathmodRef->RootObjet.CurrentTreestruct.tmin = MathmodRef->RootObjet
    .CurrentTreestruct.tmax = MathmodRef->RootObjet
    .CurrentTreestruct.name = MathmodRef->RootObjet
    .CurrentTreestruct.Component = MathmodRef->RootObjet
    .CurrentTreestruct.Grid = QStringList();
    MathmodRef->RootObjet.CurrentTreestruct.Noise =
        MathmodRef->RootObjet.CurrentTreestruct.text = "";
    MathmodRef->RootObjet.CurrentTreestruct.type = UNDEFINED_TYPE;
    // Initialize the current JSON Object
    MathmodRef->RootObjet.CurrentJsonObject = QJsonObject();
    // Initialize the Current Pariso Trees truct
    MathmodRef->RootObjet.CurrentParisoTreestruct.clear();
}

void DrawingOptions::MandatoryParFieldprocess(const QJsonObject &QObj,
        const MandatoryParField &idx,
        const ModelType &mod)
{
    // Batch mode: "Eval2": true -> Eval2(); default Eval4().
    mmpswitch::setBatchMode((QObj.contains("Eval2") && QObj["Eval2"].toBool())
        ? mmpswitch::BATCH_EVAL2 : mmpswitch::BATCH_EVAL4);

    QString result, arg = MandatoryParFieldToQString(idx);
    QJsonArray lst;

    lst = QObj[arg].toArray();
    ObjArrayToString(lst, result);
    switch (idx)
    {
    case PAR_FX:
        MathmodRef->ParObjet->masterthread->expression_X =
            result.toStdString();
        MathmodRef->ParObjet->masterthread->componentsNumber =
            uint(lst.size());
        MathmodRef->RootObjet.CurrentTreestruct.fx =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_FY:
        MathmodRef->ParObjet->masterthread->expression_Y =
            result.toStdString();
        MathmodRef->ParObjet->masterthread->expression_YSize =
            lst.size();
        MathmodRef->RootObjet.CurrentTreestruct.fy =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_FZ:
        MathmodRef->ParObjet->masterthread->expression_Z =
            result.toStdString();
        MathmodRef->ParObjet->masterthread->expression_ZSize =
            lst.size();
        MathmodRef->RootObjet.CurrentTreestruct.fz =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_FW:
        if (mod == PAR_4D_TYPE)
        {
            MathmodRef->ParObjet->masterthread->expression_W =
                result.toStdString();
            MathmodRef->RootObjet.CurrentTreestruct.fw =
                result.split(";",Qt::SkipEmptyParts);
        }
        break;
    case PAR_UMIN:
        MathmodRef->ParObjet->masterthread->inf_u =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.umin =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_UMAX:
        MathmodRef->ParObjet->masterthread->sup_u =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.umax =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_VMAX:
        MathmodRef->ParObjet->masterthread->sup_v =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.vmax =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_VMIN:
        MathmodRef->ParObjet->masterthread->inf_v =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.vmin =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_COMP:
        MathmodRef->RootObjet.CurrentTreestruct.Component =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case PAR_NAME:
        MathmodRef->RootObjet.CurrentTreestruct.name =
            result.split(";",Qt::SkipEmptyParts);
        break;
    }
}

void DrawingOptions::MandatoryIsoFieldprocess(const QJsonObject &QObj,
        const MandatoryIsoField &idx)
{
    // Batch mode: "Eval2": true -> Eval2(); default Eval4().
    mmpswitch::setBatchMode((QObj.contains("Eval2") && QObj["Eval2"].toBool())
        ? mmpswitch::BATCH_EVAL2 : mmpswitch::BATCH_EVAL4);

    QString result, arg = MandatoryIsoFieldToQString(idx);
    QJsonArray lst;

    lst = QObj[arg].toArray();
    ObjArrayToString(lst, result);
    switch (idx)
    {
    case ISO_FXYZ:
        MathmodRef->IsoObjet->masterthread->ImplicitFunction =
            result.toStdString();
        MathmodRef->IsoObjet->masterthread->componentsNumber =
            uint(lst.size());
        MathmodRef->RootObjet.CurrentTreestruct.fxyz =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_XMAX:
        MathmodRef->IsoObjet->masterthread->XlimitSup =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.xmax =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_YMAX:
        MathmodRef->IsoObjet->masterthread->YlimitSup =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.ymax =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_ZMAX:
        MathmodRef->IsoObjet->masterthread->ZlimitSup =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.zmax =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_XMIN:
        MathmodRef->IsoObjet->masterthread->XlimitInf =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.xmin =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_YMIN:
        MathmodRef->IsoObjet->masterthread->YlimitInf =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.ymin =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_ZMIN:
        MathmodRef->IsoObjet->masterthread->ZlimitInf =
            result.toStdString();
        MathmodRef->RootObjet.CurrentTreestruct.zmin =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_COMP:
        MathmodRef->RootObjet.CurrentTreestruct.Component =
            result.split(";",Qt::SkipEmptyParts);
        break;
    case ISO_NAME:
        MathmodRef->RootObjet.CurrentTreestruct.name =
            result.split(";",Qt::SkipEmptyParts);
        break;
    }
}

void DrawingOptions::OptionalIsoScriptFieldprocess(
    const QJsonObject &QObj, OptionnalIsoScriptFIELD idx)
{
    QString result, arg = "";
    QJsonArray lst;
    bool argnotnull = false;
    switch (idx)
    {
    case ISO_VECT:
        arg = "Vect";
        argnotnull = MathmodRef->IsoObjet->masterthread->vectnotnull =
                         QObj[arg].isArray();
        break;
    case ISO_GRID:
        arg = "Grid";
        argnotnull = MathmodRef->IsoObjet->masterthread->gridnotnull =
                         QObj[arg].isArray();
        break;
    case ISO_CND:
        arg = "Cnd";
        argnotnull = MathmodRef->IsoObjet->masterthread->cndnotnull =
                         QObj[arg].isArray();
        break;
    case ISO_CONST:
        arg = "Const";
        argnotnull = MathmodRef->IsoObjet->masterthread->constnotnull =
                         QObj[arg].isArray();
        break;
    case ISO_FUNCT:
        arg = "Funct";
        argnotnull = MathmodRef->IsoObjet->masterthread->functnotnull = QObj[arg].isArray();
        break;
    case ISO_IMPORTFUNCT:
        arg = "Import";
        argnotnull = MathmodRef->IsoObjet->masterthread->importnotnull =
                         QObj[arg].isArray();
        break;
    }
    if (argnotnull)
    {
        lst = QObj[arg].toArray();
        ObjArrayToString(lst, result);
    }
    switch (idx)
    {
    case ISO_VECT:
        if (argnotnull)
        {
            MathmodRef->IsoObjet->masterthread->vect.clear();
            for (int j = 0; j < lst.size(); j++)
                MathmodRef->IsoObjet->masterthread->vect.push_back(
                    (lst[j].toString()).toUInt());
            MathmodRef->IsoObjet->masterthread->Vect =
                result.toStdString();
            MathmodRef->RootObjet.CurrentTreestruct.Vect =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->IsoObjet->masterthread->Vect = "";
        }
        break;
    case ISO_GRID:
        if (argnotnull)
        {
            MathmodRef->IsoObjet->masterthread->grid.clear();
            for (int j = 0; j < lst.size(); j++)
                MathmodRef->IsoObjet->masterthread->grid.push_back(
                    (lst[j].toString()).toUInt());
            MathmodRef->IsoObjet->masterthread->Grid =
                result.toStdString();
            MathmodRef->RootObjet.CurrentTreestruct.Grid =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->IsoObjet->masterthread->Grid = "";
        }
        break;
    case ISO_CND:
        if (argnotnull)
        {
            MathmodRef->IsoObjet->masterthread->Condition = result.toStdString();
            for(int i=0; i<lst.size(); i++)
                MathmodRef->LocalScene.componentsinfos.ParisoCondition.push_back((lst[i].toString()).replace(" ", "")=="");
            MathmodRef->RootObjet.CurrentTreestruct.Cnd = result.split(";");
        }
        else
        {
            for(int i=0; i<lst.size(); i++)
                MathmodRef->LocalScene.componentsinfos.ParisoCondition.push_back(false);
            MathmodRef->IsoObjet->masterthread->Condition = "";
        }
        break;
    case ISO_FUNCT:
        if (argnotnull)
        {
            MathmodRef->IsoObjet->masterthread->Funct = result.toStdString();
            MathmodRef->IsoObjet->masterthread->FunctSize = uint(lst.size())+MathmodRef->IsoObjet->masterthread->componentsNumber;
            MathmodRef->RootObjet.CurrentTreestruct.Funct = result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->IsoObjet->masterthread->Funct = "";
            MathmodRef->IsoObjet->masterthread->FunctSize = 0;
        }
        break;
    case ISO_CONST:
        if (argnotnull)
        {
            MathmodRef->IsoObjet->masterthread->Const =
                result.toStdString();
            MathmodRef->IsoObjet->masterthread->ConstSize =
                uint(lst.size());
            MathmodRef->RootObjet.CurrentTreestruct.Const =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->IsoObjet->masterthread->Const = "";
            MathmodRef->IsoObjet->masterthread->ConstSize = 0;
        }
        break;
    case ISO_IMPORTFUNCT:
        if (argnotnull)
        {
            ObjArrayToInternalFunctEnum(lst, (MathmodRef->IsoObjet->masterthread->ImportedInternalFunctions));
        }
        else
        {
            MathmodRef->IsoObjet->masterthread->ImportedInternalFunctions.clear();
        }
        break;
    }
}
void DrawingOptions::OptionalParScriptFieldprocess(
    const QJsonObject &QObj, OptionnalParScriptFIELD idx)
{
    QString result, arg = "";
    QJsonArray lst;
    bool argnotnull = false;
    switch (idx)
    {
    case PAR_VECT:
        arg = "Vect";
        argnotnull = MathmodRef->ParObjet->masterthread->vectnotnull =
                         QObj[arg].isArray();
        break;
    case PAR_GRID:
        arg = "Grid";
        argnotnull = MathmodRef->ParObjet->masterthread->gridnotnull =
                         QObj[arg].isArray();
        break;
    case PAR_CONST:
        arg = "Const";
        argnotnull = MathmodRef->ParObjet->masterthread->constnotnull =
                         QObj[arg].isArray();
        break;
    case PAR_FUNCT:
        arg = "Funct";
        argnotnull = MathmodRef->ParObjet->masterthread->functnotnull =
                         QObj[arg].isArray();
        break;
    case PAR_CND:
        arg = "Cnd";
        argnotnull = MathmodRef->ParObjet->masterthread->cndnotnull =
                         QObj[arg].isArray();
        break;
    case PAR_IMPORTFUNCT:
        arg = "Import";
        argnotnull = MathmodRef->ParObjet->masterthread->importnotnull =
                         QObj[arg].isArray();
        break;
    }
    if (argnotnull)
    {
        lst = QObj[arg].toArray();
        ObjArrayToString(lst, result);
    }
    switch (idx)
    {
    case PAR_VECT:
        if (argnotnull)
        {
            MathmodRef->ParObjet->masterthread->vect.clear();
            for (int j = 0; j < lst.size(); j++)
                MathmodRef->ParObjet->masterthread->vect.push_back(
                    (lst[j].toString()).toUInt());
            MathmodRef->ParObjet->masterthread->Vect =
                result.toStdString();
            MathmodRef->RootObjet.CurrentTreestruct.Vect =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->ParObjet->masterthread->Vect = "";
        }
        break;
    case PAR_GRID:
        if (argnotnull)
        {
            MathmodRef->ParObjet->masterthread->grid.clear();
            for (int j = 0; j < lst.size(); j++)
                MathmodRef->ParObjet->masterthread->grid.push_back(
                    (lst[j].toString()).toUInt());
            MathmodRef->ParObjet->masterthread->Grid =
                result.toStdString();
            MathmodRef->RootObjet.CurrentTreestruct.Grid =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->ParObjet->masterthread->Grid = "";
        }
        break;
    case PAR_CND:
        if (argnotnull)
        {
            MathmodRef->ParObjet->masterthread->expression_CND = result.toStdString();
            for(int i=0; i<lst.size(); i++)
                MathmodRef->LocalScene.componentsinfos.ParisoCondition.push_back((lst[i].toString()).replace(" ", "") == "");
            MathmodRef->RootObjet.CurrentTreestruct.Cnd = result.split(";");
        }
        else
        {
            for(int i=0; i<lst.size(); i++)
                MathmodRef->LocalScene.componentsinfos.ParisoCondition.push_back(false);
            MathmodRef->ParObjet->masterthread->expression_CND = "";
        }
        break;
    case PAR_CONST:
        if (argnotnull)
        {
            MathmodRef->ParObjet->masterthread->Const = result.toStdString();
            MathmodRef->ParObjet->masterthread->ConstSize = uint(lst.size());
            MathmodRef->RootObjet.CurrentTreestruct.Const = result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->ParObjet->masterthread->Const = "";
            MathmodRef->ParObjet->masterthread->ConstSize = 0;
        }
        break;
    case PAR_FUNCT:
        if (argnotnull)
        {
            MathmodRef->ParObjet->masterthread->Funct =
                result.toStdString();
            MathmodRef->ParObjet->masterthread->FunctSize =
                uint(lst.size());
            MathmodRef->RootObjet.CurrentTreestruct.Funct =
                result.split(";",Qt::SkipEmptyParts);
        }
        else
        {
            MathmodRef->ParObjet->masterthread->Funct = "";
            MathmodRef->ParObjet->masterthread->FunctSize = 0;
        }
        break;
    case PAR_IMPORTFUNCT:
        if (argnotnull)
        {
            ObjArrayToInternalFunctEnum(lst, (MathmodRef->ParObjet->masterthread->ImportedInternalFunctions));
        }
        else
        {
            MathmodRef->ParObjet->masterthread->ImportedInternalFunctions.clear();
        }
        break;
    }
}

void DrawingOptions::BuildAllVect()
{
    const OptionnalIsoScriptFIELD optiso[] = {ISO_VECT, ISO_GRID, ISO_CND, ISO_CONST, ISO_FUNCT, ISO_IMPORTFUNCT};
    OptIsoFields = std::vector<OptionnalIsoScriptFIELD>(
                       optiso, optiso + sizeof(optiso) / sizeof(OptionnalIsoScriptFIELD));

    const OptionnalParScriptFIELD optpar[] = {PAR_VECT, PAR_GRID, PAR_CND, PAR_CONST,
                                              PAR_FUNCT, PAR_IMPORTFUNCT
                                             };
    OptParFields = std::vector<OptionnalParScriptFIELD>(
                       optpar, optpar + sizeof(optpar) / sizeof(OptionnalParScriptFIELD));
    const MandatoryIsoField maniso[] = {ISO_FXYZ, ISO_XMIN, ISO_XMAX,
                                        ISO_YMIN, ISO_YMAX, ISO_ZMIN,
                                        ISO_ZMAX, ISO_COMP, ISO_NAME
                                       };
    MandIsoFields = std::vector<MandatoryIsoField>(
                        maniso, maniso + sizeof(maniso) / sizeof(MandatoryIsoField));
    const MandatoryParField manpar[] = {PAR_FX,   PAR_FY,   PAR_FZ,   PAR_FW,
                                        PAR_UMIN, PAR_UMAX, PAR_VMIN, PAR_VMAX,
                                        PAR_COMP, PAR_NAME
                                       };
    MandParFields = std::vector<MandatoryParField>(
                        manpar, manpar + sizeof(manpar) / sizeof(MandatoryParField));
}

int DrawingOptions::JSON_choice_activated(const QString &arg1)
{
    QJsonArray array = JSONMathModels["MathModels"].toArray();
    QJsonObject QObj, QObj1;
    QJsonObject QTextureObj, QPigmentObj;
    bool loadtext, loadpigm;
    QMessageBox msgBox;
    updateCurrentTreestruct();
    MathmodRef->LocalScene.componentsinfos.ParisoCondition.clear();
    MathmodRef->LocalScene.componentsinfos.hsv.clear();
    MathmodRef->ParObjet->masterthread->param3d_C=
            MathmodRef->ParObjet->param4D=
            MathmodRef->ParObjet->masterthread->param4D=
            MathmodRef->ParObjet->masterthread->param4d_C=false;
    for (int i = 0; i < array.size(); i++)
    {
        if ((QObj1 = array[i].toObject())["ParIso"].isArray() &&
                (QObj1)["Name"].toString() == arg1)
        {
            if (!VerifiedJsonModel(mmToJson((array[i].toObject()))))
                return (0);
            ShowSliders(array[i].toObject());
            QJsonArray listeObj = QObj1["ParIso"].toArray();
            QJsonArray listeIsoObj;
            QJsonArray listeParObj;
            QJsonObject QPar, QIso;
            for (int i = 0; i < listeObj.size(); i++)
                if ((listeObj[i].toObject())["Iso3D"].isObject())
                    listeIsoObj.append(listeObj[i].toObject());
                else
                    listeParObj.append(listeObj[i].toObject());
            // Right now, we only support pariso object with 1 Iso3D and 1 Param3D objects.
            if (listeParObj.size() > 0)
                QPar = listeParObj[0].toObject();
            if (listeIsoObj.size() > 0)
                QIso = listeIsoObj[0].toObject();
            if (QPar["Texture"].isObject())
                QTextureObj = QPar["Texture"].toObject();
            if (QPar["Pigment"].isObject())
                QPigmentObj = QPar["Pigment"].toObject();
            // Colors
            loadtext = MathmodRef->ParObjet->masterthread->rgbtnotnull =
                           (QPar["Texture"].isObject());
            // Pigment
            loadpigm = MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                           (QPar["Pigment"].isObject());
            LoadMandatoryAndOptionnalFields(QPar["Param3D"].toObject(), PAR_TYPE,
                                            loadtext, QTextureObj, loadpigm,
                                            QPigmentObj);
            // Save this Current Parametric Tree struct
            MathmodRef->RootObjet.CurrentParisoTreestruct.push_back(
                MathmodRef->RootObjet.CurrentTreestruct);
            if (QIso["Texture"].isObject())
                QTextureObj = QIso["Texture"].toObject();
            if (QIso["Pigment"].isObject())
                QPigmentObj = QIso["Pigment"].toObject();
            // Colors
            loadtext = MathmodRef->IsoObjet->masterthread->rgbtnotnull =
                           (QIso["Texture"].isObject());
            // Pigment
            loadpigm = MathmodRef->IsoObjet->masterthread->vrgbtnotnull =
                           (QIso["Pigment"].isObject());
            LoadMandatoryAndOptionnalFields(QIso["Iso3D"].toObject(), ISO_TYPE,
                                            loadtext, QTextureObj, loadpigm,
                                            QPigmentObj);
            // Save this Current Isosurface Tree struct
            MathmodRef->RootObjet.CurrentParisoTreestruct.push_back(
                MathmodRef->RootObjet.CurrentTreestruct);
            QJsonDocument document;
            document.setObject(QObj1);
            MathmodRef->RootObjet.CurrentTreestruct.text = QString(document.toJson());
            // Update the current pariso struct
            MathmodRef->RootObjet.CurrentJsonObject = QObj1;
            loadOperations(QObj1);
            CurrentFormulaType = 2;
            /// process the new surface
            MathmodRef->LocalScene.componentsinfos.ParisoCurrentComponentIndex = 0;
            MathmodRef->LocalScene.componentsinfos.ParisoNbComponents =2;
            MathmodRef->LocalScene.componentsinfos.pariso = true;
            MathmodRef->ParisoObjectProcess();
            ui.parisogroupbox->show();
            return (1);
        }
        else
        {
            MathmodRef->LocalScene.componentsinfos.pariso = false;
            MathmodRef->LocalScene.componentsinfos.ParisoNbComponents = 1;
            MathmodRef->LocalScene.componentsinfos.ParisoCurrentComponentIndex = 0;
            ui.parisogroupbox->hide();
            if ((QObj1 = array[i].toObject())["Iso3D"].isObject() &&
                    (QObj = (array[i].toObject())["Iso3D"].toObject())["Name"]
                    .toArray()[0]
                    .toString() == arg1)
            {
                if (!VerifiedJsonModel(mmToJson((array[i].toObject()))))
                    return (0);
                ShowSliders(array[i].toObject());
                // Colors
                if ((loadtext = MathmodRef->IsoObjet->masterthread->rgbtnotnull = QObj1["Texture"].isObject()))
                    QTextureObj = QObj1["Texture"].toObject();
                // Pigment
                if ((loadpigm = MathmodRef->IsoObjet->masterthread->vrgbtnotnull = QObj1["Pigment"].isObject()))
                    QPigmentObj = QObj1["Pigment"].toObject();
                LoadMandatoryAndOptionnalFields(QObj, ISO_TYPE, loadtext, QTextureObj,
                                                loadpigm, QPigmentObj);
                QJsonDocument document;
                document.setObject(array[i].toObject());
                MathmodRef->RootObjet.CurrentTreestruct.text =
                    QString(document.toJson());
                // Update the current parametric struct
                MathmodRef->RootObjet.CurrentJsonObject = array[i].toObject();
                loadOperations(MathmodRef->RootObjet.CurrentJsonObject);

                CurrentFormulaType = 2;
                /// process the new surface
                MathmodRef->ProcessNewIsoSurface();
                return (2);
            }
            else if (((array[i].toObject())["Param3D"].isObject() &&
                     (QObj = (array[i].toObject())["Param3D"].toObject())["Name"]
                     .toArray()[0]
                     .toString() == arg1)  ||

                     ( (MathmodRef->ParObjet->masterthread->param3d_C =  (array[i].toObject())["Param3D_C"].isObject() ) &&
                     (QObj = (array[i].toObject())["Param3D_C"].toObject())["Name"]
                     .toArray()[0]
                     .toString() == arg1))
            {
                if (!VerifiedJsonModel(mmToJson((array[i].toObject()))))
                    return (0);
                ShowSliders(array[i].toObject());
                // Colors
                if ((loadtext =
                            MathmodRef->ParObjet->masterthread->rgbtnotnull =
                                QObj1["Texture"].isObject()))
                    QTextureObj = QObj1["Texture"].toObject();
                // Pigment
                if ((loadpigm =
                            MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                                QObj1["Pigment"].isObject()))
                    QPigmentObj = QObj1["Pigment"].toObject();
                LoadMandatoryAndOptionnalFields(QObj, PAR_TYPE, loadtext, QTextureObj,
                                                loadpigm, QPigmentObj);
                QJsonDocument document;
                document.setObject(array[i].toObject());
                MathmodRef->RootObjet.CurrentTreestruct.text =
                    QString(document.toJson());
                MathmodRef->RootObjet.CurrentJsonObject = array[i].toObject();
                loadOperations(MathmodRef->RootObjet.CurrentJsonObject);
                CurrentFormulaType = 1;
                /// process the new surface
                MathmodRef->ParametricSurfaceProcess(1);
                return (1);
            }
            else if (((( MathmodRef->ParObjet->masterthread->param4D = MathmodRef->ParObjet->param4D =  (array[i].toObject())["Param4D"].isObject())) &&
                     (QObj = (array[i].toObject())["Param4D"].toObject())["Name"]
                     .toArray()[0]
                     .toString() == arg1)  ||

                     ((MathmodRef->ParObjet->masterthread->param4d_C = (array[i].toObject())["Param4D_C"].isObject()) &&
                                          (QObj = (array[i].toObject())["Param4D_C"].toObject())["Name"]
                                          .toArray()[0]
                                          .toString() == arg1))
            {
                if (!VerifiedJsonModel(mmToJson((array[i].toObject()))))
                    return (0);
                ShowSliders(array[i].toObject());
                // Colors
                if ((loadtext =
                            MathmodRef->ParObjet->masterthread->rgbtnotnull =
                                QObj1["Texture"].isObject()))
                    QTextureObj = QObj1["Texture"].toObject();
                // Pigment
                if ((loadpigm =
                            MathmodRef->ParObjet->masterthread->vrgbtnotnull =
                                QObj1["Pigment"].isObject()))
                    QPigmentObj = QObj1["Pigment"].toObject();
                LoadMandatoryAndOptionnalFields(QObj, PAR_4D_TYPE, loadtext,
                                                QTextureObj, loadpigm, QPigmentObj);
                QJsonDocument document;
                document.setObject(array[i].toObject());
                MathmodRef->RootObjet.CurrentTreestruct.text =
                    QString(document.toJson());
                MathmodRef->RootObjet.CurrentJsonObject = array[i].toObject();
                loadOperations(MathmodRef->RootObjet.CurrentJsonObject);
                CurrentFormulaType = 3;
                /// process the new surface
                MathmodRef->ParametricSurfaceProcess(3);
                return (3);
            }
        }
    }
    return (0);
}

void DrawingOptions::LoadMandatoryAndOptionnalFields(
    const QJsonObject &qobj, const ModelType &mod, bool loadtext,
    const QJsonObject &QTextureObj, bool loadpigm,
    const QJsonObject &QPigmentObj)
{
    // We First deactivate the pariso flag
    MathmodRef->LocalScene.componentsinfos.pariso = false;
    MathmodRef->RootObjet.CurrentTreestruct.type = mod;
    switch (mod)
    {
    case PAR_TYPE:
        for (std::vector<MandatoryParField>::const_iterator it =
                    MandParFields.begin();
                it != MandParFields.end(); ++it)
        {
            MandatoryParField Opt = *it;
            MandatoryParFieldprocess(qobj, Opt);
        }

        for (std::vector<OptionnalParScriptFIELD>::const_iterator it =
                    OptParFields.begin();
                it != OptParFields.end(); ++it)
        {
            OptionnalParScriptFIELD Opt = *it;
            OptionalParScriptFieldprocess(qobj, Opt);
        }
        // Colors
        MathmodRef->ParObjet->masterthread->clearTextureInfos();
        break;
    case PAR_4D_TYPE:
        for (std::vector<MandatoryParField>::const_iterator it =
                    MandParFields.begin();
                it != MandParFields.end(); ++it)
        {
            MandatoryParField Opt = *it;
            MandatoryParFieldprocess(qobj, Opt, PAR_4D_TYPE);
        }

        for (std::vector<OptionnalParScriptFIELD>::const_iterator it =
                    OptParFields.begin();
                it != OptParFields.end(); ++it)
        {
            OptionnalParScriptFIELD Opt = *it;
            OptionalParScriptFieldprocess(qobj, Opt);
        }
        // Colors
        MathmodRef->ParObjet->masterthread->clearTextureInfos();

        break;
    case ISO_TYPE:
        for (std::vector<MandatoryIsoField>::const_iterator it =
                    MandIsoFields.begin();
                it != MandIsoFields.end(); ++it)
        {
            MandatoryIsoField Opt = *it;
            MandatoryIsoFieldprocess(qobj, Opt);
        }

        for (std::vector<OptionnalIsoScriptFIELD>::const_iterator it =
                    OptIsoFields.begin();
                it != OptIsoFields.end(); ++it)
        {
            OptionnalIsoScriptFIELD Opt = *it;
            OptionalIsoScriptFieldprocess(qobj, Opt);
        }
        // Colors
        MathmodRef->IsoObjet->masterthread->clearTextureInfos();

        break;
    case PARISO_TYPE:
        break;
    case UNDEFINED_TYPE:
        break;
    }

    if (loadtext)
    {
        LoadTexture(QTextureObj, mod);
    }
    // Pigment
    if (loadpigm)
    {
        LoadPigment(QPigmentObj, mod);
    }
}
void DrawingOptions::on_choice_activated(const QString &arg)
{
    QJsonObject tmp;
    int Result = JSON_choice_activated(arg);
    if (Result != 0)
    {
        UpdateScriptEditorAndTreeObject();
    }
    //Store current JsonObject
    PreviousJsonObject(MathmodRef->RootObjet.CurrentJsonObject);
}
void DrawingOptions::grabGestures(const QList<Qt::GestureType> &gestures)
{
    ui.openGLWidget->grabGestures(gestures);
}
void DrawingOptions::Run_JsonObject_activeted()
{
    QJsonParseError err;
    QString script =
        ui.ScriptEditor->toPlainText()
        .trimmed()
        .replace("\n", "")
        .replace("\t", "")
        .replace("DOTSYMBOL", Parameters->dotsymbol.toStdString().c_str());
    QJsonDocument doc = QJsonDocument::fromJson(script.toUtf8(), &err);
    if (err.error)
    {
        ShowErrorMessage(err, script);
        return;
    }
    DrawJsonModel(doc.object());
}

void DrawingOptions::slot_comboBox18_3_activated(const QString &arg1)
{
    if (arg1 == "Triangles")
    {
        MathmodRef->slot_triangles_clicked();
        return;
    }
    if (arg1 == "Normales")
    {
        MathmodRef->draw_norm_clicked();
        return;
    }
    if (arg1 == "Fill")
    {
        MathmodRef->fill();
        return;
    }
    if (arg1 == "Mesh")
    {
        MathmodRef->Mesh();
        return;
    }
}

void DrawingOptions::slot_checkBox_clicked()
{
    MathmodRef->slot_uv_clicked();
}

void DrawingOptions::LoadNewFileModels(bool upd)
{
    QString mathmodcollection;
    mathmodcollection = QFileDialog::getOpenFileName(
                            nullptr, tr("Load Json Script"), "", tr("Json (*.js)"));
    if (upd)
        ClearCollectionState();
    MathmodRef->RootObjet.ReadJsonFile(mathmodcollection, JSONMathModels);
    // Core load may fail for non-collection files (single-model scripts):
    // the lists then stay as the old code left them (no MathModels array).
    MathmodRef->scriptCollection.loadFromFile(mathmodcollection.toStdString());
    PopulateCollection(MathmodRef->scriptCollection);
    AddListModels(upd);
}

void DrawingOptions::ClearCollectionState()
{
    ui.ObjectClasse->clear();
    for (int i = 0; i < MathmodRef->RootObjet.MyJsonObjectSelection.count();
            i++)
        MathmodRef->RootObjet.MyJsonObjectSelection.removeAt(i);
    MathmodRef->RootObjet.NbIsoStruct = MathmodRef->RootObjet.NbParamStruct = 0;
    MathmodRef->collection.JPar.clear();
    MathmodRef->collection.JIso.clear();
    MathmodRef->collection.JParIso.clear();
    MathmodRef->scriptCollection = scriptmodel::Collection();
}

// GUI-convergence: populate the widget-side lists (JIso/JPar/JParIso and
// the model combo) FROM the engine-side scriptmodel::Collection — the core
// reader that owns the file's entry set, kinds and names. The GUI no longer
// re-derives WHICH entries exist or what they are called; it maps core
// entries onto its view-model structs (jiso/jpar/jpariso feed the property
// panels) in file order, exactly as before.
static QString modelNameOf(const nlohmann::json &node)
{
    if (node.is_object() && node.contains("Name") && node["Name"].is_array()
        && node["Name"].size() > 0)
    {
        const nlohmann::json &v = node["Name"][0];
        if (v.is_string()) return QString::fromStdString(v.get<std::string>());
        if (v.is_number()) return QString::number(v.get<double>());
    }
    return QString();
}

void DrawingOptions::PopulateCollection(const scriptmodel::Collection &core)
{
    QStringList lst;
    for (const scriptmodel::CollectionEntry &entry : core.models)
    {
        const nlohmann::json &script = entry.script;
        if (entry.isPariso)
        {
            // The GUI's part set: Param3D / Param3D_C / Param4D_C / Iso3D
            // (no Param4D), the entry-level "Name" titles the list.
            jpariso newjpariso;
            for (const nlohmann::json &part : script["ParIso"])
            {
                if (!part.is_object())
                    continue;
                if (part.contains("Param3D") && part["Param3D"].is_object())
                {
                    jpar j; j.read(part["Param3D"]); newjpariso.JPar = j;
                }
                else if (part.contains("Param3D_C") && part["Param3D_C"].is_object())
                {
                    jpar j; j.read(part["Param3D_C"]); newjpariso.JPar = j;
                }
                else if (part.contains("Param4D_C") && part["Param4D_C"].is_object())
                {
                    jpar j; j.read(part["Param4D_C"]); newjpariso.JPar = j;
                }
                else if (part.contains("Iso3D") && part["Iso3D"].is_object())
                {
                    jiso j; j.read(part["Iso3D"]); newjpariso.JIso = j;
                }
            }
            newjpariso.Name = entry.name;
            lst.append(QString::fromStdString(newjpariso.Name));
            MathmodRef->collection.JParIso.append(newjpariso);
        }
        else if (entry.isIso)
        {
            jiso newjiso;
            newjiso.read(script["Iso3D"]);
            MathmodRef->collection.JIso.append(newjiso);
            lst.append(modelNameOf(script["Iso3D"]));
        }
        else if (entry.isParametric)
        {
            // The GUI's key order: Param3D, Param4D, Param3D_C, Param4D_C.
            static const char *keys[] = {"Param3D", "Param4D",
                                         "Param3D_C", "Param4D_C"};
            for (const char *key : keys)
            {
                if (script.contains(key) && script[key].is_object())
                {
                    jpar newjpar;
                    newjpar.read(script[key]);
                    MathmodRef->collection.JPar.append(newjpar);
                    lst.append(modelNameOf(script[key]));
                    break;
                }
            }
        }
    }
    lst.insert(0, "Examples (" + QString::number(lst.count()) + ")");
    // Load the script containing isosurface and parametric formulas:
    ui.choice->clear();
    ui.choice->insertItems(0, lst);
}

bool DrawingOptions::LoadCollectionFileDirect(const QString &path)
{
    if (!QFile::exists(path))
        return false;
    ClearCollectionState();
    MathmodRef->RootObjet.ReadJsonFile(path, JSONMathModels);
    // The engine-side reader owns the entry set/kinds/names (GUI-convergence).
    if (!MathmodRef->scriptCollection.loadFromFile(path.toStdString()))
        return false;
    PopulateCollection(MathmodRef->scriptCollection);
    AddListModels(true);
    return true;
}

void DrawingOptions::LoadK3DSurfScript(QString filename, int type)
{
    int current = 0, currentfunction = 0, separator = 0;
    QString
            name, line, IsoFct, Xfct, Yfct, Zfct, xlimit, ylimit, zlimit, ulimit,
            vlimit, xmin, xmax, ymin, ymax, zmin, zmax, umin, umax, vmin, vmax,
            condition, Au, Bu, Cu, Duv, Euv, Fuv, comments;
    int EquationsNumber = 0;
    QString JsonString = "";
    int FctType = -1;
    filename = QFileDialog::getOpenFileName(
                   nullptr, QObject::tr("Open K3DSurf script File"), "",
                   QObject::tr("K3DS (*.k3ds)"));
    QFile file(filename);
    if (type == 1)
    {
        if (file.open(QIODevice::ReadOnly | QIODevice::Text))
        {
            QTextStream stream(&file);
            while (!stream.atEnd())
            {
                line = (stream.readLine()).trimmed(); // line of text excluding '\n'
                if (line.contains("F():"))
                {
                    currentfunction = 1;
                    FctType = 0;
                }
                else if (line.contains("[x]:"))
                    currentfunction = 2;
                else if (line.contains("[y]:"))
                    currentfunction = 3;
                else if (line.contains("[z]:"))
                    currentfunction = 4;
                else if (line.contains("X():"))
                {
                    currentfunction = 21;
                    FctType = 1;
                }
                else if (line.contains("Y():"))
                    currentfunction = 22;
                else if (line.contains("Z():"))
                    currentfunction = 23;
                else if (line.contains("[u]:"))
                    currentfunction = 24;
                else if (line.contains("[v]:"))
                    currentfunction = 25;
                else if (line.contains("Cnd:"))
                    currentfunction = 5;
                else if (line.contains("A[u]:"))
                    currentfunction = 6;
                else if (line.contains("B[u]:"))
                    currentfunction = 7;
                else if (line.contains("C[u]:"))
                    currentfunction = 8;
                else if (line.contains("D[u,v]:"))
                    currentfunction = 9;
                else if (line.contains("E[u,v]:"))
                    currentfunction = 10;
                else if (line.contains("F[u,v]:"))
                    currentfunction = 11;
                else if (line.contains("#"))
                    currentfunction = 12;
                else if (line.contains("/*"))
                    currentfunction = 13;
                else if (line.contains("*/"))
                    currentfunction = 14;
                else if (line.contains("Name:"))
                    currentfunction = 15;
                else if (line.contains(";"))
                    currentfunction = 16;
                else
                    currentfunction = 18;
                switch (currentfunction)
                {
                case 1:
                    IsoFct += line.remove(0, 4);
                    current = 1;
                    break;
                case 21:
                    Xfct += line.replace("X():", "");
                    current = 21;
                    break;
                case 22:
                    Yfct += line.replace("Y():", "");
                    current = 22;
                    break;
                case 23:
                    Zfct += line.replace("Z():", "");
                    current = 23;
                    break;
                case 24:
                    ulimit += line.replace("[u]:", "");
                    current = 24;
                    break;
                case 25:
                    vlimit += line.replace("[v]:", "");
                    current = 25;
                    break;
                case 2:
                    xlimit = line.remove(0, 4);
                    current = 2;
                    break;
                case 3:
                    ylimit = line.remove(0, 4);
                    current = 3;
                    break;
                case 4:
                    zlimit = line.remove(0, 4);
                    current = 4;
                    break;
                case 5:
                    condition = line.remove(0, 4);
                    current = 5;
                    break;
                case 6:
                    Au = line.remove(0, 5);
                    current = 6;
                    break;
                case 7:
                    Bu = line.remove(0, 5);
                    current = 7;
                    break;
                case 8:
                    Cu = line.remove(0, 5);
                    current = 8;
                    break;
                case 9:
                    Duv = line.remove(0, 7);
                    current = 9;
                    break;
                case 10:
                    Euv = line.remove(0, 7);
                    current = 10;
                    break;
                case 11:
                    Fuv = line.remove(0, 7);
                    current = 11;
                    break;
                case 12:
                    comments += line.replace("#", "");
                    current = 12;
                    break;
                case 13:
                    comments += line.replace("/*", "").replace("*/", "");
                    current = 13;
                    break;
                case 14:
                    comments += line.replace("*/", "");
                    current = 14;
                    break;
                case 15:
                    name = line.remove(0, 5);
                    current = 15;
                    break;
                case 16:
                    // Save the equation:
                    name = name.trimmed();
                    if (FctType == 0)
                    {
                        EquationsNumber++;
                        if (name == "")
                            name = "_" + QString::number(EquationsNumber);
                        xlimit = xlimit.trimmed();
                        separator = xlimit.indexOf(",");
                        xmin = xlimit.left(separator);
                        xmax = xlimit.remove(xmin + ",");
                        ylimit = ylimit.trimmed();
                        separator = ylimit.indexOf(",");
                        ymin = ylimit.left(separator);
                        ymax = ylimit.remove(ymin + ",");
                        zlimit = zlimit.trimmed();
                        separator = zlimit.indexOf(",");
                        zmin = zlimit.left(separator);
                        zmax = zlimit.remove(zmin + ",");
                        if (JsonString != "")
                            JsonString += ",";
                        JsonString += "{\"Iso3D\": {  \
                         \"Description \": [ \"" +
                                      comments + "\"], ";
                        JsonString += "\"Name\": [\"" + name + "\"], ";
                        JsonString += "\"Component\": [\"" + name + "\"], ";
                        JsonString += "\"Fxyz\": [\"" + IsoFct.trimmed() + "\"], ";
                        JsonString += "\"Cnd\": [\"" + condition + "\"], ";
                        JsonString += "\"Xmin\": [\"" + xmin + "\"], ";
                        JsonString += "\"Xmax\": [\"" + xmax + "\"], ";
                        JsonString += "\"Ymin\": [\"" + ymin + "\"], ";
                        JsonString += "\"Ymax\": [\"" + ymax + "\"], ";
                        JsonString += "\"Zmin\": [\"" + zmin + "\"], ";
                        JsonString += "\"Zmax\": [\"" + zmax + "\"] ";
                        JsonString += "}}";
                    }
                    else if (FctType == 1)
                    {
                        EquationsNumber++;
                        if (name == "")
                            name = "_" + QString::number(EquationsNumber);

                        ulimit = ulimit.trimmed();
                        separator = ulimit.indexOf(",");
                        umin = ulimit.left(separator);
                        umax = ulimit.remove(umin + ",");
                        vlimit = vlimit.trimmed();
                        separator = vlimit.indexOf(",");
                        vmin = vlimit.left(separator);
                        vmax = vlimit.remove(vmin + ",");
                        if (JsonString != "")
                            JsonString += ",";
                        JsonString += "{\"Param3D\": {  \
                         \"Description \": [ \"" +
                                      comments + "\"],";
                        JsonString += "\"Name\": [\"" + name + "\"],";
                        JsonString += "\"Component\": [\"" + name + "\"],";
                        JsonString += "\"Fx\": [\"" + Xfct.trimmed() + "\"],";
                        JsonString += "\"Fy\": [\"" + Yfct.trimmed() + "\"],";
                        JsonString += "\"Fz\": [\"" + Zfct.trimmed() + "\"],";
                        JsonString += "\"Cnd\": [\"" + condition + "\"],";
                        JsonString += "\"Umin\": [\"" + umin + "\"],";
                        JsonString += "\"Umax\": [\"" + umax + "\"],";
                        JsonString += "\"Vmin\": [\"" + vmin + "\"],";
                        JsonString += "\"Vmax\": [\"" + vmax + "\"]";
                        JsonString += "}}";
                    }
                    current = 16;
                    // Init all Parameters fo new formula:
                    IsoFct = Xfct = Yfct = Zfct = name = comments = condition = "";
                    umin = umax = vmin = vmax = xmin = xmax = ymin = ymax = zmin = zmax = "";
                    ulimit = vlimit = xlimit = ylimit = zlimit = "";
                    FctType = -1;
                    break;
                case 18:
                    if (current == 1)
                        IsoFct += line;
                    else if (current == 2)
                        xlimit += line;
                    else if (current == 3)
                        ylimit += line;
                    else if (current == 4)
                        zlimit += line;
                    else if (current == 21)
                        Xfct += line;
                    else if (current == 22)
                        Yfct += line;
                    else if (current == 23)
                        Zfct += line;
                    else if (current == 24)
                        ulimit += line;
                    else if (current == 25)
                        vlimit += line;
                    else if (current == 5)
                        condition += line;
                    else if (current == 6)
                        Au += line;
                    else if (current == 7)
                        Bu += line;
                    else if (current == 8)
                        Cu += line;
                    else if (current == 9)
                        Duv += line;
                    else if (current == 10)
                        Euv += line;
                    else if (current == 11)
                        Fuv += line;
                    else if (current == 12)
                        comments += line;
                    else if (current == 13)
                        comments += line;
                    else if (current == 14)
                        comments += line;
                    else if (current == 15)
                        name += line;
                    break;
                }
            }
            file.close();
            JsonString = " { \"MathModels\": [ " + JsonString + "]}";
            QFile f(filename.replace(".k3ds", ".js"));
            if (f.exists())
                f.remove();
            if (!f.open(QIODevice::ReadWrite | QIODevice::Text))
            {
                return;
            }
            QTextStream t(&f);
            t << JsonString;
            f.close();
        }
    }
}

QTreeWidgetItem *DrawingOptions::ChildItemTreeProperty(QTreeWidgetItem *item,
        QString proprty)
{
    int childcount = item->childCount();
    for (int j = 0; j < childcount; j++)
    {
        if ((item->child(j))->text(0).contains(proprty))
            return item->child(j);
    }
    return nullptr;
}

void DrawingOptions::ParseItemTree(QTreeWidgetItem *item, QList<bool> &list, bool viewall)
{
    int childcount = item->childCount();
    bool sel = false;
    bool result;
    for (int j = 0; j < childcount; j++)
    {
        item->child(j)->setForeground(0, QColor(255, 255, 255, 255));
        if (!viewall)
        {
            result = false;
            for (int k = 1; k < select.selectedoptions.selectedwords.count(); k++)
            {
                sel = (item->child(j))
                      ->text(0)
                      .contains(select.selectedoptions.selectedwords[k],
                                (select.selectedoptions.sensitive
                                 ? Qt::CaseSensitive
                                 : Qt::CaseInsensitive));
                result = result || sel;
                list[k - 1] = (list.at(k - 1) || sel);
            }
            if (result)
                item->child(j)->setForeground(0, QColor(255, 0, 0, 255));
        }
    }
}

void DrawingOptions::SearchListModels()
{
    QTreeWidgetItem *Toplevel;
    QTreeWidgetItem *Childlevel = nullptr;
    QTreeWidgetItem *SubChildlevel;
    int topcount = ui.ObjectClasse->topLevelItemCount();
    int childcount;
    bool sel1 = false;
    int searchresult = 0;
    // init boolean lists:
    for (int i = 0; i < select.selectedoptions.selectedwords.count() - 1; i++)
    {
        select.selectedoptions.namelist.append(false);
        select.selectedoptions.functlist.append(false);
        select.selectedoptions.cmpnamelist.append(false);
        select.selectedoptions.complist.append(false);
    }
    for (int i = 0; i < topcount; ++i)
    {
        Toplevel = ui.ObjectClasse->topLevelItem(i);
        childcount = Toplevel->childCount();
        searchresult = 0;
        for (int j = 0; j < childcount; j++)
        {
            sel1 = true;
            if (!select.selectedoptions.showall)
            {
                // init boolean lists:
                for (int m = 0; m < select.selectedoptions.selectedwords.count() - 1;
                        m++)
                {
                    select.selectedoptions.namelist[m] = false;
                    select.selectedoptions.functlist[m] = false;
                    select.selectedoptions.cmpnamelist[m] = false;
                    select.selectedoptions.complist[m] = false;
                }
                // Search in scripts names:
                if (select.selectedoptions.parsenames)
                    for (int k = 1; k < select.selectedoptions.selectedwords.count();
                            k++)
                    {
                        select.selectedoptions.namelist[k - 1] =
                            (Toplevel->child(j))
                            ->text(0)
                            .contains(select.selectedoptions.selectedwords[k],
                                      (select.selectedoptions.sensitive
                                       ? Qt::CaseSensitive
                                       : Qt::CaseInsensitive));
                    }
                // continue searching in the functions list when needed:
                if (select.selectedoptions.parsefunctions &&
                        (Childlevel = ChildItemTreeProperty(Toplevel->child(j),
                                      "Parameters")) != nullptr)
                    if ((SubChildlevel =
                                ChildItemTreeProperty(Childlevel, "Functions")) != nullptr)
                    {
                        ParseItemTree(SubChildlevel, select.selectedoptions.functlist);
                    }
                // continue searching in the components names list when needed:
                if (select.selectedoptions.parsecmpnames &&
                        (Childlevel = ChildItemTreeProperty(Toplevel->child(j),
                                      "Components")) != nullptr)
                {
                    ParseItemTree(Childlevel, select.selectedoptions.cmpnamelist);
                    int ct = Childlevel->childCount();
                    for (int m = 0; m < ct; m++)
                        ParseItemTree(Childlevel->child(m),
                                      select.selectedoptions.complist);
                }
                // now look in the search results
                if (select.selectedoptions.AND)
                {
                    sel1 = true;
                    for (int l = 0; l < select.selectedoptions.selectedwords.count() - 1;
                            l++)
                        sel1 = sel1 && (select.selectedoptions.namelist.at(l) ||
                                        select.selectedoptions.functlist.at(l) ||
                                        select.selectedoptions.cmpnamelist.at(l) ||
                                        select.selectedoptions.complist.at(l));
                }
                else
                {
                    sel1 = false;
                    for (int l = 0; l < select.selectedoptions.selectedwords.count() - 1;
                            l++)
                        sel1 = sel1 || (select.selectedoptions.namelist.at(l) ||
                                        select.selectedoptions.functlist.at(l) ||
                                        select.selectedoptions.cmpnamelist.at(l) ||
                                        select.selectedoptions.complist.at(l));
                }
            }
            else
            {
                // Make sure the text color is white when showall is activated
                if ((Childlevel = ChildItemTreeProperty(Toplevel->child(j),
                                                        "Parameters")) != nullptr)
                    if ((SubChildlevel =
                                ChildItemTreeProperty(Childlevel, "Functions")) != nullptr)
                    {
                        ParseItemTree(SubChildlevel, select.selectedoptions.functlist,
                                      true);
                    }
                // Components names and their childs:
                if ((Childlevel = ChildItemTreeProperty(Toplevel->child(j),
                                                        "Components")) != nullptr)
                {
                    ParseItemTree(Childlevel, select.selectedoptions.cmpnamelist, true);
                    int ct = Childlevel->childCount();
                    for (int m = 0; m < ct; m++)
                        ParseItemTree(Childlevel->child(m), select.selectedoptions.complist, true);
                }
            }
            // Now count and show only scripts with appropiate search results:
            if (sel1)
                searchresult++;
            (Toplevel->child(j))->setHidden(!sel1);
            if (Toplevel->text(0).contains("IsoSurfaces"))
                Toplevel->setText(0, "IsoSurfaces (" + QString::number(searchresult) +
                                  ")");
            else if (Toplevel->text(0).contains("Parametric"))
                Toplevel->setText(0,
                                  "Parametric (" + QString::number(searchresult) + ")");
            else
                Toplevel->setText(0, "My Selection (" + QString::number(searchresult) +
                                  ")");
        }
    }
    // Clear boolean lists:
    select.selectedoptions.namelist.clear();
    select.selectedoptions.functlist.clear();
    select.selectedoptions.cmpnamelist.clear();
    select.selectedoptions.complist.clear();
}

void DrawingOptions::AddListModels(bool update)
{
    if (!update)
    {
        QMenu *contextMenu = new QMenu(ui.ObjectClasse);
        ui.ObjectClasse->setContextMenuPolicy(Qt::ActionsContextMenu);
        QAction *addElement =
            new QAction("Add Current Model to MySelection", contextMenu);
        QAction *deleteElement =
            new QAction("Erase selected row from MySelection", contextMenu);
        QAction *separator = new QAction(ui.ObjectClasse);
        separator->setSeparator(true);
        ui.ObjectClasse->addAction(addElement);
        ui.ObjectClasse->addAction(separator);
        ui.ObjectClasse->addAction(deleteElement);
        connect(addElement, SIGNAL(triggered()), this,
                SLOT(slot_pushButton_2_clicked()));
        connect(deleteElement, SIGNAL(triggered()), this,
                SLOT(slot_unselect_clicked()));
    }
    QColor greenColor = QColor(0, 255, 0, 50);
    // Parametric:
    QTreeWidgetItem *ParlistItem = new QTreeWidgetItem(ui.ObjectClasse);
    QString Text = "Parametric (" +
                   QString::number(MathmodRef->collection.JPar.count()) + ")";
    ParlistItem->setBackground(0, greenColor);
    ParlistItem->setText(0, Text);
    for (int i = 0; i < MathmodRef->collection.JPar.count(); ++i)
    {
        QTreeWidgetItem *nameitem = new QTreeWidgetItem(ParlistItem);
        nameitem->setText(0, QString::fromStdString(MathmodRef->collection.JPar[i].Name[0]));
        if (MathmodRef->collection.JPar[i].Component.size() > 0)
        {
            QTreeWidgetItem *cmpitem = new QTreeWidgetItem(nameitem);
            cmpitem->setText(0, "Components");
            for (int j = 0; j < MathmodRef->collection.JPar[i].Component.size();
                    j++)
            {
                QTreeWidgetItem *cmpitem2 = new QTreeWidgetItem(cmpitem);
                cmpitem2->setText(0, QString::fromStdString(MathmodRef->collection.JPar[i].Component.at(j)));
                QTreeWidgetItem *cmpitem3 = new QTreeWidgetItem(cmpitem2);
                cmpitem3->setText(0, "X(u,v) = " +
                                  QString::fromStdString(MathmodRef->collection.JPar[i].Fx.at(j)));
                QTreeWidgetItem *cmpitem4 = new QTreeWidgetItem(cmpitem2);
                cmpitem4->setText(0, "Y(u,v) = " +
                                  QString::fromStdString(MathmodRef->collection.JPar[i].Fy.at(j)));
                QTreeWidgetItem *cmpitem5 = new QTreeWidgetItem(cmpitem2);
                cmpitem5->setText(0, "Z(u,v) = " +
                                  QString::fromStdString(MathmodRef->collection.JPar[i].Fz.at(j)));
                QTreeWidgetItem *cmpitem6 = new QTreeWidgetItem(cmpitem2);
                cmpitem6->setText(
                    0, "U = [" + QString::fromStdString(MathmodRef->collection.JPar[i].Umin.at(j)) + ", " +
                    QString::fromStdString(MathmodRef->collection.JPar[i].Umax.at(j)) + "]");
                QTreeWidgetItem *cmpitem7 = new QTreeWidgetItem(cmpitem2);
                cmpitem7->setText(
                    0, "V = [" + QString::fromStdString(MathmodRef->collection.JPar[i].Vmin.at(j)) + ", " +
                    QString::fromStdString(MathmodRef->collection.JPar[i].Vmax.at(j)) + "]");
                // Grid resolution:
                if (MathmodRef->collection.JPar[i].Grid.size() > 0 &&
                        2 * j + 1 < MathmodRef->collection.JPar[i].Grid.size())
                {
                    QTreeWidgetItem *cmpitem8 = new QTreeWidgetItem(cmpitem2);
                    cmpitem8->setText(
                        0, "Grid = (" + QString::fromStdString(MathmodRef->collection.JPar[i].Grid.at(2 * j)) +
                        " , " + QString::fromStdString(MathmodRef->collection.JPar[i].Grid.at(2 * j + 1)) +
                        ")");
                }
            }
        }
        // Add Global parameters:
        if (MathmodRef->collection.JPar[i].Csts.size() ||
                MathmodRef->collection.JPar[i].Funct.size())
        {
            QTreeWidgetItem *parameteritem = new QTreeWidgetItem(nameitem);
            parameteritem->setText(0, "Parameters:");
            if (MathmodRef->collection.JPar[i].Csts.size() > 0)
            {
                QTreeWidgetItem *cstitem = new QTreeWidgetItem(parameteritem);
                cstitem->setText(0, "Constantes:");
                for (int j = 0; j < MathmodRef->collection.JPar[i].Csts.size(); j++)
                {
                    QTreeWidgetItem *cstitem2 = new QTreeWidgetItem(cstitem);
                    cstitem2->setText(0, QString::fromStdString(MathmodRef->collection.JPar[i].Csts.at(j)));
                }
            }
            if (MathmodRef->collection.JPar[i].Funct.size() > 0)
            {
                QTreeWidgetItem *fctitem = new QTreeWidgetItem(parameteritem);
                fctitem->setText(0, "Functions:");
                for (int j = 0; j < MathmodRef->collection.JPar[i].Funct.size(); j++)
                {
                    QTreeWidgetItem *fctitem2 = new QTreeWidgetItem(fctitem);
                    fctitem2->setText(0, QString::fromStdString(MathmodRef->collection.JPar[i].Funct.at(j)));
                }
            }
        }
    }
    ParlistItem->sortChildren(0, Qt::AscendingOrder);
    // Iso:
    QTreeWidgetItem *IsolistItem = IsolistItemRef =
                                       new QTreeWidgetItem(ui.ObjectClasse);
    Text = "IsoSurfaces (" +
           QString::number(MathmodRef->collection.JIso.count()) + ")";
    IsolistItem->setBackground(0, greenColor);
    IsolistItem->setText(0, Text);
    for (int i = 0; i < MathmodRef->collection.JIso.count(); ++i)
    {
        QTreeWidgetItem *nameitem = new QTreeWidgetItem(IsolistItem);
        nameitem->setText(0, QString::fromStdString(MathmodRef->collection.JIso[i].Name[0]));
        if (MathmodRef->collection.JIso[i].Component.size() > 0)
        {
            QTreeWidgetItem *cmpitem = new QTreeWidgetItem(nameitem);
            cmpitem->setText(0, "Components");
            for (int j = 0; j < MathmodRef->collection.JIso[i].Component.size();
                    j++)
            {
                QTreeWidgetItem *cmpitem2 = new QTreeWidgetItem(cmpitem);
                cmpitem2->setText(0, QString::fromStdString(MathmodRef->collection.JIso[i].Component.at(j)));
                QTreeWidgetItem *cmpitem3 = new QTreeWidgetItem(cmpitem2);
                cmpitem3->setText(0, "F(x,y,z) = " +
                                  QString::fromStdString(MathmodRef->collection.JIso[i].Fxyz.at(j)));
                QTreeWidgetItem *cmpitem6 = new QTreeWidgetItem(cmpitem2);
                cmpitem6->setText(
                    0, "X = [" + QString::fromStdString(MathmodRef->collection.JIso[i].Xmin.at(j)) + ", " +
                    QString::fromStdString(MathmodRef->collection.JIso[i].Xmax.at(j)) + "]");
                QTreeWidgetItem *cmpitem7 = new QTreeWidgetItem(cmpitem2);
                cmpitem7->setText(
                    0, "Y = [" + QString::fromStdString(MathmodRef->collection.JIso[i].Ymin.at(j)) + ", " +
                    QString::fromStdString(MathmodRef->collection.JIso[i].Ymax.at(j)) + "]");
                QTreeWidgetItem *cmpitem8 = new QTreeWidgetItem(cmpitem2);
                cmpitem8->setText(
                    0, "Z = [" + QString::fromStdString(MathmodRef->collection.JIso[i].Zmin.at(j)) + ", " +
                    QString::fromStdString(MathmodRef->collection.JIso[i].Zmax.at(j)) + "]");
                // Grid resolution:
                if (MathmodRef->collection.JIso[i].Grid.size() > 0 &&
                        j < MathmodRef->collection.JIso[i].Grid.size())
                {
                    QTreeWidgetItem *cmpitem9 = new QTreeWidgetItem(cmpitem2);
                    cmpitem9->setText(0, "Grid = " +
                                      QString::fromStdString(MathmodRef->collection.JIso[i].Grid.at(j)));
                }
            }
        }
        // Add Global parameters:
        if (MathmodRef->collection.JIso[i].Csts.size() ||
                MathmodRef->collection.JIso[i].Funct.size())
        {
            QTreeWidgetItem *parameteritem = new QTreeWidgetItem(nameitem);
            parameteritem->setText(0, "Parameters:");
            if (MathmodRef->collection.JIso[i].Csts.size() > 0)
            {
                QTreeWidgetItem *cstitem = new QTreeWidgetItem(parameteritem);
                cstitem->setText(0, "Constantes:");
                for (int j = 0; j < MathmodRef->collection.JIso[i].Csts.size(); j++)
                {
                    QTreeWidgetItem *cstitem2 = new QTreeWidgetItem(cstitem);
                    cstitem2->setText(0, QString::fromStdString(MathmodRef->collection.JIso[i].Csts.at(j)));
                }
            }
            if (MathmodRef->collection.JIso[i].Funct.size() > 0)
            {
                QTreeWidgetItem *fctitem = new QTreeWidgetItem(parameteritem);
                fctitem->setText(0, "Functions:");
                for (int j = 0; j < MathmodRef->collection.JIso[i].Funct.size(); j++)
                {
                    QTreeWidgetItem *fctitem2 = new QTreeWidgetItem(fctitem);
                    fctitem2->setText(0, QString::fromStdString(MathmodRef->collection.JIso[i].Funct.at(j)));
                }
            }
        }
    }
    IsolistItemRef->sortChildren(0, Qt::AscendingOrder);
    // Parametric:
    QTreeWidgetItem *ParisolistItem = new QTreeWidgetItem(ui.ObjectClasse);
    Text = "Pariso (" +
                   QString::number(MathmodRef->collection.JParIso.count()) + ")";
    ParisolistItem->setBackground(0, greenColor);
    ParisolistItem->setText(0, Text);
    for (int i = 0; i < MathmodRef->collection.JParIso.count(); ++i)
    {
        QTreeWidgetItem *nameitem = new QTreeWidgetItem(ParisolistItem);
        nameitem->setText(0, QString::fromStdString(MathmodRef->collection.JParIso[i].Name));
    }
    ParisolistItem->sortChildren(0, Qt::AscendingOrder);
    // My Selection:
    // Isosurfaces:
    QTreeWidgetItem *MyselectionItem = new QTreeWidgetItem(ui.ObjectClasse);
    MyselectionItemReference = MyselectionItem;
    MyselectionItem->setBackground(0, greenColor);
    MyselectionItem->setText(0, "My Selection");
    return;
}

void DrawingOptions::on_action_Exit_triggered()
{
    MathmodRef->close();
    this->close();
}

void DrawingOptions::on_actionTriangles_triggered()
{
    MathmodRef->slot_triangles_clicked();
}

void DrawingOptions::on_actionInfos_triggered()
{
    infos *= -1;
    MathmodRef->setInfoVisible(infos == 1);
}

void DrawingOptions::on_actionFill_triggered()
{
    MathmodRef->fill();
}

void DrawingOptions::on_ObjectClasse_clicked(const QModelIndex &index)
{
    if (!MathmodRef->IsoObjet->isRunning() &&
            !MathmodRef->ParObjet->isRunning())
    {
        on_InitTButton_clicked();
        // int result;
        QString tst;
        MathmodRef->LocalScene.IndexCurrentFormula = -1;
        if (index.data().isValid())
        {
            QVariant data = index.data();
            QString s = data.toString();
            QModelIndex parent = index.parent();
            if (parent.data().isValid())
            {
                QString prt = parent.data().toString();
                if (prt != "My Selection")
                {
                    on_choice_activated(s);
                }
                else
                {
                    for (int i = 0;
                            i < MathmodRef->RootObjet.MyJsonObjectSelection.size(); i++)
                        if ((MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Iso3D"].isObject()))
                        {
                            if (s == (tst = (MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Iso3D"]).toObject()["Name"].toArray()[0].toString()))
                            {
                                DrawJsonModel(MathmodRef->RootObjet.MyJsonObjectSelection.at(i).toObject());
                                return;
                            }
                        }
                        else if ((MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param3D"].isObject()))
                        {
                            if (s == (tst = (MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param3D"]).toObject()["Name"].toArray()[0].toString()))
                            {
                                DrawJsonModel(MathmodRef->RootObjet.MyJsonObjectSelection.at(i).toObject());
                                return;
                            }
                        }
                        else if ((MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param4D"].isObject()))
                        {
                            if (s == (tst = (MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param4D"]).toObject()["Name"].toArray()[0].toString()))
                            {
                                DrawJsonModel(MathmodRef->RootObjet.MyJsonObjectSelection.at(i).toObject());
                                return;
                            }
                        }
                        else if ((MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param3D_C"].isObject()))
                        {
                            if (s == (tst = (MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param3D_C"]).toObject()["Name"].toArray()[0].toString()))
                            {
                                DrawJsonModel(MathmodRef->RootObjet.MyJsonObjectSelection.at(i).toObject());
                                return;
                            }
                        }
                        else if ((MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param4D_C"].isObject()))
                        {
                            if (s == (tst = (MathmodRef->RootObjet.MyJsonObjectSelection[i].toObject()["Param4D_C"]).toObject()["Name"].toArray()[0].toString()))
                            {
                                DrawJsonModel(MathmodRef->RootObjet.MyJsonObjectSelection.at(i).toObject());
                                return;
                            }
                        }
                }
            }
        }
        return;
    }
}

void DrawingOptions::slot_pushButton_2_clicked()
{
    MathmodRef->RootObjet.MyJsonObjectSelection.append(MathmodRef->RootObjet.CurrentJsonObject);
    AddObjectToMySelectionTree();
}

void DrawingOptions::slot_unselect_clicked()
{
    int index =
        MyselectionItemReference->indexOfChild(ui.ObjectClasse->currentItem());
    MathmodRef->RootObjet.MyJsonObjectSelection.removeAt(index);
    MyselectionItemReference->removeChild(ui.ObjectClasse->currentItem());
}

void DrawingOptions::slot_XYZscrollBar_valueChanged(int value)
{
    MathmodRef->xyzg_valueChanged(value, ISO_TYPE);
}

void DrawingOptions::UpdateDescription(int position, ModelType type, TreeStruct &currentstruct)
{
    if (type == PAR_TYPE)
    {
        if (position > -1)
        {
            IndexcurrentComponent = position;
            MathmodRef->LocalScene.IndexCurrentFormula == position
            ? MathmodRef->LocalScene.IndexCurrentFormula = -1
                    : MathmodRef->LocalScene.IndexCurrentFormula = position;
            // currentFormula = sparent;
            ui.paramNameEdit->setText(currentstruct.Component.at(position));
            ui.XEdit->setText(currentstruct.fx.at(position));
            ui.YEdit->setText(currentstruct.fy.at(position));
            ui.ZEdit->setText(currentstruct.fz.at(position));
            ui.umin->setText(currentstruct.umin.at(position));
            ui.vmin->setText(currentstruct.vmin.at(position));
            ui.umax->setText(currentstruct.umax.at(position));
            ui.vmax->setText(currentstruct.vmax.at(position));
            if (!currentstruct.Component.empty())
                ui.paramNameEdit->setText(currentstruct.Component.at(position));
            else
                ui.paramNameEdit->setText("");
            if (!currentstruct.Cnd.empty())
            {
                ui.CndUpdateEdit_2->setText(currentstruct.Cnd.at(position));
            }
            else
            {
                ui.CndUpdateEdit_2->setText("");
            }
            // Function:
            if (!currentstruct.Funct.empty())
            {
                ui.tableWidget_Fct_2->clearContents();
                ui.tableWidget_Fct_2->setRowCount(0);
                for (int i = 0; i < currentstruct.Funct.size(); i++)
                {
                    ui.tableWidget_Fct_2->setRowCount(i + 1);
                    ui.tableWidget_Fct_2->setItem(i, 0, new QTableWidgetItem(currentstruct.Funct.at(i)));
                }
            }
            else
            {
                ui.tableWidget_Fct_2->clearContents();
                ui.tableWidget_Fct_2->setRowCount(0);
            }
            // Constantes:
            if (!currentstruct.Const.empty())
            {
                ui.tableWidget_Cst_2->clearContents();
                ui.tableWidget_Cst_2->setRowCount(0);
                for (int i = 0; i < currentstruct.Const.size(); i++)
                {
                    ui.tableWidget_Cst_2->setRowCount(i + 1);
                    ui.tableWidget_Cst_2->setItem(i, 0, new QTableWidgetItem(currentstruct.Const.at(i)));
                }
            }
            else
            {
                ui.tableWidget_Cst_2->clearContents();
                ui.tableWidget_Cst_2->setRowCount(0);
            }
        }
        ui.stackedProperties->setCurrentIndex(2);
    }
    if (type == PAR_4D_TYPE)
    {
        if (position > -1)
        {
            IndexcurrentComponent = position;
            MathmodRef->LocalScene.IndexCurrentFormula == position
            ? MathmodRef->LocalScene.IndexCurrentFormula = -1
                    : MathmodRef->LocalScene.IndexCurrentFormula = position;
            // currentFormula = sparent;
            ui.paramNameEdit_2->setText(currentstruct.Component.at(position));
            ui.XEdit_2->setText(currentstruct.fx.at(position));
            ui.YEdit_2->setText(currentstruct.fy.at(position));
            ui.ZEdit_2->setText(currentstruct.fz.at(position));
            ui.WEdit_2->setText(currentstruct.fw.at(position));
            ui.umin_2->setText(currentstruct.umin.at(position));
            ui.vmin_2->setText(currentstruct.vmin.at(position));
            ui.umax_2->setText(currentstruct.umax.at(position));
            ui.vmax_2->setText(currentstruct.vmax.at(position));
            if (!currentstruct.Component.empty())
                ui.paramNameEdit_2->setText(currentstruct.Component.at(position));
            else
                ui.paramNameEdit_2->setText("");
        }
        ui.stackedProperties->setCurrentIndex(3);
    }
    if (type == ISO_TYPE)
    {
        if (position > -1)
        {
            IndexcurrentComponent = position;
            MathmodRef->LocalScene.IndexCurrentFormula == position
            ? MathmodRef->LocalScene.IndexCurrentFormula = -1
                    : MathmodRef->LocalScene.IndexCurrentFormula = position;
            ui.UpdateEdit->setText(currentstruct.fxyz.at(position));
            ui.xmin->setText(currentstruct.xmin.at(position));
            ui.ymin->setText(currentstruct.ymin.at(position));
            ui.zmin->setText(currentstruct.zmin.at(position));
            ui.xmax->setText(currentstruct.xmax.at(position));
            ui.ymax->setText(currentstruct.ymax.at(position));
            ui.zmax->setText(currentstruct.zmax.at(position));
            if (!currentstruct.Component.empty())
                ui.isoNameEdit->setText(currentstruct.Component.at(position));
            else
                ui.isoNameEdit->setText("");

            if (!currentstruct.Cnd.empty())
            {
                position < currentstruct.Cnd.size()
                ? ui.CndUpdateEdit->setText(currentstruct.Cnd.at(position))
                : ui.CndUpdateEdit->setText(currentstruct.Cnd.at(0));
            }
            else
            {
                ui.CndUpdateEdit->setText("");
            }
            // Function:
            if (!currentstruct.Funct.empty())
            {
                ui.tableWidget_Fct->clearContents();
                ui.tableWidget_Fct->setRowCount(0);
                for (int i = 0; i < currentstruct.Funct.size(); i++)
                {
                    ui.tableWidget_Fct->setRowCount(i + 1);
                    ui.tableWidget_Fct->setItem(i, 0, new QTableWidgetItem(currentstruct.Funct.at(i)));
                }
            }
            else
            {
                ui.tableWidget_Fct->clearContents();
                ui.tableWidget_Fct->setRowCount(0);
            }
            // Constantes:
            if (!currentstruct.Const.empty())
            {
                ui.tableWidget_Cst->clearContents();
                ui.tableWidget_Cst->setRowCount(0);
                for (int i = 0; i < currentstruct.Const.size(); i++)
                {
                    ui.tableWidget_Cst->setRowCount(i + 1);
                    ui.tableWidget_Cst->setItem(i, 0, new QTableWidgetItem(currentstruct.Const.at(i)));
                }
            }
            else
            {
                ui.tableWidget_Cst->clearContents();
                ui.tableWidget_Cst->setRowCount(0);
            }
        }
        ui.stackedProperties->setCurrentIndex(1);
    }
}

void DrawingOptions::oncolor_2activated(int index)
{
    MathmodRef->colorstype(index);
}

void DrawingOptions::onred_2valueChanged(int value)
{
    MathmodRef->red(value, IndexcurrentComponent);
}

void DrawingOptions::ongreen_2valueChanged(int value)
{
    MathmodRef->green(value, IndexcurrentComponent);
}

void DrawingOptions::onblue_2valueChanged(int value)
{
    MathmodRef->blue(value, IndexcurrentComponent);
}

void DrawingOptions::on_red_ParIso_valueChanged(int value)
{
    const int colortype = ui.color_5->currentIndex();
    if (colortype == 0 || colortype == 1) // per-component (front/back)
    {
        for (const auto &g : comboTargetComponents())
            MathmodRef->red(value, int(g));
    }
    else // Grid/BackGround: global (the target is irrelevant)
        MathmodRef->red(value, -1);
}

void DrawingOptions::on_green_ParIso_valueChanged(int value)
{
    const int colortype = ui.color_5->currentIndex();
    if (colortype == 0 || colortype == 1) // per-component (front/back)
    {
        for (const auto &g : comboTargetComponents())
            MathmodRef->green(value, int(g));
    }
    else // Grid/BackGround: global (the target is irrelevant)
        MathmodRef->green(value, -1);
}

void DrawingOptions::on_blue_ParIso_valueChanged(int value)
{
    const int colortype = ui.color_5->currentIndex();
    if (colortype == 0 || colortype == 1) // per-component (front/back)
    {
        for (const auto &g : comboTargetComponents())
            MathmodRef->blue(value, int(g));
    }
    else // Grid/BackGround: global (the target is irrelevant)
        MathmodRef->blue(value, -1);
}

void DrawingOptions::removeat(int idx, QJsonObject& QObj, QString str)
{
    QJsonArray array;
    array = QObj[str].toArray();
    array.removeAt(idx);
    QObj[str] = array;
}

void DrawingOptions::removeat2(int idx, QJsonObject& QObj, QString str)
{
    if (QObj[str].isArray())
    {
        QJsonArray array;
        array = QObj[str].toArray();
        array.removeAt(idx);
        QObj[str] = array;
    }
    else
        QObj.remove(str);
}

void DrawingOptions::appendall(QJsonObject& QObj, QString str, QTableWidget* table)
{
    if (QObj[str].isArray() && table->rowCount() > 0)
    {
        QJsonArray array2;
        for (int i = 0; i < table->rowCount(); i++)
        {
            if ((table->item(i, 0))->text() != "")
                array2.append((table->item(i, 0))->text());
        }
        QObj[str] = array2;
    }
    else
        QObj.remove(str);
}

void DrawingOptions::replaceat(int idx, QJsonObject& QObj, QString str, QTextEdit* text)
{
    QJsonArray array;
    array = QObj[str].toArray();
    array.replace(idx, text->toPlainText());
    QObj[str] = array;
}

void DrawingOptions::insertat(int idx, QJsonObject& QObj, QString str, QTextEdit* text)
{
    QJsonArray array;
    array = QObj[str].toArray();
    array.insert(idx, text->toPlainText());
    QObj[str] = array;
}

void DrawingOptions::appednew(QJsonObject& QObj, QString str, QTextEdit* text)
{
    QJsonArray array;
    array = QObj[str].toArray();
    array.append(text->toPlainText());
    QObj[str] = array;
}

void DrawingOptions::on_updateJObject(QJsonObject &copyCurrentObject)
{
    QJsonArray array;
    if (copyCurrentObject["Iso3D"].isObject())
    {
        if (IndexcurrentComponent != -1)
        {
            QJsonObject copyCurrentObject2 = copyCurrentObject["Iso3D"].toObject();
            // Cut the component at the index indexcurrentFormula :
            if ((ui.isoNameEdit->toPlainText()).replace(" ", "") == "")
            {
                for(uint ui=0; ui<MandatoryIsosurfaceFields.size(); ui++)
                    if(MandatoryIsosurfaceFields[ui] != "Name")
                        removeat(IndexcurrentComponent, copyCurrentObject2, MandatoryIsosurfaceFields[ui]);

                removeat2(IndexcurrentComponent, copyCurrentObject2, "Grid");
                removeat2(IndexcurrentComponent, copyCurrentObject2, "Cnd");
                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst);
                // Some keys cleaning..
                copyCurrentObject2.remove("Param3D");
                copyCurrentObject2.remove("Param4D");
                copyCurrentObject["Iso3D"] = copyCurrentObject2;
            }
            // Update the component at the index indexcurrentFormula;
            else if ((copyCurrentObject["Iso3D"].toObject())["Component"].toArray().size() > 0 &&
                     IndexcurrentComponent > -1 && IndexcurrentComponent <
                     (copyCurrentObject["Iso3D"].toObject())["Component"].toArray().size() &&
                     (((copyCurrentObject["Iso3D"].toObject())["Component"].toArray())[IndexcurrentComponent]).toString().replace(" ", "") ==
                     (ui.isoNameEdit->toPlainText()).replace(" ", ""))
            {
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fxyz", ui.UpdateEdit);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Xmin", ui.xmin);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Xmax", ui.xmax);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Ymin", ui.ymin);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Ymax", ui.ymax);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Zmin", ui.zmin);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Zmax", ui.zmax);
                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst);

                copyCurrentObject2.remove("Param3D");
                copyCurrentObject2.remove("Param4D");
                copyCurrentObject["Iso3D"] = copyCurrentObject2;
            }
            else
            {
                // Add new component:
                if ((((copyCurrentObject["Iso3D"].toObject())["Component"].toArray())[IndexcurrentComponent]).toString().replace(" ", "") !=
                        (ui.isoNameEdit->toPlainText()).replace(" ", ""))
                {
                    appednew(copyCurrentObject2, "Component", ui.isoNameEdit);
                    appednew(copyCurrentObject2, "Fxyz", ui.UpdateEdit);
                    appednew(copyCurrentObject2, "Xmin", ui.xmin);
                    appednew(copyCurrentObject2, "Xmax", ui.xmax);
                    appednew(copyCurrentObject2, "Ymin", ui.ymin);
                    appednew(copyCurrentObject2, "Ymax", ui.ymax);
                    appednew(copyCurrentObject2, "Zmin", ui.zmin);
                    appednew(copyCurrentObject2, "Zmax", ui.zmax);

                    if (copyCurrentObject2["Cnd"].isArray())
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        array.append(ui.CndUpdateEdit->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else if (ui.CndUpdateEdit->toPlainText() != "")
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        for (int i = 0; i < copyCurrentObject2["Fxyz"].toArray().count();
                                i++)
                            array.append(ui.CndUpdateEdit->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Cnd");

                    if (copyCurrentObject2["Grid"].isArray())
                    {
                        array = copyCurrentObject2["Grid"].toArray();
                        array.append(QString::number(ui.xyzg->value()));
                        copyCurrentObject2["Grid"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Grid");
                }
                else
                {
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fxyz", ui.UpdateEdit);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Xmin", ui.xmin);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Xmax", ui.xmax);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Ymin", ui.ymin);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Ymax", ui.ymax);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Zmin", ui.zmin);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Zmax", ui.zmax);

                    if (copyCurrentObject2["Cnd"].isArray())
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        array.insert(IndexcurrentComponent, ui.CndUpdateEdit->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else if (ui.CndUpdateEdit->toPlainText() != "")
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        for (int i = 0; i < copyCurrentObject2["Fxyz"].toArray().count();
                                i++)
                            array.append(ui.CndUpdateEdit->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Cnd");
                }

                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst);

                copyCurrentObject["Iso3D"] = copyCurrentObject2;
            }
        }
    }
    else if (copyCurrentObject["Param3D"].isObject() || copyCurrentObject["Param3D_C"].isObject())
    {
        copyCurrentObject.remove("Iso3D");
        QJsonObject copyCurrentObject2 =
                copyCurrentObject["Param3D"].isObject() ? copyCurrentObject["Param3D"].toObject() : copyCurrentObject["Param3D_C"].toObject();
        if (IndexcurrentComponent != -1)
        {
            if ((ui.paramNameEdit->toPlainText()).replace(" ", "") == "")
            {
                for(uint ui=0; ui<MandatoryParmetric3DFields.size(); ui++)
                    if(MandatoryParmetric3DFields[ui] != "Name")
                        removeat(IndexcurrentComponent, copyCurrentObject2, MandatoryParmetric3DFields[ui]);
                removeat2(2*IndexcurrentComponent, copyCurrentObject2, "Grid");
                removeat2(2*IndexcurrentComponent, copyCurrentObject2, "Grid");
                removeat2(IndexcurrentComponent, copyCurrentObject2, "Cnd");
                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct_2);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst_2);
                // Some keys cleaning..
                copyCurrentObject2.remove("Iso3D");
                copyCurrentObject2.remove("Param4D");
                if(copyCurrentObject["Param3D"].isObject())
                    copyCurrentObject["Param3D"] = copyCurrentObject2;
                else
                    copyCurrentObject["Param3D_C"] = copyCurrentObject2;
            }
            else if ((((copyCurrentObject["Param3D"].toObject())["Component"].toArray()).count() > 0 &&
                     IndexcurrentComponent > -1 && IndexcurrentComponent <
                     ((copyCurrentObject["Param3D"].toObject())["Component"].toArray()).size() &&
                     ((copyCurrentObject["Param3D"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") ==
                     (ui.paramNameEdit->toPlainText()).replace(" ", ""))  ||

                     (((copyCurrentObject["Param3D_C"].toObject())["Component"].toArray()).count() > 0 &&
                     IndexcurrentComponent > -1 && IndexcurrentComponent <
                     ((copyCurrentObject["Param3D_C"].toObject())["Component"].toArray()).size() &&
                     ((copyCurrentObject["Param3D_C"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") ==
                     (ui.paramNameEdit->toPlainText()).replace(" ", ""))
                     )
            {
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fx", ui.XEdit);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fy", ui.YEdit);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fz", ui.ZEdit);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Umin", ui.umin);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Umax", ui.umax);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Vmin", ui.vmin);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Vmax", ui.vmax);
                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct_2);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst_2);
                if (copyCurrentObject2["Cnd"].isArray() &&
                        copyCurrentObject2["Cnd"].toArray().count() > IndexcurrentComponent)
                {
                    array = copyCurrentObject2["Cnd"].toArray();
                    array.replace(IndexcurrentComponent, ui.CndUpdateEdit_2->toPlainText());
                    copyCurrentObject2["Cnd"] = array;
                }
                else if (ui.CndUpdateEdit_2->toPlainText() != "")
                {
                    array = copyCurrentObject2["Cnd"].toArray();
                    for (int i = 0; i < copyCurrentObject2["Fx"].toArray().count(); i++)
                        array.append(ui.CndUpdateEdit_2->toPlainText());
                    copyCurrentObject2["Cnd"] = array;
                }
                else
                    copyCurrentObject2.remove("Cnd");
                if(copyCurrentObject["Param3D"].isObject())
                    copyCurrentObject["Param3D"] = copyCurrentObject2;
                else
                    copyCurrentObject["Param3D_C"] = copyCurrentObject2;
            }
            else
            {
                if ((((copyCurrentObject["Param3D"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") !=
                        (ui.paramNameEdit->toPlainText()).replace(" ", "")) ||
                    (((copyCurrentObject["Param3D_C"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") !=
                                                (ui.paramNameEdit->toPlainText()).replace(" ", ""))
                    )
                {
                    appednew(copyCurrentObject2, "Component", ui.paramNameEdit);
                    appednew(copyCurrentObject2, "Fx", ui.XEdit);
                    appednew(copyCurrentObject2, "Fy", ui.YEdit);
                    appednew(copyCurrentObject2, "Fz", ui.ZEdit);
                    appednew(copyCurrentObject2, "Umin", ui.umin);
                    appednew(copyCurrentObject2, "Umax", ui.umax);
                    appednew(copyCurrentObject2, "Vmin", ui.vmin);
                    appednew(copyCurrentObject2, "Vmax", ui.vmax);
                    if (copyCurrentObject2["Grid"].isArray())
                    {
                        array = copyCurrentObject2["Grid"].toArray();
                        int pos=2*IndexcurrentComponent;
                        array.append((array.at(pos).toString()));
                        array.append((array.at(pos+1).toString()));
                        copyCurrentObject2["Grid"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Grid");

                    if (copyCurrentObject2["Cnd"].isArray())
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        array.append(ui.CndUpdateEdit_2->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else if (ui.CndUpdateEdit_2->toPlainText() != "")
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        for (int i = 0; i < copyCurrentObject2["Fx"].toArray().count(); i++)
                            array.append(ui.CndUpdateEdit_2->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Cnd");
                }
                else
                {
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fx", ui.XEdit);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fy", ui.YEdit);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fz", ui.ZEdit);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Umin", ui.umin);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Umax", ui.umax);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Vmin", ui.vmin);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Vmax", ui.vmax);
                    array = copyCurrentObject2["Component"].toArray();
                    array.insert(IndexcurrentComponent, ui.paramNameEdit->toPlainText());
                    copyCurrentObject2["Component"] = array;
                    if (copyCurrentObject2["Cnd"].isArray())
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        array.append(ui.CndUpdateEdit_2->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else if (ui.CndUpdateEdit_2->toPlainText() != "")
                    {
                        array = copyCurrentObject2["Cnd"].toArray();
                        for (int i = 0; i < copyCurrentObject2["Fx"].toArray().count(); i++)
                            array.append(ui.CndUpdateEdit_2->toPlainText());
                        copyCurrentObject2["Cnd"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Cnd");
                }
                appendall(copyCurrentObject2, "Funct", ui.tableWidget_Fct_2);
                appendall(copyCurrentObject2, "Const", ui.tableWidget_Cst_2);
                if(copyCurrentObject["Param3D"].isObject())
                    copyCurrentObject["Param3D"] = copyCurrentObject2;
                else
                    copyCurrentObject["Param3D_C"] = copyCurrentObject2;
            }
        }
    }
    else if (copyCurrentObject["Param4D"].isObject() || copyCurrentObject["Param4D_C"].isObject())
    {
        copyCurrentObject.remove("Iso3D");
        copyCurrentObject.remove("Param3D");
        copyCurrentObject.remove("Param3D_C");
        QJsonObject copyCurrentObject2 = copyCurrentObject["Param4D"].isObject() ? copyCurrentObject["Param4D"].toObject() : copyCurrentObject["Param4D_C"].toObject();
        if (IndexcurrentComponent != -1)
        {
            if ((ui.paramNameEdit_2->toPlainText()).replace(" ", "") == "")
            {
                for(uint ui=0; ui<MandatoryParmetric4DFields.size(); ui++)
                    if(MandatoryParmetric4DFields[ui] != "Name")
                        removeat(IndexcurrentComponent, copyCurrentObject2, MandatoryParmetric4DFields[ui]);
                removeat2(2*IndexcurrentComponent, copyCurrentObject2, "Grid");
                removeat2(2*IndexcurrentComponent, copyCurrentObject2, "Grid");
                if(copyCurrentObject["Param4D"].isObject())
                    copyCurrentObject["Param4D"] = copyCurrentObject2;
                else
                    copyCurrentObject["Param4D_C"] = copyCurrentObject2;
            }
            else if ((((copyCurrentObject["Param4D"].toObject())["Component"].toArray()).count() > 0 &&
                     IndexcurrentComponent > -1 && IndexcurrentComponent <((copyCurrentObject["Param4D"].toObject())["Component"].toArray()).size() &&
                     ((copyCurrentObject["Param4D"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") ==(ui.paramNameEdit_2->toPlainText()).replace(" ", ""))
                 ||
                     (((copyCurrentObject["Param4D_C"].toObject())["Component"].toArray()).count() > 0 &&
                                          IndexcurrentComponent > -1 && IndexcurrentComponent <((copyCurrentObject["Param4D_C"].toObject())["Component"].toArray()).size() &&
                                          ((copyCurrentObject["Param4D_C"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") ==(ui.paramNameEdit_2->toPlainText()).replace(" ", ""))
                )
            {
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fx", ui.XEdit_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fy", ui.YEdit_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fz", ui.ZEdit_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Fw", ui.WEdit_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Umin", ui.umin_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Umax", ui.umax_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Vmin", ui.vmin_2);
                replaceat(IndexcurrentComponent, copyCurrentObject2, "Vmax", ui.vmax_2);
                if(copyCurrentObject["Param4D"].isObject())
                    copyCurrentObject["Param4D"] = copyCurrentObject2;
                else
                    copyCurrentObject["Param4D_C"] = copyCurrentObject2;
            }
            else
            {
                if ((((copyCurrentObject["Param4D"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") !=
                        (ui.paramNameEdit_2->toPlainText()).replace(" ", "")) ||
                        (((copyCurrentObject["Param4D_C"].toObject())["Component"].toArray())[IndexcurrentComponent].toString().replace(" ", "") !=
                                                (ui.paramNameEdit_2->toPlainText()).replace(" ", ""))
                        )
                {
                    appednew(copyCurrentObject2, "Component", ui.paramNameEdit_2);
                    appednew(copyCurrentObject2, "Fx", ui.XEdit_2);
                    appednew(copyCurrentObject2, "Fy", ui.YEdit_2);
                    appednew(copyCurrentObject2, "Fz", ui.ZEdit_2);
                    appednew(copyCurrentObject2, "Fw", ui.WEdit_2);
                    appednew(copyCurrentObject2, "Umin", ui.umin_2);
                    appednew(copyCurrentObject2, "Umax", ui.umax_2);
                    appednew(copyCurrentObject2, "Vmin", ui.vmin_2);
                    appednew(copyCurrentObject2, "Vmax", ui.vmax_2);
                    if (copyCurrentObject2["Grid"].isArray())
                    {
                        array = copyCurrentObject2["Grid"].toArray();
                        int pos=2*IndexcurrentComponent;
                        array.append((array.at(pos).toString()));
                        array.append((array.at(pos+1).toString()));
                        copyCurrentObject2["Grid"] = array;
                    }
                    else
                        copyCurrentObject2.remove("Grid");
                    if(copyCurrentObject["Param4D"].isObject())
                        copyCurrentObject["Param4D"] = copyCurrentObject2;
                    else
                        copyCurrentObject["Param4D_C"] = copyCurrentObject2;
                }
                else
                {
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Component", ui.paramNameEdit_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fx", ui.XEdit_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fy", ui.YEdit_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fz", ui.ZEdit_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Fw", ui.WEdit_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Umin", ui.umin_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Umax", ui.umax_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Vmin", ui.vmin_2);
                    insertat(IndexcurrentComponent, copyCurrentObject2, "Vmax", ui.vmax_2);

                    if(copyCurrentObject["Param4D"].isObject())
                        copyCurrentObject["Param4D"] = copyCurrentObject2;
                    else
                        copyCurrentObject["Param4D_C"] = copyCurrentObject2;
                }
            }
        }
    }
}

void DrawingOptions::RunUpdatedJObject(QJsonObject &CurrentObject)
{
    if (IndexcurrentComponent != -1)
    {
        if (CurrentObject["Iso3D"].isObject())
        {
            CurrentObject.remove("Param3D");CurrentObject.remove("Param3D_C");
            CurrentObject.remove("Param4D");CurrentObject.remove("Param4D_C");
            CurrentObject.remove("ParIso");
            DrawJsonModel(CurrentObject);
        }
        else if (CurrentObject["Param3D"].isObject() || CurrentObject["Param3D_C"].isObject())
        {
            CurrentObject.remove("Iso3D");
            CurrentObject.remove("Param4D");CurrentObject.remove("Param4D_C");
            CurrentObject.remove("ParIso");
            DrawJsonModel(CurrentObject);
        }
        else if (CurrentObject["Param4D"].isObject() || CurrentObject["Param4D_C"].isObject())
        {
            CurrentObject.remove("Iso3D");
            CurrentObject.remove("Param3D");CurrentObject.remove("Param3D_C");
            CurrentObject.remove("ParIso");
            DrawJsonModel(CurrentObject);
        }
        else
        {
            CurrentObject.remove("Iso3D");
            CurrentObject.remove("Param3D");
            CurrentObject.remove("Param4D");
            CurrentObject.remove("Param3D_C");
            CurrentObject.remove("Param4D_C");
            DrawJsonModel(CurrentObject);
        }
    }
}

void DrawingOptions::on_updateButton_clicked()
{
    QJsonObject CurrentObject = MathmodRef->RootObjet.CurrentJsonObject;
    QJsonObject parisoComponent;
    if (CurrentObject["ParIso"].isArray())
    {
        QJsonArray listeObj = CurrentObject["ParIso"].toArray();
        QJsonArray listeIsoObj;
        QJsonArray listeParObj;
        for (int i = 0; i < listeObj.size(); i++)
            if ((listeObj[i].toObject())["Iso3D"].isObject())
                listeIsoObj.append(listeObj[i].toObject());
            else
                listeParObj.append(listeObj[i].toObject());
        int page = ui.parisocomboBox->currentIndex();
        if (page == 1) // Iso3D
        {
            parisoComponent = listeIsoObj[0].toObject();
            on_updateJObject(parisoComponent);
            QJsonArray newlisteObj;
            newlisteObj.append(parisoComponent);
            if (listeParObj.size() > 0)
                newlisteObj.append(listeParObj[0].toObject());
            CurrentObject["ParIso"] = newlisteObj;
            RunUpdatedJObject(CurrentObject);
        }
        else if (page == 0)   // Param3D
        {
            parisoComponent = listeParObj[0].toObject();
            on_updateJObject(parisoComponent);
            QJsonArray newlisteObj;
            newlisteObj.append(parisoComponent);
            if (listeIsoObj.size() > 0)
                newlisteObj.append(listeIsoObj[0].toObject());
            CurrentObject["ParIso"] = newlisteObj;
            RunUpdatedJObject(CurrentObject);
        }
    }
    else
    {
        CurrentObject.remove("ParIso");
        on_updateJObject(CurrentObject);
        RunUpdatedJObject(CurrentObject);
    }
    PreviousJsonObject(CurrentObject);
}

void DrawingOptions::on_updateParam_clicked()
{
    on_updateButton_clicked();
    PreviousJsonObject(MathmodRef->RootObjet.CurrentJsonObject);
}

void DrawingOptions::on_actionPolygonWavefront_obj_triggered()
{
    MathmodRef->SaveSceneAsObjPoly();
}

void DrawingOptions::on_actionColorPolygonWavefront_obj_triggered()
{
    MathmodRef->SaveSceneAsObjPoly(1);
}

void DrawingOptions::on_linecolumn_2_valueChanged(int value)
{
    ui.ParamgroupBox_2->setTitle("Grid(u,v)/MaxGrid = (" + QString::number(value) +
                                 ", " + QString::number(value) +") / "+QString::number(Parameters->ParMaxGrid));
    if (!MathmodRef->ParObjet->isRunning())
    {
        (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray()) ?
        MathmodRef->linecolumn_valueChanged(value, PARISO_TYPE) : MathmodRef->linecolumn_valueChanged(value, PAR_TYPE);
    }
    else
    {
        ui.uv->blockSignals(true);
        ui.uv->setChecked(false);
        ui.uv->blockSignals(false);
        MathmodRef->uvactivated = -1;
    }
}

void DrawingOptions::on_lineScrollBar_valueChanged(int value)
{
    ui.ParamgroupBox_2->setTitle(
        "Grid(u,v)/MaxGrid = (" + QString::number(value) + ", " +
        QString::number(MathmodRef->ParObjet->Ugrid) +") / "+QString::number(Parameters->ParMaxGrid));
    if (!MathmodRef->ParObjet->isRunning())
    {
        MathmodRef->line_valueChanged(value);
    }
    else
    {
        ui.uv->blockSignals(true);
        ui.uv->setChecked(false);
        ui.uv->blockSignals(false);
        MathmodRef->uvactivated = -1;
    }
}

void DrawingOptions::on_coloneScrollBar_valueChanged(int value)
{
    ui.ParamgroupBox_2->setTitle(
        "Param Grid(u,v)/MaxGrid = (" +
        QString::number(MathmodRef->ParObjet->Vgrid) + ", " +
        QString::number(value) +") / "+QString::number(Parameters->ParMaxGrid));
    if (!MathmodRef->ParObjet->isRunning())
    {
        MathmodRef->column_valueChanged(value);
    }
    else
    {
        ui.uv->blockSignals(true);
        ui.uv->setChecked(false);
        ui.uv->blockSignals(false);
        MathmodRef->uvactivated = -1;
    }
}
void DrawingOptions::on_IsoComponent_activated(int index)
{
    UpdateDescription(index, ISO_TYPE, MathmodRef->RootObjet.CurrentTreestruct);
    updateShowIsoCmp(index);
    // Sync the viewer's yellow mesh lines with the selection.
    MathmodRef->setSelectedComponent(globalIndexFor(index, ISO_TYPE));
}
void DrawingOptions::updateShowParComp(int index)
{
    if(MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[index])
    {
        ui.ShowParComp->setChecked(true);
        ui.ShowParComp->setText(tr("Hide"));
    }
    else
    {
        ui.ShowParComp->setChecked(false);
        ui.ShowParComp->setText(tr("Show"));
    }
}
void DrawingOptions::updateShowIsoCmp(int index)
{
    uint idx=0;
    if(!MathmodRef->LocalScene.componentsinfos.pariso)
        idx = index;
    else
        idx = MathmodRef->LocalScene.componentsinfos.NbComponentsType[0]+index;
    if(MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[idx])
    {
        ui.ShowIsoComp->setChecked(true);
        ui.ShowIsoComp->setText(tr("Hide"));
    }
    else
    {
        ui.ShowIsoComp->setChecked(false);
        ui.ShowIsoComp->setText(tr("Show"));
    }
}
void DrawingOptions::on_ParamComponent_activated(int index)
{
    UpdateDescription(index, PAR_TYPE, MathmodRef->RootObjet.CurrentTreestruct);
    updateShowParComp(index);
    // Sync the viewer's yellow mesh lines with the selection.
    MathmodRef->setSelectedComponent(globalIndexFor(index, PAR_TYPE));
}
uint DrawingOptions::globalIndexFor(int localIndex, ModelType type) const
{
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    if (ci.pariso && type == ISO_TYPE)
        return ci.NbComponentsType[0] + uint(localIndex);
    return uint(localIndex);
}

void DrawingOptions::syncCompoundSelectionCombos(uint globalIndex)
{
    // Reflect the selection in the single shared component combo (colors and
    // image-texture sections): a single selected component shows its name
    // (the target is that component); several selected components show
    // "Selected" (the target is the whole selection set).
    const auto &sel = MathmodRef->selectedComponents();
    int selectedCount = 0;
    for (const auto &b : sel)
        if (b)
            selectedCount++;
    ui.comboBoxColorComponent->blockSignals(true);
    if (selectedCount > 1)
        ui.comboBoxColorComponent->setCurrentIndex(ComboSelectedIndex);
    else
        ui.comboBoxColorComponent->setCurrentIndex(int(globalIndex) + 2);
    ui.comboBoxColorComponent->blockSignals(false);
    RefreshColorSliders();
    RefreshImageTexturePathLabel(ui.comboBoxColorComponent->currentIndex());
}

void DrawingOptions::resetCompoundSelectionCombos()
{
    // The selection is cleared: the target reverts to "All" (every component).
    ui.comboBoxColorComponent->blockSignals(true);
    ui.comboBoxColorComponent->setCurrentIndex(ComboAllIndex);
    ui.comboBoxColorComponent->blockSignals(false);
    RefreshColorSliders();
    RefreshImageTexturePathLabel(ComboAllIndex);
}

void DrawingOptions::deselectCompoundSelection()
{
    MathmodRef->setSelectedComponent(UINT_MAX);
    resetCompoundSelectionCombos();
}

void DrawingOptions::replaceSelectionFlow(uint globalIndex)
{
    // Map the global component index to the local combo index of the side it
    // belongs to, then route through the same selection flow as the combos
    // (description, Show/Hide checkbox, IndexcurrentComponent, viewer's yellow
    // mesh lines).
    const auto &cur = MathmodRef->RootObjet.CurrentJsonObject;
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    const bool pariso = cur["ParIso"].isArray();
    uint total = 0;
    for (uint n : ci.NbComponentsType) total += n;
    if (globalIndex >= total)
        return; // stale/out-of-range index: leave the selection unchanged

    uint typeStart = 0, type = 0;
    for (uint i = 0; i < ci.NbComponentsType.size(); i++)
    {
        if (globalIndex < typeStart + ci.NbComponentsType[i]) { type = i; break; }
        typeStart += ci.NbComponentsType[i];
    }
    const uint local = globalIndex - typeStart;
    QComboBox *combo = nullptr;
    bool isoSide = false;
    bool is4D = false;
    if (pariso)
    {
        // ParIso: type 0 = param, type 1 = iso.
        isoSide = (type == 1);
    }
    else
    {
        isoSide = cur["Iso3D"].isObject();
        is4D = (cur["Param4D"].isObject() || cur["Param4D_C"].isObject());
    }
    if (isoSide)
        combo = ui.IsoComponent;
    else if (is4D)
        combo = ui.ParamComponent_2;
    else
        combo = ui.ParamComponent;
    // Reflect the selection in the combo (blocked so the change does not
    // re-enter the activated handler), then route through the same selection
    // flow as the combos.
    if (!combo || local >= (uint)combo->count())
        return; // stale/out-of-range local index: leave the selection unchanged
    combo->blockSignals(true);
    combo->setCurrentIndex(local);
    combo->blockSignals(false);
    if (isoSide)
        on_IsoComponent_activated(local);
    else if (is4D)
        on_ParamComponent_2_activated(local);
    else
        on_ParamComponent_activated(local);
    // Reflect the selection in the colors and image-texture compound
    // selection combos.
    syncCompoundSelectionCombos(globalIndex);
}

void DrawingOptions::reflectPrimarySelection(uint primary)
{
    // Reflect the primary (most-recently-selected) compound in the Model
    // Details combo, the description, the Show/Hide checkbox, and the shared
    // Colors/Textures Component combo — without re-entering the
    // combo-activated flow (which would replace the selection).
    const auto &cur = MathmodRef->RootObjet.CurrentJsonObject;
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    const bool pariso = cur["ParIso"].isArray();
    uint typeStart = 0, type = 0;
    for (uint i = 0; i < ci.NbComponentsType.size(); i++)
    {
        if (primary < typeStart + ci.NbComponentsType[i]) { type = i; break; }
        typeStart += ci.NbComponentsType[i];
    }
    const uint local = primary - typeStart;
    bool isoSide = false;
    bool is4D = false;
    if (pariso)
    {
        // ParIso: type 0 = param, type 1 = iso.
        isoSide = (type == 1);
    }
    else
    {
        isoSide = cur["Iso3D"].isObject();
        is4D = (cur["Param4D"].isObject() || cur["Param4D_C"].isObject());
    }
    QComboBox *combo = nullptr;
    if (isoSide)
        combo = ui.IsoComponent;
    else if (is4D)
        combo = ui.ParamComponent_2;
    else
        combo = ui.ParamComponent;
    if (!combo || local >= (uint)combo->count())
        return; // stale/out-of-range local index: leave the selection unchanged
    combo->blockSignals(true);
    combo->setCurrentIndex(local);
    combo->blockSignals(false);
    // Description + Show/Hide for the primary (the on_*_activated handlers
    // would replace the selection; replicate their side effects only).
    if (isoSide)
    {
        UpdateDescription(local, ISO_TYPE, MathmodRef->RootObjet.CurrentTreestruct);
        updateShowIsoCmp(local);
    }
    else if (is4D)
    {
        UpdateDescription(local, PAR_4D_TYPE, MathmodRef->RootObjet.CurrentTreestruct);
    }
    else
    {
        UpdateDescription(local, PAR_TYPE, MathmodRef->RootObjet.CurrentTreestruct);
        updateShowParComp(local);
    }
    syncCompoundSelectionCombos(primary);
}

QString DrawingOptions::componentNameForGlobalIndex(uint g) const
{
    const auto &cur = MathmodRef->RootObjet.CurrentJsonObject;
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    const bool pariso = cur["ParIso"].isArray();
    uint typeStart = 0, type = 0;
    for (uint i = 0; i < ci.NbComponentsType.size(); i++)
    {
        if (g < typeStart + ci.NbComponentsType[i]) { type = i; break; }
        typeStart += ci.NbComponentsType[i];
    }
    if (g >= typeStart + ci.NbComponentsType[type])
        return QString(); // stale/out-of-range index
    const uint local = g - typeStart;
    bool isoSide = false;
    bool is4D = false;
    if (pariso)
    {
        isoSide = (type == 1);
    }
    else
    {
        isoSide = cur["Iso3D"].isObject();
        is4D = (cur["Param4D"].isObject() || cur["Param4D_C"].isObject());
    }
    QComboBox *combo = nullptr;
    if (isoSide)
        combo = ui.IsoComponent;
    else if (is4D)
        combo = ui.ParamComponent_2;
    else
        combo = ui.ParamComponent;
    if (!combo || local >= (uint)combo->count())
        return QString();
    return combo->itemText(local);
}

void DrawingOptions::selectCompoundWithMode(uint globalIndex, const QString &mode)
{
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    uint total = 0;
    for (uint n : ci.NbComponentsType) total += n;
    if (globalIndex >= total)
        return; // stale/out-of-range index: leave the selection unchanged

    if (mode == "replace")
    {
        replaceSelectionFlow(globalIndex);
        return;
    }
    // add / toggle: toggle this compound in the selection (add is a no-op
    // when the compound is already selected), then reflect the primary.
    const bool already = MathmodRef->isComponentSelected(globalIndex);
    if (mode == "toggle" || !already)
        MathmodRef->toggleSelectedComponent(globalIndex);
    const uint primary = MathmodRef->selectedComponent();
    if (primary == UINT_MAX)
        resetCompoundSelectionCombos();
    else
        reflectPrimarySelection(primary);
}

void DrawingOptions::on_viewerPicked(uint globalIndex, bool additive)
{
    // Viewer Alt+Left-Click: map the global component index to the local combo
    // index of the side it belongs to, then route through the same selection
    // flow as the combos (description, Show/Hide checkbox, IndexcurrentComponent,
    // viewer's yellow mesh lines). additive (Ctrl held) toggles the hit in the
    // multi-selection instead of replacing it.
    const auto &ci = MathmodRef->LocalScene.componentsinfos;
    uint total = 0;
    for (uint n : ci.NbComponentsType) total += n;
    if (globalIndex >= total)
        return; // stale/out-of-range index: leave the selection unchanged

    const bool alreadySelected = MathmodRef->isComponentSelected(globalIndex);

    // Per-component toggle-deselect: a second Alt+Click on a selected compound
    // removes just that compound (the yellow lines of the others remain and
    // the colors/image-texture combos reflect the primary).
    if (additive || alreadySelected)
    {
        MathmodRef->toggleSelectedComponent(globalIndex);
        const uint primary = MathmodRef->selectedComponent();
        if (primary == UINT_MAX)
            resetCompoundSelectionCombos();
        else
            reflectPrimarySelection(primary);
        return;
    }

    replaceSelectionFlow(globalIndex);
}
void DrawingOptions::on_xyzcheckBox2_clicked()
{
    MathmodRef->LocalScene.animxyz *= -1;
}
void DrawingOptions::on_xycheckBox2_clicked()
{
    MathmodRef->LocalScene.animx *= -1;
}
void DrawingOptions::on_xyhorizontalScrollBar2_valueChanged(int value)
{
    MathmodRef->LocalScene.animxValueStep = float(value) / 4;
}
void DrawingOptions::on_xzcheckBox2_clicked()
{
    MathmodRef->LocalScene.animy *= -1;
}
void DrawingOptions::on_xzhorizontalScrollBar2_valueChanged(int value)
{
    MathmodRef->LocalScene.animyValueStep = float(value) / 4;
}
void DrawingOptions::on_yzcheckBox2_clicked()
{
    MathmodRef->LocalScene.animz *= -1;
}
void DrawingOptions::on_yzhorizontalScrollBar2_valueChanged(int value)
{
    MathmodRef->LocalScene.animzValueStep = float(value) / 4;
}
void DrawingOptions::on_InitMatrix_2_clicked()
{
    MathmodRef->LocalScene.RotStrength =
        MathmodRef->LocalScene.animxValueStep =
            MathmodRef->LocalScene.animyValueStep =
                MathmodRef->LocalScene.animzValueStep = 0.0;
}
void DrawingOptions::on_xycheckBox_clicked()
{
    MathmodRef->ParObjet->tetaxy_ok *= -1;
}
void DrawingOptions::on_xyhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetaxy = value / 4.0;
}
void DrawingOptions::on_xzcheckBox_clicked()
{
    MathmodRef->ParObjet->tetaxz_ok *= -1;
}
void DrawingOptions::on_xzhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetaxz = value / 4.0;
}
void DrawingOptions::on_yzcheckBox_clicked()
{
    MathmodRef->ParObjet->tetayz_ok *= -1;
}
void DrawingOptions::on_yzhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetayz = value / 4.0;
}
void DrawingOptions::on_xwcheckBox_clicked()
{
    MathmodRef->ParObjet->tetaxw_ok *= -1;
}
void DrawingOptions::on_xwhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetaxw = value / 4.0;
}
void DrawingOptions::on_ywcheckBox_clicked()
{
    MathmodRef->ParObjet->tetayw_ok *= -1;
}
void DrawingOptions::on_ywhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetayw = value / 4.0;
}
void DrawingOptions::on_zwcheckBox_clicked()
{
    MathmodRef->ParObjet->tetazw_ok *= -1;
}
void DrawingOptions::on_zwhorizontalScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->tetazw = value / 4.0;
}
void DrawingOptions::on_linecolumn_3_valueChanged(int value)
{
    ui.ParamgroupBox_3->setTitle("Grid(u,v)/MaxGrid = (" + QString::number(value) +
                                 ", " + QString::number(value) +") / "+QString::number(Parameters->ParMaxGrid));
    if (!MathmodRef->ParObjet->isRunning())
    {
        MathmodRef->linecolumn_valueChanged_2(value);
    }
    else
    {
        ui.uv4D->blockSignals(true);
        ui.uv4D->setChecked(false);
        ui.uv4D->blockSignals(false);
        MathmodRef->uvactivated4D = -1;
    }
}
void DrawingOptions::oncolor_4activated(int index)
{
    MathmodRef->colorstypeParam(index);
}
void DrawingOptions::on_uv4D_clicked()
{
    MathmodRef->slot_uv4D_clicked();
}
void DrawingOptions::on_uv_clicked()
{
    (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray()) ?
    MathmodRef->slot_uv_clicked(PARISO_TYPE) : MathmodRef->slot_uv_clicked(PAR_TYPE);
}
void DrawingOptions::on_InitMatrix_clicked()
{
    MathmodRef->ParObjet->mat4D.unit();
    on_calculate_clicked();
}
void DrawingOptions::on_ActivateCND_clicked(bool checked)
{
    ui.CNDgroupBox->setEnabled(checked);
    MathmodRef->LocalScene.activarecnd = checked;
    MathmodRef->update();
}
void DrawingOptions::on_TCNDcheckBox_clicked(bool checked)
{
    MathmodRef->LocalScene.cndoptions[3] = checked;
    MathmodRef->update();
}
void DrawingOptions::on_FCNDcheckBox_clicked(bool checked)
{
    MathmodRef->LocalScene.cndoptions[0] = checked;
    MathmodRef->update();
}
void DrawingOptions::on_TNCNDcheckBox_clicked(bool checked)
{
    MathmodRef->LocalScene.cndoptions[4] = checked;
    MathmodRef->update();
}
void DrawingOptions::on_FNCNDcheckBox_clicked(bool checked)
{
    MathmodRef->LocalScene.cndoptions[1] = checked;
    MathmodRef->update();
}
void DrawingOptions::on_TBordercheckBox_clicked(bool checked)
{
    MathmodRef->LocalScene.cndoptions[2] = checked;
    MathmodRef->update();
}
void DrawingOptions::on_actionMesh_triggered()
{
    MathmodRef->Mesh();
}
QJsonObject DrawingOptions::Modeltype(const QJsonObject &jsObj)
{
    QJsonObject tmp;
    if(jsObj["Iso3D"].isObject())
        tmp["Iso3D"]= jsObj["Iso3D"].toObject();
    else
        if(jsObj["Par3D"].isObject())
            tmp["Par3D"]= jsObj["Par3D"].toObject();
    else
        if(jsObj["Par3D_C"].isObject())
            tmp["Par3D_C"]= jsObj["Par3D_C"].toObject();
    else
        if(jsObj["Par4D"].isObject())
            tmp["Par4D"]= jsObj["Par4D"].toObject();
    else
        if(jsObj["Par4D_C"].isObject())
            tmp["Par4D_C"]= jsObj["Par4D_C"].toObject();
    else
        if(jsObj["ParIso"].isObject())
            tmp["ParIso"]= jsObj["ParIso"].toObject();
    else
        if(jsObj["Sliders"].isObject())
            tmp["Sliders"]= jsObj["Sliders"].toObject();
    return tmp;
}
void DrawingOptions::PreviousJsonObject(const QJsonObject &jsObj)
{
    //Store current JsonObject
    MathmodRef->RootObjet.PreviousJsonObject.append(jsObj);
    MathmodRef->RootObjet.IndexCurrentJsonObject = MathmodRef->RootObjet.PreviousJsonObject.size()-1;
}
void DrawingOptions::on_calculate_clicked()
{
    QJsonObject tmp;
    on_InitTButton_clicked();
    Run_JsonObject_activeted();
    PreviousJsonObject(MathmodRef->RootObjet.CurrentJsonObject);
}
void DrawingOptions::on_actionAbout_2_triggered()
{
    ab.show();
}
void DrawingOptions::on_actionLoad_json_script_triggered()
{
    LoadNewFileModels(true);
}
void DrawingOptions::on_actionScreenshot_triggered()
{
    videoplay();
}
void DrawingOptions::on_actionEditor_triggered()
{
    editorwin();
}
void DrawingOptions::on_cut_clicked()
{
    if (ui.IsoComponent->count() > 1)
    {
        ui.isoNameEdit->setText("");
        on_updateButton_clicked();
    }
    else
    {
        QMessageBox msgBox;
        msgBox.setText(tr("There is only one component"));
        msgBox.exec();
    }
}
void DrawingOptions::on_actionConvert_K3DS_script_triggered()
{
    LoadK3DSurfScript("", 1);
}
void DrawingOptions::on_ParamComponent_2_activated(int index)
{
    UpdateDescription(index, PAR_4D_TYPE,
                      MathmodRef->RootObjet.CurrentTreestruct);
    // Sync the viewer's yellow mesh lines with the selection.
    MathmodRef->setSelectedComponent(globalIndexFor(index, PAR_4D_TYPE));
}
void DrawingOptions::on_updateParam_2_clicked()
{
    on_updateButton_clicked();
    PreviousJsonObject(MathmodRef->RootObjet.CurrentJsonObject);
}
void DrawingOptions::Multiplier(int x, int y, int z, QJsonObject &iso,
                                int index)
{
    QString Minx, Miny, Minz, Maxx, Maxy, Maxz;
    QString Difx, Dify, Difz;
    QString componentName, fct, cnd, grid;
    QJsonArray oldminx, oldminy, oldminz, oldmaxx, oldmaxy, oldmaxz, oldcmpname,
               oldfxyz, oldcnd, oldgrid;
    bool cndb = false;
    bool gridb = false;
    oldminx = iso["Iso3D"].toObject()["Xmin"].toArray();
    oldminy = iso["Iso3D"].toObject()["Ymin"].toArray();
    oldminz = iso["Iso3D"].toObject()["Zmin"].toArray();
    oldmaxx = iso["Iso3D"].toObject()["Xmax"].toArray();
    oldmaxy = iso["Iso3D"].toObject()["Ymax"].toArray();
    oldmaxz = iso["Iso3D"].toObject()["Zmax"].toArray();
    oldcmpname = iso["Iso3D"].toObject()["Component"].toArray();
    oldfxyz = iso["Iso3D"].toObject()["Fxyz"].toArray();
    if ((gridb = (iso["Iso3D"].toObject()["Grid"].isArray())))
        grid =
            (oldgrid = iso["Iso3D"].toObject()["Grid"].toArray())[index].toString();
    if ((cndb = (iso["Iso3D"].toObject()["Cnd"].isArray())))
        cnd = (oldcnd = iso["Iso3D"].toObject()["Cnd"].toArray())[index].toString();
    componentName = oldcmpname[index].toString();


    //************//


    QJsonArray ConstArraytmp, ConstArray, SlidersArray;
    QString CutWidth;
    QJsonObject tmpJsObj;

    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    CutWidth    = "((CutWidth"+QString::number(OpIndex)+"-50)/10)";
    ConstArray.append("CutWidth"+QString::number(OpIndex)+" = 60");
    //Add Slider
    tmpJsObj = iso["Sliders"].toObject();
    SlidersArray = tmpJsObj["Name"].toArray();
    SlidersArray.append("CutWidth"+QString::number(OpIndex));
    tmpJsObj["Name"] = SlidersArray;
    SlidersArray = tmpJsObj["Position"].toArray();
    SlidersArray.append("60");
    tmpJsObj["Position"] = SlidersArray;
    SlidersArray = tmpJsObj["Max"].toArray();
    SlidersArray.append("100");
    tmpJsObj["Max"] = SlidersArray;
    SlidersArray = tmpJsObj["Min"].toArray();
    SlidersArray.append("-100");
    tmpJsObj["Min"] = SlidersArray;
    SlidersArray = tmpJsObj["Step"].toArray();
    SlidersArray.append("1");
    tmpJsObj["Step"] = SlidersArray;
    iso["Sliders"] = tmpJsObj;



    //************//
    fct = oldfxyz[index].toString();
    Minx = "(" + oldminx[index].toString() + ")";
    Miny = "(" + oldminy[index].toString() + ")";
    Minz = "(" + oldminz[index].toString() + ")";
    Maxx = "(" + oldmaxx[index].toString() + ")";
    Maxy = "(" + oldmaxy[index].toString() + ")";
    Maxz = "(" + oldmaxz[index].toString() + ")";
    Difx = "((" + Maxx + "-" + Minx + ")/" + QString::number(x) + ")";
    Dify = "((" + Maxy + "-" + Miny + ")/" + QString::number(y) + ")";
    Difz = "((" + Maxz + "-" + Minz + ")/" + QString::number(z) + ")";
    int l = 0;
    for (int i = 0; i < x; i++)
        for (int j = 0; j < y; j++)
            for (int k = 0; k < z; k++)
            {
                oldminx.append(Minx + "+" + QString::number(i) + "*" + Difx +"+"+CutWidth);
                oldmaxx.append(Minx + "+" + QString::number(i + 1) + "*" + Difx +"-"+CutWidth);
                oldminy.append(Miny + "+" + QString::number(j) + "*" + Dify +"+"+CutWidth);
                oldmaxy.append(Miny + "+" + QString::number(j + 1) + "*" + Dify +"-"+CutWidth);
                oldminz.append(Minz + "+" + QString::number(k) + "*" + Difz +"+"+CutWidth);
                oldmaxz.append(Minz + "+" + QString::number(k + 1) + "*" + Difz +"-"+CutWidth);
                oldcmpname.append(componentName + QString::number(l));
                oldfxyz.append(fct);
                if (cndb)
                    oldcnd.append(cnd);
                if (gridb)
                    oldgrid.append(grid);
                l++;
            }
    oldminx.removeAt(index);
    oldminy.removeAt(index);
    oldminz.removeAt(index);
    oldmaxx.removeAt(index);
    oldmaxy.removeAt(index);
    oldmaxz.removeAt(index);
    oldcmpname.removeAt(index);
    oldfxyz.removeAt(index);
    if (cndb)
        oldcnd.removeAt(index);
    if (gridb)
        oldgrid.removeAt(index);
    QJsonObject tmp = iso["Iso3D"].toObject();
    tmp["Xmin"] = oldminx;
    tmp["Ymin"] = oldminy;
    tmp["Zmin"] = oldminz;
    tmp["Xmax"] = oldmaxx;
    tmp["Ymax"] = oldmaxy;
    tmp["Zmax"] = oldmaxz;
    tmp["Component"] = oldcmpname;
    tmp["Fxyz"] = oldfxyz;
    if (cndb)
        tmp["Cnd"] = oldcnd;
    if (gridb)
        tmp["Grid"] = oldgrid;
    iso["Iso3D"] = tmp;
}
void DrawingOptions::UpdateGuiMaxgrid()
{
    int maxgrd = int(Parameters->IsoMaxGrid);
    ui.xyzg->blockSignals(true);
    ui.xyzg->setMaximum(maxgrd);
    ui.xyzg->setValue(int(InitIsoGrid));
    ui.Isogroupbox->setTitle("Iso Grid/Max Grid ("+QString::number(int(InitIsoGrid)) +"/500 ) :");
    ui.xyzg->blockSignals(false);
    ui.linecolumn_2->blockSignals(true);
    ui.linecolumn_2->setMaximum(int(Parameters->ParMaxGrid));
    ui.linecolumn_2->setValue(int(InitParGrid));
    ui.linecolumn_2->blockSignals(false);
    ui.linecolumn_3->blockSignals(true);
    ui.linecolumn_3->setMaximum(int(Parameters->ParMaxGrid));
    ui.linecolumn_3->setValue(int(InitParGrid));
    ui.linecolumn_3->blockSignals(false);
}
void DrawingOptions::UpdateGui()
{

    UpdateGuiMaxgrid();
    ListeModelTexture LstModelTexture = (Parameters->LoadCollectionModels(
            JSONMathModels, MathmodRef->collection));
    // Load the script containing isosurface and parametric formulas:
    ui.choice->insertItems(0, LstModelTexture.listeModels);
    ui.comboBoxTexture->insertItems(0, LstModelTexture.listeTextures);
    ui.comboBoxPigment->insertItems(0, LstModelTexture.listePigments);
    // Block signals while populating: inserting the first item changes the
    // current index (-1 -> 0) and would fire currentIndexChanged, resetting
    // rayTracerMaterialIndex to "None" on every UpdateGui.
    ui.comboBoxRayTracerMaterial->blockSignals(true);
    ui.comboBoxRayTracerMaterial->insertItems(0, LstModelTexture.listeMaterials);
    ui.comboBoxRayTracerMaterial->blockSignals(false);
    MathmodRef->setInfoVisible(infos == 1);
    AddListModels();

    // Threads setting:
    SetThreadValues(Threads);
    // OpenGl specular:
    SetSpecularValues(Parameters->Specular);
    // OpenGl shininess:
    SetShininessValue(Parameters->Shininess);
    // OpenGl diffuse:
    SetDiffuseValues(Parameters->Diffuse);
    // OpenGl Ambient:
    SetAmbientValues(Parameters->Ambient);
    // Gl Front Face Suupport

    if(!Parameters->glFrontFacingSupport)
        SetglFrontFacingSupport();

    QList<int> Sizes1;
    Sizes1 << 750 << 650;
    ui.splitter_9->setSizes(Sizes1);

    // Pigment/texture
    ui.textureEdit->hide();
    // Hide all sliders
    HideSliders();

    // Script Editor font size
    ui.ScriptEditor->setFontPointSize(Parameters->scripteditorfontsize);

    resize(1350, 700);
}
void DrawingOptions::on_TimeStepScrollBar_valueChanged(int value)
{
    double P = 1.0 / double(value);
    uint maxnbthreads = MathmodRef->IsoObjet->WorkerThreadsNumber;
    ui.label_5->setText("1/" + QString::number(value));
    MathmodRef->IsoObjet->masterthread->pace = P;
    for (uint nbthreds = 0; nbthreds < maxnbthreads - 1; nbthreds++)
        MathmodRef->IsoObjet->workerthreads[nbthreds].pace = P;
    MathmodRef->ParObjet->masterthread->pace = P;
    for (uint nbthreds = 0; nbthreds < maxnbthreads - 1; nbthreds++)
        MathmodRef->ParObjet->workerthreads[nbthreds].pace = P;
}
void DrawingOptions::on_InitTButton_clicked()
{
    uint maxnbthreads = MathmodRef->IsoObjet->WorkerThreadsNumber;
    MathmodRef->IsoObjet->masterthread->stepMorph = 0;
    for (uint nbthreds = 0; nbthreds < maxnbthreads - 1; nbthreds++)
        MathmodRef->IsoObjet->workerthreads[nbthreds].stepMorph = 0;
    MathmodRef->ParObjet->masterthread->stepMorph = 0;
    for (uint nbthreds = 0; nbthreds < maxnbthreads - 1; nbthreds++)
        MathmodRef->ParObjet->workerthreads[nbthreds].stepMorph = 0;
}
void DrawingOptions::ShowErrorMessage(QJsonParseError &err, QString &script)
{
    QString sortie;
    QMessageBox message;
    message.setWindowTitle(tr("Error at : "));
    sortie = (script);
    int before, after;
    if (sortie.length() > (err.offset + 30))
        after = 30;
    else
        after = sortie.length() - err.offset;
    sortie.truncate(err.offset + after);
    if (err.offset - 30 > 0)
        before = 30;
    else
        before = 0;
    sortie = sortie.remove(0, err.offset - before);
    sortie.replace("\t", " ");
    sortie.replace("\n", " ");
    sortie.insert(before, " >>> Error <<< ");
    message.setText(tr("Error : ") + err.errorString() +
                    " at position: " + QString::number(err.offset) +
                    "\n\n***********\n" + "..." + sortie + "...");
    message.adjustSize();
    message.exec();
    return;
}
void DrawingOptions::ReadCollectionFile(QString JsonFileName,
        QJsonObject &js)
{
    QJsonParseError err;
    QString sortie;
    QFile JsonFile(JsonFileName);
    if (!JsonFile.exists())
    {
        QFile file2(":/mathmodcollection_empty.js");
        file2.copy(JsonFileName);
        QFile::setPermissions(JsonFileName,
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    QFile file(JsonFileName);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        QJsonDocument doc = QJsonDocument::fromJson(
                                ((file.readAll()).trimmed())
                                .replace("\n", "")
                                .replace("\t", "")
                                .replace("DOTSYMBOL", Parameters->dotsymbol.toStdString().c_str()),
                                &err);
        if (err.error)
        {
            QMessageBox message;
            message.setWindowTitle(tr("Error at : ") + JsonFileName);
            file.close();
            if (file.open(QIODevice::ReadOnly | QIODevice::Text))
            {
                sortie = (file.readAll());
                int before, after;
                if (sortie.length() > (err.offset + 30))
                    after = 30;
                else
                    after = sortie.length() - err.offset;
                sortie.truncate(err.offset + after);
                if (err.offset - 30 > 0)
                    before = 30;
                else
                    before = 0;
                sortie = sortie.remove(0, err.offset - before);
                sortie.replace("\t", " ");
                sortie.replace("\n", " ");
                sortie.insert(before, " >>> Error <<< ");
                message.setText(tr("Error : ") + err.errorString() +
                                " at position: " + QString::number(err.offset) +
                                "\n\n***********\n" + "..." + sortie + "...");
                message.adjustSize();
                message.exec();
                file.close();
            }
            return;
        }
        js = doc.object();
        file.close();
    }
    return;
}
void DrawingOptions::SaveToFile_CurentMathModel(
    QJsonObject CurrentJsonObject)
{
    QString fileName = QFileDialog::getSaveFileName(this, "Save to file", "",
                       "JSON Files (*.js)");
    if (fileName != "")
    {
        QJsonObject collection;
        ReadCollectionFile(fileName, collection);
        QJsonDocument document;
        if (collection["MathModels"].isArray())
        {
            QJsonArray array = collection["MathModels"].toArray();
            array.append(CurrentJsonObject);
            collection["MathModels"] = array;
            document.setObject(collection);
            QFile f(fileName);
            if (f.open(QIODevice::ReadWrite | QIODevice::Text))
            {
                QTextStream t(&f);
                QString tmp = QString(document.toJson()).toLatin1();
                t << tmp.toUtf8();
                f.close();
            }
        }
    }
}
void DrawingOptions::on_pushButton_2_clicked()
{
    QJsonParseError err;
    QString sortie;
    QString script =
        ui.ScriptEditor->toPlainText().trimmed().replace("\n", "").replace("\t", "").replace("DOTSYMBOL", Parameters->dotsymbol.toStdString().c_str());
    QJsonDocument doc = QJsonDocument::fromJson(script.toUtf8(), &err);
    if (err.error)
    {
        ShowErrorMessage(err, script);
        return;
    }
    SaveToFile_CurentMathModel(doc.object());
}
void DrawingOptions::on_pushButton_3_clicked()
{
    ui.isoNameEdit->setText(ui.isoNameEdit->toPlainText() + "_01");
    on_updateButton_clicked();
}
void DrawingOptions::on_cut_2_clicked()
{
    if (ui.ParamComponent->count() > 1)
    {
        ui.paramNameEdit->setText("");
        on_updateButton_clicked();
    }
    else
    {
        QMessageBox msgBox;
        msgBox.setText("Only one component in this mathematical model.");
        msgBox.exec();
    }
}
void DrawingOptions::on_pushButton_4_clicked()
{
    ui.paramNameEdit->setText(ui.paramNameEdit->toPlainText() + "_01");
    on_updateButton_clicked();
}
void DrawingOptions::on_color_5_activated(int index)
{
    MathmodRef->colorstypeParIso(index);
    RefreshColorSliders();
}
void DrawingOptions::on_transparent_ParIso_valueChanged(int value)
{
    const int colortype = ui.color_5->currentIndex();
    if (colortype == 0 || colortype == 1) // per-component (front/back)
    {
        for (const auto &g : comboTargetComponents())
            MathmodRef->transparency(value, int(g));
    }
    else // Grid/BackGround: global (the target is irrelevant)
        MathmodRef->transparency(value, -1);
}

void DrawingOptions::RefreshColorSliders()
{
    // Refresh the Colors tab sliders from the stored colors of the target
    // component (or the global grid/background color when Grid/BackGround is
    // the selected target). For "All"/"Selected" targets, the stored values
    // of the primary target component are shown (the edit applies to the
    // whole target set).
    const int colortype = ui.color_5->currentIndex();
    auto &scene = MathmodRef->LocalScene;
    float r = 0.0f, g = 0.0f, b = 0.0f, t = 1.0f;
    if (colortype == 0) // Front Surface (per component)
    {
        const uint target = comboTargetPrimary();
        if (target == UINT_MAX || target >= 100)
            return;
        int base = target * 4;
        r = scene.frontcols[base + 0];
        g = scene.frontcols[base + 1];
        b = scene.frontcols[base + 2];
        t = scene.frontcols[base + 3];
    }
    else if (colortype == 1) // Back Surface (per component)
    {
        const uint target = comboTargetPrimary();
        if (target == UINT_MAX || target >= 100)
            return;
        int base = target * 4;
        r = scene.backcols[base + 0];
        g = scene.backcols[base + 1];
        b = scene.backcols[base + 2];
        t = scene.backcols[base + 3];
    }
    else if (colortype == 2) // Grid (global)
    {
        r = scene.gridcol[0];
        g = scene.gridcol[1];
        b = scene.gridcol[2];
        t = scene.gridcol[3];
    }
    else // BackGround (global)
    {
        r = scene.groundcol[0];
        g = scene.groundcol[1];
        b = scene.groundcol[2];
        t = scene.groundcol[3];
    }
    ui.red_ParIso->blockSignals(true);
    ui.green_ParIso->blockSignals(true);
    ui.blue_ParIso->blockSignals(true);
    ui.transparent_ParIso->blockSignals(true);
    ui.red_ParIso->setValue(int(r * 255.0f + 0.5f));
    ui.green_ParIso->setValue(int(g * 255.0f + 0.5f));
    ui.blue_ParIso->setValue(int(b * 255.0f + 0.5f));
    ui.transparent_ParIso->setValue(int(t * 255.0f + 0.5f));
    ui.red_ParIso->blockSignals(false);
    ui.green_ParIso->blockSignals(false);
    ui.blue_ParIso->blockSignals(false);
    ui.transparent_ParIso->blockSignals(false);
}

void DrawingOptions::on_comboBoxColorComponent_currentIndexChanged(int index)
{
    RefreshColorSliders();
    RefreshImageTexturePathLabel(index);
}

void DrawingOptions::RefreshImageTexturePathLabel(int index)
{
    if (index < 0)
    {
        ui.labelImageTexturePath->setText("");
        return;
    }
    const auto targets = comboTargetComponents();
    if (targets.isEmpty())
    {
        ui.labelImageTexturePath->setText("(no image)");
        return;
    }
    // Single target: show its path (same as before). Multiple targets: show
    // the shared path when all target components carry the same image,
    // "(mixed)" when they differ, "(no image)" when none carries an image.
    QString common;
    bool anyPath = false;
    bool mixed = false;
    for (const auto &g : targets)
    {
        const QString path = MathmodRef->ImageTexturePathForComponent(g);
        if (path.isEmpty())
            continue;
        if (!anyPath)
        {
            common = path;
            anyPath = true;
            continue;
        }
        if (path != common)
            mixed = true;
    }
    if (!anyPath)
        ui.labelImageTexturePath->setText("(no image)");
    else if (mixed)
        ui.labelImageTexturePath->setText("(mixed)");
    else
        ui.labelImageTexturePath->setText(common);
}

QVector<uint> DrawingOptions::comboTargetComponents() const
{
    const int index = ui.comboBoxColorComponent->currentIndex();
    const int total = qMax(0, ui.comboBoxColorComponent->count() - 2);
    if (index == ComboAllIndex)
    {
        // "All": every component of the CURRENT model. Derive the count from
        // the meshed component ranges instead of the shared combo entries:
        // the combo is only refreshed by the model-selection path, so after
        // an editor Run (or with a stale/empty combo) the entry count would
        // not match the model — and an empty target list silently turned
        // texture/pigment/color application into a no-op.
        const uint n = uint(MathmodRef->LocalScene.componentsinfos.ParisoVertex.size() / 2);
        QVector<uint> out;
        out.reserve(int(n));
        for (uint g = 0; g < n; g++)
            out.append(g);
        return out;
    }
    if (index == ComboSelectedIndex)
    {
        // "Selected": the viewer's selection set (only the components that
        // still exist in the current model).
        QVector<uint> out;
        const auto &sel = MathmodRef->selectedComponents();
        for (uint g = 0; g < sel.size(); g++)
            if (sel[g] && g < uint(total))
                out.append(g);
        return out;
    }
    if (index < 0 || index > total + 1)
        return {};
    const uint globalIndex = uint(index - 2);
    return {globalIndex};
}

uint DrawingOptions::comboTargetPrimary() const
{
    const auto targets = comboTargetComponents();
    if (targets.isEmpty())
        return UINT_MAX;
    // Prefer the viewer's primary (most-recently-selected) component when it
    // is in the target set; otherwise fall back to the first target.
    const uint primary = MathmodRef->selectedComponent();
    for (const auto &g : targets)
        if (g == primary)
            return primary;
    return targets.first();
}

void DrawingOptions::UpdateComponentCombo()
{
    // Build the global list of component names for the current script (the
    // same order as the componentsinfos.NbComponentsType entries). The Colors/
    // Textures tab shares ONE component combo for both the colors and the
    // image-texture sections. The combo's first two entries are the "All" and
    // "Selected" targets; component names start at index 2.
    QStringList names;
    if (MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray())
    {
        for (const auto &ts : MathmodRef->RootObjet.CurrentParisoTreestruct)
            names.append(ts.Component);
    }
    else
    {
        names.append(MathmodRef->RootObjet.CurrentTreestruct.Component);
    }
    ui.comboBoxColorComponent->clear();
    QStringList head{"All", "Selected"};
    ui.comboBoxColorComponent->addItems(head);
    ui.comboBoxColorComponent->addItems(names);
    // A new model is rendered: the target resets to "All" (every component).
    ui.comboBoxColorComponent->setCurrentIndex(names.size() > 0 ? 0 : -1);
    MathmodRef->ResizeImageTextureComponents(uint(names.size()));
    RefreshColorSliders();
    RefreshImageTexturePathLabel(ui.comboBoxColorComponent->currentIndex());
}
void DrawingOptions::on_comboBoxTexture_activated(int index)
{
    if (index <= 0)
        return;
    QJsonObject preset = MathmodRef->collection.JTextures[index - 1].toObject();
    ui.textureEdit->setText(QString(QJsonDocument(preset).toJson()));
    // Apply the preset to the current target components only (the viewer's
    // selection, the "All"/"Selected" targets, or a single component) -
    // never globally, and never via a full model re-parse. ParIso models
    // have no refresh path: the preset stays edit-text only.
    if (!MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray())
    {
        const auto targets = comboTargetComponents();
        const QJsonObject textureBlock = preset["Texture"].toObject();
        for (const auto &g : targets)
            MathmodRef->SetComponentTexture(g, textureBlock, false);
        RefreshComponentTextureColors(false);
    }
}
void DrawingOptions::on_comboBoxPigment_activated(int index)
{
    if (index <= 0)
        return;
    QJsonObject preset = MathmodRef->collection.JPigments[index - 1].toObject();
    ui.textureEdit->setText(QString(QJsonDocument(preset).toJson()));
    // See on_comboBoxTexture_activated for the per-component flow.
    if (!MathmodRef->RootObjet.CurrentJsonObject["ParIso"].isArray())
    {
        const auto targets = comboTargetComponents();
        const QJsonObject pigmentBlock = preset["Pigment"].toObject();
        for (const auto &g : targets)
            MathmodRef->SetComponentTexture(g, pigmentBlock, true);
        RefreshComponentTextureColors(true);
    }
}

void DrawingOptions::RefreshComponentTextureColors(bool isPigment)
{
    // ParIso models have no refresh path (pre-existing behavior).
    const auto &j = MathmodRef->RootObjet.CurrentJsonObject;
    if (j["ParIso"].isArray())
        return;
    const bool isIso = j["Iso3D"].isObject();
    const int type = isIso ? 1 : 0;
    if (isPigment)
        MathmodRef->CalculatePigmentPoints(type);
    else
        MathmodRef->CalculateTexturePoints(type);
    MathmodRef->LocalScene.componentsinfos.Interleave = true;
    MathmodRef->update();
}
void DrawingOptions::on_actionTrianglesWavefront_obj_triggered()
{
    MathmodRef->SaveSceneAsObjTrian();
}
void DrawingOptions::on_actionColorTrianglesWavefront_obj_triggered()
{
    MathmodRef->SaveSceneAsObjTrian(1);
}
void DrawingOptions::on_ShowtextureScript_clicked()
{
    static int show = -1;
    show *= -1;
    if (show == 1)
    {
        ui.textureEdit->show();
        ui.ShowtextureScript->setText("Hide Script");
    }
    else
    {
        ui.textureEdit->hide();
        ui.ShowtextureScript->setText("Show Script");
    }
}
void DrawingOptions::on_pushButton_5_clicked()
{
    QJsonParseError err;
    QString script = ui.textureEdit->toPlainText().trimmed().replace("\n", "").replace("\t", "").replace("DOTSYMBOL", Parameters->dotsymbol.toStdString().c_str());
    QJsonDocument doc = QJsonDocument::fromJson(script.toUtf8(), &err);
    if (err.error)
    {
        ShowErrorMessage(err, script);
        return;
    }
    QJsonObject tmp = doc.object();
    if (tmp["Texture"].isObject())
    {
        MathmodRef->collection.JTextures[ui.comboBoxTexture->currentIndex() - 1] =doc.object();
        on_comboBoxTexture_activated(ui.comboBoxTexture->currentIndex());
    }
    else
    {
        MathmodRef->collection.JPigments[ui.comboBoxPigment->currentIndex() - 1] =doc.object();
        on_comboBoxPigment_activated(ui.comboBoxPigment->currentIndex());
    }
}

void DrawingOptions::on_pushButtonClearTexture_clicked()
{
    if (ui.comboBoxColorComponent->count() <= 2)
        return;
    const auto targets = comboTargetComponents();
    if (targets.isEmpty())
        return;
    for (const auto &component : targets)
        MathmodRef->ClearComponentTexture(component);
    // ParIso models have no refresh path (pre-existing behavior).
    const auto &j = MathmodRef->RootObjet.CurrentJsonObject;
    if (j["ParIso"].isArray())
        return;
    // Turn the vertex-color flag off first: the refreshes below turn it back
    // on only if the model's global texture/pigment (or a remaining slot)
    // needs vertex colors. Without this reset a previously applied
    // per-component texture would keep showing stale vertex colors.
    if (MathmodRef->LocalScene.componentsinfos.ThereisRGBA.size() > 0)
        MathmodRef->LocalScene.componentsinfos.ThereisRGBA[0] = false;
    // Re-apply the model's global flow (texture or pigment - exactly one is
    // active for a model) so cleared components render with the model's own
    // colors. Slots are gone, so the slot pass is a no-op.
    const bool isIso = j["Iso3D"].isObject();
    const int type = isIso ? 1 : 0;
    MathmodRef->CalculateTexturePoints(type);
    MathmodRef->CalculatePigmentPoints(type);
    MathmodRef->LocalScene.componentsinfos.Interleave = true;
    MathmodRef->update();
}

void DrawingOptions::on_checkBoxImageTexture_toggled(bool checked)
{
    if (checked)
    {
        // No image loaded yet: ask the user for one.
        if (!MathmodRef->HasImageTexture())
        {
            ui.checkBoxImageTexture->setChecked(false);
            on_pushButtonChooseImage_clicked();
            return;
        }
        MathmodRef->EnableImageTexture(true);
    }
    else
    {
        MathmodRef->EnableImageTexture(false);
    }
}

void DrawingOptions::on_pushButtonChooseImage_clicked()
{
    if (ui.comboBoxColorComponent->count() <= 2)
        return;
    const auto targets = comboTargetComponents();
    if (targets.isEmpty())
        return;
    QString fileName = QFileDialog::getOpenFileName(
        this,
        "Choose Image Texture",
        "",
        "Images (*.png *.jpg *.jpeg *.bmp *.gif *.ppm *.pgm *.pbm *.pam *.pnm *.pfm *.psd *.svg);;All files (*)");
    if (fileName.isEmpty())
        return;
    // Load the image into every target component (All / Selected / one).
    for (const auto &component : targets)
    {
        if (!MathmodRef->LoadImageTexture(fileName, component))
            return;   // file not loadable: keep the previous image
    }
    RefreshImageTexturePathLabel(ui.comboBoxColorComponent->currentIndex());
    ui.checkBoxImageTexture->setChecked(true);
}

void DrawingOptions::on_pushButtonClearImage_clicked()
{
    if (ui.comboBoxColorComponent->count() <= 2)
        return;
    const auto targets = comboTargetComponents();
    if (targets.isEmpty())
        return;
    for (const auto &component : targets)
        MathmodRef->ClearImageTexture(component);
    if (!MathmodRef->HasImageTexture())
        ui.checkBoxImageTexture->setChecked(false);
    RefreshImageTexturePathLabel(ui.comboBoxColorComponent->currentIndex());
}

void DrawingOptions::on_comboBoxImageProjection_activated(int index)
{
    MathmodRef->SetImageTextureProjection(index);
}

void DrawingOptions::on_actionRayTrace_triggered()
{
    MathmodRef->rayTraceCurrentModel();
}

void DrawingOptions::on_C1ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 0);
}
void DrawingOptions::on_C2ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 1);
}
void DrawingOptions::on_C3ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 2);
}
void DrawingOptions::on_C4ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 3);
}
void DrawingOptions::on_C5ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 4);
}
void DrawingOptions::on_C6ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 5);
}
void DrawingOptions::on_C7ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 6);
}
void DrawingOptions::on_C8ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 7);
}
void DrawingOptions::on_C9ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 8);
}
void DrawingOptions::on_C10ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 9);
}
void DrawingOptions::on_C11ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 10);
}
void DrawingOptions::on_C12ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 11);
}
void DrawingOptions::on_C13ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 12);
}
void DrawingOptions::on_C14ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 13);
}
void DrawingOptions::on_C15ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 14);
}
void DrawingOptions::on_C16ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 15);
}
void DrawingOptions::on_C17ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 16);
}
void DrawingOptions::on_C18ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 17);
}
void DrawingOptions::on_C19ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 18);
}
void DrawingOptions::on_C20ScrollBar_valueChanged(int val)
{
    CScrollBar_valueChanged(val, 19);
}
void DrawingOptions::CScrollBar_valueChanged(int val, int idx)
{
    MathmodRef->LocalScene.slider = 1;
    MathmodRef->IsoObjet->masterthread->SliderValues[uint(idx)] =val;
    MathmodRef->ParObjet->masterthread->SliderValues[uint(idx)] =val;
    SliderArray[idx].SliderLabel->setText(qlstnames.at(idx) + " = " +QString::number(val));
    if (CurrentFormulaType == 2)
        MathmodRef->ProcessNewIsoSurface();
    else
        MathmodRef->ParametricSurfaceProcess(CurrentFormulaType);
    MathmodRef->LocalScene.slider = -1;
}
void DrawingOptions::on_PredefinedSets_activated(int index)
{
    indexcurrentSet = index;
    if (index > 0)
    {
        int size = (qlstnames.size());
        MathmodRef->LocalScene.slider = 1;
        for (int i = 0; i < size; ++i)
        {
            MathmodRef->IsoObjet->masterthread->SliderValues[uint(i)] =
                qlstPos.at(i + (index - 1) * size).toDouble();
            MathmodRef->ParObjet->masterthread->SliderValues[uint(i)] =
                qlstPos.at(i + (index - 1) * size).toDouble();
        }
        for (int sl = 0; sl < 20; sl++)
        {
            if (size >= (sl + 1))
            {
                (SliderArray[sl].SliderLabel)
                ->setText(qlstnames.at(sl) + " = " +qlstPos.at(sl + (index - 1) * size) + "(" +qlstStep.at(sl) + ")");
                (SliderArray[sl].SliderScrollBar)->blockSignals(true);
                if (qlstmin.size() > qlstnames.size())
                {
                    (SliderArray[sl].SliderScrollBar)->setMaximum(qlstmax.at(sl + (index - 1) * size).toInt());
                    (SliderArray[sl].SliderScrollBar)->setMinimum(qlstmin.at(sl + (index - 1) * size).toInt());
                    (SliderArray[sl].SliderScrollBar)->setSingleStep(qlstStep.at(sl + (index - 1) * size).toInt());
                    (SliderArray[sl].SliderLabel)->setText(qlstnames.at(sl) + " = " +qlstPos.at(sl + (index - 1) * size) + "(" +qlstStep.at(sl + (index - 1) * size) + ")");
                    (SliderArray[sl].SliderLabelMin)->setText(qlstmin.at(sl + (index - 1) * size));
                    (SliderArray[sl].SliderLabelMax)->setText(qlstmax.at(sl + (index - 1) * size));
                }
                (SliderArray[sl].SliderScrollBar)->setSliderPosition(qlstPos.at(sl + (index - 1) * size).toInt());
                (SliderArray[sl].SliderScrollBar)->blockSignals(false);
            }
        }
        // Draw
        if (CurrentFormulaType == 2)
            MathmodRef->ProcessNewIsoSurface();
        else
            MathmodRef->ParametricSurfaceProcess(CurrentFormulaType);
        MathmodRef->LocalScene.slider = -1;
    }
}
void DrawingOptions::CIndextoolButton_clicked(int idx)
{
    int range = (indexcurrentSet < 1)? (idx - 1) : (indexcurrentSet - 1) * qlstnames.size() + (idx - 1);
    sliderconf.currentSlider = (idx - 1);
    sliderconf.ui.MaxEdit->setText(qlstmax[range]);
    sliderconf.ui.MinEdit->setText(qlstmin[range]);
    sliderconf.ui.StepEdit->setText(qlstStep[range]);
    sliderconf.ui.PosEdit->setText(qlstPos[range]);
    sliderconf.ui.ParametersComboBox->blockSignals(true);
    sliderconf.ui.ParametersComboBox->setCurrentIndex(idx);
    sliderconf.ui.ParametersComboBox->blockSignals(false);
    sliderconf.show();
}
void DrawingOptions::on_C20toolButton_clicked()
{
    CIndextoolButton_clicked(20);
}
void DrawingOptions::on_C19toolButton_clicked()
{
    CIndextoolButton_clicked(19);
}
void DrawingOptions::on_C18toolButton_clicked()
{
    CIndextoolButton_clicked(18);
}
void DrawingOptions::on_C17toolButton_clicked()
{
    CIndextoolButton_clicked(17);
}
void DrawingOptions::on_C16toolButton_clicked()
{
    CIndextoolButton_clicked(16);
}
void DrawingOptions::on_C15toolButton_clicked()
{
    CIndextoolButton_clicked(15);
}
void DrawingOptions::on_C14toolButton_clicked()
{
    CIndextoolButton_clicked(14);
}
void DrawingOptions::on_C13toolButton_clicked()
{
    CIndextoolButton_clicked(13);
}
void DrawingOptions::on_C12toolButton_clicked()
{
    CIndextoolButton_clicked(12);
}
void DrawingOptions::on_C11toolButton_clicked()
{
    CIndextoolButton_clicked(11);
}
void DrawingOptions::on_C10toolButton_clicked()
{
    CIndextoolButton_clicked(10);
}
void DrawingOptions::on_C9toolButton_clicked()
{
    CIndextoolButton_clicked(9);
}
void DrawingOptions::on_C8toolButton_clicked()
{
    CIndextoolButton_clicked(8);
}
void DrawingOptions::on_C7toolButton_clicked()
{
    CIndextoolButton_clicked(7);
}
void DrawingOptions::on_C6toolButton_clicked()
{
    CIndextoolButton_clicked(6);
}
void DrawingOptions::on_C5toolButton_clicked()
{
    CIndextoolButton_clicked(5);
}
void DrawingOptions::on_C4toolButton_clicked()
{
    CIndextoolButton_clicked(4);
}
void DrawingOptions::on_C3toolButton_clicked()
{
    CIndextoolButton_clicked(3);
}
void DrawingOptions::on_C2toolButton_clicked()
{
    CIndextoolButton_clicked(2);
}
void DrawingOptions::on_C1toolButton_clicked()
{
    CIndextoolButton_clicked(1);
}
void DrawingOptions::clear_slider()
{
    MathmodRef->IsoObjet->masterthread->SliderNames.clear();
    MathmodRef->IsoObjet->masterthread->SliderValues.clear();
    MathmodRef->ParObjet->masterthread->SliderNames.clear();
    MathmodRef->ParObjet->masterthread->SliderValues.clear();
}
void DrawingOptions::update_slider_param()
{
    int SliderIndex = sliderconf.currentSlider;
    for (int sl = 0; sl < 20; sl++)
    {
        if (SliderIndex == sl)
        {
            qlstmax[sl] = sliderconf.ui.MaxEdit->text();
            qlstmin[sl] = sliderconf.ui.MinEdit->text();
            qlstStep[sl] = sliderconf.ui.StepEdit->text();
            qlstPos[sl] = sliderconf.ui.PosEdit->text();
            (SliderArray[sl].SliderScrollBar)->blockSignals(true);
            (SliderArray[sl].SliderScrollBar)->setMaximum(qlstmax.at(sl).toInt());
            (SliderArray[sl].SliderScrollBar)->setMinimum(qlstmin.at(sl).toInt());
            (SliderArray[sl].SliderScrollBar)->setSingleStep(qlstStep.at(sl).toInt());
            (SliderArray[sl].SliderScrollBar)->setPageStep(qlstStep.at(sl).toInt());
            (SliderArray[sl].SliderScrollBar)->setSliderPosition(qlstPos.at(sl).toInt());
            (SliderArray[sl].SliderLabel)->setText(qlstnames.at(sl) + " = " + qlstPos.at(sl) + "(" +qlstStep.at(sl) + ")");
            (SliderArray[sl].SliderLabelMin)->setText(qlstmin.at(sl));
            (SliderArray[sl].SliderLabelMax)->setText(qlstmax.at(sl));
            (SliderArray[sl].SliderScrollBar)->blockSignals(false);
            MathmodRef->IsoObjet->masterthread->SliderNames.push_back(qlstnames.at(sl).toStdString());
            MathmodRef->ParObjet->masterthread->SliderNames.push_back(qlstnames.at(sl).toStdString());
            MathmodRef->IsoObjet->masterthread->SliderValues.push_back(qlstPos.at(sl).toDouble());
            MathmodRef->ParObjet->masterthread->SliderValues.push_back(qlstPos.at(sl).toDouble());
        }
    }
    // Draw
    MathmodRef->LocalScene.slider = 1;
    if (CurrentFormulaType == 2)
        MathmodRef->ProcessNewIsoSurface();
    else
        MathmodRef->ParametricSurfaceProcess(CurrentFormulaType);
    MathmodRef->LocalScene.slider = -1;
}
void DrawingOptions::on_AddSetButton_clicked()
{
    QJsonArray array1, array2, array3, array4, array5;
    QJsonObject tmp, tmp2;
    tmp = MathmodRef->RootObjet.CurrentJsonObject;
    tmp2 = tmp["Sliders"].toObject();
    array2 = tmp2["Position"].toArray();
    array3 = tmp2["Min"].toArray();
    array4 = tmp2["Max"].toArray();
    array5 = tmp2["Step"].toArray();
    int size = qlstnames.size();
    if (tmp2["SetNames"].isArray())
    {
        array1 = tmp2["SetNames"].toArray();
        array1.append("Objet_"+QString::number(tmp2["SetNames"].toArray().size()));
    }
    else
        tmp2.remove("SetNames");
    for (int sl = 0; sl < 20; sl++)
    {
        if (size >= (sl + 1))
        {
            array2.append(QString::number((SliderArray[sl].SliderScrollBar)->sliderPosition()));
            array3.append(QString::number((SliderArray[sl].SliderScrollBar)->minimum()));
            array4.append(QString::number((SliderArray[sl].SliderScrollBar)->maximum()));
            array5.append(QString::number((SliderArray[sl].SliderScrollBar)->singleStep()));
        }
    }
    if (tmp2["SetNames"].isArray())
    {
        tmp2["SetNames"] = array1;
    }
    else
        tmp2.remove("SetNames");
    tmp2["Position"] = array2;
    tmp2["Min"] = array3;
    tmp2["Max"] = array4;
    tmp2["Step"] = array5;
    tmp["Sliders"] = tmp2;
    DrawJsonModel(tmp);
}
void DrawingOptions::on_CutSetButton_clicked()
{
    int size2 = qlstPos.size();
    int size = qlstnames.size();
    if (size2 >= 2 * size)
    {
        QJsonArray array1, array2, array3, array4, array5;
        QJsonObject tmp, tmp2;
        tmp = MathmodRef->RootObjet.CurrentJsonObject;
        tmp2 = tmp["Sliders"].toObject();
        if (tmp2["SetNames"].isArray())
        {
            array1 = tmp2["SetNames"].toArray();
            array1.removeAt(indexcurrentSet - 1);
        }
        array2 = tmp2["Position"].toArray();
        for (int i = 0; i < size; i++)
            array2.removeAt((indexcurrentSet - 1) * size);
        array3 = tmp2["Min"].toArray();
        for (int i = 0; i < size; i++)
            array3.removeAt((indexcurrentSet - 1) * size);
        array4 = tmp2["Max"].toArray();
        for (int i = 0; i < size; i++)
            array4.removeAt((indexcurrentSet - 1) * size);
        array5 = tmp2["Step"].toArray();
        for (int i = 0; i < size; i++)
            array5.removeAt((indexcurrentSet - 1) * size);
        if (tmp2["SetNames"].isArray())
        {
            tmp2["SetNames"] = array1;
        }
        else
            tmp2.remove("SetNames");
        tmp2["Position"] = array2;
        tmp2["Min"] = array3;
        tmp2["Max"] = array4;
        tmp2["Step"] = array5;
        tmp["Sliders"] = tmp2;
        DrawJsonModel(tmp);
    }
}
void DrawingOptions::on_AddParam_clicked()
{
    addnewparam.ui.NameEdit->setText("ParamName");
    addnewparam.ui.MaxEdit->setText("50");
    addnewparam.ui.MinEdit->setText("0");
    addnewparam.ui.StepEdit->setText("1");
    addnewparam.ui.PosEdit->setText("10");
    addnewparam.show();
}
void DrawingOptions::on_CutParam_clicked()
{
    int index = ui.ParametersList->currentIndex();
    if (index > 0)
    {
        QJsonArray array2;
        QJsonObject tmp, tmp2;
        int names, position;
        tmp = MathmodRef->RootObjet.CurrentJsonObject;
        tmp2 = tmp["Sliders"].toObject();
        array2 = tmp2["Name"].toArray();
        names = array2.size();
        array2.removeAt(index - 1);
        tmp2["Name"] = array2;
        array2 = tmp2["Max"].toArray();
        position = array2.size();
        for (int i = 0; i * names < position; i++)
            array2.removeAt(index - 1 - i + i * names);
        tmp2["Max"] = array2;
        array2 = tmp2["Min"].toArray();
        position = array2.size();
        for (int i = 0; i * names < position; i++)
            array2.removeAt(index - 1 - i + i * names);
        tmp2["Min"] = array2;
        array2 = tmp2["Step"].toArray();
        position = array2.size();
        for (int i = 0; i * names < position; i++)
            array2.removeAt(index - 1 - i + i * names);
        tmp2["Step"] = array2;
        array2 = tmp2["Position"].toArray();
        position = array2.size();
        for (int i = 0; i * names < position; i++)
            array2.removeAt(index - 1 - i + i * names);
        tmp2["Position"] = array2;
        tmp["Sliders"] = tmp2;
        DrawJsonModel(tmp);
    }
}
void DrawingOptions::add_new_param()
{
    QJsonArray array2;
    QJsonObject tmp, tmp2;
    int names, position;
    tmp = MathmodRef->RootObjet.CurrentJsonObject;
    tmp2 = tmp["Sliders"].toObject();
    array2 = tmp2["Name"].toArray();
    names = array2.empty() ? 0 : array2.size();
    array2.append(addnewparam.ui.NameEdit->text());
    tmp2["Name"] = array2;
    array2 = tmp2["Position"].toArray();
    position = array2.empty() ? 0 : array2.size();
    if (names == 0)
        array2.append(addnewparam.ui.PosEdit->text());
    else
        for (int i = 1; i * names <= position; i++)
            array2.insert(i * names + i - 1, addnewparam.ui.PosEdit->text());
    tmp2["Position"] = array2;
    array2 = tmp2["Max"].toArray();
    position = array2.empty() ? 0 : array2.size();
    if (names == 0)
        array2.append(addnewparam.ui.MaxEdit->text());
    else
        for (int i = 1; i * names <= position; i++)
            array2.insert(i * names + i - 1, addnewparam.ui.MaxEdit->text());
    tmp2["Max"] = array2;
    array2 = tmp2["Min"].toArray();
    position = array2.empty() ? 0 : array2.size();
    if (names == 0)
        array2.append(addnewparam.ui.MinEdit->text());
    else
        for (int i = 1; i * names <= position; i++)
            array2.insert(i * names + i - 1, addnewparam.ui.MinEdit->text());
    tmp2["Min"] = array2;
    array2 = tmp2["Step"].toArray();
    position = array2.empty() ? 0 : array2.size();
    if (names == 0)
        array2.append(addnewparam.ui.StepEdit->text());
    else
        for (int i = 1; i * names <= position; i++)
            array2.insert(i * names + i - 1, addnewparam.ui.StepEdit->text());
    tmp2["Step"] = array2;
    tmp["Sliders"] = tmp2;
    DrawJsonModel(tmp);
}
void DrawingOptions::update_infos_param(int index)
{
    CIndextoolButton_clicked(index);
    sliderconf.currentSlider = index - 1;
}
void DrawingOptions::on_actionFrames_triggered()
{
    MathmodRef->frames_clicked();
}
void DrawingOptions::SetSpecularValues(int *spec)
{
    ui.red_Specular->blockSignals(true);
    ui.red_Specular->setSliderPosition(spec[0]);
    ui.red_Specular->blockSignals(false);
    ui.green_Specular->blockSignals(true);
    ui.green_Specular->setSliderPosition(spec[1]);
    ui.green_Specular->blockSignals(false);
    ui.blue_Specular->blockSignals(true);
    ui.blue_Specular->setSliderPosition(spec[2]);
    ui.blue_Specular->blockSignals(false);
    ui.transparent_Specular->blockSignals(true);
    ui.transparent_Specular->setSliderPosition(spec[3]);
    ui.transparent_Specular->blockSignals(false);
    MathmodRef->lightSpecular[0]= Parameters->Specular[0]/100.0f;
    MathmodRef->lightSpecular[1]= Parameters->Specular[1]/100.0f;
    MathmodRef->lightSpecular[2]= Parameters->Specular[2]/100.0f;
    MathmodRef->lightSpecular[3]= Parameters->Specular[3]/100.0f;
}
void DrawingOptions::SetDiffuseValues(int *spec)
{
    ui.red_Diffuse->blockSignals(true);
    ui.red_Diffuse->setSliderPosition(spec[0]);
    ui.red_Diffuse->blockSignals(false);
    ui.green_Diffuse->blockSignals(true);
    ui.green_Diffuse->setSliderPosition(spec[1]);
    ui.green_Diffuse->blockSignals(false);
    ui.blue_Diffuse->blockSignals(true);
    ui.blue_Diffuse->setSliderPosition(spec[2]);
    ui.blue_Diffuse->blockSignals(false);
    ui.transparent_Diffuse->blockSignals(true);
    ui.transparent_Diffuse->setSliderPosition(spec[3]);
    ui.transparent_Diffuse->blockSignals(false);
    MathmodRef->lightDiffuse[0]= Parameters->Diffuse[0]/100.0f;
    MathmodRef->lightDiffuse[1]= Parameters->Diffuse[1]/100.0f;
    MathmodRef->lightDiffuse[2]= Parameters->Diffuse[2]/100.0f;
    MathmodRef->lightDiffuse[3]= Parameters->Diffuse[3]/100.0f;
}
void DrawingOptions::SetAmbientValues(int *spec)
{
    ui.red_Ambient->blockSignals(true);
    ui.red_Ambient->setSliderPosition(spec[0]);
    ui.red_Ambient->blockSignals(false);
    ui.green_Ambient->blockSignals(true);
    ui.green_Ambient->setSliderPosition(spec[1]);
    ui.green_Ambient->blockSignals(false);
    ui.blue_Ambient->blockSignals(true);
    ui.blue_Ambient->setSliderPosition(spec[2]);
    ui.blue_Ambient->blockSignals(false);
    ui.transparent_Ambient->blockSignals(true);
    ui.transparent_Ambient->setSliderPosition(spec[3]);
    ui.transparent_Ambient->blockSignals(false);
    MathmodRef->lightAmbient[0]= Parameters->Ambient[0]/100.0f;
    MathmodRef->lightAmbient[1]= Parameters->Ambient[1]/100.0f;
    MathmodRef->lightAmbient[2]= Parameters->Ambient[2]/100.0f;
    MathmodRef->lightAmbient[3]= Parameters->Ambient[3]/100.0f;
}
void DrawingOptions::SetThreadValues(int *thread)
{
    ui.ThreadNumberScrollBar->blockSignals(true);
    ui.ThreadNumberScrollBar->setSliderPosition(thread[0]);
    ui.ThreadNumberScrollBar->setMinimum(thread[1]);
    ui.ThreadNumberScrollBar->setMaximum(thread[2]);
    ui.ThreadgroupBox->setTitle(
        "Threads: " + QString::number(ui.ThreadNumberScrollBar->minimum()) +
        "  <  " + QString::number(thread[0]) + "  <  " +
        QString::number(ui.ThreadNumberScrollBar->maximum()));
    ui.ThreadNumberScrollBar->blockSignals(false);
}
void DrawingOptions::SetShininessValue(int shin)
{
    ui.ShininessScrollBar->blockSignals(true);
    ui.ShininessScrollBar->setSliderPosition(shin);
    ui.ShininessScrollBar->blockSignals(false);
    MathmodRef->LocalScene.shininess = Parameters->Shininess;
}
void DrawingOptions::SetglFrontFacingSupport()
{
    ui.GLFrontSurfaceSupport->blockSignals(true);
    ui.GLFrontSurfaceSupport->setChecked(false);
    ui.GLFrontSurfaceSupport->blockSignals(false);
    MathmodRef->LocalScene.glFrontFacingSupport = 0;
}
void DrawingOptions::on_red_Specular_valueChanged(int value)
{
    MathmodRef->redSpec(value);
    if (ui.GcheckBox->isChecked())
    {
        ui.green_Specular->blockSignals(true);
        ui.green_Specular->setSliderPosition(value);
        ui.green_Specular->blockSignals(false);
        MathmodRef->greenSpec(value);
    }
    if (ui.BcheckBox->isChecked())
    {
        ui.blue_Specular->blockSignals(true);
        ui.blue_Specular->setSliderPosition(value);
        ui.blue_Specular->blockSignals(false);
        MathmodRef->blueSpec(value);
    }
}
void DrawingOptions::on_green_Specular_valueChanged(int value)
{
    MathmodRef->greenSpec(value);
    if (ui.RcheckBox->isChecked())
    {
        ui.red_Specular->blockSignals(true);
        ui.red_Specular->setSliderPosition(value);
        ui.red_Specular->blockSignals(false);
        MathmodRef->redSpec(value);
    }
    if (ui.BcheckBox->isChecked())
    {
        ui.blue_Specular->blockSignals(true);
        ui.blue_Specular->setSliderPosition(value);
        ui.blue_Specular->blockSignals(false);
        MathmodRef->blueSpec(value);
    }
}
void DrawingOptions::on_blue_Specular_valueChanged(int value)
{
    MathmodRef->blueSpec(value);
    if (ui.GcheckBox->isChecked())
    {
        ui.green_Specular->blockSignals(true);
        ui.green_Specular->setSliderPosition(value);
        ui.green_Specular->blockSignals(false);
        MathmodRef->greenSpec(value);
    }
    if (ui.RcheckBox->isChecked())
    {
        ui.red_Specular->blockSignals(true);
        ui.red_Specular->setSliderPosition(value);
        ui.red_Specular->blockSignals(false);
        MathmodRef->redSpec(value);
    }
    //MathmodRef->InitSpecularParameters();
}
void DrawingOptions::on_transparent_Specular_valueChanged(int value)
{
    MathmodRef->transSpec(value);
}
void DrawingOptions::on_ShininessScrollBar_valueChanged(int value)
{
    MathmodRef->Shininess(value);
}
void DrawingOptions::on_ThreadNumberScrollBar_valueChanged(int value)
{
    MathmodRef->ParObjet->UpdateThredsNumber(uint(value));
    MathmodRef->IsoObjet->UpdateThredsNumber(uint(value));
    ui.ThreadgroupBox->setTitle(
        "Threads: " + QString::number(ui.ThreadNumberScrollBar->minimum()) +
        "  <  " + QString::number(value) + "  <  " +
        QString::number(ui.ThreadNumberScrollBar->maximum()));
}
void DrawingOptions::on_StopCalculationsButton_clicked()
{
    MathmodRef->IsoObjet->stopcalculations(true);
    MathmodRef->ParObjet->stopcalculations(true);
}
void DrawingOptions::on_stopButton_clicked()
{
    on_StopCalculationsButton_clicked();
}
void DrawingOptions::on_actionScripts_selection_triggered()
{
    select.show();
}
void DrawingOptions::on_actionAnimation_Rotation_triggered()
{
    MathmodRef->anim();
}
void DrawingOptions::on_actionMorph_use_t_parameter_triggered()
{
    MathmodRef->morph();
}
void DrawingOptions::on_TreeViewButton_clicked()
{
    ShowCurrentObjectTree = !ShowCurrentObjectTree;
    if (ShowCurrentObjectTree)
    {
        UpdateTreeObject();
        ui.ObjectClasseCurrent->show();
    }
    else
    {
        UpdateTreeObject();
        ui.ObjectClasseCurrent->hide();
    }
}
void DrawingOptions::on_ObjectClasseCurrent_clicked(const QModelIndex &idx)
{
    QModelIndex parentItem = idx.parent();
    if (!parentItem.isValid())
    {
        int row = idx.row();
        if (MathmodRef->RootObjet.CurrentParisoTreestruct.size() > 0 &&
                int(MathmodRef->RootObjet.CurrentParisoTreestruct.size()) > row)
            ui.parisocomboBox->setCurrentIndex(row);
    }
}
void DrawingOptions::on_parisocomboBox_currentIndexChanged(int index)
{
    if (index >= 0)
    {
        ModelType type = MathmodRef->RootObjet.CurrentParisoTreestruct[index].type;
        if (type == ISO_TYPE)
            UpdateIsoModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[index]);
        else if (type == PAR_TYPE)
            UpdatePar3DModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[index]);
        else if (type == PAR_4D_TYPE)
            UpdatePar4DModelDetailsPage(MathmodRef->RootObjet.CurrentParisoTreestruct[index]);
    }
}
void DrawingOptions::on_ApplypushButton_clicked()
{
    int maxisogrid = 0;
    bool IsInt=false;
    QString maxtxt= ui.IsoMaxGridLineEdit->text().replace(" ", "");
    maxisogrid = maxtxt.toInt(&IsInt, 10);
    if ( IsInt && maxisogrid != Parameters->IsoMaxGrid)
    {
        Parameters->IsoMaxGrid = maxisogrid;
        ui.Isogroupbox->setTitle("Grid/MaxGrid = (" +
                                 QString::number(ui.xyzg->value()) + "/" +
                                 QString::number(maxisogrid) + ")");
        ui.xyzg->blockSignals(true);
        ui.xyzg->setMaximum(maxisogrid);
        ui.xyzg->blockSignals(false);
    }
    else
    {
        QMessageBox msgBox;
        msgBox.setText("Invalid number");
        msgBox.exec();
    }
}
void DrawingOptions::updateParametricGridSliders(int maxpargrid)
{
    Parameters->ParMaxGrid = maxpargrid;
    ui.linecolumn_2->blockSignals(true);
    ui.linecolumn_2->setMaximum(int(maxpargrid));
    ui.linecolumn_2->blockSignals(false);
    ui.linecolumn_3->blockSignals(true);
    ui.linecolumn_3->setMaximum(int(maxpargrid));
    ui.linecolumn_3->blockSignals(false);
    ui.ParamgroupBox_3->setTitle("Grid(u,v)/MaxGrid = ("+ QString::number(ui.linecolumn_3->value()) +
                                 ", " + QString::number(ui.linecolumn_3->value()) +")/"+QString::number(maxpargrid));
    ui.ParamgroupBox_2->setTitle("Grid(u,v)/MaxGrid = ("+ QString::number(ui.linecolumn_2->value()) +
                                 ", " + QString::number(ui.linecolumn_2->value()) +")/"+QString::number(maxpargrid));
}
void DrawingOptions::on_ApplypushButton_2_clicked()
{
    int maxpargrid = 0;
    bool IsInt=false;
    QString maxtxt= ui.ParMaxGridLineEdit->text().replace(" ", "");
    maxpargrid = maxtxt.toInt(&IsInt, 10);
    if ( IsInt && maxpargrid != Parameters->ParMaxGrid)
        updateParametricGridSliders(maxpargrid);

    else
    {
        QMessageBox msgBox;
        msgBox.setText("Invalid number");
        msgBox.exec();
    }
}
void DrawingOptions::on_ApplypushButton_3_clicked()
{
    int maxpargrid = 0;
    bool IsInt=false;
    QString maxtxt= ui.ParMaxGridLineEdit_2->text().replace(" ", "");
    maxpargrid = maxtxt.toInt(&IsInt, 10);
    if ( IsInt && maxpargrid != Parameters->ParMaxGrid)
        updateParametricGridSliders(maxpargrid);
    else
    {
        QMessageBox msgBox;
        msgBox.setText("Invalid number");
        msgBox.exec();
    }
}
#include <QDesktopServices>

void DrawingOptions::on_actionDocumentation_triggered()
{
    QString link = "";
    link  = ((Parameters->docabsolutepath) == "" ?
    (QString("file:///%1/%2")
     .arg(QApplication::applicationDirPath())
     .arg(Parameters->docpartialpath)):
    Parameters->docabsolutepath);
    link.contains("http") ? QDesktopServices::openUrl(link):
                            QDesktopServices::openUrl(QUrl(link, QUrl::TolerantMode));
}
void DrawingOptions::on_ScaleButton_clicked()
{
    bool valx=false, valy=false, valz=false;
    double fx = ui.lineEditSx->text().toDouble(&valx);
    double fy = ui.lineEditSy->text().toDouble(&valy);
    double fz = ui.lineEditSz->text().toDouble(&valz);
    if (valx && valy && valz)
    {
        MathmodRef->factx=fx;
        MathmodRef->facty=fy;
        MathmodRef->factz=fz;
    }
    else
    {
        QMessageBox msgBox;
        msgBox.setText("Invalid number");
        msgBox.exec();
    }
}
void DrawingOptions::on_ShowIsoComp_clicked()
{
    if(!ui.ShowIsoComp->isChecked())
    {
        ui.ShowIsoComp->setText(tr("Show"));
        if(!MathmodRef->LocalScene.componentsinfos.pariso)
            MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[IndexcurrentComponent]=false;
        else
            MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[MathmodRef->LocalScene.componentsinfos.NbComponentsType[0]+IndexcurrentComponent]=false;
    }
    else
    {
        ui.ShowIsoComp->setText(tr("Hide"));
        if(!MathmodRef->LocalScene.componentsinfos.pariso)
            MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[IndexcurrentComponent]=true;
        else
            MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[MathmodRef->LocalScene.componentsinfos.NbComponentsType[0]+IndexcurrentComponent]=true;
    }
    MathmodRef->update();
}
void DrawingOptions::on_ShowParComp_clicked()
{
    if(!ui.ShowParComp->isChecked())
    {
        ui.ShowParComp->setText(tr("Show"));
        MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[IndexcurrentComponent]=false;
    }
    else
    {
        ui.ShowParComp->setText(tr("Hide"));
        MathmodRef->LocalScene.componentsinfos.ShowParIsoCmp[IndexcurrentComponent]=true;
    }
    MathmodRef->update();
}
void DrawingOptions::on_actionAxe_triggered()
{
    MathmodRef->LocalScene.axe *=-1;
    MathmodRef->update();
}
void DrawingOptions::on_actionPlan_triggered()
{
    MathmodRef->LocalScene.plan *=-1;
    MathmodRef->update();
}
void DrawingOptions::on_red_Ambient_valueChanged(int value)
{
    MathmodRef->redAmb(value);
}
void DrawingOptions::on_green_Ambient_valueChanged(int value)
{
    MathmodRef->greenAmb(value);
}
void DrawingOptions::on_blue_Ambient_valueChanged(int value)
{
    MathmodRef->blueAmb(value);
}
void DrawingOptions::on_transparent_Ambient_valueChanged(int value)
{
    MathmodRef->transAmb(value);
}
void DrawingOptions::on_red_Diffuse_valueChanged(int value)
{
    MathmodRef->redDiff(value);
}
void DrawingOptions::on_green_Diffuse_valueChanged(int value)
{
    MathmodRef->greenDiff(value);
}
void DrawingOptions::on_blue_Diffuse_valueChanged(int value)
{
    MathmodRef->blueDiff(value);
}
void DrawingOptions::on_transparent_Diffuse_valueChanged(int value)
{
    MathmodRef->transDiff(value);
}
void DrawingOptions::on_GLFrontSurfaceSupport_clicked()
{
    if(!(ui.GLFrontSurfaceSupport->isChecked()))
        MathmodRef->glfrontfacesupp(0);
    else
        MathmodRef->glfrontfacesupp(1);
}
void DrawingOptions::on_actionbox_triggered()
{
    MathmodRef->boundingboxOk();
    MathmodRef->update();
}
void DrawingOptions::on_actionUndo_triggered()
{
    if(MathmodRef->RootObjet.IndexCurrentJsonObject>0)
    {
        DrawJsonModel(MathmodRef->RootObjet.PreviousJsonObject.at(MathmodRef->RootObjet.IndexCurrentJsonObject-1).toObject());
        MathmodRef->RootObjet.IndexCurrentJsonObject = (MathmodRef->RootObjet.IndexCurrentJsonObject-1);
    }
}
void DrawingOptions::on_actionRedo_triggered()
{
    if(MathmodRef->RootObjet.IndexCurrentJsonObject < MathmodRef->RootObjet.PreviousJsonObject.size()-1)
    {
        DrawJsonModel(MathmodRef->RootObjet.PreviousJsonObject.at(MathmodRef->RootObjet.IndexCurrentJsonObject+1).toObject());
        MathmodRef->RootObjet.IndexCurrentJsonObject = (MathmodRef->RootObjet.IndexCurrentJsonObject+1);
    }
}
void DrawingOptions::on_actionClear_triggered()
{
    MathmodRef->RootObjet.PreviousJsonObject = QJsonArray();
    MathmodRef->RootObjet.IndexCurrentJsonObject = -1;
}
void DrawingOptions::loadOperations(QJsonObject CurrentJsObject)
{
    if(CurrentJsObject.contains("Operations"))
    {
        QJsonObject Operations = CurrentJsObject["Operations"].toObject();
        QJsonArray OperationsList = Operations["OperationsList"].toArray();
        QJsonArray Operation;
        MathmodRef->ParObjet->OperationsTree.clear();
        MathmodRef->IsoObjet->OperationsTree.clear();
        for(int i=0; i<OperationsList.size(); i++)
        {
            Operation = OperationsList[i].toArray();
            QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
            if(TypeInfos.contains("PAR"))
            {
                if(TypeInfos.contains("THICK"))
                {
                    MathmodRef->ParObjet->OperationsTree.push_back(std::make_shared<ParThickness>());
                    MathmodRef->ParObjet->OperationsTree[MathmodRef->ParObjet->OperationsTree.size()-1]->loadOperation(mmToJsonA(Operation));
                }
                if(TypeInfos.contains("SCAL"))
                {
                    MathmodRef->ParObjet->OperationsTree.push_back(std::make_shared<ParScal>());
                    MathmodRef->ParObjet->OperationsTree[MathmodRef->ParObjet->OperationsTree.size()-1]->loadOperation(mmToJsonA(Operation));
                }
            }
            else if(TypeInfos.contains("ISO"))
                {
                    if(TypeInfos.contains("THICK"))
                    {
                        MathmodRef->IsoObjet->OperationsTree.push_back(std::make_shared<IsoThickness>());
                        MathmodRef->IsoObjet->OperationsTree[MathmodRef->IsoObjet->OperationsTree.size()-1]->loadOperation(mmToJsonA(Operation));
                    }
                    if(TypeInfos.contains("SCAL"))
                    {
                        MathmodRef->IsoObjet->OperationsTree.push_back(std::make_shared<IsoScal>());
                        MathmodRef->IsoObjet->OperationsTree[MathmodRef->IsoObjet->OperationsTree.size()-1]->loadOperation(mmToJsonA(Operation));
                    }
                }
        }
    }
}
bool DrawingOptions::FieldExistAndValid(QJsonObject  & myObject, QString fieldName)
{
    if (myObject.contains(fieldName))
    {
        QJsonValue value = myObject.value(fieldName);
        if (value.isNull())
        {
            myObject.remove(fieldName);
            return false;
        }
        else
            return true;
    }
    return false;
}
void DrawingOptions::ApplyThiIsoOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    bool ShowOriginalSurf, ShowUpperSurf, ShowBottomSurf, RawScript ;
    QJsonArray FxyzArray, NewFxyzArray, FctArray, Vetc, ConstArray, ConstArraytmp,
            CNDArray, NewCNDArray, SlidersArray, ImportArraytmp;
    QJsonObject tmp2,tmp3;
    QString Bool, tmpScalVar, tmpScalVarmax, tmpScalVarmin, ThickVar;
    QString T = "";
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;

    ShowOriginalSurf =  Operation[1].toBool();
    ShowUpperSurf =  Operation[2].toBool();
    ShowBottomSurf =  Operation[3].toBool();
    T = Operation[4].toString();
    RawScript =  Operation[5].toBool();
    tmp2= OriginalObj["Iso3D"].toObject();
    FxyzArray = tmp2["Fxyz"].toArray();
    FctArray = tmp2["Funct"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    Bool = ((ShowBottomSurf) ? "1" : "0");
    ConstArray.append("ShowBottomSurf_"+QString::number(OpIndex)+"="+Bool);
    Bool = ((ShowUpperSurf) ? "1" : "0");
    ConstArray.append("ShowUpperSurf_"+QString::number(OpIndex)+"="+Bool);
    Bool = ((ShowOriginalSurf) ? "1" : "0");
    ConstArray.append("ShowOriginalSurf_"+QString::number(OpIndex)+"="+Bool);
    Bool = ((RawScript) ? "1" : "0");
    ConstArray.append("RawScript_"+QString::number(OpIndex)+"="+Bool);
    ThickVar    = "((Thick"+QString::number(OpIndex)+"-50)/10)";
    ConstArray.append("Thick"+QString::number(OpIndex)+" = 60");
    //Add Slider
    tmp3 = OriginalObj["Sliders"].toObject();
    SlidersArray = tmp3["Name"].toArray();
    SlidersArray.append("Thick"+QString::number(OpIndex));
    tmp3["Name"] = SlidersArray;
    SlidersArray = tmp3["Position"].toArray();
    SlidersArray.append("60");
    tmp3["Position"] = SlidersArray;
    SlidersArray = tmp3["Max"].toArray();
    SlidersArray.append("100");
    tmp3["Max"] = SlidersArray;
    SlidersArray = tmp3["Min"].toArray();
    SlidersArray.append("-100");
    tmp3["Min"] = SlidersArray;
    SlidersArray = tmp3["Step"].toArray();
    SlidersArray.append("1");
    tmp3["Step"] = SlidersArray;
    OriginalObj["Sliders"] = tmp3;
    QString ShowUpperSurfStr, ShowBottomSurfStr, ShowOriginalSurfStr;
    QString ShowUpperSurfRawStr, ShowBottomSurfRawStr, ShowOriginalSurfRawStr;
    for(uint i=0; i<MathmodRef->IsoObjet->masterthread->componentsNumber; i++)
    {
        QString ThExpression= "ThExpression_"+QString::number(OpIndex);
        QString I="_"+QString::number(OpIndex)+"_"+QString::number(i);
        QString fxyzt=FxyzArray.at(i).toString();
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);

        if(ALL || (!ALL && IncludeComponent))
        {
            ShowOriginalSurfStr = "*(if(ShowOriginalSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x,y,z,t),(1)))";
            ShowOriginalSurfRawStr = "(if(ShowOriginalSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x,y,z,t),(1)))";
        }
        else
        {
            ShowOriginalSurfStr = "*(fffxyz"+I+"(x,y,z,t))";
            ShowOriginalSurfRawStr = "(fffxyz"+I+"(x,y,z,t))";
        }

        if(ALL || (!ALL && IncludeComponent))
        {
                ShowUpperSurfRawStr = "*(if(ShowUpperSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x+"+ThExpression+"(x,y,z,t)*R_fct(DFFFx(x,y,z,t), DFFFy(x,y,z,t), DFFFz(x,y,z,t),t),"
                                                                                                                    "y+"+ThExpression+"(x,y,z,t)*R_fct(DFFFy(x,y,z,t), DFFFz(x,y,z,t), DFFFx(x,y,z,t),t),"
                                                                                                                    "z+"+ThExpression+"(x,y,z,t)*R_fct(DFFFz(x,y,z,t), DFFFx(x,y,z,t), DFFFy(x,y,z,t),t),"
                                                                                                                    "t), (1)))";
                ShowUpperSurfStr = "*(if(ShowUpperSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x+get(0)*get(3),y+get(1)*get(3),z+get(2)*get(3),t),(1)))";
        }
        else
            ShowUpperSurfStr = ShowUpperSurfRawStr = "";

        if(ALL || (!ALL && IncludeComponent))
        {
            ShowBottomSurfStr = "*(if(ShowBottomSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x-get(0)*get(3),y-get(1)*get(3),z-get(2)*get(3),t),(1)))";
            ShowBottomSurfRawStr = "*(if(ShowBottomSurf_"+QString::number(OpIndex)+"=(1),fffxyz"+I+"(x-"+ThExpression+"(x,y,z,t)*R_fct(DFFFx(x,y,z,t), DFFFy(x,y,z,t), DFFFz(x,y,z,t),t),"
                                                                                                                       "y-"+ThExpression+"(x,y,z,t)*R_fct(DFFFy(x,y,z,t), DFFFz(x,y,z,t), DFFFx(x,y,z,t),t),"
                                                                                                                       "z-"+ThExpression+"(x,y,z,t)*R_fct(DFFFz(x,y,z,t), DFFFx(x,y,z,t), DFFFy(x,y,z,t),t),"
                                                                                                                       "t),(1)))";
        }
        else
            ShowBottomSurfStr = ShowBottomSurfRawStr = "";
        QString fct_opt("fffxyz_opt"+I+"=psh((0),(fffxyz"+I+"(x+epsilon,y,z,t)-fffxyz"+I+"(x,y,z,t))/epsilon)"
                    "*psh((1),(fffxyz"+I+"(x,y+epsilon,z,t)-fffxyz"+I+"(x,y,z,t))/epsilon)"
                    "*psh((2),(fffxyz"+I+"(x,y,z+epsilon,t)-fffxyz"+I+"(x,y,z,t))/epsilon)"
                    "*psh((3),("+ThickVar+"*ThExpression_"+QString::number(OpIndex)+"(x,y,z,t)/sqrt(get(0)*get(0)+ get(1)*get(1)+ get(2)*get(2))))");
        fct_opt+= ShowOriginalSurfStr+ShowUpperSurfStr+ShowBottomSurfStr;
        QString fct_raw="fffxyz_raw"+I+"="+ShowOriginalSurfRawStr+ShowUpperSurfRawStr+ShowBottomSurfRawStr;
        QString fct="fffxyz"+I+"= if(RawScript_"+QString::number(OpIndex)+"=(1), fffxyz_raw"+I+"(x,y,z,t), fffxyz_opt"+I+"(x,y,z,t))";
        FctArray.append(ThExpression+"="+T);
        FctArray.append("R_fct="+ThickVar+"*x/sqrt(x*x+y*y+z*z)");
        FctArray.append("fffxyz"+I+"="+fxyzt);
        FctArray.append("DFFFx=((fffxyz"+I+"(x+epsilon,y,z,t)-fffxyz"+I+"(x,y,z,t))/epsilon)");
        FctArray.append("DFFFy=((fffxyz"+I+"(x,y+epsilon,z,t)-fffxyz"+I+"(x,y,z,t))/epsilon)");
        FctArray.append("DFFFz=((fffxyz"+I+"(x,y,z+epsilon,t)-fffxyz"+I+"(x,y,z,t))/epsilon)");
        FctArray.append(fct_opt);
        FctArray.append(fct_raw);
        FctArray.append(fct);
        NewFxyzArray.append("fffxyz"+I+"(x,y,z,t)");
    }
    tmp2["Fxyz"] = NewFxyzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    if (!tmp2["Vect"].isArray())
    {
        (Vetc=tmp2["Vect"].toArray()).append("4");
        tmp2["Vect"]= Vetc;
    }
    OriginalObj["Iso3D"] = tmp2;
}
void DrawingOptions::ApplyScaParOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    QString SxVar="", SyVar="", SzVar="";
    QJsonArray NewFxArray, NewFyArray, NewFzArray,
            ConstArray;
    QJsonArray FxArray, FyArray, FzArray,
            FctArray, ConstArraytmp,
            ImportArraytmp, ComponentArray, SlidersArray,
            CNDArray, GridArray, tmpArray,SlidersNameArray,SlidersPositionArray,SlidersMaxArray,SlidersMinArray,SlidersStepArray;
    QJsonObject tmp2,tmpJsObj, tmp2JsObj, transObj, ThtransObj;
    QString ScalVar;
    bool Scx, Scy, Scz;
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;

    tmp2 = OriginalObj["Param3D"].toObject();
    FxArray = tmp2["Fx"].toArray();
    FyArray = tmp2["Fy"].toArray();
    FzArray = tmp2["Fz"].toArray();

    FctArray = tmp2["Funct"].toArray();
    ComponentArray = tmp2["Component"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }

    Scx = (Operation[1].toString().remove(" ") != "");
    if (Scx) {
        SxVar    = "((ScalX"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalX"+QString::number(OpIndex)+" = 60");
        SxVar = SxVar+"*("+Operation[1].toString().remove(" ") +")*";
    }
    Scy = (Operation[2].toString().remove(" ") != "");
    if (Scy) {
        SyVar    = "((ScalY"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalY"+QString::number(OpIndex)+" = 60");
        SyVar = SyVar+"*("+Operation[2].toString().remove(" ") +")*";
    }
    Scz = (Operation[3].toString().remove(" ") != "");
    if (Scz) {
        SzVar    = "((ScalZ"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalZ"+QString::number(OpIndex)+" = 60");
        SzVar = SzVar+"*("+Operation[3].toString().remove(" ") +")*";
    }
    //Add Slider
    tmpJsObj = OriginalObj["Sliders"].toObject();
    SlidersNameArray = tmpJsObj["Name"].toArray();
    SlidersPositionArray = tmpJsObj["Position"].toArray();
    SlidersMinArray = tmpJsObj["Min"].toArray();
    SlidersMaxArray = tmpJsObj["Max"].toArray();
    SlidersStepArray = tmpJsObj["Step"].toArray();
    if(Scx) {
        SlidersNameArray.append("ScalX"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }
    if(Scy) {
        SlidersNameArray.append("ScalY"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }
    if(Scz) {
        SlidersNameArray.append("ScalZ"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }

    tmpJsObj["Name"] = SlidersNameArray;
    tmpJsObj["Position"] = SlidersPositionArray;
    tmpJsObj["Max"] = SlidersMaxArray;
    tmpJsObj["Min"] = SlidersMinArray;
    tmpJsObj["Step"] = SlidersStepArray;
    OriginalObj["Sliders"] = tmpJsObj;

    uint componentNumber = ComponentArray.size();
    for(uint i=0; i<componentNumber; i++)
    {
        QString I=QString::number(OpIndex)+"_"+QString::number(i);
        FctArray.append("FFFx_Orig"+I+"="+FxArray.at(i).toString());
        FctArray.append("FFFy_Orig"+I+"="+FyArray.at(i).toString());
        FctArray.append("FFFz_Orig"+I+"="+FzArray.at(i).toString());
        QString fx=FxArray.at(i).toString();
        QString fy=FyArray.at(i).toString();
        QString fz=FzArray.at(i).toString();
        FctArray.append("fffx"+I+"="+fx);
        FctArray.append("fffy"+I+"="+fy);
        FctArray.append("fffz"+I+"="+fz);
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);
        if(ALL || (!ALL && IncludeComponent))
        {
            NewFxArray.append(SxVar+"fffx"+I+"(u,v,t)");
            NewFyArray.append(SyVar+"fffy"+I+"(u,v,t)");
            NewFzArray.append(SzVar+"fffz"+I+"(u,v,t)");
        }
        else
        {
            NewFxArray.append("fffx"+I+"(x,y,z,t)");
            NewFyArray.append("fffy"+I+"(x,y,z,t)");
            NewFzArray.append("fffz"+I+"(x,y,z,t)");
        }
    }
    tmp2["Fx"] = NewFxArray;
    tmp2["Fy"] = NewFyArray;
    tmp2["Fz"] = NewFzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    OriginalObj["Param3D"] = tmp2;
}
void DrawingOptions::ApplyTwistIsoOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    QString axis, twist, TwistVar, min, dif;
    QJsonArray NewFxyzArray, ConstArray, MinX, MinY, MinZ, MaxX, MaxY, MaxZ;
    QJsonArray FxyzArray, FctArray, ConstArraytmp,
            ImportArraytmp, ComponentArray, SlidersArray,
            CNDArray, GridArray, tmpArray,SlidersNameArray,SlidersPositionArray,SlidersMaxArray,SlidersMinArray,SlidersStepArray;
    QJsonObject tmp2,tmpJsObj;
    QString ScalVar;
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    axis = Operation[1].toString().remove(" ");
    if(axis!="X" && axis !="Y" && axis !="Z")
    {
        QMessageBox message;
        message.setText("Error : Axis must be X, Y or Z");
        message.adjustSize();
        message.exec();
        return;
    }
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;
    tmp2 = OriginalObj["Iso3D"].toObject();
    FxyzArray = tmp2["Fxyz"].toArray();
    MaxX = tmp2["Xmax"].toArray();
    MinX = tmp2["Xmin"].toArray();
    MaxY = tmp2["Ymax"].toArray();
    MinY = tmp2["Ymin"].toArray();
    MaxZ = tmp2["Zmax"].toArray();
    MinZ = tmp2["Zmin"].toArray();
    FctArray = tmp2["Funct"].toArray();
    ComponentArray = tmp2["Component"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    //Add Slider
    tmpJsObj = OriginalObj["Sliders"].toObject();
    SlidersNameArray = tmpJsObj["Name"].toArray();
    SlidersPositionArray = tmpJsObj["Position"].toArray();
    SlidersMinArray = tmpJsObj["Min"].toArray();
    SlidersMaxArray = tmpJsObj["Max"].toArray();
    SlidersStepArray = tmpJsObj["Step"].toArray();
    if (axis=="X") {
        TwistVar    = "((TwistX"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistX"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/";
        SlidersNameArray.append("TwistX"+QString::number(OpIndex));
    }
    if (axis=="Y") {
        TwistVar    = "((TwistY"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistY"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/";
        SlidersNameArray.append("TwistY"+QString::number(OpIndex));
    }
    if (axis=="Z") {
        TwistVar    = "((TwistZ"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistZ"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/";
        SlidersNameArray.append("TwistZ"+QString::number(OpIndex));
    }

    SlidersPositionArray.append("60");
    SlidersMaxArray.append("100");
    SlidersMinArray.append("-100");
    SlidersStepArray.append("1");

    tmpJsObj["Name"] = SlidersNameArray;
    tmpJsObj["Position"] = SlidersPositionArray;
    tmpJsObj["Max"] = SlidersMaxArray;
    tmpJsObj["Min"] = SlidersMinArray;
    tmpJsObj["Step"] = SlidersStepArray;
    OriginalObj["Sliders"] = tmpJsObj;

    uint componentNumber = ComponentArray.size();
    for(uint i=0; i<componentNumber; i++)
    {
        QString I=QString::number(OpIndex)+"_"+QString::number(i);
        FctArray.append("FFFxyz_Orig"+I+"="+FxyzArray.at(i).toString());
        QString fxyz=FxyzArray.at(i).toString();
        FctArray.append("fffxyz"+I+"="+fxyz);
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);
        if(ALL || (!ALL && IncludeComponent))
        {
            if (axis=="X") {
                min= "("+MinX.at(i).toString()+")";
                dif= "("+MaxX.at(i).toString()+"-"+MinX.at(i).toString()+")";
                NewFxyzArray.append("fffxyz"+I+"(x,y*cos((x-"+min+")*"+TwistVar+dif+") - z*sin((x-"+min+")*"+TwistVar+dif+"), y*sin((x-"+min+")*"+TwistVar+dif+") + z*cos((x-"+min+")*"+TwistVar+dif+"), t)");
            }
            if (axis=="Y") {
                min= "("+MinY.at(i).toString()+")";
                dif= "("+MaxY.at(i).toString()+"-"+MinY.at(i).toString()+")";
                NewFxyzArray.append("fffxyz"+I+"(x*cos((y-"+min+")*"+TwistVar+dif+") - z*sin((y-"+min+")*"+TwistVar+dif+"), y, x*sin((y-"+min+")*"+TwistVar+dif+") + z*cos((y-"+min+")*"+TwistVar+dif+"), t)");
            }
            if (axis=="Z") {
                min= "("+MinZ.at(i).toString()+")";
                dif= "("+MaxZ.at(i).toString()+"-"+MinZ.at(i).toString()+")";
                NewFxyzArray.append("fffxyz"+I+"(x*cos((z-"+min+")*"+TwistVar+dif+") - y*sin((z-"+min+")*"+TwistVar+dif+"), x*sin((z-"+min+")*"+TwistVar+dif+") + y*cos((z-"+min+")*"+TwistVar+dif+"), z, t)");
            }
        }
        else
        {
            NewFxyzArray.append("fffxyz"+I+"(x,y,z,t)");
        }
    }
    tmp2["Fxyz"] = NewFxyzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    OriginalObj["Iso3D"] = tmp2;
}
void DrawingOptions::ApplyTwistParOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    QString axis, twist, TwistVar, MinX="", MinY="", MinZ="", MaxX="", MaxY="", MaxZ="", DifX="", DifY="", DifZ="";
    QJsonArray NewFxArray, NewFyArray, NewFzArray,
            ConstArray;
    QJsonArray FxArray, FyArray, FzArray,
            FctArray, ConstArraytmp,
            ImportArraytmp, ComponentArray, SlidersArray,
            CNDArray, GridArray, tmpArray,SlidersNameArray,SlidersPositionArray,SlidersMaxArray,SlidersMinArray,SlidersStepArray;
    QJsonObject tmp2,tmpJsObj;
    QString ScalVar;
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    axis = Operation[1].toString().remove(" ");
    if(axis!="X" && axis !="Y" && axis !="Z")
    {
        QMessageBox message;
        message.setText("Error : Axis must be X, Y or Z");
        message.adjustSize();
        message.exec();
        return;
    }
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;
    MaxX=Operation[3].toString().remove(" ");
    MinX=Operation[4].toString().remove(" ");
    MaxY=Operation[5].toString().remove(" ");
    MinY=Operation[6].toString().remove(" ");
    MaxZ=Operation[7].toString().remove(" ");
    MinZ=Operation[8].toString().remove(" ");
    DifX = "("+MaxX+"-"+MinX+")";
    DifY = "("+MaxY+"-"+MinY+")";
    DifZ = "("+MaxZ+"-"+MinZ+")";
    tmp2 = OriginalObj["Param3D"].toObject();
    FxArray = tmp2["Fx"].toArray();
    FyArray = tmp2["Fy"].toArray();
    FzArray = tmp2["Fz"].toArray();

    FctArray = tmp2["Funct"].toArray();
    ComponentArray = tmp2["Component"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    //Add Slider
    tmpJsObj = OriginalObj["Sliders"].toObject();
    SlidersNameArray = tmpJsObj["Name"].toArray();
    SlidersPositionArray = tmpJsObj["Position"].toArray();
    SlidersMinArray = tmpJsObj["Min"].toArray();
    SlidersMaxArray = tmpJsObj["Max"].toArray();
    SlidersStepArray = tmpJsObj["Step"].toArray();
    if (axis=="X") {
        TwistVar    = "((TwistX"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistX"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/"+DifX;
        SlidersNameArray.append("TwistX"+QString::number(OpIndex));
    }
    if (axis=="Y") {
        TwistVar    = "((TwistY"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistY"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/"+DifY;
        SlidersNameArray.append("TwistY"+QString::number(OpIndex));
    }
    if (axis=="Z") {
        TwistVar    = "((TwistZ"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("TwistZ"+QString::number(OpIndex)+" = 60");
        TwistVar = TwistVar+"*("+Operation[2].toString().remove(" ") +")/"+DifZ;
        SlidersNameArray.append("TwistZ"+QString::number(OpIndex));
    }

    SlidersPositionArray.append("60");
    SlidersMaxArray.append("100");
    SlidersMinArray.append("-100");
    SlidersStepArray.append("1");

    tmpJsObj["Name"] = SlidersNameArray;
    tmpJsObj["Position"] = SlidersPositionArray;
    tmpJsObj["Max"] = SlidersMaxArray;
    tmpJsObj["Min"] = SlidersMinArray;
    tmpJsObj["Step"] = SlidersStepArray;
    OriginalObj["Sliders"] = tmpJsObj;

    uint componentNumber = ComponentArray.size();
    for(uint i=0; i<componentNumber; i++)
    {
        QString I=QString::number(OpIndex)+"_"+QString::number(i);
        FctArray.append("FFFx_Orig"+I+"="+FxArray.at(i).toString());
        FctArray.append("FFFy_Orig"+I+"="+FyArray.at(i).toString());
        FctArray.append("FFFz_Orig"+I+"="+FzArray.at(i).toString());
        QString fx=FxArray.at(i).toString();
        QString fy=FyArray.at(i).toString();
        QString fz=FzArray.at(i).toString();
        FctArray.append("fffx"+I+"="+fx);
        FctArray.append("fffy"+I+"="+fy);
        FctArray.append("fffz"+I+"="+fz);
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);
        if(ALL || (!ALL && IncludeComponent))
        {
            if (axis=="X") {
                NewFxArray.append("fffx"+I+"(u,v,t)");
                NewFyArray.append("fffy"+I+"(u,v,t)*cos((fffx"+I+"(u,v,t)-"+MinX+")*"+TwistVar+")-fffz"+I+"(u,v,t)*sin((fffx"+I+"(u,v,t)-"+MinX+")*"+TwistVar+")");
                NewFzArray.append("fffy"+I+"(u,v,t)*sin((fffx"+I+"(u,v,t)-"+MinX+")*"+TwistVar+")+fffz"+I+"(u,v,t)*cos((fffx"+I+"(u,v,t)-"+MinX+")*"+TwistVar+")");
            }
            if (axis=="Y") {
                NewFxArray.append("fffx"+I+"(u,v,t)*cos((fffy"+I+"(u,v,t)-"+MinY+")*"+TwistVar+")-fffz"+I+"(u,v,t)*sin((fffy"+I+"(u,v,t)-"+MinY+")*"+TwistVar+")");
                NewFyArray.append("fffy"+I+"(u,v,t)");
                NewFzArray.append("fffx"+I+"(u,v,t)*sin((fffy"+I+"(u,v,t)-"+MinY+")*"+TwistVar+")+fffz"+I+"(u,v,t)*cos((fffy"+I+"(u,v,t)-"+MinY+")*"+TwistVar+")");
            }
            if (axis=="Z") {
                NewFxArray.append("fffx"+I+"(u,v,t)*sin((fffz"+I+"(u,v,t)-"+MinZ+")*"+TwistVar+")+fffy"+I+"(u,v,t)*cos((fffz"+I+"(u,v,t)-"+MinZ+")*"+TwistVar+")");
                NewFyArray.append("fffx"+I+"(u,v,t)*cos((fffz"+I+"(u,v,t)-"+MinZ+")*"+TwistVar+")-fffy"+I+"(u,v,t)*sin((fffz"+I+"(u,v,t)-"+MinZ+")*"+TwistVar+")");
                NewFzArray.append("fffz"+I+"(u,v,t)");
            }
        }
        else
        {
            NewFxArray.append("fffx"+I+"(u,v,t)");
            NewFyArray.append("fffy"+I+"(u,v,t)");
            NewFzArray.append("fffz"+I+"(u,v,t)");
        }
    }
    tmp2["Fx"] = NewFxArray;
    tmp2["Fy"] = NewFyArray;
    tmp2["Fz"] = NewFzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    OriginalObj["Param3D"] = tmp2;
}
void DrawingOptions::ApplyScaIsoOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    QString SxVar="", SyVar="", SzVar="";
    QJsonArray FxyzArray, NewFxyzArray, FctArray, ConstArray, ConstArraytmp,
            SlidersNameArray,SlidersPositionArray,SlidersMaxArray,SlidersMinArray,SlidersStepArray,ImportArraytmp;
    QJsonObject tmp2,tmp3;
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;
    bool Scx, Scy, Scz;
    tmp2= OriginalObj["Iso3D"].toObject();
    FxyzArray = tmp2["Fxyz"].toArray();
    FctArray = tmp2["Funct"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    Scx = (Operation[1].toString().remove(" ") != "");
    if (Scx) {
        SxVar    = "((ScalX"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalX"+QString::number(OpIndex)+" = 60");
        SxVar = SxVar+"*("+Operation[1].toString().remove(" ") +")*";
    }
    Scy = (Operation[2].toString().remove(" ") != "");
    if (Scy) {
        SyVar    = "((ScalY"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalY"+QString::number(OpIndex)+" = 60");
        SyVar = SyVar+"*("+Operation[2].toString().remove(" ") +")*";
    }
    Scz = (Operation[3].toString().remove(" ") != "");
    if (Scz) {
        SzVar    = "((ScalZ"+QString::number(OpIndex)+"-50)/10)";
        ConstArray.append("ScalZ"+QString::number(OpIndex)+" = 60");
        SzVar = SzVar+"*("+Operation[3].toString().remove(" ") +")*";
    }
    //Add Slider
    tmp3 = OriginalObj["Sliders"].toObject();
    SlidersNameArray = tmp3["Name"].toArray();
    SlidersPositionArray = tmp3["Position"].toArray();
    SlidersMinArray = tmp3["Min"].toArray();
    SlidersMaxArray = tmp3["Max"].toArray();
    SlidersStepArray = tmp3["Step"].toArray();
    if(Scx) {
        SlidersNameArray.append("ScalX"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }
    if(Scy) {
        SlidersNameArray.append("ScalY"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }
    if(Scz) {
        SlidersNameArray.append("ScalZ"+QString::number(OpIndex));
        SlidersPositionArray.append("60");
        SlidersMaxArray.append("100");
        SlidersMinArray.append("-100");
        SlidersStepArray.append("1");
    }

    tmp3["Name"] = SlidersNameArray;
    tmp3["Position"] = SlidersPositionArray;
    tmp3["Max"] = SlidersMaxArray;
    tmp3["Min"] = SlidersMinArray;
    tmp3["Step"] = SlidersStepArray;
    OriginalObj["Sliders"] = tmp3;
    for(uint i=0; i<MathmodRef->IsoObjet->masterthread->componentsNumber; i++)
    {
        QString I="_"+QString::number(OpIndex)+"_"+QString::number(i);
        QString fxyzt=FxyzArray.at(i).toString();
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);
        FctArray.append("fffxyz"+I+"="+fxyzt);
        if(ALL || (!ALL && IncludeComponent))
            NewFxyzArray.append("fffxyz"+I+"("+SxVar+"x,"+SyVar+"y,"+SzVar+"z,t)");
        else
            NewFxyzArray.append("fffxyz"+I+"(x,y,z,t)");
    }
    tmp2["Fxyz"] = NewFxyzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    OriginalObj["Iso3D"] = tmp2;
}
bool DrawingOptions::ApplyOpToComponent(int ComponentId, QStringList & ComponentList)
{
    bool ok=false;
    int cpId=0;
    for(int i=0; i<ComponentList.size(); i++)
    {
        cpId=ComponentList[i].toInt(&ok, 10);
        if(ok && ComponentId==cpId)
            return true;
    }
    return false;
}
void DrawingOptions::ApplyThiParOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    bool ShowOriginalSurf, ShowUpperSurf, ShowBoumdarySurfs ;
    QJsonArray NewFxArray, NewFyArray, NewFzArray,
            NewFuminArray, NewFvminArray, NewFumaxArray,
            NewFvmaxArray, NewComponentArray, NewCNDArray, NewGridArray, ConstArray;
    QString T = "";
    QJsonArray FxArray, FyArray, FzArray,
            FctArray, ConstArraytmp,
            FuminArray, FvminArray, FumaxArray, FvmaxArray,
            ImportArraytmp, ComponentArray, SlidersArray,
            CNDArray, GridArray, tmpArray;
    QJsonObject tmp2,tmpJsObj, tmp2JsObj, transObj, ThtransObj;
    QString ScalVar;
    bool CND=false, Grid=false;
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;
    ShowOriginalSurf =  Operation[1].toBool();
    ShowUpperSurf =  Operation[2].toBool();
    ShowBoumdarySurfs =  Operation[3].toBool();
    T = Operation[4].toString();

    tmp2 = OriginalObj["Param3D"].toObject();
    FxArray = tmp2["Fx"].toArray();
    FyArray = tmp2["Fy"].toArray();
    FzArray = tmp2["Fz"].toArray();
    FuminArray = tmp2["Umin"].toArray();
    FumaxArray = tmp2["Umax"].toArray();
    FvminArray = tmp2["Vmin"].toArray();
    FvmaxArray = tmp2["Vmax"].toArray();

    FctArray = tmp2["Funct"].toArray();
    ComponentArray = tmp2["Component"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    if((CND=tmp2["Cnd"].isArray()))
    {
        CNDArray = tmp2["Cnd"].toArray();
    }
    if((Grid=tmp2["Grid"].isArray()))
    {
        GridArray = tmp2["Grid"].toArray();
    }
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    ScalVar    = "((Thick"+QString::number(OpIndex)+"-50)/10)";
    ConstArray.append("Thick"+QString::number(OpIndex)+" = 60");
    //Add Slider
    tmpJsObj = OriginalObj["Sliders"].toObject();
    SlidersArray = tmpJsObj["Name"].toArray();
    SlidersArray.append("Thick"+QString::number(OpIndex));
    tmpJsObj["Name"] = SlidersArray;
    SlidersArray = tmpJsObj["Position"].toArray();
    SlidersArray.append("60");
    tmpJsObj["Position"] = SlidersArray;
    SlidersArray = tmpJsObj["Max"].toArray();
    SlidersArray.append("100");
    tmpJsObj["Max"] = SlidersArray;
    SlidersArray = tmpJsObj["Min"].toArray();
    SlidersArray.append("-100");
    tmpJsObj["Min"] = SlidersArray;
    SlidersArray = tmpJsObj["Step"].toArray();
    SlidersArray.append("1");
    tmpJsObj["Step"] = SlidersArray;
    OriginalObj["Sliders"] = tmpJsObj;
    uint componentNumber = ComponentArray.size();
    for(uint i=0; i<componentNumber; i++)
    {
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);
        QString I=QString::number(OpIndex)+"_"+QString::number(i);
        QString Umin="Umin_"+I;
        QString Umax="Umax_"+I;
        QString Vmin="Vmin_"+I;
        QString Vmax="Vmax_"+I;

        FctArray.append("FFFx_Orig"+I+"="+FxArray.at(i).toString());
        FctArray.append("FFFy_Orig"+I+"="+FyArray.at(i).toString());
        FctArray.append("FFFz_Orig"+I+"="+FzArray.at(i).toString());

        FctArray.append("ThExpression_"+QString::number(OpIndex)+"="+T);

        FctArray.append("DFFFxu=((FFFx_Orig"+I+"(u+epsilon,v,t)-FFFx_Orig"+I+"(u,v,t))/epsilon)");
        FctArray.append("DFFFxv=((FFFx_Orig"+I+"(u,v+epsilon,t)-FFFx_Orig"+I+"(u,v,t))/epsilon)");
        FctArray.append("DFFFyu=((FFFy_Orig"+I+"(u+epsilon,v,t)-FFFy_Orig"+I+"(u,v,t))/epsilon)");
        FctArray.append("DFFFyv=((FFFy_Orig"+I+"(u,v+epsilon,t)-FFFy_Orig"+I+"(u,v,t))/epsilon)");
        FctArray.append("DFFFzu=((FFFz_Orig"+I+"(u+epsilon,v,t)-FFFz_Orig"+I+"(u,v,t))/epsilon)");
        FctArray.append("DFFFzv=((FFFz_Orig"+I+"(u,v+epsilon,t)-FFFz_Orig"+I+"(u,v,t))/epsilon)");

        FctArray.append("n1=(DFFFyu(u,v,t)*DFFFzv(u,v,t)-DFFFzu(u,v,t)*DFFFyv(u,v,t))");
        FctArray.append("n2=(DFFFzu(u,v,t)*DFFFxv(u,v,t)-DFFFxu(u,v,t)*DFFFzv(u,v,t))");
        FctArray.append("n3=(DFFFxu(u,v,t)*DFFFyv(u,v,t)-DFFFyu(u,v,t)*DFFFxv(u,v,t))");
        FctArray.append("R_fct=u/sqrt(u*u+v*v+t*t)");
        ConstArray.append("Umin_"+I+"="+FuminArray.at(i).toString());
        ConstArray.append("Umax_"+I+"="+FumaxArray.at(i).toString());
        ConstArray.append("Vmin_"+I+"="+FvminArray.at(i).toString());
        ConstArray.append("Vmax_"+I+"="+FvmaxArray.at(i).toString());
        if(ShowOriginalSurf || !ALL)
        {
            NewFxArray.append("FFFx_Orig"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Orig"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Orig"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i));
                NewGridArray.append(GridArray.at(2*i+1));
            }
        }
        if((ShowUpperSurf && ALL) || (ShowUpperSurf && (!ALL && IncludeComponent)))
        {
            FctArray.append("FFFx_Up"+I+"=FFFx_Orig"+I+"(u,v,t)+"+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,v,t)*R_fct(n1(u,v,t),n2(u,v,t),n3(u,v,t))");
            FctArray.append("FFFy_Up"+I+"=FFFy_Orig"+I+"(u,v,t)+"+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,v,t)*R_fct(n2(u,v,t),n3(u,v,t),n1(u,v,t))");
            FctArray.append("FFFz_Up"+I+"=FFFz_Orig"+I+"(u,v,t)+"+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,v,t)*R_fct(n3(u,v,t),n1(u,v,t),n2(u,v,t))");
            NewFxArray.append("FFFx_Up"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Up"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Up"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i).toString());
                NewGridArray.append(GridArray.at(2*i+1).toString());
            }
        }
        if((ShowBoumdarySurfs && ALL) || (ShowUpperSurf && (!ALL && IncludeComponent)))
        {
            FctArray.append("FFFx_Right"+I+"=FFFx_Orig"+I+"(u,"+Vmin+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmin+",t)*R_fct(n1(u,"+Vmin+",t),n2(u,"+Vmin+",t),n3(u,"+Vmin+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");
            FctArray.append("FFFy_Right"+I+"=FFFy_Orig"+I+"(u,"+Vmin+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmin+",t)*R_fct(n2(u,"+Vmin+",t),n3(u,"+Vmin+",t),n1(u,"+Vmin+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");
            FctArray.append("FFFz_Right"+I+"=FFFz_Orig"+I+"(u,"+Vmin+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmin+",t)*R_fct(n3(u,"+Vmin+",t),n1(u,"+Vmin+",t),n2(u,"+Vmin+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");

            FctArray.append("FFFx_Left"+I+"=FFFx_Orig"+I+"(u,"+Vmax+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmax+",t)*R_fct(n1(u,"+Vmax+",t),n2(u,"+Vmax+",t),n3(u,"+Vmax+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");
            FctArray.append("FFFy_Left"+I+"=FFFy_Orig"+I+"(u,"+Vmax+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmax+",t)*R_fct(n2(u,"+Vmax+",t),n3(u,"+Vmax+",t),n1(u,"+Vmax+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");
            FctArray.append("FFFz_Left"+I+"=FFFz_Orig"+I+"(u,"+Vmax+",t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"(u,"+Vmax+",t)*R_fct(n3(u,"+Vmax+",t),n1(u,"+Vmax+",t),n2(u,"+Vmax+",t)))*(v-"+Vmin+")/("+Vmax+"-"+Vmin+")");

            FctArray.append("FFFx_Front"+I+"=FFFx_Orig"+I+"("+Umin+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umin+",v,t)*R_fct(n1("+Umin+",v,t),n2("+Umin+",v,t),n3("+Umin+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");
            FctArray.append("FFFy_Front"+I+"=FFFy_Orig"+I+"("+Umin+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umin+",v,t)*R_fct(n2("+Umin+",v,t),n3("+Umin+",v,t),n1("+Umin+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");
            FctArray.append("FFFz_Front"+I+"=FFFz_Orig"+I+"("+Umin+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umin+",v,t)*R_fct(n3("+Umin+",v,t),n1("+Umin+",v,t),n2("+Umin+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");

            FctArray.append("FFFx_Back"+I+"=FFFx_Orig"+I+"("+Umax+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umax+",v,t)*R_fct(n1("+Umax+",v,t),n2("+Umax+",v,t),n3("+Umax+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");
            FctArray.append("FFFy_Back"+I+"=FFFy_Orig"+I+"("+Umax+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umax+",v,t)*R_fct(n2("+Umax+",v,t),n3("+Umax+",v,t),n1("+Umax+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");
            FctArray.append("FFFz_Back"+I+"=FFFz_Orig"+I+"("+Umax+",v,t)+("+ScalVar+"*ThExpression_"+QString::number(OpIndex)+"("+Umax+",v,t)*R_fct(n3("+Umax+",v,t),n1("+Umax+",v,t),n2("+Umax+",v,t)))*(u-"+Umin+")/("+Umax+"-"+Umin+")");

            NewFxArray.append("FFFx_Left"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Left"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Left"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i));
                NewGridArray.append(GridArray.at(2*i+1));
            }
            NewFxArray.append("FFFx_Right"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Right"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Right"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i));
                NewGridArray.append(GridArray.at(2*i+1));
            }
            NewFxArray.append("FFFx_Front"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Front"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Front"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i));
                NewGridArray.append(GridArray.at(2*i+1));
            }
            NewFxArray.append("FFFx_Back"+I+"(u,v,t)");
            NewFyArray.append("FFFy_Back"+I+"(u,v,t)");
            NewFzArray.append("FFFz_Back"+I+"(u,v,t)");
            NewFuminArray.append("Umin_"+I);
            NewFumaxArray.append("Umax_"+I);
            NewFvminArray.append("Vmin_"+I);
            NewFvmaxArray.append("Vmax_"+I);
            NewComponentArray.append(ComponentArray.at(i).toString()+"_"+I);
            if(CND)
                NewCNDArray.append(CNDArray.at(i));
            if(Grid)
            {
                NewGridArray.append(GridArray.at(2*i));
                NewGridArray.append(GridArray.at(2*i+1));
            }
        }
    }
    tmp2["Fx"] = NewFxArray;
    tmp2["Fy"] = NewFyArray;
    tmp2["Fz"] = NewFzArray;
    tmp2["Umin"]= NewFuminArray;
    tmp2["Umax"]= NewFumaxArray;
    tmp2["Vmin"]= NewFvminArray;
    tmp2["Vmax"]= NewFvmaxArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Component"]= NewComponentArray;
    tmp2["Import"]= ImportArraytmp;
    if(Grid)
        tmp2["Grid"]= NewGridArray;
    else
        tmp2.remove("Grid");
    if(CND)
        tmp2["Cnd"]= NewCNDArray;
    else
        tmp2.remove("Cnd");
    OriginalObj["Param3D"] = tmp2;
}
void DrawingOptions::ApplyIsoOperation(QJsonObject & OriginalObj, QJsonArray &OperationsList)
{
    QJsonArray  Operation;

    for(int l=0; l<OperationsList.size(); l++)
    {
        Operation = OperationsList[l].toArray();
        QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
        // Skip this operations when the model type doesn't much the operation type
        if(!TypeInfos.contains("ISO"))
            continue;
        // End Skip
        if(TypeInfos.contains("THICK"))
            ApplyThiIsoOperation(OriginalObj, Operation);
        if(TypeInfos.contains("SCAL"))
            ApplyScaIsoOperation(OriginalObj, Operation);
        if(TypeInfos.contains("TWIST"))
            ApplyTwistIsoOperation(OriginalObj, Operation);
        if(TypeInfos.contains("SPLT"))
            ApplyTwistIsoOperation(OriginalObj, Operation);
    }
}
void DrawingOptions::ApplyParOperation(QJsonObject & OriginalObj, QJsonArray & OperationsList)
{
    QJsonArray  Operation;

    for(int l=0; l<OperationsList.size(); l++)
    {
        Operation = OperationsList[l].toArray();
        QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
        // Skip this operations when the model type doesn't much the operation type
        if(!TypeInfos.contains("PAR"))
            continue;
        // End Skip
        if(TypeInfos.contains("THICK"))
            ApplyThiParOperation(OriginalObj, Operation);
        if(TypeInfos.contains("SCAL"))
            ApplyScaParOperation(OriginalObj, Operation);
        if(TypeInfos.contains("TWIST"))
            ApplyTwistParOperation(OriginalObj, Operation);
    }
}
//Takes the operations list in mathobject and apply them to "OriginalObj" script
void DrawingOptions::ApplyOperations(QJsonObject mathObject)
{
    QJsonObject OriginalObj=((mathObject["Operations"]).toObject())["OriginalObj"].toObject();
    QJsonArray OperationsList=((mathObject["Operations"]).toObject())["OperationsList"].toArray();
    QString ObjType="";
    QString strFromObj = QJsonDocument((mathObject["Operations"]).toObject()).toJson(QJsonDocument::Indented).toStdString().c_str();

    if(FieldExistAndValid(OriginalObj,"Param3D_C") || FieldExistAndValid(OriginalObj,"Param4D_C"))
    {
        MemoryErrorMsg(COMPLEX_FCTS_UNSUPPORTED);
        return;
    }
    if(FieldExistAndValid(OriginalObj,"ParIso"))
    {
        MemoryErrorMsg(PARISO_OBJ_UNSUPPORTED);
        return;
    }
    if(!FieldExistAndValid(mathObject,"Operations"))
    {
        MemoryErrorMsg(EMPTY_OP_LIST);
        return;
    }
    OriginalObj["Operations"] = (mathObject["Operations"]).toObject();
    if(FieldExistAndValid(OriginalObj,"Param3D"))
    {
        ApplyParOperation(OriginalObj, OperationsList);
        ui.OperationsTextEditPAR->setText(strFromObj.replace("[\n                ", "[").replace("[                ", "[").replace("            ]", "]").replace("\n]", "]").replace("\t", "").replace("[            ", "["));
    }
    else
    {
        if(FieldExistAndValid(OriginalObj,"Iso3D"))
        {
            ApplyIsoOperation(OriginalObj, OperationsList);
            ui.OperationsTextEditISO->setText(strFromObj.replace("[\n                ", "[").replace("[                ", "[").replace("            ]", "]").replace("\n]", "]").replace("\t", "").replace("[            ", "["));
        }
        else
        {
            MemoryErrorMsg(UNKOWN_MATH_OBJECT);
            return;
        }
    }
    DrawJsonModel(OriginalObj);
    PreviousJsonObject(OriginalObj);
}
void DrawingOptions::THICK_OP(QJsonObject & tmp, QString type, QString th)
{
    QJsonArray tmpArray, transArray;
    QJsonObject tmpJsObj;
    QString T  = "";
    if(tmp["Iso3D"].isNull())
        tmp.remove("Iso3D");
    if(tmp["ParIso"].isNull())
        tmp.remove("ParIso");
    //Look for an attached Transformations lists:
    if(FieldExistAndValid(tmp,"Operations"))
        tmpJsObj = tmp["Operations"].toObject();
    else
    {
        tmpJsObj = tmp["Operations"].toObject();
        tmp.remove("Operations");
    }
    transArray = tmpJsObj["OperationsList"].toArray();
    if(type == "PAR")
    {
        tmpArray.append("THICK_PAR_ALL");
        tmpArray.append(ui.FctOriginal_1->isChecked());
        tmpArray.append(ui.UpperFct_1->isChecked());
        tmpArray.append(ui.checkBoxBoundary->isChecked());
        tmpArray.append(th);
    }
    else if(type == "ISO")
    {
        tmpArray.append("THICK_ISO_ALL");
        tmpArray.append(ui.FctOriginal_2->isChecked());
        tmpArray.append(ui.UpperFct_2->isChecked());
        tmpArray.append(ui.DownFct_2->isChecked());
        tmpArray.append(th);
        tmpArray.append(ui.Rawscript_2->isChecked());
    }
    transArray.append(tmpArray);
    tmpJsObj["OperationsList"] = transArray;
    if(!FieldExistAndValid(tmpJsObj,"OriginalObj"))
    {
        tmpJsObj["OriginalObj"] = tmp;
    }
    tmp["Operations"] = tmpJsObj;
}
void DrawingOptions::SCAL_OP(QJsonObject & tmp, QString type, QString sx, QString sy, QString sz)
{
    QJsonArray tmpArray, transArray;
    QJsonObject tmpJsObj;
    QString T  = "";
    if(tmp["Iso3D"].isNull())
        tmp.remove("Iso3D");
    if(tmp["ParIso"].isNull())
        tmp.remove("ParIso");
    //Look for an attached Transformations lists:
    if(FieldExistAndValid(tmp,"Operations"))
        tmpJsObj = tmp["Operations"].toObject();
    else
    {
        tmpJsObj = tmp["Operations"].toObject();
        tmp.remove("Operations");
    }
    transArray = tmpJsObj["OperationsList"].toArray();
    if(type == "PAR")
    {
        tmpArray.append("SCAL_PAR_ALL");
        tmpArray.append(sx);
        tmpArray.append(sy);
        tmpArray.append(sz);
    }
    else if(type == "ISO")
    {
        tmpArray.append("SCAL_ISO_ALL");
        tmpArray.append(sx);
        tmpArray.append(sy);
        tmpArray.append(sz);
    }
    transArray.append(tmpArray);
    tmpJsObj["OperationsList"] = transArray;
    if(!FieldExistAndValid(tmpJsObj,"OriginalObj"))
    {
        tmpJsObj["OriginalObj"] = tmp;
    }
    tmp["Operations"] = tmpJsObj;
}
void DrawingOptions::TORS_OP(QJsonObject & tmp, QString type, QString axis, QString twist)
{
    QJsonArray tmpArray, transArray;
    QJsonObject tmpJsObj;
    QString T  = "";
    if(tmp["Iso3D"].isNull())
        tmp.remove("Iso3D");
    if(tmp["ParIso"].isNull())
        tmp.remove("ParIso");
    //Look for an attached Transformations lists:
    if(FieldExistAndValid(tmp,"Operations"))
        tmpJsObj = tmp["Operations"].toObject();
    else
    {
        tmpJsObj = tmp["Operations"].toObject();
        tmp.remove("Operations");
    }
    transArray = tmpJsObj["OperationsList"].toArray();
    if(type == "PAR")
    {
        tmpArray.append("TWIST_PAR_ALL");
        tmpArray.append(axis);
        tmpArray.append(twist);
        tmpArray.append(QString::number(MathmodRef->BoxMaxX,'g',3));
        tmpArray.append(QString::number(MathmodRef->BoxMinX,'g',3));
        tmpArray.append(QString::number(MathmodRef->BoxMaxY,'g',3));
        tmpArray.append(QString::number(MathmodRef->BoxMinY,'g',3));
        tmpArray.append(QString::number(MathmodRef->BoxMaxZ,'g',3));
        tmpArray.append(QString::number(MathmodRef->BoxMinZ,'g',3));
    }
    else if(type == "ISO")
    {
        tmpArray.append("TWIST_ISO_ALL");
        tmpArray.append(axis);
        tmpArray.append(twist);
    }
    transArray.append(tmpArray);
    tmpJsObj["OperationsList"] = transArray;
    if(!FieldExistAndValid(tmpJsObj,"OriginalObj"))
    {
        tmpJsObj["OriginalObj"] = tmp;
    }
    tmp["Operations"] = tmpJsObj;
}
void DrawingOptions::on_SaveThButtonPAR_clicked()
{
    QString Thickness = ui.ThicknessVal_1->text().replace(" ", "");
    if (Thickness == "")
    {
        QMessageBox message;
        message.setText("Error : Th(u,v,t) is empty");
        message.adjustSize();
        message.exec();
        return;
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    THICK_OP(CurrentJsonObject, "PAR", Thickness);
    ApplyOperations(CurrentJsonObject);
}
void DrawingOptions::on_SaveThButtonISO_clicked()
{
    QString Thickness = ui.ThicknessVal_2->text().replace(" ", "");
    if (Thickness == "")
    {
        QMessageBox message;
        message.setText("Error : Th(x,y,z,t) is empty");
        message.adjustSize();
        message.exec();
        return;
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    THICK_OP(CurrentJsonObject, "ISO", Thickness);
    ApplyOperations(CurrentJsonObject);
}
void DrawingOptions::on_UndoPushButton_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::on_RedoPushButton_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_RedoPushButton_0_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_UndopushButton_0_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::on_RegenerateButtonISO_clicked()
{
    QJsonParseError err;
    QString script = ui.OperationsTextEditISO->toPlainText().trimmed().replace("\n","").replace("\t","");
    QJsonDocument doc = QJsonDocument::fromJson(script.toUtf8(), &err);
    if (err.error)
    {
        ShowErrorMessage(err, script);
        return;
    }
    QJsonObject tmp = doc.object();
    if (tmp["OriginalObj"].isObject() && tmp["OperationsList"].isArray())
    {
        QJsonObject CurrentJsonObject= MathmodRef->RootObjet.CurrentJsonObject; //= tmp["OriginalObj"].toObject();
        CurrentJsonObject["Operations"]=tmp;
        ApplyOperations(CurrentJsonObject);
    }
}
void DrawingOptions::on_RegenerateButtonPAR_clicked()
{
    QJsonParseError err;
    QString script = ui.OperationsTextEditPAR->toPlainText().trimmed().replace("\n","").replace("\t","");
    QJsonDocument doc = QJsonDocument::fromJson(script.toUtf8(), &err);
    if (err.error)
    {
        ShowErrorMessage(err, script);
        return;
    }
    QJsonObject tmp = doc.object();
    if (tmp["OriginalObj"].isObject() && tmp["OperationsList"].isArray())
    {
        QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
        CurrentJsonObject["Operations"]=tmp;
        ApplyOperations(CurrentJsonObject);
    }
}
void DrawingOptions::on_RedoPushButton_1_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_UndopushButton_1_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::on_RedoPushButton_2_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_UndoPushButton_2_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::on_SaveScIsoButton_clicked()
{
    QString Sx= ui.SxIsolineEdit->text().replace(" ", ""),
            Sy= ui.SyIsolineEdit->text().replace(" ", ""),
            Sz= ui.SzIsolineEdit->text().replace(" ", "");
    if (Sx == "" && Sy == "" && Sz == "")
    {
        QMessageBox message;
        message.setText("Error : Sx(x,y,z,t), Sy(x,y,z,t) and Sz(x,y,z,t) are empty");
        message.adjustSize();
        message.exec();
        return;
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    SCAL_OP(CurrentJsonObject, "ISO", Sx, Sy, Sz);
    ApplyOperations(CurrentJsonObject);
}
void DrawingOptions::on_SaveScParButton_clicked()
{
    QString Sx= ui.SxParlineEdit->text().replace(" ", ""),
            Sy= ui.SyParlineEdit->text().replace(" ", ""),
            Sz= ui.SzParlineEdit->text().replace(" ", "");
    if (Sx == "" && Sy == "" && Sz == "")
    {
        QMessageBox message;
        message.setText("Error : Sx(u,v,t), Sy(u,v,t) and Sz(u,v,t) are empty");
        message.adjustSize();
        message.exec();
        return;
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    SCAL_OP(CurrentJsonObject, "PAR", Sx, Sy, Sz);
    ApplyOperations(CurrentJsonObject);
}
void DrawingOptions::on_choice_currentTextChanged(const QString &ScriptName)
{
    on_choice_activated(ScriptName);
}

void DrawingOptions::on_SaveTorParButton_clicked()
{
    QString Tx= ui.TxParlineEdit->text().replace(" ", ""),
            Ty= ui.TyParlineEdit->text().replace(" ", ""),
            Tz= ui.TzParlineEdit->text().replace(" ", ""),
    twist="", axis="";
    bool Twistx=ui.XradioButton->isChecked(),
         Twisty=ui.YradioButton->isChecked(),
         Twistz=ui.ZradioButton->isChecked();
    if (Tx == "" && Ty == "" && Tz == "")
    {
        QMessageBox message;
        message.setText("Error : TwistX, TwistY and TwistZ are empty");
        message.adjustSize();
        message.exec();
        return;
    }
    if (!Twistx && !Twisty && !Twistz)
    {
        QMessageBox message;
        message.setText("Error : No action has been activated");
        message.adjustSize();
        message.exec();
        return;
    }
    if(Twistx)
    {
        if( Tx != "")
        {
            twist=Tx;
            axis="X";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistX is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    if(Twisty)
    {
        if( Ty != "")
        {
            twist=Ty;
            axis="Y";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistY is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    if(Twistz)
    {
        if( Tz != "")
        {
            twist=Tz;
            axis="Z";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistZ is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    TORS_OP(CurrentJsonObject, "PAR", axis, twist);
    ApplyOperations(CurrentJsonObject);
}
void DrawingOptions::on_RedoTorButton_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_UndoTorButton_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::on_SaveTorIso_clicked()
{
    QString Tx= ui.TxIsolineEdit->text().replace(" ", ""),
            Ty= ui.TyIsolineEdit->text().replace(" ", ""),
            Tz= ui.TzIsolineEdit->text().replace(" ", ""),
    twist="", axis="";
    bool Twistx=ui.XISOradioButton->isChecked(),
         Twisty=ui.YISOradioButton->isChecked(),
         Twistz=ui.ZISOradioButton->isChecked();
    if (Tx == "" && Ty == "" && Tz == "")
    {
        QMessageBox message;
        message.setText("Error : TwistX, TwistY and TwistZ are empty");
        message.adjustSize();
        message.exec();
        return;
    }
    if (!Twistx && !Twisty && !Twistz)
    {
        QMessageBox message;
        message.setText("Error : No action has been activated");
        message.adjustSize();
        message.exec();
        return;
    }
    if(Twistx)
    {
        if( Tx != "")
        {
            twist=Tx;
            axis="X";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistX is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    if(Twisty)
    {
        if( Ty != "")
        {
            twist=Ty;
            axis="Y";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistY is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    if(Twistz)
    {
        if( Tz != "")
        {
            twist=Tz;
            axis="Z";
        }
        else
        {
            QMessageBox message;
            message.setText("Error : TwistZ is empty");
            message.adjustSize();
            message.exec();
            return;
        }
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    TORS_OP(CurrentJsonObject, "ISO", axis, twist);
    ApplyOperations(CurrentJsonObject);

}
void DrawingOptions::on_RedoTorIso_clicked()
{
    on_actionRedo_triggered();
}
void DrawingOptions::on_UndoTorIso_clicked()
{
    on_actionUndo_triggered();
}
void DrawingOptions::SPLT_OP(QJsonObject & tmp, QString type, QString sx, QString sy, QString sz)
{
    QJsonArray tmpArray, transArray;
    QJsonObject tmpJsObj;
    QString T  = "";
    if(tmp["Iso3D"].isNull())
        tmp.remove("Iso3D");
    if(tmp["ParIso"].isNull())
        tmp.remove("ParIso");
    //Look for an attached Transformations lists:
    if(FieldExistAndValid(tmp,"Operations"))
        tmpJsObj = tmp["Operations"].toObject();
    else
    {
        tmpJsObj = tmp["Operations"].toObject();
        tmp.remove("Operations");
    }
    transArray = tmpJsObj["OperationsList"].toArray();
    if(type == "ISO")
    {
        tmpArray.append("TPLT_ISO_ALL");
        tmpArray.append(sx);
        tmpArray.append(sy);
        tmpArray.append(sz);
    }
    else
        if(type == "PAR")
        {}
        else
            return;
    transArray.append(tmpArray);
    tmpJsObj["OperationsList"] = transArray;
    if(!FieldExistAndValid(tmpJsObj,"OriginalObj"))
    {
        tmpJsObj["OriginalObj"] = tmp;
    }
    tmp["Operations"] = tmpJsObj;
}
void DrawingOptions::on_Multiplier_clicked()
{
    /*
    int i = ui.xcomboBox->currentIndex(), j = ui.ycomboBox->currentIndex(),
        k = ui.zcomboBox->currentIndex();
    if (i > 0 && j > 0 && k > 0)
    {
        QJsonObject copyCurrentObject = MathmodRef->RootObjet.CurrentJsonObject;
        // Erase unused Keys:
        copyCurrentObject.remove("Param3D");
        copyCurrentObject.remove("Param4D");
        copyCurrentObject.remove("Param3D_C");
        copyCurrentObject.remove("Param4D_C");
        Multiplier(i, j, k, copyCurrentObject, IndexcurrentComponent);
        DrawJsonModel(copyCurrentObject);
    }
    // Init Combo
    ui.xcomboBox->setCurrentIndex(0);
    ui.ycomboBox->setCurrentIndex(0);
    ui.zcomboBox->setCurrentIndex(0);
    */
    QString Tx= QString::number(ui.xcomboBox->currentIndex()),
            Ty= QString::number(ui.ycomboBox->currentIndex()),
            Tz= QString::number(ui.zcomboBox->currentIndex());
    if (Tx == "" || Ty == "" || Tz == "" || (Tx == "1" && Ty == "1" && Tz == "1"))
    {
        QMessageBox message;
        message.setText("Error : SplitX, SplitY and SplitZ not set");
        message.adjustSize();
        message.exec();
        return;
    }
    QJsonObject CurrentJsonObject = MathmodRef->RootObjet.CurrentJsonObject;
    SPLT_OP(CurrentJsonObject, "ISO", Tx, Ty, Tz);
    ApplyOperations(CurrentJsonObject);
}

void DrawingOptions::ApplySplitIsoOperation(QJsonObject & OriginalObj, QJsonArray & Operation)
{
    QJsonArray FxyzArray, NewFxyzArray, FctArray, Vetc, ConstArray, ConstArraytmp,
            CNDArray, NewCNDArray, SlidersArray, ImportArraytmp;
    QJsonObject tmp2,tmp3;
    QString Bool, tmpScalVar, tmpScalVarmax, tmpScalVarmin, SplitVar;
    QString T = "", Tx = "", Ty = "", Tz = "";
    QStringList TypeInfos= Operation[0].toString().split("_",Qt::SkipEmptyParts);
    bool ALL= TypeInfos.contains("ALL");
    bool IncludeComponent = false;

    Tx =  Operation[1].toString();
    Ty =  Operation[2].toString();
    Tz =  Operation[3].toString();
    tmp2= OriginalObj["Iso3D"].toObject();
    FxyzArray = tmp2["Fxyz"].toArray();
    FctArray = tmp2["Funct"].toArray();
    ConstArraytmp = tmp2["Const"].toArray();
    tmp2.remove("Import");
    ImportArraytmp.append("All");
    int OpIndex=0;
    for (int i = 0; i < ConstArraytmp.size(); ++i)
    {
        if(ConstArraytmp[i].toString().contains("OpIndex"))
        {
            OpIndex = ConstArraytmp[i].toString().remove(" ").remove("OpIndex=").toInt();
        }
        else
            ConstArray.append(ConstArraytmp[i].toString());
    }
    OpIndex = OpIndex+1;
    if(OpIndex==1)
    {
        ConstArray.append("epsilon=1/100000");
    }
    ConstArray.append("OpIndex="+QString::number(OpIndex));
    SplitVar    = "((SplitVar"+QString::number(OpIndex)+"-50)/10)";
    ConstArray.append("SplitVar"+QString::number(OpIndex)+" = 60");
    //Add Slider
    tmp3 = OriginalObj["Sliders"].toObject();
    SlidersArray = tmp3["Name"].toArray();
    SlidersArray.append("Thick"+QString::number(OpIndex));
    tmp3["Name"] = SlidersArray;
    SlidersArray = tmp3["Position"].toArray();
    SlidersArray.append("60");
    tmp3["Position"] = SlidersArray;
    SlidersArray = tmp3["Max"].toArray();
    SlidersArray.append("100");
    tmp3["Max"] = SlidersArray;
    SlidersArray = tmp3["Min"].toArray();
    SlidersArray.append("-100");
    tmp3["Min"] = SlidersArray;
    SlidersArray = tmp3["Step"].toArray();
    SlidersArray.append("1");
    tmp3["Step"] = SlidersArray;
    OriginalObj["Sliders"] = tmp3;
    for(uint i=0; i<MathmodRef->IsoObjet->masterthread->componentsNumber; i++)
    {
        QString I="_"+QString::number(OpIndex)+"_"+QString::number(i);
        QString fxyzt=FxyzArray.at(i).toString();
        FctArray.append("fffxyz"+I+"="+fxyzt);
        if(!ALL)
            IncludeComponent = ApplyOpToComponent(i, TypeInfos);

        if(ALL || (!ALL && IncludeComponent))
        {
        }
        else
        {
        }
        NewFxyzArray.append("fffxyz"+I+"(x,y,z,t)");
    }
    tmp2["Fxyz"] = NewFxyzArray;
    tmp2["Funct"]= FctArray;
    tmp2["Const"]= ConstArray;
    tmp2["Import"]= ImportArraytmp;
    if (!tmp2["Vect"].isArray())
    {
        (Vetc=tmp2["Vect"].toArray()).append("4");
        tmp2["Vect"]= Vetc;
    }
    OriginalObj["Iso3D"] = tmp2;
}