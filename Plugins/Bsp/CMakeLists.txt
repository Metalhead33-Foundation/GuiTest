add_library(LotteBsp SHARED
    LteBspMap.cpp
    LteBspCull.cpp
    LteBspShader.cpp
)
add_library(MhLib::Bsp ALIAS LotteBsp)
mh_configure_shared_lib(LotteBsp MH_BSP_EXPORT)

target_include_directories(LotteBsp PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteBsp PUBLIC MhLib::Lotte)

mh_install_library(LotteBsp EXPORT_NAME Bsp)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Bsp)
