find_package(assimp CONFIG REQUIRED)

add_library(LotteAssimp SHARED
    LteAssimpIO.cpp
    LteAssimpMaterial.cpp
    LteAssimpMesh.cpp
)
add_library(MhLib::Assimp ALIAS LotteAssimp)
mh_configure_shared_lib(LotteAssimp MH_ASSIMP_EXPORT)

target_include_directories(LotteAssimp PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteAssimp
    PUBLIC  MhLib::Lotte
    PRIVATE assimp::assimp
)
