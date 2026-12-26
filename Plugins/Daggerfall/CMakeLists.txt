add_library(LotteDaggerfall SHARED
    LteDaggerfallTex.cpp
    LteDaggerfallWoods.cpp
    LteDaggerfallGrid.cpp
)
add_library(MhLib::Daggerfall ALIAS LotteDaggerfall)
mh_configure_shared_lib(LotteDaggerfall MH_DAGGERFALL_EXPORT)

target_include_directories(LotteDaggerfall PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteDaggerfall PUBLIC MhLib::Lotte)

mh_install_library(LotteDaggerfall EXPORT_NAME Daggerfall)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Daggerfall)
