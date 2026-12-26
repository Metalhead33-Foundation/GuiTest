pkg_check_modules(LIBFFI REQUIRED IMPORTED_TARGET libffi)

add_library(Sljit SHARED
    "${CMAKE_SOURCE_DIR}/extern/sljit/sljit_src/sljitLir.c"
    SljitBackend.cpp
    SljitBackendSession.cpp
    SljitModuleCompiler.cpp
    SljitOpcodeDispatcher.cpp
)
add_library(WasmJIT::Sljit ALIAS Sljit)
mh_configure_shared_lib(Sljit "")
set_target_properties(Sljit PROPERTIES
    VERSION 1.0.0
    SOVERSION 1
)
target_compile_definitions(Sljit PRIVATE SLJIT_WX_EXECUTABLE_ALLOCATOR=1)
target_include_directories(Sljit PRIVATE "${CMAKE_SOURCE_DIR}/extern/sljit/sljit_src")
target_link_libraries(Sljit
    PUBLIC  WasmJIT::WasmBase
    PRIVATE PkgConfig::LIBFFI
)
if(UNIX AND NOT APPLE)
    target_link_options(Sljit PRIVATE -Wl,--no-undefined)
endif()

include(GNUInstallDirs)
install(TARGETS Sljit LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
