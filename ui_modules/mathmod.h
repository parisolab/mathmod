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

#ifndef mathmod_H
#define mathmod_H

#include "comvar.h"
#include "../pariso/isosurface/Iso3D.h"
#include "../pariso/parametric/Model3D.h"
#include <QFileDialog>
#include <QOpenGLWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QTextStream>
#include <QTimer>
#include <math.h>
#include <qpixmap.h>
#include <QImage>
#include <qthread.h>
#include <stdlib.h>
#include "../scriptmodel/collection.h"
#include "../json_parser/parisodef.h"
#include "collectionview.h"   // jcollection (Qt view-model)
#include "../ui_modules/ParisoMathObject.h"
#include <QOpenGLFunctions>
#include <QLabel>
#include <QVector3D>
#include <QQuaternion>
#include <QMatrix4x4>
#include <QPainter>
#include <QGesture>
#include <QDateTime>
#include <vector>
#include <cstdint>
#include <utility>

// One triangle plus its centroid view-space depth: reusable scratch element
// for the back-to-front transparency sort (MathMod::SortTransparentIndices).
struct TriangleDepth {
    uint32_t i0, i1, i2;
    float depthZ;
};

class MathMod : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT

signals:
    // Emitted when Alt+Left-Click hits a compound in the viewer. globalIndex
    // is the component index across the whole scene (summed over all types;
    // see ObjectProperties::componentsinfos). additive (Ctrl held) requests an
    // add/remove toggle of that compound instead of a replace.
    void componentPicked(uint globalIndex, bool additive);

