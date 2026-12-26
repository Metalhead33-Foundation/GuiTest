find_package(LibJit REQUIRED)

add_library(LibJit SHARED
    LibJitContext.cpp
    LibJitBackend.cpp
    LibJitPlugin.cpp
    LibJitTypeTranslation.cpp
    LibjitModuleCompiler.cpp
    LibjitOpcodeDispatcher.cpp
)
add_library(WasmJIT::LibJit ALIAS LibJit)
mh_configure_shared_lib(LibJit "")
set_target_properties(LibJit PROPERTIES
    VERSION 1.0.0
    SOVERSION 1
)
target_link_libraries(LibJit
    PUBLIC  WasmJIT::WasmBase
    PRIVATE LibJit::LibJit
)
if(UNIX AND NOT APPLE)
    target_link_options(LibJit PRIVATE -Wl,--no-undefined)
endif()

# Create the plugin-loader alias symlink next to libLibJit.so.
add_custom_command(TARGET LibJit POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E create_symlink
        "$<TARGET_FILE_NAME:LibJit>"
        "${CMAKE_CURRENT_BINARY_DIR}/libwasmjit-backend-libjit.so"
    VERBATIM
)

include(GNUInstallDirs)
install(TARGETS LibJit LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/libwasmjit-backend-libjit.so"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
