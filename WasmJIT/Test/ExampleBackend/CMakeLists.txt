add_library(wasmjit-backend-example SHARED
    ExampleBackend.cpp
)
mh_configure_shared_lib(wasmjit-backend-example "")
target_link_libraries(wasmjit-backend-example PRIVATE WasmJIT::WasmBase)