public:
    uint Ugrid, Vgrid, CutV, CutU;
    int btgauche, btdroit, btmilieu, latence;
    int Xgrid, Ygrid, Zgrid, CutX, CutY, CutZ, TypeTriangle;
    QBasicTimer *timer;
    double factx=1.0, facty=1.0, factz=1.0;
    ObjectProperties LocalScene;
    QString FramesDir;
    Iso3D *IsoObjet;
    Par3D *ParObjet;
    int TypeFormule;
    QMessageBox message;
    ErrorMessage stError;
    //ImprovedNoise *PerlinNoise;
    int xyzactivated, isomesh, uvactivated, uvactivated4D;
    ParisoMathObject RootObjet;
    jcollection collection;
    // The engine-side collection (migration GUI-convergence): the core
    // reader (scriptmodel::Collection) owns the loaded file's model list,
    // names, kinds and MaterialList — the GUI widgets map FROM it instead
    // of re-deriving the knowledge.
    scriptmodel::Collection scriptCollection;
    QString labelinfos;
    int FistTimecalibrate = -1;
    double hauteur_fenetre,difMaximum,decalage_xo,decalage_yo,decalage_zo;
    GLfloat BoxMinX, BoxMinY, BoxMinZ,BoxMaxX, BoxMaxY, BoxMaxZ;
    GLfloat oldminx, oldminy, oldminz,oldmaxx,oldmaxy,oldmaxz;
    GLfloat difX, difY, difZ;
    uint CubeStartIndex=0, PlanStartIndex=0, AxesStartIndex=0;
    uint XStartIndex=0, YStartIndex=0, ZStartIndex=0,
    XletterIndex=0,YletterIndex=0,ZletterIndex=0;
    float wh=0.57;
    GLfloat AxeArray[3*36]={5.0f*wh/4.0f, 0.0, 0.0,0.0, 0.0, 0.0,
                                  0.0, 5.0f*wh/4.0f, 0.0,0.0, 0.0, 0.0,
                                  0.0, 0.0, 5.0f*wh/4.0f,0.0, 0.0, 0.0,
                                  5.0f*wh/4.0f, 0.0, 0.0, 95.0f*wh/80.0f, 95.0f*wh/4000.0f, 0.0,
                                  95.0f*wh/80.0f, 0.0,  95.0f*wh/4000.0f,95.0f*wh/80.0f, -95.0f*wh/4000.0f, 0.0,
                                  95.0f*wh/80.0f, 0.0,  -95.0f*wh/4000.0f,95.0f*wh/80.0f, 95.0f*wh/4000.0f, 0.0,
                                   0.0, 5.0f*wh/4.0f, 0.0,95.0f*wh/4000.0f, 95.0f*wh/80.0f, 0.0,
                                   0.0, 95.0f*wh/80.0f, 95.0f*wh/4000.0f,-95.0f*wh/4000.0f, 95.0f*wh/80.0f, 0.0,
                                   0.0, 95.0f*wh/80.0f, -95.0f*wh/4000.0f,95.0f*wh/4000.0f, 95.0f*wh/80.0f, 0.0,
                                   0.0, 0.0, 5.0f*wh/4.0f,95.0f*wh/4000.0f, 0.0, 95.0f*wh/80.0f,
                                   0.0, 95.0f*wh/4000.0f, 95.0f*wh/80.0f,-95.0f*wh/4000.0f, 0.0, 95.0f*wh/80.0f,
                                   0.0, -95.0f*wh/4000.0f, 95.0f*wh/80.0f,95.0f*wh/4000.0f, 0.0, 95.0f*wh/80.0f,
                                   5.0f*wh/4.0f + (2.5f)*95.0f*wh/4000.0f, 0.0f, -95.0f*wh/4000.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f, 0.0f, 95.0f*wh/4000.0f,
                                   5.0f*wh/4.0f + (2.5f)*95.0f*wh/4000.0f, 0.0f, 95.0f*wh/4000.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f, 0.0f, -95.0f*wh/4000.0f,
                                   0.0f, 5.0f*wh/4.0f + (2.5f)*95.0f*wh/4000.0f, 95.0f*wh/4000.0f, 0.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f, -95.0f*wh/4000.0f,
                                   0.0f, 5.0f*wh/4.0f + (2.0f)*95.0f*wh/4000.0f, 0.0f, 0.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f, 95.0f*wh/4000.0f,
                                   60.0f*wh/4000.0f, -60.0f*wh/4000.0f, 5.0f*wh/4.0f + (2.5f)*95.0f*wh/4000.0f, -60.0f*wh/4000.0f, 60.0f*wh/4000.0f, 5.0f*wh/4.0f + (2.5f)*95.0f*wh/4000.0f,
                                   60.0f*wh/4000.0f, -60.0f*wh/4000.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f, -60.0f*wh/4000.0f, 60.0f*wh/4000.0f, 5.0f*wh/4.0f + (1.5f)*95.0f*wh/4000.0f
                                  };
    GLfloat PlanArray[3*60]=
    {
        -(4*wh/3)/4, (4*wh/3), -(5*wh/4),
        -(4*wh/3)/4, -(4*wh/3), -(5*wh/4),
        0.0, (4*wh/3), -(5*wh/4),
        0.0, -(4*wh/3), -(5*wh/4),
        (4*wh/3)/4, (4*wh/3), -(5*wh/4),
        (4*wh/3)/4, -(4*wh/3), -(5*wh/4),
        (4*wh/3), -(4*wh/3)/4, -(5*wh/4),
        -(4*wh/3), -(4*wh/3)/4, -(5*wh/4),
        (4*wh/3), 0.0, -(5*wh/4),
        -(4*wh/3), 0.0, -(5*wh/4),
        (4*wh/3), (4*wh/3)/4, -(5*wh/4),
        -(4*wh/3), (4*wh/3)/4, -(5*wh/4),
        -(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        -(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        -3*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        -3*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        -(4*wh/3)/2, (4*wh/3), -(5*wh/4),
        -(4*wh/3)/2, -(4*wh/3), -(5*wh/4),
        -5*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        -5*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        -3*(4*wh/3)/4, (4*wh/3), -(5*wh/4),
        -3*(4*wh/3)/4, -(4*wh/3), -(5*wh/4),
        -7*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        -7*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        (4*wh/3)/8, (4*wh/3), -(5*wh/4),
        (4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        3*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        3*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        (4*wh/3)/2, (4*wh/3), -(5*wh/4),
        (4*wh/3)/2, -(4*wh/3), -(5*wh/4),
        5*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        5*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        3*(4*wh/3)/4, (4*wh/3), -(5*wh/4),
        3*(4*wh/3)/4, -(4*wh/3), -(5*wh/4),
        7*(4*wh/3)/8, (4*wh/3), -(5*wh/4),
        7*(4*wh/3)/8, -(4*wh/3), -(5*wh/4),
        (4*wh/3), -(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), -(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), -3*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), -3*(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), -(4*wh/3)/2, -(5*wh/4),
        -(4*wh/3), -(4*wh/3)/2, -(5*wh/4),
        (4*wh/3), -5*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), -5*(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), -3*(4*wh/3)/4, -(5*wh/4),
        -(4*wh/3), -3*(4*wh/3)/4, -(5*wh/4),
        (4*wh/3), -7*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), -7*(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), (4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), (4*wh/3)/8, -(5*wh/4),
        (4*wh/3), 3*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), 3*(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), (4*wh/3)/2, -(5*wh/4),
        -(4*wh/3), (4*wh/3)/2, -(5*wh/4),
        (4*wh/3), 5*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), 5*(4*wh/3)/8, -(5*wh/4),
        (4*wh/3), 3*(4*wh/3)/4, -(5*wh/4),
        -(4*wh/3), 3*(4*wh/3)/4, -(5*wh/4),
        (4*wh/3), 7*(4*wh/3)/8, -(5*wh/4),
        -(4*wh/3), 7*(4*wh/3)/8, -(5*wh/4)
    };
    bool PutObjectInsideCubeOk=false;
    GLuint vbo[2];
    float gridcol[4]  ={0.4f, 0.4f, 0.4f, 0.9f};
    float lightPosition[4] = {0, 0, 10, 0};
    float lightAmbient[4]  = {0.5f, 0.5f, 0.5f, 1.0f};//{0.4f, 0.4f, 0.4f, 0.1};
    float lightDiffuse[4]  = {0.8f, 0.8f, 0.8f, 1.0};
    float lightSpecular[4] = {0.5f, 0.5f, 0.5f, 0.1f};//{0.4f, 0.4f, 0.4f, 0.1};
    float frontColor[4] = {0.1f, 0.7f, 0.2f, 1};
    float backColor[4]  = {0.72f, 0.5f, 0.1, 1};
    int shininessVal=20;
    int screenWidth=100;
    int screenHeight=100;
    bool mouseLeftDown=false;
    bool mouseRightDown=false;
    float mouseY=0;
    float cameraDistance=1.4f;
    bool vboSupported, vboUsed;
    QMatrix4x4 matrixProjectionx;
    GLuint shaderprogramId = 0;
    bool glslSupported;
    GLint uniformFrontColor;
    GLint uniformBackColor;
    GLint uniformGridColor;
    GLint uniformThereisRGBA;
    GLint uniformHSVactive;
    GLint uniformShininess;
    GLint uniformglFrontFacing_1;
    GLint uniformglFrontFacing_2;
    GLint uniformdrawgridColor;
    GLint uniformMatrixModelView;
    GLint uniformMatrixModelViewProjection;
    GLint uniformMatrixNormal;
    GLint uniformLightPosition;
    GLint uniformLightAmbient;
    GLint uniformLightDiffuse;
    GLint uniformLightSpecular;
    GLint uniformUseMaterialColor;
    GLint uniformMaterialColor;
    GLint uniformMaterialSpecTint;
    GLint uniformMaterialReflect;
    GLint attribVertexPosition;
    GLint attribVertexNormal;
    GLint attribVertexColor;
    GLint attribVertexTexCoord;
    GLint attribVertexUV;
    // Image-as-texture state (parametric surfaces and isosurfaces, one image
    // per component): the image is stored as a QImage and uploaded to the GPU
    // lazily (in draw()) once the GL context is available. m_uvVbo holds one
    // (u,v) pair per vertex.
    struct ImageTextureComponent
    {
        QImage image;
        QString path;
        GLuint glTexture = 0;
        bool dirty = false;
        bool hasAlpha = false;
    };
    std::vector<ImageTextureComponent> m_imageTextureComponents;
    // GL textures of dropped slots, deleted lazily in EnsureImageTextureUploaded().
    std::vector<GLuint> m_imageTexturePendingDeletes;
    // Per-component procedural Texture/Pigment slots: one per component,
    // holding the raw Texture/Pigment block JSON of the preset applied to it.
    // An empty json means the component carries no slot.
    struct ComponentTextureSlot
    {
        QJsonObject json; // raw Texture/Pigment block; empty = not assigned
        bool isPigment = false;
    };
    std::vector<ComponentTextureSlot> m_componentTextures;
    // Set when ApplyComponentTextureSlots writes vertex colors: draw() must
    // re-upload the vertex buffer even when no mesh fit is pending, otherwise
    // the viewer keeps showing stale vertex colors (the ray tracer evaluates
    // the slots directly and is unaffected).
    bool m_recolorPendingUpload = false;
    GLuint m_uvVbo = 0;
    std::vector<float> uvCoords;
    GLint uniformImageTexture = -1;
    GLint uniformUseImageTexture = -1;
    bool imageTextureEnabled = false;
    // Image-texture projection: 0 = FLAT (parametric UVs, or a planar
    // projection of the vertex positions for isosurfaces), 1 = SPHERICAL
    // (equirectangular mapping from the object-space position).
    int imageTextureProjection = 0;
    // Ray tracer render settings (Appearance -> Ray Tracer tab): output
    // resolution in pixels and the antialiasing grid side (side x side rays
    // per pixel; 1 = no supersampling).
    int rayTracerWidth = 1024;
    int rayTracerHeight = 768;
    int rayTracerSamples = 2;
    // POV-Ray style reflection (Appearance -> Ray Tracer tab). Sliders are
    // scaled ints: amounts ×0.01, ior ×0.01, falloff/exponent ×0.1.
    int rayTracerReflMax = 0;        // reflection at grazing incidence (0..1)
    int rayTracerReflMin = 0;        // reflection face-on (0..1)
    bool rayTracerFresnel = false;   // angle-dependent (Schlick) reflection
    int rayTracerIor = 150;          // index of refraction (1.0..2.5)
    int rayTracerFalloff = 10;       // min->max transition rate (0.1..8.0)
    bool rayTracerMetallic = false;  // tint reflection with the surface color
    int rayTracerReflExp = 10;       // reflected-image contrast (0.2..5.0)
    int rayTracerReflDepth = 3;      // reflection recursion depth (1..8)
    int rayTracerMaterialIndex = 0;  // MaterialList preset (0 = None / model colors)
    bool rayTracerFloor = false;     // optional checker floor (ray tracer only)
    // Ray tracer realism options (Appearance -> Ray Tracer). The model's
    // "RayTrace" JSON object overrides these per script (see raytracerbridge).
    bool rayTracerShadows = false;    // shadow rays
    int  rayTracerSoftShadows = 0;    // soft shadow radius (0..100 -> 0.00..1.00)
    int  rayTracerAperture = 0;       // depth-of-field aperture (0..50 -> 0.00..0.50)
    int  rayTracerFog = 0;            // fog density (0..50 -> 0.00..0.50)
    int  rayTracerBatch = 128;        // rays per batched evaluation
    int  rayTracerAO = 0;             // ambient occlusion radius (0..50 -> 0.00..0.50)
    // Viewer-side material preset (same combo as the ray tracer): parsed
    // coefficients kept so the OpenGL viewer stays synchronized with the
    // ray-traced appearance (pigment color, finish light scales,
    // roughness-derived shininess, metallic specular tint).
    bool viewerMaterialActive = false;
    float matColorRgb[3] = {1.0f, 1.0f, 1.0f};
    float matAmbScale = 1.0f;
    float matDifScale = 1.0f;
    float matSpeScale = 1.0f;
    float matShininess = -1.0f; // < 0: use the viewer's shininess setting
    float matSpecTint = 0.0f;   // 1: pigment-tinted specular (metallic)
    // Material reflection { min, max } — compensated in the fragment shader
    // (the GL viewer has no reflection pass; metals would render black).
    float matReflMin = 0.0f;
    float matReflMax = 0.0f;
    GLint uniformImageTextureProjection = -1;
    QVector2D mousePressPosition;
    qreal angularSpeed = 0;
    // Middle-button camera-pan state: pressing the middle button and dragging
    // pans the camera (the surface stays placed at the axis center and the
    // rotation stays relative to the object center). Double-pressing the middle
    // button re-centers the view on the mathematical object's center.
    float panX = 0.0f, panY = 0.0f;
    float panStartX = 0.0f, panStartY = 0.0f;
    bool mouseMiddleDown = false;
    qint64 lastMiddlePressTime = 0;
    bool lastMiddlePress = false;
    QMatrix4x4 matrixViewx;
    QQuaternion rotation= QQuaternion::fromAxisAndAngle(QVector3D(1.0,0.0,0.0), 270)*
            QQuaternion::fromAxisAndAngle(QVector3D(0.0,0.0,1.0), 225)*
            QQuaternion::fromAxisAndAngle(QVector3D(1.0,-1.0,0.0), -29);
    QQuaternion rotationx;
    QQuaternion rotationy;
    QQuaternion rotationz;
    QQuaternion oldRotation= rotation;
    QMatrix4x4 matrixModelViewProjectionx;
    QMatrix4x4 matrixNormalx;
    // Order-independent transparency state: the 3x3 rotation block of the
    // model-view matrix (column-major) when the triangle indices were last
    // sorted back-to-front. transparentSorted starts false so the first
    // transparent frame always sorts; lastSortedPolyNumber detects a new
    // model (different triangle count) even without rotation change.
    float lastSortedViewRot[9] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    bool transparentSorted = false;
    uint lastSortedPolyNumber = 0;
    // Batched wireframe index buffers: the per-triangle GL_LINE_LOOP draws
    // (DrawTrianglMesh, DrawParisoCND) and the per-polygon draws
    // (DrawMinimalTopology) are expanded into single contiguous GL_LINES index
    // buffers (a loop a,b,c becomes the index pairs a,b / b,c / c,a), so each
    // wireframe mode is one draw call instead of one draw call per
    // triangle/polygon.
    GLuint wireVbo = 0;
    uint wireCount = 0;
    GLuint minTopoVbo = 0;
    uint minTopoCount = 0;
    int minTopoTypeDrawing = 0;   // scene->typedrawing the minTopo buffer was built for
    std::vector<uint> wireBuf;
    std::vector<uint> minTopoBuf;
    // Multi-component selection (global indices across all types). The set is
    // the source of truth for the yellow mesh lines (each selected component
    // is drawn in a yellowish colour); m_selectedComponent is the "primary"
    // (most-recently-selected) index, which the combos reflect. Driven by
    // DrawingOptions (combo / MCP / Alt+Click in the viewer).
    std::vector<char> m_selectedComponents;
    uint m_selectedComponent = UINT_MAX;
    // Reusable scratch for SortTransparentIndices (grown as needed, so the
    // per-rotation-frame sort performs no heap allocations).
    std::vector<TriangleDepth> sortTriBuf;
    std::vector<uint32_t> sortBucketCursor;
    qreal acc;
    QVector3D n;
    // In-viewer info overlay: the viewer-info text rendered as a Qt overlay
    // on top of the GL widget (top-left, semi-transparent backing). m_infoText
    // is kept in sync with the overlay and is painted onto screenshots
    // (screenshot()/Copyscreenshot()/FramesSave()).
    QLabel *m_infoOverlay = nullptr;
    QString m_infoText;
    bool m_infoVisible = true;
    void repositionInfoOverlay();
    // Set by PutObjectInsideCube() after the vertices are fitted: the VBO may
    // hold the unfitted vertices if a repaint copied them (CopyData in draw())
    // before Winitialize_GL() fitted them. draw() then re-uploads the fitted
    // vertices instead of leaving the object rendered out of the camera focus.
    bool m_fitPendingUpload = false;
