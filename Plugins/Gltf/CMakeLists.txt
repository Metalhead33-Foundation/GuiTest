pkg_check_modules(SIMDJSON REQUIRED IMPORTED_TARGET simdjson)
pkg_check_modules(SIMDUTF  REQUIRED IMPORTED_TARGET simdutf)

find_package(fastgltf QUIET)
if(NOT fastgltf_FOUND)
    find_library(MHLIB_FASTGLTF_LIB NAMES fastgltf HINTS "${MHLIB_FASTGLTF_LIBDIR}" /usr/local/lib64 /usr/local/lib REQUIRED)
endif()

add_library(LotteGltf SHARED
    LteGltfIO.cpp
    LteGltfMesh.cpp
)
add_library(MhLib::Gltf ALIAS LotteGltf)
mh_configure_shared_lib(LotteGltf MH_GLTF_EXPORT)

target_include_directories(LotteGltf PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteGltf
    PUBLIC  MhLib::Lotte
    PRIVATE PkgConfig::SIMDJSON PkgConfig::SIMDUTF
)
if(TARGET fastgltf::fastgltf)
    target_link_libraries(LotteGltf PRIVATE fastgltf::fastgltf)
else()
    target_link_libraries(LotteGltf PRIVATE "${MHLIB_FASTGLTF_LIB}")
endif()

mh_install_library(LotteGltf EXPORT_NAME Gltf)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Gltf)
