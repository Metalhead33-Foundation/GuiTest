find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()

add_executable(ScriptingGen
    main.cpp
    DescriptorIr.cpp
    EmitQuickJs.cpp
    EmitLua.cpp
    EmitRuby.cpp
    EmitPython.cpp
    EmitTypeScript.cpp
    EmitWasmJit.cpp
    EmitConformanceTests.cpp
)
mh_apply_common_flags(ScriptingGen)

target_include_directories(ScriptingGen PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(ScriptingGen PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(ScriptingGen PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

mh_install_executable(ScriptingGen)