public:
    MathMod(QWidget *, uint  th= Threads[0], uint initpargrid = InitParGrid, uint initisogrid = InitIsoGrid, int *pt = CalculFactor);
    ~MathMod();
    // In-viewer info overlay: infoText() feeds the MCP/control server and
    // the screenshot text pass; setInfoText/setInfoVisible are slots (see the
    // public slots section) fed by the UpdateMessageSignal connections in
    // main.cpp.
    QString infoText() const { return m_infoText; }
    void ParametricSurfaceProcess(int type = 1);
    void ParisoObjectProcess();
    void Initparametricpage();
    void updateGL();
    // Image-as-texture (parametric surfaces and isosurfaces, one image per
    // component): load/clear/toggle and lazy GPU upload of the images. The UV
    // array is built from the mesh and uploaded to m_uvVbo on every mesh
    // change (in CopyData).
    void ResizeImageTextureComponents(uint count);
    bool LoadImageTexture(const QString &path, uint component);
    void ClearImageTexture(uint component);
    // Per-component procedural Texture/Pigment: resize/assign the slots and
    // check whether a component renders with vertex colors.
    void ResizeComponentTextures(uint count);
    void SetComponentTexture(uint component, const QJsonObject &texture, bool isPigment);
    void ClearComponentTexture(uint component);
    bool ComponentUsesVertexColors(uint cmpIndex, uint typeIndex) const;
    void EnableImageTexture(bool enabled);
    void EnsureImageTextureUploaded();
    void RebuildImageTextureUVs(ObjectProperties *scene);
    void SetImageTextureProjection(int projection);
    void BindImageTextureForComponent(uint component);
    bool HasImageTexture() const;
    bool AnyImageTextureHasAlpha() const;
    // Whether the given component (global index) is rendered transparent:
    // front/back color alpha < 1, the global transparency flag, or an image
    // texture carrying transparent pixels for that component.
    bool ComponentIsTransparent(const ObjectProperties *scene, uint component) const;
    // Whether any component of the scene is rendered transparent.
    bool AnyComponentTransparent(const ObjectProperties *scene) const;
    bool IsComponentTextured(uint component) const;
    QString ImageTexturePathForComponent(uint component) const;
    // Alt+Left-Click compound picking: ray-triangle intersection against the
    // current scene mesh (visible components only, double-sided). Returns the
    // global component index or UINT_MAX when nothing is hit.
    uint pickComponentAt(QPoint pos) const;
    // Replace the selection with just g (UINT_MAX clears the selection).
    void setSelectedComponent(uint g);
    // Toggle g in the selection (add or remove just that component).
    void toggleSelectedComponent(uint g);
    // Clear the whole selection.
    void clearSelection();
    // The primary (most-recently-selected) component (global index; UINT_MAX = none).
    uint selectedComponent() const;
    // Whether g is in the selection (out-of-range = false).
    bool isComponentSelected(uint g) const;
    // The selection set (global indices; out-of-range entries read as false).
    const std::vector<char> &selectedComponents() const { return m_selectedComponents; }
    // Keep the selection set in sync with the scene's component count.
    void ResizeSelectedComponents(uint count);
    // Triangle-index ranges of one component (global index) in the scene mesh.
    // Shared by pickComponentAt() and the yellow mesh-line drawing.
    std::vector<std::pair<uint,uint>> selectedComponentTriangleRanges(const ObjectProperties *scene, uint g) const;
    // Draw the selected components' triangle-mesh edges in a yellowish colour.
    void drawSelectedComponentLines(ObjectProperties *scene);
