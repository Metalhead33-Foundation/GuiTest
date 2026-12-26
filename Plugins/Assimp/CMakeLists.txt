find_package(assimp CONFIG REQUIRED)

add_library(LotteAssimp SHARED
    LteAssimpIO.cpp
    LteAssimpMaterial.cpp
    LteAssimpMesh.cpp
)
add_library(MhLib::Assimp ALIAS LotteAssimp)
mh_configure_shared_lib(LotteAssimp MH_ASSIMP_EXPORT)

target_include_directories(LotteAssimp PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteAssimp
    PUBLIC  MhLib::Lotte
    PRIVATE assimp::assimp
)

mh_install_library(LotteAssimp EXPORT_NAME Assimp)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Assimp)
