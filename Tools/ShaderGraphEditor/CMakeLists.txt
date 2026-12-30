cmake_minimum_required(VERSION 3.20)

set(CMAKE_AUTOMOC ON)

find_package(SpirvTools REQUIRED)
find_package(SpirvCross REQUIRED COMPONENTS Core GLSL)
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND AND PkgConfig_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()

add_executable(ShaderGraphEditor
    main.cpp
    GraphDocument.hpp
    GraphDocument.cpp
    NodeCanvasView.hpp
    NodeCanvasView.cpp
    MainWindow.hpp
    MainWindow.cpp
    "${CMAKE_SOURCE_DIR}/Sandbox/SpirvGraphJson.cpp"
    "${CMAKE_SOURCE_DIR}/Lib/KaldiGLCommon/GlSpirvShader.cpp"
)

mh_apply_common_flags(ShaderGraphEditor)
target_include_directories(ShaderGraphEditor PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/Lib"
    "${CMAKE_SOURCE_DIR}/Lib/KaldiGLCommon"
    "${CMAKE_SOURCE_DIR}/Sandbox"
)
target_link_libraries(ShaderGraphEditor PRIVATE
    Qt6::Widgets
    MhLib::SpirvAsm
    MhLib::Euphemy
    MhLib::Elvavena
    SpirvTools::SpirvTools
    SpirvCross::Core
    SpirvCross::GLSL
)
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(ShaderGraphEditor PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(ShaderGraphEditor PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

mh_install_executable(ShaderGraphEditor)