public slots:
    // In-viewer info overlay (see members above): setInfoText is the slot
    // fed by the UpdateMessageSignal connections in main.cpp; setInfoVisible
    // toggles it (Infos action).
    void setInfoText(QString text);
    void setInfoVisible(bool visible);
    void fill();
    void draw_norm_clicked();
    void linecolumn_valueChanged(int, ModelType type=PAR_TYPE);
    void line_valueChanged(int);
    void column_valueChanged(int);
    void linecolumn_valueChanged_2(int);
    void linecolumn_valueupdate(int);
    void line_valueupdate(int);
    void column_valueupdate(int);
    void ProcessNewIsoSurface();
    void xyzg_valueChanged(int, ModelType);
    void xyzg_valueupdate(int);
    void slot_checkBox73_clicked(ModelType type=ISO_TYPE);
    void slot_uv_clicked(ModelType type=PAR_TYPE);
    void slot_uv4D_clicked();
    void Mesh();
    void slot_triangles_clicked();
    int ParseIso();
    int ParsePar();
    void ShowErrormessage();
    void frames_clicked();
    // Back-to-front sort of one contiguous range of the model's triangle
    // indices (order-independent transparency). Sorts [startIndex, startIndex+3*rangeTriangles)
    // of the CPU-side index array in place and re-uploads that range to the element VBO
    // at bufferByteOffset. Call it whenever the model/view rotation changes while
    // transparency is active.
    void SortTransparentIndices(
        const float* vertices,           // Pointer to interleaved vertex array (color/normal/position)
        size_t vertexStrideFloats,       // Number of floats per vertex (10 for interleaved color/normal/position)
        size_t positionOffsetFloats,     // Float offset of the position within a vertex (7 for this layout)
        uint* indices,                   // CPU-side index array (sorted in place)
        size_t startIndex,               // First index of the range (index offset, multiple of 3)
        size_t rangeTriangles,           // Number of triangles in the range
        const float* modelViewMatrix,    // Column-major 4x4 matrix (standard OpenGL layout)
        GLuint indexBufferId,            // GL_ELEMENT_ARRAY_BUFFER VBO
        size_t bufferByteOffset);        // Byte offset of the range in the VBO (= startIndex * sizeof(GLuint))
    // (Re)build the batched wireframe index buffers from the CPU-side index
    // arrays (see the wireVbo/minTopoVbo members below).
    void BuildWireframeBuffers(ObjectProperties *scene, bool buildWire, bool buildMin);
    // Make sure the batched wireframe buffers exist for the active display
    // modes; force=true rebuilds them (after a mesh change or a transparency
    // sort that reordered the indices).
    void EnsureWireframeBuffers(ObjectProperties *scene, bool force);
    void CreateShaderProgram();
    void draw(ObjectProperties *);
    void plan();
    void CopyData(ObjectProperties *);
    void DrawMinimalTopology(ObjectProperties *);
    void DrawTrianglMesh(ObjectProperties *);
    void DrawParisoCND(ObjectProperties *, uint);
    void DrawNormals(ObjectProperties *);
    void DrawAxe();
    void proj();
    // Draw one Pariso type. opaqueOnly/transparentOnly restrict the draw to
    // the corresponding subset of components (two-pass fill: opaque compounds
    // first with depth writes, then transparent ones blended back-to-front
    // without depth writes).
    void DrawPariso(ObjectProperties *, uint, bool opaqueOnly = false, bool transparentOnly = false);
    void drawCube();
    void initializeGL() override;
    void Winitialize_GL();
    void resizeGL(int, int) override;
    void paintGL()  override;
    void timerEvent(QTimerEvent *)  override;
    void mousePressEvent(QMouseEvent *)  override;
    void mouseMoveEvent(QMouseEvent *)  override;
    void mouseReleaseEvent(QMouseEvent *)  override;
    void keyPressEvent(QKeyEvent *)  override;
    bool event(QEvent *event) override;
    void pinchTriggered(QPinchGesture*);
    virtual void run();
    void InitSpecularParameters();
    void Shininess(int);
    int memoryallocation(uint, uint , uint , int *);
    void PutObjectInsideCube();
    void screenshot();
    void FramesShot();
    void FramesSave();
    QImage Copyscreenshot();
    void grabGestures(const QList<Qt::GestureType> &gestures);
    bool gestureEvent(QGestureEvent *event);
