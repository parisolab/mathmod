HEADERS   = ui_modules/drawingoptions.h \
            ui_modules/about.h \
            ui_modules/ParisoMathObject.h \
            ui_modules/comvar.h \
            ui_modules/mathmod.h \
            ui_modules/selectoptions.h \
            pariso/parametric/Model3D.h \
            pariso/parametric/ND/Matrix4D.h \
            pariso/isosurface/Iso3D.h \
            pariso/parisoobject.h \
            pariso/isosurface/TableMap.h \
            json_parser/parisodef.h \
            json_parser/jiso.h \
            json_parser/jpar.h \
            screenshot/video.h \
            ui_modules/parametersoptions.h \
            pariso/commun.h \
            pariso/isosurface/isotransformation.h \
            pariso/parametric/paratransformation.h \
            ui_modules/sliderparam.h \
            ui_modules/addparam.h \
            ui_modules/editor.h \
            ui_modules/uicontrolserver.h \
            mathmodparser/mmp.h \
            mathmodparser/mmp_ops.h \
            mathmodparser/mmp_internal.h \
            mathmodparser/mmp_bridge.h \
            mathmodparser/impl/mmp_vm_arena.h \
            mathmodparser/impl/mmp_vm_exec.h \
            mathmodparser/impl/mmp_vm_program.h \
            mathmodparser/impl/mmp_vm_api.h \
            mathmodparser/impl/mmp_vm_batch.h \
            mathmodparser/impl/mmp_parse_tables.h \
            mathmodparser/impl/mmp_parse_grammar.h \
            mathmodparser/impl/mmp_parse_expr.h \
            raytracer/raytracer.h \
            rtscene/rscene.h \
            scriptmodel/scriptmodel.h \
            scriptmodel/collection.h \
            ui_modules/collectionview.h \
            ui_modules/appi18n.h
SOURCES   = ui_modules/drawingoptions.cpp \
            ui_modules/about.cpp \
            ui_modules/ParisoMathObject.cpp \
            ui_modules/editor.cpp \
            ui_modules/mathmod.cpp \
            ui_modules/selectoptions.cpp \
            mathmodparser/mmp_parse.cc \
            mathmodparser/mmp_vm.cc \
            pariso/parametric/Model3D.cpp \
            pariso/parametric/ND/Matrix4D.cpp \
            pariso/isosurface/Iso3D.cpp \
            pariso/parisoobject.cpp \
            main.cpp \
            json_parser/parisodef.cpp \
            json_parser/jiso.cpp \
            json_parser/jpar.cpp \
            screenshot/video.cpp \
            ui_modules/parametersoptions.cpp \
            pariso/commun.cpp \
            pariso/isosurface/isotransformation.cpp \
            pariso/parametric/paratransformation.cpp \
            pariso/isosurface/internalfunctions.cpp \
            ui_modules/sliderparam.cpp \
            ui_modules/addparam.cpp \
            ui_modules/uicontrolserver.cpp \
            raytracer/raytracer.cpp \
            rtscene/rscene.cpp \
            scriptmodel/scriptmodel.cpp \
            scriptmodel/collection.cpp \
            ui_modules/collectionview.cpp \
            ui_modules/appi18n.cpp

FORMS     = ui_forms/drawingoptions.ui \
            ui_forms/about.ui \
            ui_forms/editor.ui \
            ui_forms/sliderparam.ui \
            ui_forms/addparam.ui \
            ui_forms/selectoptions.ui

RC_FILE 	= mm.rc
RESOURCES       += myressources.qrc
QT              += opengl  widgets network
greaterThan(QT_MAJOR_VERSION, 5) {
    QT += openglwidgets
}
TRANSLATIONS   += translations/mathmod_fr.ts \
                 translations/mathmod_ar.ts

OTHER_FILES     += \
                mathmodcollection.js \
                mathmodconfig.js
# install
target.path    = $TARGET
sources.files  = $$SOURCES $$HEADERS $$RESOURCES $$FORMS mathmod.pro
sources.path   = $TARGET
INSTALLS      += target sources
