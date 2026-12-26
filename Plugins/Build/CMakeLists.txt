add_library(LotteBuild SHARED
    LteBuildArt.cpp
    LteBuildMap.cpp
    LteBuildCull.cpp
)
add_library(MhLib::Build ALIAS LotteBuild)
mh_configure_shared_lib(LotteBuild MH_BUILD_EXPORT)

target_include_directories(LotteBuild PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteBuild PUBLIC MhLib::Lotte)
