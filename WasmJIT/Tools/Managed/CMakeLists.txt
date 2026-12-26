add_executable(wasmjit-managed
    main.cpp
)
mh_apply_common_flags(wasmjit-managed)
target_include_directories(wasmjit-managed PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wasmjit-managed PRIVATE WasmJIT::WasmBase)

mh_install_executable(wasmjit-managed)
