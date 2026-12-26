pkg_check_modules(LIBFFI REQUIRED IMPORTED_TARGET libffi)
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
    pkg_check_modules(CATCH2_WITH_MAIN REQUIRED IMPORTED_TARGET catch2-with-main)
endif()

set(_wasm_build_output_dir "${CMAKE_CURRENT_BINARY_DIR}/wasm_test_modules")
set(_wasm_testsuite_build_dir "${CMAKE_CURRENT_BINARY_DIR}/wasm_testsuite")
set(_generated_deps "")

# Optional AssemblyScript fixtures (requires npx + local node_modules).
if(MHLIB_NPX AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/node_modules")
    file(GLOB _as_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/wasm/*.ts")
    foreach(_src ${_as_sources})
        get_filename_component(_base "${_src}" NAME_WE)
        set(_out "${_wasm_build_output_dir}/${_base}.wasm")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_wasm_build_output_dir}"
            COMMAND "${MHLIB_NPX}" asc "${_src}" -o "${_out}"
                --optimize --runtime stub --noAssert --initialMemory 1
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _generated_deps "${_out}")
    endforeach()
endif()

# Official WebAssembly spec suite + WAT fixtures via wasm-tools.
if(MHLIB_WASM_TOOLS)
    file(GLOB _wast_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/extern/WasmTestsuite/*.wast")
    list(FILTER _wast_sources EXCLUDE REGEX "type-subtyping\\.wast$")
    set(_atomic_wast "${CMAKE_SOURCE_DIR}/extern/WasmTestsuite/proposals/threads/atomic.wast")
    if(EXISTS "${_atomic_wast}")
        list(APPEND _wast_sources "${_atomic_wast}")
    endif()
    foreach(_src ${_wast_sources})
        get_filename_component(_base "${_src}" NAME_WE)
        set(_out "${_wasm_testsuite_build_dir}/${_base}.json")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_wasm_testsuite_build_dir}"
            COMMAND "${MHLIB_WASM_TOOLS}" json-from-wast "${_src}" -o "${_out}"
                --wasm-dir "${_wasm_testsuite_build_dir}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _generated_deps "${_out}")
    endforeach()

    file(GLOB _wat_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/wasm_wat/*.wat")
    foreach(_src ${_wat_sources})
        get_filename_component(_base "${_src}" NAME_WE)
        set(_out "${_wasm_build_output_dir}/${_base}.wasm")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_wasm_build_output_dir}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_out}"
            COMMAND "${MHLIB_WASM_TOOLS}" parse "${_src}" -o "${_out}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _generated_deps "${_out}")
    endforeach()

    # CM-9a component-model reference corpus.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/extern/component-model/test")
        set(_corpus_dir "${_wasm_testsuite_build_dir}/component-corpus")
        set(_corpus_manifest "${_corpus_dir}/manifest.tsv")
        add_custom_command(
            OUTPUT "${_corpus_manifest}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_corpus_dir}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/component_corpus.py"
                --corpus "${CMAKE_SOURCE_DIR}/extern/component-model/test"
                --tools "${MHLIB_WASM_TOOLS}"
                --out "${_corpus_dir}"
                --known-failures "${CMAKE_CURRENT_SOURCE_DIR}/component_known_failures.txt"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/component_corpus.py"
            COMMENT "Extracting component-model corpus manifest"
            VERBATIM
        )
        list(APPEND _generated_deps "${_corpus_manifest}")
    endif()
endif()

add_custom_target(WasmJitTestAssets DEPENDS ${_generated_deps})

file(GLOB _header_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/headers/*.cpp")

add_executable(WasmJit
    main.cpp
    helper.cpp
    Diagnose.cpp
    TestBackend.cpp
    LibJitBackendTests.cpp
    SljitBackendTests.cpp
    WastScript.cpp
    SpecSuite.cpp
    ProposalDocsTests.cpp
    ComponentCorpusTests.cpp
    ManagedContainerTests.cpp
    TypeGraphTests.cpp
    LayeringTests.cpp
    HeaderDocTests.cpp
    SurfaceTests.cpp
    BackendAbiTests.cpp
    RuntimeTests.cpp
    ConcurrencyTests.cpp
    PluginTests.cpp
    HeaderTierTests.cpp
    HostObjectTests.cpp
    AsmjitBackendTests.cpp
    AsmjitTypeTranslatorTests.cpp
    AsmjitModuleCompilerTests.cpp
    LegacyEhTests.cpp
    MemoryProviderTests.cpp
    ConfigurationTests.cpp
    BranchHintTests.cpp
    ../Tools/Bindings/BindingModel.cpp
    ../Tools/Bindings/BindingSchema.cpp
    ../Tools/Bindings/Emit.cpp
    ../Tools/Bindings/EmitObjects.cpp
    ../Tools/Bindings/EmitShared.cpp
    ../Tools/Bindings/EmitRust.cpp
    ../Tools/Bindings/EmitWeb.cpp
    ../Tools/Bindings/EmitManaged.cpp
    ../Tools/Bindings/EmitDynamic.cpp
    ../Tools/Bindings/EmitCpp.cpp
    ../Tools/Bindings/frontend/cpp/CppFrontend.cpp
    ../Tools/Bindings/frontend/wit/WitFrontend.cpp
    BindingSchemaTests.cpp
    CallCacheTests.cpp
    ByteOrderTests.cpp
    WasiStubTests.cpp
    ${_header_tests}
)
mh_apply_common_flags(WasmJit)
add_dependencies(WasmJit WasmJitTestAssets wasmjit-backend-example)

target_compile_definitions(WasmJit PRIVATE
    WASM_TESTSUITE_DIR="${_wasm_testsuite_build_dir}/"
    WASM_TESTSUITE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/"
    WASM_TEST_DIR="${_wasm_build_output_dir}/"
)

target_include_directories(WasmJit PRIVATE
    "${CMAKE_SOURCE_DIR}/WasmJIT"
    "${CMAKE_SOURCE_DIR}/WasmJIT/Tools/Bindings"
    "${CMAKE_SOURCE_DIR}/extern/sljit/sljit_src"
)

target_link_libraries(WasmJit PRIVATE
    WasmJIT::WasmBase
    WasmJIT::WasmStub
    WasmJIT::LibJit
    WasmJIT::Asmjit
    WasmJIT::Sljit
    jit
    PkgConfig::LIBFFI
)
if(TARGET asmjit::asmjit)
    target_link_libraries(WasmJit PRIVATE asmjit::asmjit)
else()
    target_link_libraries(WasmJit PRIVATE asmjit)
endif()
if(TARGET Catch2::Catch2WithMain)
    target_link_libraries(WasmJit PRIVATE Catch2::Catch2WithMain)
else()
    target_link_libraries(WasmJit PRIVATE PkgConfig::CATCH2_WITH_MAIN)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(WasmJit PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(WasmJit PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

if(MHLIB_BUILD_WASMJIT_TESTS)
    add_test(NAME wasmjit_layering COMMAND WasmJit "[layering]")
endif()
