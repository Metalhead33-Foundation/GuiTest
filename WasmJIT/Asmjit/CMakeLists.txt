find_package(asmjit CONFIG REQUIRED)

add_library(Asmjit SHARED
    AsmjitContext.cpp
    AsmjitTypeTranslator.cpp
    AsmjitModuleCompiler.cpp
    AsmjitBackend.cpp
)
add_library(WasmJIT::Asmjit ALIAS Asmjit)
mh_configure_shared_lib(Asmjit "")
set_target_properties(Asmjit PROPERTIES
    VERSION 1.0.0
    SOVERSION 1
)
target_link_libraries(Asmjit
    PUBLIC  WasmJIT::WasmBase
    PRIVATE asmjit::asmjit
)

mh_install_library(Asmjit EXPORT_SET WasmJITTargets)
