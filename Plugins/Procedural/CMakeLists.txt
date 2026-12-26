add_library(LotteProcedural SHARED
    LteMaterialLibrary.cpp
    LteProceduralMaterialEval.cpp
    LteProceduralMaterial.cpp
    LteProceduralMaterialTextures.cpp
)
add_library(MhLib::Procedural ALIAS LotteProcedural)
mh_configure_shared_lib(LotteProcedural MH_PROCEDURAL_EXPORT)

target_include_directories(LotteProcedural PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteProcedural PUBLIC MhLib::Lotte)
