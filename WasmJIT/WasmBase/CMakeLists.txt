pkg_check_modules(LIBFFI REQUIRED IMPORTED_TARGET libffi)
find_package(hwy CONFIG QUIET)
if(NOT TARGET hwy::hwy)
    pkg_check_modules(HWY REQUIRED IMPORTED_TARGET libhwy)
endif()
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()

add_library(WasmBase SHARED
    WasmArtifact.cpp
    WasmAgent.cpp
    WasmBackendRegistry.cpp
    WasmCompilationPolicy.cpp
    WasmConfiguration.cpp
    WasmByteOrder.cpp
    WasmComponent.cpp
    WasmCallCache.cpp
    WasmComponentInstance.cpp
    WasmComponentRuntime.cpp
    WasmComponentValidation.cpp
    WasmContinuation.cpp
    WasmDiagnostics.cpp
    WasmException.cpp
    WasmExn.cpp
    WasmGcHeap.cpp
    WasmManagedContainer.cpp
    WasmHostType.cpp
    WasmLegacyEh.cpp
    WasmMemory.cpp
    WasmModule.cpp
    WasmModuleInstance.cpp
    WasmNullInstantiator.cpp
    WasmOpcodeDispatcher.cpp
    WasmRegistryImportResolver.cpp
    WasmRuntime.cpp
    WasmRoundingOps.cpp
    WasmSection.cpp
    WasmStack.cpp
    WasmStore.cpp
    WasmString.cpp
    WasmStringOps.cpp
    WasmTable.cpp
    WasmTrap.cpp
    WasmTailTrampoline.cpp
    WasmType.cpp
    WasmTypeStore.cpp
    WasmTypeRegistry.cpp
    WasmValidator.cpp
    WasmVersion.cpp
    wasm_atomic.cpp
    wasm_f16.cpp
    wasm_simd_fused.cpp
    wasm_simd_scalar.cpp
    wasm_simd_vector.cpp
)
add_library(WasmJIT::WasmBase ALIAS WasmBase)
mh_configure_shared_lib(WasmBase WASMJIT_BUILD)

set_target_properties(WasmBase PROPERTIES
    VERSION 1.0.0
    SOVERSION 1
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_compile_definitions(WasmBase PRIVATE HWY_SHARED_DEFINE)
target_include_directories(WasmBase PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/WasmJIT>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}/WasmBase>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}/WasmBase/internal>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(WasmBase
    PUBLIC
        MhLib::Elvavena
        MhLib::Euphemy
    PRIVATE
        PkgConfig::LIBFFI
        ${CMAKE_DL_LIBS}
)
if(TARGET hwy::hwy)
    target_link_libraries(WasmBase PRIVATE hwy::hwy)
else()
    target_link_libraries(WasmBase PRIVATE PkgConfig::HWY)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(WasmBase PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(WasmBase PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

# Install rules (public vs internal header tiers + pkg-config descriptor).
include(GNUInstallDirs)
set(_wasm_internal_headers
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmSection.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmLegacyEh.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmTypeStore.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmCanonicalType.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmTypeRegistry.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmGcHeap.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmManagedContainer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmValidator.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmTailTrampoline.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmValidation.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmDeterminism.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponent.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentAbi.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentAsync.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentRuntime.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentSection.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentValidation.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/WasmComponentParser.inc"
)
file(GLOB _wasm_all_headers
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.inc"
)
set(_wasm_public_headers ${_wasm_all_headers})
list(REMOVE_ITEM _wasm_public_headers ${_wasm_internal_headers})

mh_install_library(WasmBase EXPORT_SET WasmJITTargets)
install(FILES ${_wasm_public_headers} DESTINATION "${MHLIB_INSTALL_INCLUDEDIR}/WasmBase")
install(FILES ${_wasm_internal_headers} DESTINATION "${MHLIB_INSTALL_INCLUDEDIR}/WasmBase/internal")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/wasmjit.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/wasmjit.pc"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/wasmjit.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)
