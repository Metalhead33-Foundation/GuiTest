add_library(LotteJkl SHARED
    LteJklArchive.cpp
    LteJklMaterial.cpp
    LteJklMap.cpp
    LteJklCull.cpp
)
add_library(MhLib::Jkl ALIAS LotteJkl)
mh_configure_shared_lib(LotteJkl MH_JKL_EXPORT)

target_include_directories(LotteJkl PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteJkl PUBLIC MhLib::Lotte)
