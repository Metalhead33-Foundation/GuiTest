add_library(LotteJkl SHARED
    LteJklArchive.cpp
    LteJklMaterial.cpp
    LteJklMap.cpp
    LteJklCull.cpp
)
add_library(MhLib::Jkl ALIAS LotteJkl)
mh_configure_shared_lib(LotteJkl MH_JKL_EXPORT)

target_include_directories(LotteJkl PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(LotteJkl PUBLIC MhLib::Lotte)

mh_install_library(LotteJkl EXPORT_NAME Jkl)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Jkl)
