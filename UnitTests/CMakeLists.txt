find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND AND PkgConfig_FOUND)
    pkg_check_modules(CATCH2_WITH_MAIN REQUIRED IMPORTED_TARGET catch2-with-main)
endif()
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND AND PkgConfig_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()
find_package(OpenSSL REQUIRED)
find_package(PhysFS REQUIRED)

if(MHLIB_BUILD_TESTS)
find_package(assimp CONFIG REQUIRED)
find_package(SpirvCross REQUIRED COMPONENTS Core GLSL HLSL)

pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(LIBUNIBREAK REQUIRED IMPORTED_TARGET libunibreak)
find_package(SpirvTools REQUIRED)
pkg_check_modules(YAML_0_1 REQUIRED IMPORTED_TARGET yaml-0.1)

set(_ut_shader_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(_ut_prov_dir "${_ut_shader_dir}/provenance")
set(_ut_prov_src_dir "${CMAKE_CURRENT_SOURCE_DIR}/shaders/provenance")
set(_ut_generated_conformance_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/conformance")
set(_ut_asset_deps "")

# Generated live QuickJS + WasmJIT engine bindings from Plugins/Scripting/Descriptors/*.json.
set(_ut_engine_binding_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/engine_bindings")
set(_ut_engine_descriptors
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/ElvCore.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/EuphServices.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/SephaWindow.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/HarukaAudio.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/LottePresentation.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/PhysFsIo.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/Random.json"
)
set(_ut_engine_binding_sources "")
set(_ut_engine_binding_headers "")
foreach(_desc ${_ut_engine_descriptors})
    get_filename_component(_base "${_desc}" NAME_WE)
    set(_whpp "${_ut_engine_binding_dir}/${_base}WasmHost.hpp")
    add_custom_command(
        OUTPUT "${_whpp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_engine_binding_dir}"
        COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit wasm-host --output "${_whpp}"
        DEPENDS ScriptingGen "${_desc}"
        COMMENT "Generating WasmJIT host thunks for ${_base}"
        VERBATIM
    )
    list(APPEND _ut_engine_binding_headers "${_whpp}")
    if(MHLIB_INSTALLED_WITH_QUICKJS)
        set(_qhpp "${_ut_engine_binding_dir}/${_base}QuickJs.hpp")
        set(_qcpp "${_ut_engine_binding_dir}/${_base}QuickJs.cpp")
        add_custom_command(
            OUTPUT "${_qhpp}" "${_qcpp}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_engine_binding_dir}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit quickjs-hpp --output "${_qhpp}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit quickjs-cpp --output "${_qcpp}"
            DEPENDS ScriptingGen "${_desc}"
            COMMENT "Generating QuickJS bindings for ${_base}"
            VERBATIM
        )
        list(APPEND _ut_engine_binding_headers "${_qhpp}")
        list(APPEND _ut_engine_binding_sources "${_qcpp}")
    endif()
    if(MHLIB_INSTALLED_WITH_LUA)
        set(_lhpp "${_ut_engine_binding_dir}/${_base}Lua.hpp")
        set(_lcpp "${_ut_engine_binding_dir}/${_base}Lua.cpp")
        add_custom_command(
            OUTPUT "${_lhpp}" "${_lcpp}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_engine_binding_dir}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit lua-hpp --output "${_lhpp}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit lua-cpp --output "${_lcpp}"
            DEPENDS ScriptingGen "${_desc}"
            COMMENT "Generating Lua bindings for ${_base}"
            VERBATIM
        )
        list(APPEND _ut_engine_binding_headers "${_lhpp}")
        list(APPEND _ut_engine_binding_sources "${_lcpp}")
    endif()
    if(MHLIB_INSTALLED_WITH_RUBY)
        set(_rhpp "${_ut_engine_binding_dir}/${_base}Ruby.hpp")
        set(_rcpp "${_ut_engine_binding_dir}/${_base}Ruby.cpp")
        add_custom_command(
            OUTPUT "${_rhpp}" "${_rcpp}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_engine_binding_dir}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit ruby-hpp --output "${_rhpp}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit ruby-cpp --output "${_rcpp}"
            DEPENDS ScriptingGen "${_desc}"
            COMMENT "Generating Ruby bindings for ${_base}"
            VERBATIM
        )
        list(APPEND _ut_engine_binding_headers "${_rhpp}")
        list(APPEND _ut_engine_binding_sources "${_rcpp}")
    endif()
    if(MHLIB_INSTALLED_WITH_PYTHON)
        set(_phpp "${_ut_engine_binding_dir}/${_base}Python.hpp")
        set(_pcpp "${_ut_engine_binding_dir}/${_base}Python.cpp")
        add_custom_command(
            OUTPUT "${_phpp}" "${_pcpp}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_engine_binding_dir}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit python-hpp --output "${_phpp}"
            COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit python-cpp --output "${_pcpp}"
            DEPENDS ScriptingGen "${_desc}"
            COMMENT "Generating Python bindings for ${_base}"
            VERBATIM
        )
        list(APPEND _ut_engine_binding_headers "${_phpp}")
        list(APPEND _ut_engine_binding_sources "${_pcpp}")
    endif()
endforeach()

# Generated Catch2 conformance suites (`Tools/ScriptingGen --emit conformance-tests`).
set(_ut_conformance_descriptors
    "${CMAKE_SOURCE_DIR}/Tools/ScriptingGen/examples/sample_widget.json"
    "${CMAKE_SOURCE_DIR}/Sandbox/JS/Descriptors/Localization.json"
    "${CMAKE_SOURCE_DIR}/Sandbox/JS/Descriptors/IO.json"
    "${CMAKE_SOURCE_DIR}/Sandbox/JS/Descriptors/Audio.json"
    "${CMAKE_SOURCE_DIR}/Sandbox/JS/Descriptors/System.json"
    "${CMAKE_SOURCE_DIR}/Sandbox/JS/Descriptors/GUI.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/ElvCore.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/EuphServices.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/SephaWindow.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/HarukaAudio.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/LottePresentation.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/PhysFsIo.json"
    "${CMAKE_SOURCE_DIR}/Plugins/Scripting/Descriptors/Random.json"
)
set(_ut_conformance_sources "")
foreach(_desc ${_ut_conformance_descriptors})
    get_filename_component(_base "${_desc}" NAME_WE)
    set(_out "${_ut_generated_conformance_dir}/${_base}ConformanceTests.cpp")
    add_custom_command(
        OUTPUT "${_out}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_generated_conformance_dir}"
        COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit conformance-tests --output "${_out}"
        DEPENDS ScriptingGen "${_desc}"
        COMMENT "Generating ScriptingGen conformance tests for ${_base}"
        VERBATIM
    )
    list(APPEND _ut_conformance_sources "${_out}")
endforeach()

# Helper to register one shader compilation rule.
function(_ut_add_shader_rule out_list_var src out_path)
    add_custom_command(
        OUTPUT "${out_path}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<SHELL_PATH:${_ut_prov_dir}>"
        COMMAND ${ARGN}
        DEPENDS "${src}"
        VERBATIM
    )
    list(APPEND ${out_list_var} "${out_path}")
    set(${out_list_var} "${${out_list_var}}" PARENT_SCOPE)
endfunction()

# Optional WGSL -> SPIR-V test assets (`naga`).
set(_ut_has_wgsl OFF)
if(MHLIB_NAGA AND EXISTS "${MHLIB_NAGA}")
    set(_ut_has_wgsl ON)
    foreach(_ext "vert" "frag" "comp")
        file(GLOB _wgsl_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.${_ext}.wgsl")
        foreach(_src ${_wgsl_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.wgsl$" ".spv" _out_name "${_name}")
            set(_out "${_ut_shader_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_shader_dir}"
                COMMAND "${MHLIB_NAGA}" --keep-coordinate-space --spirv-version 1.0 "${_src}" "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_asset_deps "${_out}")
        endforeach()
    endforeach()
endif()

# Optional shader provenance probes (matching UnitTests.pro matrix).
set(_ut_dxc_prov_deps "")
set(_ut_has_prov_dxc OFF)
if(MHLIB_DXC AND EXISTS "${MHLIB_DXC}")
    set(_ut_has_prov_dxc ON)
    foreach(_stage "comp:cs_6_0" "vert:vs_6_0" "frag:ps_6_0")
        string(REPLACE ":" ";" _parts "${_stage}")
        list(GET _parts 0 _ext)
        list(GET _parts 1 _profile)
        file(GLOB _files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.${_ext}.hlsl")
        foreach(_src ${_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.hlsl$" ".dxc.spv" _out_name "${_name}")
            set(_out "${_ut_prov_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
                COMMAND "${MHLIB_DXC}" -spirv -T "${_profile}" -E main -fspv-target-env=vulkan1.0 "${_src}" -Fo "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_dxc_prov_deps "${_out}")
        endforeach()
    endforeach()
    add_custom_target(UnitTestsDxcProvenance DEPENDS ${_ut_dxc_prov_deps})
endif()

set(_ut_has_prov_glslang OFF)
if(MHLIB_GLSLANG)
    set(_ut_has_prov_glslang ON)
    foreach(_ext "comp" "vert" "frag")
        file(GLOB _glsl_files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.${_ext}.glsl")
        foreach(_src ${_glsl_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.glsl$" ".glslang.spv" _out_name "${_name}")
            set(_out "${_ut_prov_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
                COMMAND "${MHLIB_GLSLANG}" -V --target-env vulkan1.0 -S "${_ext}" "${_src}" -o "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_asset_deps "${_out}")
        endforeach()
        file(GLOB _hlsl_files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.${_ext}.hlsl")
        foreach(_src ${_hlsl_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.hlsl$" ".glslanghlsl.spv" _out_name "${_name}")
            set(_out "${_ut_prov_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
                COMMAND "${MHLIB_GLSLANG}" -D -V --target-env vulkan1.0 -S "${_ext}" -e main "${_src}" -o "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_asset_deps "${_out}")
        endforeach()
    endforeach()
endif()

set(_ut_has_prov_naga OFF)
if(_ut_has_wgsl)
    set(_ut_has_prov_naga ON)
    foreach(_ext "comp" "vert" "frag")
        file(GLOB _files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.${_ext}.wgsl")
        foreach(_src ${_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.wgsl$" ".naga.spv" _out_name "${_name}")
            set(_out "${_ut_prov_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
                COMMAND "${MHLIB_NAGA}" --keep-coordinate-space --spirv-version 1.0 "${_src}" "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_asset_deps "${_out}")
        endforeach()
    endforeach()
endif()

set(_ut_has_prov_slang OFF)
if(MHLIB_SLANGC)
    set(_ut_has_prov_slang ON)
    foreach(_ext "comp" "vert" "frag")
        file(GLOB _files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.${_ext}.slang")
        foreach(_src ${_files})
            get_filename_component(_name "${_src}" NAME)
            string(REGEX REPLACE "\\.slang$" ".slang.spv" _out_name "${_name}")
            set(_out "${_ut_prov_dir}/${_out_name}")
            add_custom_command(
                OUTPUT "${_out}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
                COMMAND "${MHLIB_SLANGC}" -target spirv -profile spirv_1_0 "${_src}" -o "${_out}"
                DEPENDS "${_src}"
                VERBATIM
            )
            list(APPEND _ut_asset_deps "${_out}")
        endforeach()
    endforeach()
endif()

set(_ut_has_prov_llc OFF)
if(MHLIB_LLC)
    set(_ut_has_prov_llc ON)
    file(GLOB _ll_files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.comp.ll")
    foreach(_src ${_ll_files})
        get_filename_component(_name "${_src}" NAME)
        string(REGEX REPLACE "\\.ll$" ".llc.spv" _out_name "${_name}")
        set(_out "${_ut_prov_dir}/${_out_name}")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
            COMMAND "${MHLIB_LLC}" -mtriple=spirv-unknown-vulkan1.0-compute -filetype=obj "${_src}" -o "${_out}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _ut_asset_deps "${_out}")
    endforeach()
endif()

set(_ut_has_prov_llvm_spirv OFF)
if(MHLIB_LLVMSPIRV)
    set(_ut_has_prov_llvm_spirv ON)
    file(GLOB _ll_files CONFIGURE_DEPENDS "${_ut_prov_src_dir}/*.comp.ll")
    foreach(_src ${_ll_files})
        get_filename_component(_name "${_src}" NAME)
        string(REGEX REPLACE "\\.ll$" ".llvmspirv.spv" _out_name "${_name}")
        set(_out "${_ut_prov_dir}/${_out_name}")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
            COMMAND "${MHLIB_LLVMSPIRV}" "${_src}" -o "${_out}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _ut_asset_deps "${_out}")
    endforeach()
endif()

set(_ut_has_prov_rust OFF)
if(MHLIB_PROVENANCE_RUST AND MHLIB_CARGO_GPU AND EXISTS "${_ut_prov_src_dir}/rust/Cargo.toml")
    set(_ut_has_prov_rust ON)
    set(_rust_out "${_ut_prov_dir}/probe.comp.rust.spv")
    add_custom_command(
        OUTPUT "${_rust_out}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_ut_prov_dir}"
        COMMAND env "PATH=$ENV{HOME}/.cargo/bin:$ENV{PATH}"
            "CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/provenance-rust-target"
            "${MHLIB_CARGO_GPU}" build
            --shader-crate "${_ut_prov_src_dir}/rust"
            --output-dir "${_ut_prov_dir}"
            --target spirv-unknown-vulkan1.1
            --auto-install-rust-toolchain
        COMMAND "${CMAKE_COMMAND}" -E rename "${_ut_prov_dir}/probe_comp.spv" "${_rust_out}"
        DEPENDS "${_ut_prov_src_dir}/rust/Cargo.toml"
        VERBATIM
    )
    list(APPEND _ut_asset_deps "${_rust_out}")
endif()

add_custom_target(UnitTestsAssets DEPENDS ${_ut_asset_deps})

add_executable(UnitTests
    # Sandbox loader units tested directly without copying parsers into libraries.
    ../Sandbox/ThemeJson.cpp
    ../Sandbox/ThemeHotReloader.cpp
    ../Sandbox/GuiAtlasJson.cpp
    ../Sandbox/CursorJson.cpp
    ../Sandbox/LocalizationYaml.cpp
    ../Sandbox/GuiScene.cpp
    ../Sandbox/RenderSurfaceView.cpp
    ../Sandbox/IconDemo.cpp
    ../Sandbox/IconSetJson.cpp
    ../Sandbox/ThemeDemo.cpp
    ../Sandbox/SpirvGraphJson.cpp
    # Offline tool implementation units (everything except main.cpp).
    ../Tools/AssetConverter/AssetConvert.cpp
    ../Tools/AssetConverter/GltfWrite.cpp
    ../Tools/AssetConverter/AssimpExport.cpp
    ../Tools/AssetConverter/RecordConvert.cpp
    ../Tools/VoiceAnalyser/VoiceAnalysis.cpp
    ../Tools/ScriptingGen/DescriptorIr.cpp
    ../Tools/ScriptingGen/EmitQuickJs.cpp
    ../Tools/ScriptingGen/EmitLua.cpp
    ../Tools/ScriptingGen/EmitRuby.cpp
    ../Tools/ScriptingGen/EmitPython.cpp
    ../Tools/ScriptingGen/EmitTypeScript.cpp
    ../Tools/ScriptingGen/EmitWasmJit.cpp
    ../Tools/ScriptingGen/EmitConformanceTests.cpp
    # Backend-neutral GL/SPIR-V helpers.
    ../Lib/KaldiGLCommon/GlContextConfig.cpp
    ../Lib/KaldiGLCommon/GlDeviceConfig.cpp
    ../Lib/KaldiGLCommon/GlSpirvShader.cpp
    # Generated ScriptingGen conformance suites.
    ${_ut_conformance_sources}
    # Generated engine bindings (QuickJS + WasmJIT headers).
    ${_ut_engine_binding_sources}
    ${_ut_engine_binding_headers}
    # Test suites.
    tests/asset/AssetConverterTests.cpp
    tests/asset/RecordFormatTests.cpp
    tests/asset/VisemeFormatTests.cpp
    tests/asset/VoiceAnalysisTests.cpp
    tests/asset/AssetRuntimeTests.cpp
    tests/asset/AssimpMaterialTests.cpp
    tests/asset/AssimpMeshTests.cpp
    tests/asset/GltfIOTests.cpp
    tests/asset/BspTests.cpp
    tests/asset/JklTests.cpp
    tests/asset/BuildTests.cpp
    tests/asset/DaggerfallTests.cpp
    tests/kaldi/BackendConfigTests.cpp
    tests/kaldi/BufferDeviceTests.cpp
    tests/kaldi/FormatTranslationTests.cpp
    tests/kaldi/KaldiCommandBufferTests.cpp
    tests/kaldi/KaldiDispatchSwitchTests.cpp
    tests/kaldi/KaldiDispatchTests.cpp
    tests/kaldi/KaldiGuiRendererTests.cpp
    tests/kaldi/KaldiHalTests.cpp
    tests/kaldi/VkPipelineCacheTests.cpp
    tests/kaldi/KaldiParallelRecordingTests.cpp
    tests/elvavena/BitStreamTests.cpp
    tests/elvavena/CrashReportTests.cpp
    tests/elvavena/CompressionTests.cpp
    tests/elvavena/DynamicLibTests.cpp
    tests/elvavena/ElvavenaUtilTests.cpp
    tests/elvavena/ElvFftTests.cpp
    tests/elvavena/FixedPointStringTests.cpp
    tests/elvavena/JobGraphTests.cpp
    tests/elvavena/ProfilerTests.cpp
    tests/elvavena/SpatialMathTests.cpp
    tests/elvavena/StreamBufferTests.cpp
    tests/euphemy/ConfigTests.cpp
    tests/euphemy/ImageLossyCodecTests.cpp
    tests/euphemy/ImageCodecTests.cpp
    tests/euphemy/LocalizationTests.cpp
    tests/euphemy/NeuronProgramTests.cpp
    tests/euphemy/NoiseTests.cpp
    tests/euphemy/PackageArchiveTests.cpp
    tests/euphemy/Batch8ETests.cpp
    tests/euphemy/SaveStorageTests.cpp
    tests/euphemy/WaveMetadataTests.cpp
    tests/graphics/PingPongTests.cpp
    tests/graphics/BlurTests.cpp
    tests/graphics/ReflectionTests.cpp
    tests/graphics/FogTests.cpp
    tests/graphics/EnvironmentTests.cpp
    tests/graphics/CompressedTextureTests.cpp
    tests/graphics/Ktx2Tests.cpp
    tests/graphics/ColorGradingTests.cpp
    tests/graphics/AutoExposureTests.cpp
    tests/graphics/ShellTests.cpp
    tests/graphics/GrassTests.cpp
    tests/graphics/OceanTests.cpp
    tests/graphics/KaldiBackendDiscoveryTests.cpp
    tests/graphics/materials/MaterialSeamTests.cpp
    tests/graphics/materials/ProceduralMaterialGpuTests.cpp
    tests/graphics/materials/IconGpuTests.cpp
    tests/graphics/materials/MaterialLibraryTests.cpp
    tests/graphics/materials/SurfaceScriptTests.cpp
    tests/graphics/materials/DetailMapTests.cpp
    tests/graphics/RenderSeamTests.cpp
    tests/graphics/PostChainTests.cpp
    tests/graphics/GodRaysTests.cpp
    tests/graphics/TransmissionTests.cpp
    tests/graphics/RendererEffectsTests.cpp
    tests/graphics/ScreenSpaceDisplacementTests.cpp
    tests/graphics/RendererWorldTests.cpp
    tests/graphics/RenderTargetTests.cpp
    tests/graphics/ShadowMapTests.cpp
    tests/graphics/CameraTests.cpp
    tests/graphics/ClutTests.cpp
    tests/graphics/ClipSpaceConventionsTests.cpp
    tests/graphics/CullingTests.cpp
    tests/graphics/Batch7Tests.cpp
    tests/graphics/Batch8CTests.cpp
    tests/graphics/Batch8DTests.cpp
    tests/graphics/ForwardPassTests.cpp
    tests/graphics/SceneGraphTests.cpp
    tests/graphics/SceneVisibilityTests.cpp
    tests/graphics/SceneSeamsTests.cpp
    tests/graphics/RendererGeometryTests.cpp
    tests/graphics/FrameGraphTests.cpp
    tests/graphics/LightClusterTests.cpp
    tests/graphics/OcclusionTests.cpp
    tests/graphics/ShadingTests.cpp
    tests/graphics/WriteableTexture2DTests.cpp
    tests/graphics/mesh/MeshDataTests.cpp
    tests/graphics/mesh/MorphTargetTests.cpp
    tests/graphics/mesh/MeshFormatTests.cpp
    tests/graphics/mesh/MeshUploadTests.cpp
    tests/graphics/mesh/SkinPaletteTests.cpp
    tests/graphics/mesh/VertexFormatTests.cpp
    tests/graphics/procedural/ProceduralAtlasTests.cpp
    tests/graphics/procedural/AtlasPackingTests.cpp
    tests/graphics/procedural/ProceduralIconTests.cpp
    tests/graphics/shaders/EmbeddedShaderTests.cpp
    tests/graphics/shaders/ShaderAssetTests.cpp
    tests/graphics/shaders/ShaderProvenanceTests.cpp
    tests/graphics/shaders/SpirvAsmModulesTests.cpp
    tests/graphics/shaders/SpirvGraphTests.cpp
    tests/graphics/CustomShaderTests.cpp
    tests/text/CssStyleTests.cpp
    tests/text/FontRoundTripTests.cpp
    tests/text/TextRenderingTests.cpp
    tests/gui/core/CursorTests.cpp
    tests/gui/core/GuiControlTests.cpp
    tests/gui/core/GuiRootNodeTests.cpp
    tests/gui/core/GuiBindingTests.cpp
    tests/gui/core/GuiSlicedControlTests.cpp
    tests/gui/core/GuiSkinDrawTests.cpp
    tests/gui/core/GuiViewportTests.cpp
    tests/gui/core/GuiDpiScaleTests.cpp
    tests/gui/core/GuiFlowLayoutTests.cpp
    tests/gui/core/GuiTableLayoutTests.cpp
    tests/gui/core/GuiLayoutTransactionTests.cpp
    tests/gui/core/GuiTextMeasureCacheTests.cpp
    tests/gui/core/GuiWidgetTests.cpp
    tests/gui/core/GuiMotionAndSoundTests.cpp
    tests/gui/core/GuiTier3Tests.cpp
    tests/gui/core/GuiFormHostTests.cpp
    tests/gui/core/GuiTextureViewTests.cpp
    tests/gui/core/GuiRenderSurfaceViewTests.cpp
    tests/gui/controls/GuiTier4Tests.cpp
    tests/gui/widgets/GuiGroupBoxTests.cpp
    tests/gui/widgets/GuiTabberTests.cpp
    tests/gui/widgets/GuiListSelectionTests.cpp
    tests/gui/widgets/GuiListViewTests.cpp
    tests/gui/widgets/GuiGridTests.cpp
    tests/gui/widgets/GuiGridEditTests.cpp
    tests/gui/widgets/GuiMenuTests.cpp
    tests/gui/widgets/GuiToolTipTests.cpp
    tests/gui/widgets/GuiListRowTests.cpp
    tests/gui/widgets/GuiTreeViewTests.cpp
    tests/gui/widgets/GuiCheckedListBoxTests.cpp
    tests/gui/widgets/GuiTextEditorTests.cpp
    tests/gui/widgets/GuiValidationTests.cpp
    tests/gui/widgets/GuiErrorProviderTests.cpp
    tests/gui/widgets/GuiAutoCompleteTests.cpp
    tests/gui/widgets/GuiDataObjectTests.cpp
    tests/gui/widgets/GuiDragDropTests.cpp
    tests/gui/widgets/GuiTextCompositionTests.cpp
    tests/gui/widgets/GuiComboBoxTests.cpp
    tests/gui/widgets/GuiListBoxTests.cpp
    tests/gui/widgets/GuiItemModelTests.cpp
    tests/gui/widgets/GuiLabelAnimationTests.cpp
    tests/gui/widgets/GuiDialTests.cpp
    tests/gui/widgets/GuiInputControlTests.cpp
    tests/gui/widgets/GuiTextSelectionTests.cpp
    tests/gui/widgets/GuiSliderTests.cpp
    tests/gui/layout/GuiSplitterTests.cpp
    tests/gui/layout/GuiDockPanelTests.cpp
    tests/gui/layout/GuiAnchorPanelTests.cpp
    tests/gui/layout/GuiLayoutPanelTests.cpp
    tests/gui/layout/GuiAutoSizeTests.cpp
    tests/gui/layout/GuiScrollTests.cpp
    tests/gui/input/GuiDialogTests.cpp
    tests/gui/input/GuiFocusTests.cpp
    tests/gui/access/GuiAccessibilityTests.cpp
    tests/gui/theming/ThemeDefinitionTests.cpp
    tests/gui/theming/ThemeAppearanceTests.cpp
    tests/gui/theming/GuiAtlasJsonTests.cpp
    tests/gui/theming/GuiTier5Tests.cpp
    tests/gui/theming/ThemedWidgetTests.cpp
    tests/gui/GuiBatch8Tests.cpp
    tests/audio/HarukaAudioBudgetTests.cpp
    tests/audio/HarukaAudioDeviceTests.cpp
    tests/audio/HarukaEffectsAndSpatialTests.cpp
    tests/audio/HarukaAdvancedAudioTests.cpp
    tests/audio/HarukaStreamerRingTests.cpp
    tests/audio/SoundPlaybackTests.cpp
    tests/net/HttpTests.cpp
    tests/net/EuphBatch6Tests.cpp
    tests/net/NetClockRpcTests.cpp
    tests/net/NetPredictionInterpolationTests.cpp
    tests/net/NetReplicationPipelineTests.cpp
    tests/net/NetReplicationTests.cpp
    tests/net/NetSessionTests.cpp
    tests/net/NetSnapshotTests.cpp
    tests/net/NetTelemetryCongestionTests.cpp
    tests/net/NetTransportTests.cpp
    tests/net/UdpTransportTests.cpp
    tests/platform/NativeWindowTests.cpp
    tests/platform/FileWatcherTests.cpp
    tests/platform/PlatformWrappersTests.cpp
    tests/platform/SephaTests.cpp
    tests/platform/SephaInputContractTests.cpp
    tests/platform/SephaBatch5Tests.cpp
    tests/scripting/ScriptingQuickJsTests.cpp
    tests/scripting/ScriptingBindingRuntimeTests.cpp
    tests/scripting/ScriptingGenTests.cpp
    tests/scripting/ScriptingBinaryAndWasm5ATests.cpp
    tests/scripting/ScriptingWasmSeamsTests.cpp
    tests/scripting/ScriptingWasmDelegateTests.cpp
    tests/scripting/ScriptingWasiTests.cpp
    tests/scripting/ScriptingEngineBindingsTests.cpp
    tests/scripting/ScriptingAltLanguagesTests.cpp
    tests/scripting/ScriptingAltDelegationTests.cpp
    tests/meta/DocumentationTests.cpp
    tests/EngineServicesTests.cpp
    tests/EngineRuntimeTests.cpp
    tests/EditorRuntimeTests.cpp
    tests/RendererAdvancedTests.cpp
)
mh_apply_common_flags(UnitTests)
add_dependencies(UnitTests UnitTestsAssets)
if(TARGET UnitTestsDxcProvenance)
    add_dependencies(UnitTests UnitTestsDxcProvenance)
endif()

if(NOT WIN32
        AND EXISTS "${CMAKE_SOURCE_DIR}/extern/directx-headers/dxgiformat.h"
        AND EXISTS "${CMAKE_SOURCE_DIR}/extern/dxvk/include/native/windows/windows.h")
    target_compile_definitions(UnitTests PRIVATE KALDID3D_FORMAT_TESTS)
    target_include_directories(UnitTests PRIVATE
        "${CMAKE_SOURCE_DIR}/extern/directx-headers"
        "${CMAKE_SOURCE_DIR}/extern/dxvk/include/native/windows"
        "${CMAKE_SOURCE_DIR}/extern/dxvk/include/native/directx"
    )
    target_sources(UnitTests PRIVATE ../Lib/KaldiD3DCommon/D3DUtil.cpp)
endif()

target_include_directories(UnitTests PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/Lib"
    "${CMAKE_SOURCE_DIR}/Lib/glad/include"
    "${CMAKE_SOURCE_DIR}/Lib/KaldiGLCommon"
    "${CMAKE_SOURCE_DIR}/Sandbox"
    "${CMAKE_SOURCE_DIR}/Tools/AssetConverter"
    "${CMAKE_SOURCE_DIR}/Tools/VoiceAnalyser"
    "${CMAKE_SOURCE_DIR}/Tools/ScriptingGen"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${_ut_engine_binding_dir}"
)

target_compile_definitions(UnitTests PRIVATE
    UNITTESTS_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
    SPIRV_ASM_MODULE_DIR="${_ut_shader_dir}/spirvasm/"
    KALDI_TEST_PROVENANCE_DIR="${_ut_prov_dir}/"
)
if(_ut_has_wgsl)
    target_compile_definitions(UnitTests PRIVATE
        KALDI_TEST_HAS_WGSL_SHADERS
        KALDI_TEST_SHADER_DIR="${_ut_shader_dir}/"
    )
endif()
if(_ut_has_prov_dxc)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_DXC)
endif()
if(_ut_has_prov_glslang)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_GLSLANG)
endif()
if(_ut_has_prov_naga)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_NAGA)
endif()
if(_ut_has_prov_slang)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_SLANG)
endif()
if(_ut_has_prov_llc)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_LLC)
endif()
if(_ut_has_prov_llvm_spirv)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_LLVM_SPIRV)
endif()
if(_ut_has_prov_rust)
    target_compile_definitions(UnitTests PRIVATE KALDI_TEST_HAS_PROVENANCE_RUST)
endif()
if(MHLIB_SEPHA_HAS_X11)
    pkg_check_modules(UT_X11 QUIET IMPORTED_TARGET x11)
    if(UT_X11_FOUND)
        target_compile_definitions(UnitTests PRIVATE MH_SEPHA_HAS_X11)
        target_link_libraries(UnitTests PRIVATE PkgConfig::UT_X11)
    endif()
endif()
if(MHLIB_SEPHA_HAS_XCB)
    pkg_check_modules(UT_XCB QUIET IMPORTED_TARGET xcb xcb-keysyms x11)
    if(UT_XCB_FOUND)
        target_compile_definitions(UnitTests PRIVATE MH_SEPHA_HAS_XCB)
        target_link_libraries(UnitTests PRIVATE PkgConfig::UT_XCB)
    endif()
endif()
pkg_check_modules(UT_WEBM QUIET IMPORTED_TARGET vpx opus)
if(UT_WEBM_FOUND)
    target_link_libraries(UnitTests PRIVATE PkgConfig::UT_WEBM)
endif()

target_link_libraries(UnitTests PRIVATE
    MhLib::Elvavena
    MhLib::Euphemy
    MhLib::Lotte
    MhLib::Haruka
    MhLib::Sepha
    MhLib::KaldiVK
    MhLib::SpirvAsm
    MhLib::Gltf
    MhLib::Assimp
    MhLib::Procedural
    MhLib::Bsp
    MhLib::Jkl
    MhLib::Build
    MhLib::Daggerfall
    MhLib::Scripting
    $<$<BOOL:${MHLIB_INSTALLED_WITH_LUA}>:MhLib::ScriptingLua>
    $<$<BOOL:${MHLIB_INSTALLED_WITH_RUBY}>:MhLib::ScriptingRuby>
    $<$<BOOL:${MHLIB_INSTALLED_WITH_PYTHON}>:MhLib::ScriptingPython>
    PkgConfig::HARFBUZZ
    PkgConfig::LIBUNIBREAK
    SpirvTools::SpirvTools
    PkgConfig::YAML_0_1
    assimp::assimp
    PhysFS::PhysFS
    OpenSSL::Crypto
    SpirvCross::Core
    SpirvCross::GLSL
    SpirvCross::HLSL
)
if(TARGET Catch2::Catch2WithMain)
    target_link_libraries(UnitTests PRIVATE Catch2::Catch2WithMain)
else()
    target_link_libraries(UnitTests PRIVATE PkgConfig::CATCH2_WITH_MAIN)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(UnitTests PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(UnitTests PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(UnitTests PRIVATE
        "-Wl,--no-as-needed"
        WasmJIT::Sljit
        "-Wl,--as-needed"
    )
else()
    target_link_libraries(UnitTests PRIVATE WasmJIT::Sljit)
endif()

# Register focused CTest targets (never launch unrestricted windowed display tests).
foreach(_tag "docs" "bsp" "jkl" "build" "daggerfall" "gui" "theme" "procedural" "scripting" "audio" "elvavena" "euphemy" "sepha" "kaldi" "net")
    add_test(NAME "unittests_${_tag}" COMMAND UnitTests "[${_tag}]")
    set_tests_properties("unittests_${_tag}" PROPERTIES LABELS "${_tag}")
endforeach()
endif() # MHLIB_BUILD_TESTS

if(MHLIB_BUILD_PLATFORM_TESTS)
    add_executable(PlatformTests
        tests/platform/PlatformWrappersTests.cpp
        tests/platform/FileWatcherTests.cpp
        tests/platform/SephaTests.cpp
        tests/platform/SephaInputContractTests.cpp
        tests/platform/SephaBatch5Tests.cpp
        tests/elvavena/DynamicLibTests.cpp
        tests/elvavena/ElvavenaUtilTests.cpp
        tests/elvavena/BitStreamTests.cpp
        tests/elvavena/CompressionTests.cpp
        tests/elvavena/CrashReportTests.cpp
        tests/elvavena/FixedPointStringTests.cpp
        tests/elvavena/JobGraphTests.cpp
        tests/elvavena/ProfilerTests.cpp
        tests/elvavena/SpatialMathTests.cpp
        tests/elvavena/StreamBufferTests.cpp
        tests/euphemy/ConfigTests.cpp
    )
    mh_apply_common_flags(PlatformTests)
    target_include_directories(PlatformTests PRIVATE
        "${CMAKE_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/Lib"
        "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(PlatformTests PRIVATE
        MhLib::Elvavena
        MhLib::Euphemy
        MhLib::Sepha
        OpenSSL::Crypto
        PhysFS::PhysFS
    )
    if(TARGET Catch2::Catch2WithMain)
        target_link_libraries(PlatformTests PRIVATE Catch2::Catch2WithMain)
    else()
        target_link_libraries(PlatformTests PRIVATE PkgConfig::CATCH2_WITH_MAIN)
    endif()
    if(TARGET nlohmann_json::nlohmann_json)
        target_link_libraries(PlatformTests PRIVATE nlohmann_json::nlohmann_json)
    else()
        target_link_libraries(PlatformTests PRIVATE PkgConfig::NLOHMANN_JSON)
    endif()
    add_test(NAME platform_tests COMMAND PlatformTests)
    set_tests_properties(platform_tests PROPERTIES LABELS "platform")
endif()
