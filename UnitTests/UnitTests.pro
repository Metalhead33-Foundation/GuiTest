TEMPLATE = app
CONFIG += console c++2a link_pkgconfig
CONFIG -= qt

TARGET = UnitTests

# Catch2 is consumed from the system installation (headers in <catch2/...>, shared
# libraries providing the framework and main()). The pkg-config module is the portable
# way to reach both; it expands to "-lCatch2Main -lCatch2".
PKGCONFIG += catch2-with-main
# The text tests exercise HarfBuzz shaping and libunibreak segmentation through
# Lotte, and construct HarfBuzz faces from stored OpenType tables.
PKGCONFIG += harfbuzz libunibreak

# Lotte's CSS-for-MML module is optional and only compiled when libcss is present;
# the tests for it are guarded by the same define, so they disappear with it. The define
# and the include path must match Lotte's exactly, which is what the shared .pri ensures.
include($$PWD/../extern/netsurf/netsurf.pri)
# The shader tests validate what the build embedded, with the same SPIRV-Tools the
# generator used (`ShaderGen`), so the test and the build agree on what "valid" is.
CONFIG += link_pkgconfig
PKGCONFIG += SPIRV-Tools
# The SPIR-V assembler writes its three modules here so the CLI checks in
# `docs/graphics/SPIRV_ASM.md` can be re-run against the same bytes the suite
# validated (spirv-val, spirv-cross --reflect, spirv-dis).
DEFINES += SPIRV_ASM_MODULE_DIR=\\\"$$OUT_PWD/shaders/spirvasm/\\\"

# `naga` is **not vendored**: the WGSL asset rule below calls whatever `naga` is on
# PATH, and `NAGA=/path/to/naga` overrides it. When it is missing the rule is left
# out and the WGSL-only tests are compiled out with it, so a host that has only HLSL
# tooling (`dxc`) still builds and runs everything else.
NAGA_CLI = naga
!isEmpty(NAGA): NAGA_CLI = $$NAGA



# Link to our local libraries
LIBS += -L$$OUT_PWD/../Lib/Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Lib/Euphemy -lEuphemy
LIBS += -L$$OUT_PWD/../Lib/Lotte -lLotte
# The plugins (`docs/PLUGINS.md`): the glTF and Assimp importers and the procedural-material
# recipe library the corresponding test cases exercise. Each `.pri` puts `Plugins/` on the
# include path and links the plugin library.
include($$PWD/../Plugins/Gltf/Gltf.pri)
include($$PWD/../Plugins/Assimp/Assimp.pri)
include($$PWD/../Plugins/Procedural/Procedural.pri)
# The BSP plugin (`[bsp]`): the level format reader and the tree culler.
include($$PWD/../Plugins/Bsp/Bsp.pri)
include($$PWD/../Plugins/Jkl/Jkl.pri)
include($$PWD/../Plugins/Build/Build.pri)
include($$PWD/../Plugins/Daggerfall/Daggerfall.pri)
include($$PWD/../Plugins/Scripting/Scripting.pri)
# Link the executing SLJIT WasmJIT backend into UnitTests ONLY so `[scripting][wasm][delegate]`
# can instantiate and run real Wasm modules without coupling `libMhScripting` to a codegen backend.
LIBS += -L$$OUT_PWD/../WasmJIT/Sljit -Wl,--no-as-needed -lSljit -Wl,--as-needed
unix: LIBS += -Wl,-rpath,$$OUT_PWD/../WasmJIT/Sljit
# AssimpMaterialTests constructs an aiMaterial in memory and calls the Assimp material API.
LIBS += -lassimp
# `PackageArchiveTests.cpp` mounts a container through PhysicsFS directly (the `.epak` archiver
# of `Lib/Euphemy/Io/EuphPackageArchivePhysFs.hpp`), and Euphemy keeps its own copy private.
LIBS += -lphysfs
LIBS += -lcrypto
LIBS += -L$$OUT_PWD/../Lib/Haruka -lHaruka
# The window layer: the suite pins the abstract contract, the null window, the
# factory's native-else-null fallback, and - when a server is reachable - a real window's
# resize/close round trip. The probes below must stay in step with `Sepha/Sepha.pro`; the
# defines are what the native test case is gated on.
LIBS += -L$$OUT_PWD/../Lib/Sepha -lSepha
system(pkg-config --exists x11) {
    PKGCONFIG += x11
    DEFINES += MH_SEPHA_HAS_X11
}
system(pkg-config --exists xcb xcb-keysyms x11) {
    PKGCONFIG += xcb xcb-keysyms
    DEFINES += MH_SEPHA_HAS_XCB
}
# VkUtil is a pure translation layer shipped inside the (otherwise stubbed)
# Vulkan backend, so the test binary can link it without creating a device.
LIBS += -L$$OUT_PWD/../Lib/KaldiVK -lKaldiVK
# The programmatic SPIR-V assembler (`docs/graphics/SPIRV_ASM.md`): a static library,
# linked by this suite only - nothing shipped depends on it yet.
LIBS += -L$$OUT_PWD/../Lib/SpirvAsm -lSpirvAsm
INCLUDEPATH += $$PWD/../Lib/glad/include
# GlContext.hpp only needs the backend-neutral window descriptor, so the context tests
# can include it without linking a GL library or a windowing library.
INCLUDEPATH += $$PWD/../Lib/KaldiGLCommon

