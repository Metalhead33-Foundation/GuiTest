add_library(WasmStub SHARED
    StubOpcodeDispatcher.cpp
)
add_library(WasmJIT::WasmStub ALIAS WasmStub)
mh_configure_shared_lib(WasmStub "")
set_target_properties(WasmStub PROPERTIES
    VERSION 1.0.0
    SOVERSION 1
)
target_link_libraries(WasmStub PUBLIC WasmJIT::WasmBase)

mh_install_library(WasmStub EXPORT_SET WasmJITTargets)
