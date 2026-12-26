add_library(LotteBsp SHARED
    LteBspMap.cpp
    LteBspCull.cpp
    LteBspShader.cpp
)
add_library(MhLib::Bsp ALIAS LotteBsp)
mh_configure_shared_lib(LotteBsp MH_BSP_EXPORT)

target_include_directories(LotteBsp PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteBsp PUBLIC MhLib::Lotte)