public slots:
    void anim();
    void morph();
    void starttimer();
    void stoptimer();
    bool timeractif();
    void restarttimer(int);
    void FillOk();
    void normOk();
    void boundingboxOk();
    void transparency(int, int currentposition = 0);
    void red(int, int currentposition = 0);
    void green(int, int currentposition = 0);
    void blue(int, int currentposition = 0);
    void redSpec(int);
    void greenSpec(int);
    void blueSpec(int);
    void transSpec(int);
    void redAmb(int);
    void greenAmb(int);
    void blueAmb(int);
    void transAmb(int);
    void redDiff(int);
    void greenDiff(int);
    void blueDiff(int);
    void transDiff(int);
    void glfrontfacesupp(int);
    void quality(int);
    void bmp();
    void jpg();
    void png();
    void colorstype(int);
    void colorstypeParIso(int);
    void colorstypeParam(int);
    void SaveSceneAsObjPoly(int n = 0);
    void SaveSceneAsObjTrian(int n = 0);
    void CalculateTexturePoints(int type);
    void CalculatePigmentPoints(int type);
    // jsonOverride: optional merged script JSON for the "Generate RayTrace"
    // test render (Apply) — never touches RootObjet.CurrentJsonObject.
    void rayTraceCurrentModel(const QJsonObject* jsonOverride = nullptr);
    void setViewerMaterial(int index);
    void LoadShadersFiles();
    void UpdateGL();
    int  TorsionIso();
    int  ThickIso();
    void TorsionIsoSurface();
    void AddThicknessToIsoSurface();
    int  ScaleIso();
    void ScaleIsoSurface();
};

#endif
