/***************************************************************************
 *   Copyright (C) 2025 by Abderrahman Taha                                *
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


#include "../parisoobject.h"
#include "ND/Matrix4D.h"
using std::string;

struct   ParStruct
{
    std::string fx;
    std::string fy;
    std::string fz;
    std::string fw;
    std::string cnd;
    std::string umin;
    std::string umax;
    std::string vmin;
    std::string vmax;
    std::string grid;
    int  index;
};
struct ParParametersStringList
{
    std::string ParFunctParameters;
    std::string ParComplexFunctParameters;
    std::string ColorFunctParameters;
    std::string ColorComplexFunctParameters;
};
class ParWorkerThread : public WorkerThread
{
    Q_OBJECT
public :
    uint Ugrid, Vgrid;
    FunctionParser *myParserZ, *myParserW, *myParserX, *myParserY, *Fct;
    FunctionParser_cd *myParserZ_C, *myParserW_C, *myParserX_C, *myParserY_C, *Fct_C;
    std::vector<double>  v_inf, v_sup,u_inf,u_sup,dif_v,dif_u;
    bool param4D, param3d_C, param4d_C;
    uint CurrentIndex;
    std::vector<std::complex<double>> valcomplex;
    // Model-wide psh()/get() slot storage for this thread's parsers (same
    // mechanism as Iso3D): all real parsers of the model share SharedSlots,
    // all complex parsers share SharedSlotsC, so a Funct can read slots
    // written by its caller. One copy per thread: threads evaluate
    // disjoint points, slots are per-point scratch space.
    std::vector<double> SharedSlots;
    std::vector<std::complex<double>> SharedSlotsC;
    std::vector<double>  ResX, ResY, ResZ, ResW, vals;
    uint OrignbU, OrignbV;
    struct ParParametersStringList ParParametersList;
public :
    void ParCompute(uint component =0, uint idx=0);
    void AllocateParsersForWorkerThread(uint, uint);
    void AllocateStackFactor(int *);
    void DeleteWorkerParsers();
    void run() Q_DECL_OVERRIDE;
    ParWorkerThread();
    ~ParWorkerThread() override;
    void emitMySignal();
signals:
    void mySignal(int);

};

class ParMasterThread : public MasterThread, public ParWorkerThread
{
public :
    FunctionParser *myParserUmin,*myParserUmax,
                   *myParserVmin,*myParserVmax;
    std::vector<ParStruct> ParamStructs;
    uint componentsNumber;
    std::string  expression_X, expression_Y, expression_Z, expression_W, expression_CND, inf_u, sup_u, inf_v, sup_v;
    int expression_YSize, expression_ZSize, expression_WSize,
        inf_uSize, sup_uSize, inf_vSize, sup_vSize;
public :
    void InitMasterParsers();
    void  HowManyParamSurface(std::string, int);
    uint  HowManyVariables(std::string, int);
    ErrorMessage parse_expression();
    void AllocateParsersForMasterThread();
    void AllocateParsersForThread();
    void DeleteMasterParsers();
    ParMasterThread();
    ~ParMasterThread();
};

/** The representation of a 3D model */
class Par3D : public ParisoObject
{
    Q_OBJECT
public:
    ParMasterThread *masterthread;
    ParWorkerThread *workerthreads;
    uint Ugrid, Vgrid;
    uint CutV, CutU;
    float MINX,MINY,MINZ,MINW,
          MAXX,MAXY,MAXZ,MAXW,
          DIFX,DIFY,DIFZ,DIFW,
          DIFMAXIMUM;
    Matrix4D mat4D, mat_rotation4D, mat_rotation_save4D,
             mat_homothetie4D, mat_translation4D, mat_inversetranslation4D;
    double tetaxy, tetaxz, tetayz, tetaxw, tetayw, tetazw;
    int tetaxy_ok, tetaxz_ok, tetayz_ok, tetaxw_ok, tetayw_ok, tetazw_ok, param4D;
    static std::vector<float>  ExtraDimensionVector;
    // Image-as-texture UVs, 2 floats (u,v) per vertex, parallel to
    // NormVertexTabVector (one pair per grid vertex, plus one pair per
    // CND-appended clipping vertex). Built in CalculateColorsPoints.
    std::vector<float> uvCoords;
    // Per-clipped-triangle parent info, recorded by CNDCalculation and used by
    // CalculateColorsPoints to interpolate UVs for the two clipping vertices
    // (Bprime along A->B, Cprime along A->C).
    struct ClippedUVInfo { uint Aindex, Bindex, Cindex, AlfaB, Alfa; };
    std::vector<ClippedUVInfo> clippedUVInfos;
public:
    Par3D(uint nbThreads, uint nbGrid, int *);
    ~Par3D()  override;
    void rotation4();
    void calcul_points4(uint idx=0);
    void Anim_Rot4D (uint idx=0);
    void project_4D_to_3D(uint idx=0);
    void Invert_boite_englobante4D(uint idx=0);
    void boite_englobante4D(uint index=0);
    void initialiser_LineColumn(uint, uint);
    void calcul_Norm(uint i=0);
    void make_PolyIndexTri(uint);
    void make_PolyIndexMin(uint, ComponentInfos *);
    uint CNDCalculation(uint &, struct ComponentInfos *);
    void CalculateColorsPoints(struct ComponentInfos *, uint);
    void ParamBuild(float **, uint **, uint *,
                    uint *, ComponentInfos *,
                    uint **,
                    uint *,
                    uint *);

    void InitShowComponent(struct ComponentInfos *);
    void UpdateThredsNumber(uint);
    void stopcalculations(bool);
    void WorkerThreadCopy(ParWorkerThread *);
    void MasterThreadCopy(ParMasterThread *);
    ErrorMessage ThreadParsersCopy();
    ErrorMessage  parse_expression2();
    ErrorMessage  parse_expression2_C();
    ErrorMessage  ParMorph();
    void copycomponent(struct ComponentInfos*, struct ComponentInfos*);
    void run() Q_DECL_OVERRIDE;
public :
    void emitErrorSignal();
    void emitUpdateMessageSignal();
signals:
    void ErrorSignal(int);
    void UpdateMessageSignal(QString);
};
