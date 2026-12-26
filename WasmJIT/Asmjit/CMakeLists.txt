find_package(asmjit QUIET)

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
target_link_libraries(Asmjit PUBLIC WasmJIT::WasmBase)
if(TARGET asmjit::asmjit)
    target_link_libraries(Asmjit PRIVATE asmjit::asmjit)
else()
    target_link_libraries(Asmjit PRIVATE asmjit)
endif()