# The DXGI table only needs <dxgiformat.h>, which `extern/directx-headers` ships, plus
# the scalar typedefs its <windows.h> include asks for. Compiling it straight into the test
# binary on non-Windows hosts verifies the values instead of merely asserting them
# in a README. On Windows the table already lives inside libKaldiD3D11/12, so it is
# skipped here to avoid duplicate symbols.
# The GL config provider is plain translation code (no glad, no context), so the
# configuration chain can be tested without linking a GL library.
# The theme loader is the one JSON consumer in the tree, and it lives in the Sandbox by
# policy. Compiling it into the test binary lets the tests exercise the real loader.
PKGCONFIG += nlohmann_json yaml-0.1
INCLUDEPATH += $$PWD/../Sandbox
SOURCES += ../Sandbox/ThemeJson.cpp
SOURCES += ../Sandbox/ThemeHotReloader.cpp
SOURCES += ../Sandbox/GuiAtlasJson.cpp
SOURCES += ../Sandbox/CursorJson.cpp
# The localization loader is the one YAML consumer in the tree, and it lives in the
# Sandbox for the same reason: no library may depend on a parser.
SOURCES += ../Sandbox/LocalizationYaml.cpp
# The scene is where a theme meets a widget, so the themed-render checks need it too.
SOURCES += ../Sandbox/GuiScene.cpp
SOURCES += ../Sandbox/RenderSurfaceView.cpp
# The icon catalogue behind `Sandbox --icons`: rendering claude's and grok's sheets is a
# smoke test of the icon port, and compiling the real catalogue here means
# "[procedural][icon][catalogue]" exercises the demo's own data instead of a copy of it.
SOURCES += ../Sandbox/IconDemo.cpp
SOURCES += ../Sandbox/IconSetJson.cpp
# The theme demo owns `loadThemeAtlas()`, which the themed icon catalogue reads its palette
# from, so the loader and the generator come along with it.
SOURCES += ../Sandbox/ThemeDemo.cpp
# The SPIR-V node graph serializer is JSON, so it lives in the Sandbox by the same rule;
# the round-trip test compiles the real codec instead of a copy of it.
SOURCES += ../Sandbox/SpirvGraphJson.cpp

# The asset converter's translation units - everything but `main.cpp` - so the converter tests
# run exactly the code `Tools/AssetConverter` ships. The tool is a console program, not a
# library, so compiling its sources into the test binary is how the suite reaches it (the
# same arrangement as the Sandbox loaders above).
INCLUDEPATH += $$PWD/../Tools/AssetConverter
SOURCES += ../Tools/AssetConverter/AssetConvert.cpp
SOURCES += ../Tools/AssetConverter/GltfWrite.cpp
SOURCES += ../Tools/AssetConverter/AssimpExport.cpp
SOURCES += ../Tools/AssetConverter/RecordConvert.cpp
INCLUDEPATH += $$PWD/../Tools/VoiceAnalyser
SOURCES += ../Tools/VoiceAnalyser/VoiceAnalysis.cpp
INCLUDEPATH += $$PWD/../Tools/ScriptingGen
SOURCES += ../Tools/ScriptingGen/DescriptorIr.cpp
SOURCES += ../Tools/ScriptingGen/EmitQuickJs.cpp
SOURCES += ../Tools/ScriptingGen/EmitTypeScript.cpp
SOURCES += ../Tools/ScriptingGen/EmitWasmJit.cpp
SOURCES += ../Tools/ScriptingGen/EmitConformanceTests.cpp

# ─────────────────────────────────────────────────────────────────────────────
# Generated Catch2 conformance suites (`Tools/ScriptingGen --emit conformance-tests`)
# ─────────────────────────────────────────────────────────────────────────────
SCRIPTING_GEN_CLI = $$OUT_PWD/../Tools/ScriptingGen/ScriptingGen
SCRIPTING_CONFORMANCE_DIR = $$OUT_PWD/generated/conformance
SCRIPTING_CONFORMANCE_DESCRIPTORS = \
    $$PWD/../Tools/ScriptingGen/examples/sample_widget.json \
    $$PWD/../Sandbox/JS/Descriptors/Localization.json \
    $$PWD/../Sandbox/JS/Descriptors/IO.json \
    $$PWD/../Sandbox/JS/Descriptors/Audio.json

scriptinggen_conformance.name = ScriptingGen conformance $$QMAKE_FILE_IN
scriptinggen_conformance.input = SCRIPTING_CONFORMANCE_DESCRIPTORS
scriptinggen_conformance.output = $$SCRIPTING_CONFORMANCE_DIR/${QMAKE_FILE_BASE}ConformanceTests.cpp
scriptinggen_conformance.commands = $$QMAKE_MKDIR $$SCRIPTING_CONFORMANCE_DIR && $$SCRIPTING_GEN_CLI ${QMAKE_FILE_IN} --emit conformance-tests --output ${QMAKE_FILE_OUT}
scriptinggen_conformance.depends = $$SCRIPTING_GEN_CLI
scriptinggen_conformance.variable_out = SOURCES
scriptinggen_conformance.dependency_type = TYPE_C
scriptinggen_conformance.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += scriptinggen_conformance

SOURCES += ../Lib/KaldiGLCommon/GlContextConfig.cpp
# The device provider composes the context provider with the executor policy keys.
SOURCES += ../Lib/KaldiGLCommon/GlDeviceConfig.cpp

# SPIR-V -> GLSL is exactly what the GL backends do with Lotte's output. Compiling it
# into the test binary proves the "one Vulkan blob for every backend" pipeline end to
# end without creating a GL context.
SOURCES += ../Lib/KaldiGLCommon/GlSpirvShader.cpp
# `spirv-cross-hlsl` is the D3D column: the provenance tests emit HLSL SM 5.0 in
# process instead of shelling out to the CLI. The dxc *parse* of that text stays the
# documented manual step the note labels as the weakest check.
LIBS += -lspirv-cross-core -lspirv-cross-glsl -lspirv-cross-hlsl

