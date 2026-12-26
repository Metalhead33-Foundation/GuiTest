add_library(LotteBuild SHARED
    LteBuildArt.cpp
    LteBuildMap.cpp
    LteBuildCull.cpp
)
add_library(MhLib::Build ALIAS LotteBuild)
mh_configure_shared_lib(LotteBuild MH_BUILD_EXPORT)

target_include_directories(LotteBuild PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteBuild PUBLIC MhLib::Lotte)

mh_install_library(LotteBuild EXPORT_NAME Build)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Build)
