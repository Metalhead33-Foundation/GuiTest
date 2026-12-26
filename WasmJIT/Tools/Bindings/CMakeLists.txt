find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()

add_executable(wasmjit-bindings
    main.cpp
    BindingModel.cpp
    BindingSchema.cpp
    Emit.cpp
    EmitObjects.cpp
    EmitShared.cpp
    EmitRust.cpp
    EmitWeb.cpp
    EmitManaged.cpp
    EmitDynamic.cpp
    EmitCpp.cpp
    frontend/cpp/CppFrontend.cpp
    frontend/wit/WitFrontend.cpp
)
mh_apply_common_flags(wasmjit-bindings)

target_include_directories(wasmjit-bindings PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wasmjit-bindings PRIVATE WasmJIT::WasmBase)
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(wasmjit-bindings PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(wasmjit-bindings PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

mh_install_executable(wasmjit-bindings)
