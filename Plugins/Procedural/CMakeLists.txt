add_library(LotteProcedural SHARED
    LteMaterialLibrary.cpp
    LteProceduralMaterialEval.cpp
    LteProceduralMaterial.cpp
    LteProceduralMaterialTextures.cpp
)
add_library(MhLib::Procedural ALIAS LotteProcedural)
mh_configure_shared_lib(LotteProcedural MH_PROCEDURAL_EXPORT)

target_include_directories(LotteProcedural PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteProcedural PUBLIC MhLib::Lotte)

mh_install_library(LotteProcedural EXPORT_NAME Procedural)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Procedural)