!win32 {
    # <dxgiformat.h> wants <windows.h> for its scalar typedefs. DXVK Native's header shims are
    # the vendored, header-only way to satisfy that on Linux, so the DXGI table keeps being
    # compiled and checked here instead of only on a Windows host.
    DEFINES += KALDID3D_FORMAT_TESTS
    INCLUDEPATH += $$PWD/../extern/directx-headers
    INCLUDEPATH += $$PWD/../extern/dxvk/include/native/windows
    INCLUDEPATH += $$PWD/../extern/dxvk/include/native/directx
    SOURCES += ../Lib/KaldiD3DCommon/D3DUtil.cpp
}

# ─────────────────────────────────────────────────────────────────────────────
# WGSL -> SPIR-V at build time
#
# WGSL is the *second* supported authoring language (HLSL is the first, and the
# modules Lotte ships come from `dxc` through `ShaderGen`). These assets keep the
# WGSL half honest: they are compiled to SPIR-V here with `naga` and the tests hand
# the blobs to the same SPIR-V -> GLSL cross-compiler the OpenGL backends use.
#
# This mirrors the WasmJit test harness, which compiles AssemblyScript sources
# into .wasm modules with `QMAKE_EXTRA_COMPILERS` and loads them at run time.
# `naga` comes from PATH; `qmake UnitTests.pro NAGA=/usr/bin/naga` overrides it.
#
# `--keep-coordinate-space` is not cosmetic. naga enables Naga's
# `ADJUST_COORDINATE_SPACE` writer flag by default, while `ShaderGen` passes the
# same flag for a WGSL entry, because `Gfx::ClipSpaceConventions` already maps clip
# space for each backend and a second flip would draw the GUI upside down. Both
# paths have to produce the same shader, so both pass the same choice. `--spirv-version 1.0` pins the
# target to the Vulkan 1.0 floor the engine promises.
# ─────────────────────────────────────────────────────────────────────────────
SHADER_BUILD_DIR = $$OUT_PWD/shaders
NAGA_AVAILABLE = $$system($$NAGA_CLI --version 2>/dev/null)
isEmpty(NAGA_AVAILABLE) {
    message("naga not found on PATH: the WGSL offline-compilation assets are skipped (pass NAGA=/path/to/naga to build them)")
} else {
DEFINES += KALDI_TEST_HAS_WGSL_SHADERS
DEFINES += KALDI_TEST_SHADER_DIR=\\\"$$SHADER_BUILD_DIR/\\\"

WGSL_VERTEX_SOURCES = $$files($$PWD/shaders/*.vert.wgsl)
WGSL_FRAGMENT_SOURCES = $$files($$PWD/shaders/*.frag.wgsl)
WGSL_COMPUTE_SOURCES = $$files($$PWD/shaders/*.comp.wgsl)

wgsl_vert.name = WGSL vertex $$QMAKE_FILE_IN
wgsl_vert.input = WGSL_VERTEX_SOURCES
wgsl_vert.output = $$SHADER_BUILD_DIR/${QMAKE_FILE_BASE}.spv
wgsl_vert.commands = $$QMAKE_MKDIR $$SHADER_BUILD_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
wgsl_vert.dependency_type = TYPE_C
wgsl_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += wgsl_vert

wgsl_frag.name = WGSL fragment $$QMAKE_FILE_IN
wgsl_frag.input = WGSL_FRAGMENT_SOURCES
wgsl_frag.output = $$SHADER_BUILD_DIR/${QMAKE_FILE_BASE}.spv
wgsl_frag.commands = $$QMAKE_MKDIR $$SHADER_BUILD_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
wgsl_frag.dependency_type = TYPE_C
wgsl_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += wgsl_frag

wgsl_comp.name = WGSL compute $$QMAKE_FILE_IN
wgsl_comp.input = WGSL_COMPUTE_SOURCES
wgsl_comp.output = $$SHADER_BUILD_DIR/${QMAKE_FILE_BASE}.spv
wgsl_comp.commands = $$QMAKE_MKDIR $$SHADER_BUILD_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
wgsl_comp.dependency_type = TYPE_C
wgsl_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += wgsl_comp
}

# ─────────────────────────────────────────────────────────────────────────────
# Shader provenance probes
#
# `docs/graphics/SHADER_PROVENANCE.md` records which producer can emit what. These
# rules keep the study executable: the same three probes, written in every language
# the note measured, are compiled here by the producer the note names, and
# `tests/graphics/shaders/ShaderProvenanceTests.cpp` checks the artefacts against the note's matrix.
#
# Every producer is optional, exactly like `naga` above: missing tool, no rule, and
# the matching tests disappear with it. Overrides are `DXC`, `GLSLANG`, `SLANGC`,
# `LLC` and `LLVMSPIRV`, so `qmake DXC=/opt/dxc/bin/dxc ...` works.
#
# Where the tools live is a host detail; **none of this is vendored and none of it
# ships** (`SHADERS.md` rule 4). The probe sources are the checked-in evidence, the
# `.spv` files are build output.
# ─────────────────────────────────────────────────────────────────────────────
PROVENANCE_DIR = $$SHADER_BUILD_DIR/provenance
PROVENANCE_SOURCE_DIR = $$PWD/shaders/provenance
DEFINES += KALDI_TEST_PROVENANCE_DIR=\\\"$$PROVENANCE_DIR/\\\"

DXCPATH = dxc
!isEmpty(DXC): DXCPATH = $$DXC
GLSLANG_PATH = glslang
!isEmpty(GLSLANG): GLSLANG_PATH = $$GLSLANG
SLANGC_PATH = slangc
!isEmpty(SLANGC): SLANGC_PATH = $$SLANGC
LLC_PATH = llc
!isEmpty(LLC): LLC_PATH = $$LLC
LLVMSPIRV_PATH = llvm-spirv
!isEmpty(LLVMSPIRV): LLVMSPIRV_PATH = $$LLVMSPIRV

DXC_AVAILABLE = $$system(command -v $$DXCPATH 2>/dev/null)
GLSLANG_AVAILABLE = $$system(command -v $$GLSLANG_PATH 2>/dev/null)
SLANGC_AVAILABLE = $$system(command -v $$SLANGC_PATH 2>/dev/null)
LLC_AVAILABLE = $$system(command -v $$LLC_PATH 2>/dev/null)
LLVMSPIRV_AVAILABLE = $$system(command -v $$LLVMSPIRV_PATH 2>/dev/null)

!isEmpty(DXC_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_DXC
DEFINES += KALDI_TEST_PROVENANCE_DIR=\\\"$$PROVENANCE_DIR/\\\"

prov_dxc_comp.name = dxc compute
PROV_SOURCES_DXC_COMP = $$files($$PROVENANCE_SOURCE_DIR/*.comp.hlsl)
prov_dxc_comp.input = PROV_SOURCES_DXC_COMP
prov_dxc_comp.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.dxc.spv
prov_dxc_comp.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$DXCPATH -spirv -T cs_6_0 -E main -fspv-target-env=vulkan1.0 ${QMAKE_FILE_IN} -Fo ${QMAKE_FILE_OUT}
prov_dxc_comp.dependency_type = TYPE_C
prov_dxc_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_dxc_comp

prov_dxc_vert.name = dxc vertex
PROV_SOURCES_DXC_VERT = $$files($$PROVENANCE_SOURCE_DIR/*.vert.hlsl)
prov_dxc_vert.input = PROV_SOURCES_DXC_VERT
prov_dxc_vert.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.dxc.spv
prov_dxc_vert.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$DXCPATH -spirv -T vs_6_0 -E main -fspv-target-env=vulkan1.0 ${QMAKE_FILE_IN} -Fo ${QMAKE_FILE_OUT}
prov_dxc_vert.dependency_type = TYPE_C
prov_dxc_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_dxc_vert

prov_dxc_frag.name = dxc fragment
PROV_SOURCES_DXC_FRAG = $$files($$PROVENANCE_SOURCE_DIR/*.frag.hlsl)
prov_dxc_frag.input = PROV_SOURCES_DXC_FRAG
prov_dxc_frag.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.dxc.spv
prov_dxc_frag.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$DXCPATH -spirv -T ps_6_0 -E main -fspv-target-env=vulkan1.0 ${QMAKE_FILE_IN} -Fo ${QMAKE_FILE_OUT}
prov_dxc_frag.dependency_type = TYPE_C
prov_dxc_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_dxc_frag
}

!isEmpty(GLSLANG_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_GLSLANG

# GLSL through glslang: the reference front end, and the study's baseline row.
prov_glslang_comp.name = glslang compute
PROV_SOURCES_GLSLANG_COMP = $$files($$PROVENANCE_SOURCE_DIR/*.comp.glsl)
prov_glslang_comp.input = PROV_SOURCES_GLSLANG_COMP
prov_glslang_comp.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslang.spv
prov_glslang_comp.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -V --target-env vulkan1.0 -S comp ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_glslang_comp.dependency_type = TYPE_C
prov_glslang_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_glslang_comp

prov_glslang_vert.name = glslang vertex
PROV_SOURCES_GLSLANG_VERT = $$files($$PROVENANCE_SOURCE_DIR/*.vert.glsl)
prov_glslang_vert.input = PROV_SOURCES_GLSLANG_VERT
prov_glslang_vert.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslang.spv
prov_glslang_vert.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -V --target-env vulkan1.0 -S vert ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_glslang_vert.dependency_type = TYPE_C
prov_glslang_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_glslang_vert

prov_glslang_frag.name = glslang fragment
PROV_SOURCES_GLSLANG_FRAG = $$files($$PROVENANCE_SOURCE_DIR/*.frag.glsl)
prov_glslang_frag.input = PROV_SOURCES_GLSLANG_FRAG
prov_glslang_frag.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslang.spv
prov_glslang_frag.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -V --target-env vulkan1.0 -S frag ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_glslang_frag.dependency_type = TYPE_C
prov_glslang_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_glslang_frag

# HLSL through glslang: the deprecated front end the study keeps as a comparison.
# `-e main` is not optional: without it glslang links a fragment module with no
# entry point, exits 0, and every check below would be measuring an empty module.
prov_ghlsl_comp.name = glslang HLSL compute
PROV_SOURCES_GHLSL_COMP = $$files($$PROVENANCE_SOURCE_DIR/*.comp.hlsl)
prov_ghlsl_comp.input = PROV_SOURCES_GHLSL_COMP
prov_ghlsl_comp.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslanghlsl.spv
prov_ghlsl_comp.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -D -V --target-env vulkan1.0 -S comp -e main ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_ghlsl_comp.dependency_type = TYPE_C
prov_ghlsl_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_ghlsl_comp

prov_ghlsl_vert.name = glslang HLSL vertex
PROV_SOURCES_GHLSL_VERT = $$files($$PROVENANCE_SOURCE_DIR/*.vert.hlsl)
prov_ghlsl_vert.input = PROV_SOURCES_GHLSL_VERT
prov_ghlsl_vert.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslanghlsl.spv
prov_ghlsl_vert.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -D -V --target-env vulkan1.0 -S vert -e main ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_ghlsl_vert.dependency_type = TYPE_C
prov_ghlsl_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_ghlsl_vert

prov_ghlsl_frag.name = glslang HLSL fragment
PROV_SOURCES_GHLSL_FRAG = $$files($$PROVENANCE_SOURCE_DIR/*.frag.hlsl)
prov_ghlsl_frag.input = PROV_SOURCES_GHLSL_FRAG
prov_ghlsl_frag.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.glslanghlsl.spv
prov_ghlsl_frag.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$GLSLANG_PATH -D -V --target-env vulkan1.0 -S frag -e main ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_ghlsl_frag.dependency_type = TYPE_C
prov_ghlsl_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_ghlsl_frag
}

!isEmpty(NAGA_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_NAGA

prov_naga_comp.name = naga compute probe
PROV_SOURCES_NAGA_COMP = $$files($$PROVENANCE_SOURCE_DIR/*.comp.wgsl)
prov_naga_comp.input = PROV_SOURCES_NAGA_COMP
prov_naga_comp.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.naga.spv
prov_naga_comp.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
prov_naga_comp.dependency_type = TYPE_C
prov_naga_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_naga_comp

prov_naga_vert.name = naga vertex probe
PROV_SOURCES_NAGA_VERT = $$files($$PROVENANCE_SOURCE_DIR/*.vert.wgsl)
prov_naga_vert.input = PROV_SOURCES_NAGA_VERT
prov_naga_vert.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.naga.spv
prov_naga_vert.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
prov_naga_vert.dependency_type = TYPE_C
prov_naga_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_naga_vert

prov_naga_frag.name = naga fragment probe
PROV_SOURCES_NAGA_FRAG = $$files($$PROVENANCE_SOURCE_DIR/*.frag.wgsl)
prov_naga_frag.input = PROV_SOURCES_NAGA_FRAG
prov_naga_frag.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.naga.spv
prov_naga_frag.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$NAGA_CLI --keep-coordinate-space --spirv-version 1.0 ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
prov_naga_frag.dependency_type = TYPE_C
prov_naga_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_naga_frag
}

!isEmpty(SLANGC_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_SLANG

# Slang is measured as a *candidate*, not adopted: `-profile spirv_1_0` is the flag
# the study says is not enough, and the tests are expected to fail on it (see
# `docs/graphics/SHADER_PROVENANCE.md` §5.3 and §9).
prov_slang_comp.name = slangc compute
PROV_SOURCES_SLANG_COMP = $$files($$PROVENANCE_SOURCE_DIR/*.comp.slang)
prov_slang_comp.input = PROV_SOURCES_SLANG_COMP
prov_slang_comp.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.slang.spv
prov_slang_comp.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$SLANGC_PATH -target spirv -profile spirv_1_0 ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_slang_comp.dependency_type = TYPE_C
prov_slang_comp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_slang_comp

prov_slang_vert.name = slangc vertex
PROV_SOURCES_SLANG_VERT = $$files($$PROVENANCE_SOURCE_DIR/*.vert.slang)
prov_slang_vert.input = PROV_SOURCES_SLANG_VERT
prov_slang_vert.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.slang.spv
prov_slang_vert.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$SLANGC_PATH -target spirv -profile spirv_1_0 ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_slang_vert.dependency_type = TYPE_C
prov_slang_vert.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_slang_vert

prov_slang_frag.name = slangc fragment
PROV_SOURCES_SLANG_FRAG = $$files($$PROVENANCE_SOURCE_DIR/*.frag.slang)
prov_slang_frag.input = PROV_SOURCES_SLANG_FRAG
prov_slang_frag.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.slang.spv
prov_slang_frag.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$SLANGC_PATH -target spirv -profile spirv_1_0 ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_slang_frag.dependency_type = TYPE_C
prov_slang_frag.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_slang_frag
}

!isEmpty(LLC_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_LLC

prov_llc.name = llc compute
PROV_SOURCES_LLC = $$files($$PROVENANCE_SOURCE_DIR/*.comp.ll)
prov_llc.input = PROV_SOURCES_LLC
prov_llc.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.llc.spv
prov_llc.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$LLC_PATH -mtriple=spirv-unknown-vulkan1.0-compute -filetype=obj ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_llc.dependency_type = TYPE_C
prov_llc.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_llc
}

!isEmpty(LLVMSPIRV_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_LLVM_SPIRV

prov_llvmspirv.name = llvm-spirv compute
PROV_SOURCES_LLVMSPIRV = $$files($$PROVENANCE_SOURCE_DIR/*.comp.ll)
prov_llvmspirv.input = PROV_SOURCES_LLVMSPIRV
prov_llvmspirv.output = $$PROVENANCE_DIR/${QMAKE_FILE_BASE}.llvmspirv.spv
prov_llvmspirv.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && $$LLVMSPIRV_PATH ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
prov_llvmspirv.dependency_type = TYPE_C
prov_llvmspirv.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_llvmspirv
}

# ─────────────────────────────────────────────────────────────────────────────
# rust-gpu: the Rust producer, **opt-in**
#
# `cargo gpu build` resolves crates from crates.io and builds `rustc_codegen_spirv` the
# first time (minutes), so this rule is not part of a normal build: pass
# `PROVENANCE_RUST=1` (or `RUST_GPU=1`) to qmake. It is worth the trouble because the
# study's "not attempted" verdict for Rust was the one row nobody had measured
# (`docs/graphics/SHADER_PROVENANCE.md` §5.6).
#
# Two host details the rule has to work around, both measured:
#   * `cargo gpu generate` needs a TTY, so the probe is a checked-in crate, not a template;
#   * `cargo-gpu` shells out to `cargo +<toolchain>`, which only the **rustup proxy**
#     understands, so the recipe puts `~/.cargo/bin` first on PATH. On this host the
#     distro's cargo shadowed it and the build died with "no such command: +nightly-...".
# ─────────────────────────────────────────────────────────────────────────────
CARGO_GPU_PATH = cargo-gpu
!isEmpty(CARGO_GPU): CARGO_GPU_PATH = $$CARGO_GPU
CARGO_GPU_AVAILABLE = $$system(command -v $$CARGO_GPU_PATH 2>/dev/null)
RUST_PROVENANCE_ENABLED =
!isEmpty(PROVENANCE_RUST): RUST_PROVENANCE_ENABLED = 1
!isEmpty(RUST_GPU): RUST_PROVENANCE_ENABLED = 1

!isEmpty(RUST_PROVENANCE_ENABLED) {
!isEmpty(CARGO_GPU_AVAILABLE) {
DEFINES += KALDI_TEST_HAS_PROVENANCE_RUST

PROV_SOURCES_RUST = $$files($$PROVENANCE_SOURCE_DIR/rust/Cargo.toml)
prov_rust.name = rust-gpu compute probe
prov_rust.input = PROV_SOURCES_RUST
prov_rust.output = $$PROVENANCE_DIR/probe.comp.rust.spv
# `CARGO_TARGET_DIR` keeps cargo's 186 MB codegen tree out of the source directory: the rule
# must not leave artefacts next to the crate, exactly like every other output of this project.
prov_rust.commands = $$QMAKE_MKDIR $$PROVENANCE_DIR && PATH=$$(HOME)/.cargo/bin:$$(PATH) CARGO_TARGET_DIR=$$OUT_PWD/provenance-rust-target $$CARGO_GPU_PATH build --shader-crate $$PROVENANCE_SOURCE_DIR/rust --output-dir $$PROVENANCE_DIR --target spirv-unknown-vulkan1.1 --auto-install-rust-toolchain && mv $$PROVENANCE_DIR/probe_comp.spv ${QMAKE_FILE_OUT}
prov_rust.dependency_type = TYPE_C
prov_rust.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += prov_rust
} else {
message("PROVENANCE_RUST was requested but cargo-gpu is not on PATH; the Rust probe is skipped")
}
}


INCLUDEPATH += $$PWD/../Lib
INCLUDEPATH += $$PWD/..
INCLUDEPATH += $$PWD

# The documentation checks (tests/meta/DocumentationTests.cpp) read the Markdown note tree
# from the source directory, so they need its absolute path: a path resolved from the
# working directory would depend on where the test binary is started from.
DEFINES += UNITTESTS_SOURCE_ROOT=\\\"$$PWD/..\\\"

SOURCES += \
    tests/asset/AssetConverterTests.cpp \
    tests/asset/RecordFormatTests.cpp \
    tests/asset/VisemeFormatTests.cpp \
    tests/asset/VoiceAnalysisTests.cpp \
    tests/asset/AssetRuntimeTests.cpp \
    tests/asset/AssimpMaterialTests.cpp \
    tests/asset/AssimpMeshTests.cpp \
    tests/kaldi/BackendConfigTests.cpp \
    tests/elvavena/BitStreamTests.cpp \
    tests/elvavena/CrashReportTests.cpp \
    tests/graphics/PingPongTests.cpp \
    tests/graphics/BlurTests.cpp \
    tests/graphics/ReflectionTests.cpp \
    tests/graphics/FogTests.cpp \
    tests/graphics/EnvironmentTests.cpp \
    tests/kaldi/BufferDeviceTests.cpp \
    tests/graphics/CompressedTextureTests.cpp \
    tests/graphics/Ktx2Tests.cpp \
    tests/asset/BspTests.cpp \
    tests/asset/JklTests.cpp \
    tests/asset/BuildTests.cpp \
    tests/asset/DaggerfallTests.cpp \
    tests/scripting/ScriptingQuickJsTests.cpp \
    tests/scripting/ScriptingBindingRuntimeTests.cpp \
    tests/scripting/ScriptingGenTests.cpp \
    tests/scripting/ScriptingBinaryAndWasm5ATests.cpp \
    tests/scripting/ScriptingWasmSeamsTests.cpp \
    tests/scripting/ScriptingWasmDelegateTests.cpp \
    tests/graphics/ColorGradingTests.cpp \
    tests/graphics/AutoExposureTests.cpp \
    tests/graphics/ShellTests.cpp \
    tests/graphics/GrassTests.cpp \
    tests/graphics/OceanTests.cpp \
    tests/graphics/materials/MaterialSeamTests.cpp \
    tests/graphics/RenderSeamTests.cpp \
    tests/graphics/PostChainTests.cpp \
    tests/graphics/GodRaysTests.cpp \
    tests/graphics/TransmissionTests.cpp \
    tests/graphics/RendererEffectsTests.cpp \
    tests/graphics/RendererWorldTests.cpp \
    tests/graphics/materials/ProceduralMaterialGpuTests.cpp \
    tests/graphics/materials/IconGpuTests.cpp \
    tests/graphics/RenderTargetTests.cpp \
    tests/graphics/ShadowMapTests.cpp \
    tests/graphics/CameraTests.cpp \
    tests/graphics/ClutTests.cpp \
    tests/elvavena/CompressionTests.cpp \
    tests/graphics/ClipSpaceConventionsTests.cpp \
    tests/euphemy/ConfigTests.cpp \
    tests/text/CssStyleTests.cpp \
    tests/graphics/CullingTests.cpp \
    tests/gui/core/CursorTests.cpp \
    tests/meta/DocumentationTests.cpp \
    tests/elvavena/ElvavenaUtilTests.cpp \
    tests/elvavena/ElvFftTests.cpp \
    tests/elvavena/FixedPointStringTests.cpp \
    tests/elvavena/JobGraphTests.cpp \
    tests/elvavena/ProfilerTests.cpp \
    tests/elvavena/SpatialMathTests.cpp \
    tests/text/FontRoundTripTests.cpp \
    tests/graphics/Batch7Tests.cpp \
    tests/graphics/Batch8CTests.cpp \
    tests/graphics/Batch8DTests.cpp \
    tests/graphics/ForwardPassTests.cpp \
    tests/graphics/SceneGraphTests.cpp \
    tests/graphics/SceneVisibilityTests.cpp \
    tests/graphics/SceneSeamsTests.cpp \
    tests/graphics/RendererGeometryTests.cpp \
    tests/EngineServicesTests.cpp \
    tests/EngineRuntimeTests.cpp \
    tests/EditorRuntimeTests.cpp \
    tests/RendererAdvancedTests.cpp \
    tests/graphics/FrameGraphTests.cpp \
    tests/kaldi/FormatTranslationTests.cpp \
    tests/gui/widgets/GuiGroupBoxTests.cpp \
    tests/gui/core/GuiControlTests.cpp \
    tests/gui/widgets/GuiTabberTests.cpp \
    tests/gui/input/GuiDialogTests.cpp \
    tests/gui/input/GuiFocusTests.cpp \
    tests/gui/GuiBatch8Tests.cpp \
    tests/gui/widgets/GuiListSelectionTests.cpp \
    tests/gui/widgets/GuiListViewTests.cpp \
    tests/gui/widgets/GuiGridTests.cpp \
    tests/gui/widgets/GuiGridEditTests.cpp \
    tests/gui/access/GuiAccessibilityTests.cpp \
    tests/gui/widgets/GuiMenuTests.cpp \
    tests/gui/layout/GuiSplitterTests.cpp \
    tests/gui/widgets/GuiToolTipTests.cpp \
    tests/gui/widgets/GuiListRowTests.cpp \
    tests/gui/widgets/GuiTreeViewTests.cpp \
    tests/gui/layout/GuiDockPanelTests.cpp \
    tests/gui/layout/GuiAnchorPanelTests.cpp \
    tests/gui/layout/GuiLayoutPanelTests.cpp \
    tests/gui/core/GuiRootNodeTests.cpp \
    tests/gui/widgets/GuiCheckedListBoxTests.cpp \
    tests/gui/core/GuiBindingTests.cpp \
    tests/gui/widgets/GuiTextEditorTests.cpp \
    tests/gui/widgets/GuiValidationTests.cpp \
    tests/gui/widgets/GuiErrorProviderTests.cpp \
    tests/gui/widgets/GuiAutoCompleteTests.cpp \
    tests/gui/widgets/GuiDataObjectTests.cpp \
    tests/gui/widgets/GuiDragDropTests.cpp \
    tests/gui/widgets/GuiTextCompositionTests.cpp \
    tests/gui/layout/GuiAutoSizeTests.cpp \
    tests/gui/widgets/GuiComboBoxTests.cpp \
    tests/gui/widgets/GuiListBoxTests.cpp \
    tests/gui/widgets/GuiItemModelTests.cpp \
    tests/gui/widgets/GuiLabelAnimationTests.cpp \
    tests/gui/core/GuiSlicedControlTests.cpp \
    tests/gui/core/GuiSkinDrawTests.cpp \
    tests/gui/widgets/GuiDialTests.cpp \
    tests/gui/widgets/GuiInputControlTests.cpp \
    tests/gui/widgets/GuiTextSelectionTests.cpp \
    tests/gui/layout/GuiScrollTests.cpp \
    tests/gui/widgets/GuiSliderTests.cpp \
    tests/gui/core/GuiViewportTests.cpp \
    tests/gui/core/GuiDpiScaleTests.cpp \
    tests/gui/core/GuiFlowLayoutTests.cpp \
    tests/gui/core/GuiTableLayoutTests.cpp \
    tests/gui/core/GuiLayoutTransactionTests.cpp \
    tests/gui/core/GuiTextMeasureCacheTests.cpp \
    tests/gui/core/GuiWidgetTests.cpp \
    tests/gui/core/GuiMotionAndSoundTests.cpp \
    tests/gui/core/GuiTier3Tests.cpp \
    tests/gui/controls/GuiTier4Tests.cpp \
    tests/gui/core/GuiFormHostTests.cpp \
    tests/gui/core/GuiTextureViewTests.cpp \
    tests/gui/core/GuiRenderSurfaceViewTests.cpp \
    tests/audio/HarukaAudioBudgetTests.cpp \
    tests/audio/HarukaAudioDeviceTests.cpp \
    tests/audio/HarukaEffectsAndSpatialTests.cpp \
    tests/audio/HarukaAdvancedAudioTests.cpp \
    tests/audio/HarukaStreamerRingTests.cpp \
    tests/net/HttpTests.cpp \
    tests/net/EuphBatch6Tests.cpp \
    tests/euphemy/ImageLossyCodecTests.cpp \
    tests/euphemy/ImageCodecTests.cpp \
    tests/kaldi/KaldiCommandBufferTests.cpp \
    tests/kaldi/KaldiDispatchSwitchTests.cpp \
    tests/kaldi/KaldiDispatchTests.cpp \
    tests/kaldi/KaldiGuiRendererTests.cpp \
    tests/kaldi/KaldiHalTests.cpp \
    tests/kaldi/VkPipelineCacheTests.cpp \
    tests/kaldi/KaldiParallelRecordingTests.cpp \
    tests/graphics/LightClusterTests.cpp \
    tests/euphemy/LocalizationTests.cpp \
    tests/graphics/materials/MaterialLibraryTests.cpp \
    tests/graphics/mesh/MeshDataTests.cpp \
    tests/graphics/mesh/MorphTargetTests.cpp \
    tests/graphics/mesh/MeshFormatTests.cpp \
    tests/graphics/mesh/MeshUploadTests.cpp \
    tests/platform/NativeWindowTests.cpp \
    tests/platform/FileWatcherTests.cpp \
    tests/net/NetClockRpcTests.cpp \
    tests/net/NetPredictionInterpolationTests.cpp \
    tests/net/NetReplicationPipelineTests.cpp \
    tests/net/NetReplicationTests.cpp \
    tests/net/NetSessionTests.cpp \
    tests/net/NetSnapshotTests.cpp \
    tests/net/NetTelemetryCongestionTests.cpp \
    tests/net/NetTransportTests.cpp \
    tests/euphemy/NeuronProgramTests.cpp \
    tests/euphemy/NoiseTests.cpp \
    tests/euphemy/PackageArchiveTests.cpp \
    tests/euphemy/Batch8ETests.cpp \
    tests/euphemy/SaveStorageTests.cpp \
    tests/euphemy/WaveMetadataTests.cpp \
    tests/graphics/OcclusionTests.cpp \
    tests/platform/PlatformWrappersTests.cpp \
    tests/graphics/procedural/ProceduralAtlasTests.cpp \
    tests/graphics/procedural/AtlasPackingTests.cpp \
    tests/graphics/procedural/ProceduralIconTests.cpp \
    tests/graphics/shaders/EmbeddedShaderTests.cpp \
    tests/graphics/ShadingTests.cpp \
    tests/graphics/shaders/ShaderAssetTests.cpp \
    tests/graphics/shaders/ShaderProvenanceTests.cpp \
    tests/graphics/mesh/SkinPaletteTests.cpp \
    tests/graphics/shaders/SpirvAsmModulesTests.cpp \
    tests/graphics/shaders/SpirvGraphTests.cpp \
    tests/platform/SephaTests.cpp \
    tests/platform/SephaInputContractTests.cpp \
    tests/platform/SephaBatch5Tests.cpp \
    tests/audio/SoundPlaybackTests.cpp \
    tests/elvavena/StreamBufferTests.cpp \
    tests/graphics/materials/SurfaceScriptTests.cpp \
    tests/graphics/materials/DetailMapTests.cpp \
    tests/text/TextRenderingTests.cpp \
    tests/gui/theming/ThemeDefinitionTests.cpp \
    tests/gui/theming/ThemeAppearanceTests.cpp \
    tests/gui/theming/GuiAtlasJsonTests.cpp \
    tests/gui/theming/GuiTier5Tests.cpp \
    tests/gui/theming/ThemedWidgetTests.cpp \
    tests/net/UdpTransportTests.cpp \
    tests/graphics/mesh/VertexFormatTests.cpp \
    tests/graphics/WriteableTexture2DTests.cpp

# The glTF cases link the glTF plugin (`Plugins/Gltf`, included above) - there is no switch any
# more: the importer left Lotte, so these cases are always compiled and always linked. The
# read-only fixture in `tests/asset/GltfIOTests.cpp` exercises the material conversion, the
# accessor metadata, the scene graph and the version gate.
SOURCES += tests/asset/GltfIOTests.cpp


HEADERS += \
    support/DispatchProbe.hpp \
    support/TestSupport.hpp

DISTFILES += \
    README.md \
    shaders/triangle.vert.wgsl \
    shaders/triangle.frag.wgsl \
    shaders/compute.comp.wgsl \
    shaders/light_cluster.comp.wgsl \
    shaders/provenance/probe.comp.hlsl \
    shaders/provenance/probe.vert.hlsl \
    shaders/provenance/probe.frag.hlsl \
    shaders/provenance/probe.comp.glsl \
    shaders/provenance/probe.vert.glsl \
    shaders/provenance/probe.frag.glsl \
    shaders/provenance/probe.comp.wgsl \
    shaders/provenance/probe.vert.wgsl \
    shaders/provenance/probe.frag.wgsl \
    shaders/provenance/probe.comp.slang \
    shaders/provenance/probe.vert.slang \
    shaders/provenance/probe.frag.slang \
    shaders/provenance/probe.comp.ll \
    shaders/provenance/rust/Cargo.toml \
    shaders/provenance/rust/rust-toolchain.toml \

# --- relink when a shared library changes ------------------------------------------------
#
# The same missing edge as `Sandbox.pro` documents in full: `LIBS` says where to look, not that the
# file is newer than the binary, so a rebuilt `libLotte.so` used to leave the test executable
# running the previous ABI. Here that would be worse than a stale menu - the suite would be
# asserting yesterday's widget against today's library.
unix: PRE_TARGETDEPS += \
    $$OUT_PWD/../Lib/Elvavena/libElvavena.so \
    $$OUT_PWD/../Lib/Euphemy/libEuphemy.so \
    $$OUT_PWD/../Lib/Lotte/libLotte.so \
    $$OUT_PWD/../Lib/Haruka/libHaruka.so \
    $$OUT_PWD/../Lib/Sepha/libSepha.so \
    $$OUT_PWD/../Plugins/Gltf/libLotteGltf.so \
    $$OUT_PWD/../Plugins/Assimp/libLotteAssimp.so \
    $$OUT_PWD/../Plugins/Procedural/libLotteProcedural.so \
    $$OUT_PWD/../Plugins/Bsp/libLotteBsp.so \
    $$OUT_PWD/../Plugins/Jkl/libLotteJkl.so \
    $$OUT_PWD/../Plugins/Build/libLotteBuild.so \
    $$OUT_PWD/../Plugins/Daggerfall/libLotteDaggerfall.so \
    $$OUT_PWD/../Plugins/Scripting/libMhScripting.so \
    $$OUT_PWD/../WasmJIT/WasmBase/libWasmBase.so \
    $$OUT_PWD/../WasmJIT/Sljit/libSljit.so \
    $$OUT_PWD/../Tools/ScriptingGen/ScriptingGen

    shaders/provenance/rust/src/lib.rs

system(pkg-config --exists vpx opus) {
    CONFIG += link_pkgconfig
    PKGCONFIG += vpx opus
    DEFINES += MH_EUPH_HAS_WEBM_CODECS
}
