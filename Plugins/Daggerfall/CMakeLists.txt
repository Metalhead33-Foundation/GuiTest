add_library(LotteDaggerfall SHARED
    LteDaggerfallTex.cpp
    LteDaggerfallWoods.cpp
    LteDaggerfallGrid.cpp
)
add_library(MhLib::Daggerfall ALIAS LotteDaggerfall)
mh_configure_shared_lib(LotteDaggerfall MH_DAGGERFALL_EXPORT)

target_include_directories(LotteDaggerfall PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(LotteDaggerfall PUBLIC MhLib::Lotte)
