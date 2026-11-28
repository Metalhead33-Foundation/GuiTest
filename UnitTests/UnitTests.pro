TEMPLATE = app
CONFIG += console c++2a link_pkgconfig
CONFIG -= qt

TARGET = UnitTests

# Catch2 is consumed from the system installation (headers in <catch2/...>, shared
# libraries providing the framework and main()). The pkg-config module is the portable
# way to reach both; it expands to "-lCatch2Main -lCatch2".
PKGCONFIG += catch2-with-main

# Lotte's CSS-for-MML module is optional and only compiled when libcss is present;
# the tests for it are guarded by the same define, so they disappear with it. The define
# and the include path must match Lotte's exactly, which is what the shared .pri ensures.
include($$PWD/../extern/netsurf/netsurf.pri)
# The Naga C ABI: the test binary links the same `libnaga_bridge` Lotte links, so
# `tests/NagaBridgeTests.cpp` can exercise the contract directly, and the .pri
# exports the `naga-cli` path the shader-asset rule below invokes. `NAGA=` on the
# qmake command line overrides the CLI (the Rust build itself lives in the
# NagaBridge subproject and is overridden with `NAGA_CARGO=`).
include($$PWD/../NagaBridge/naga.pri)
# The shader tests validate what the build embedded, with the same SPIRV-Tools the
# generator used (`ShaderGen`), so the test and the build agree on what "valid" is.
CONFIG += link_pkgconfig
PKGCONFIG += SPIRV-Tools
!isEmpty(NAGA): NAGA_CLI = $$NAGA



# Link to our local libraries
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Euphemy -lEuphemy
LIBS += -L$$OUT_PWD/../Lotte -lLotte
LIBS += -L$$OUT_PWD/../Haruka -lHaruka
# VkUtil is a pure translation layer shipped inside the (otherwise stubbed)
# Vulkan backend, so the test binary can link it without creating a device.
LIBS += -L$$OUT_PWD/../KaldiVK -lKaldiVK
INCLUDEPATH += $$PWD/../glad/include
# GlContext.hpp only needs SDL's window-manager structs, so the context tests can
# include it without linking a GL library.
INCLUDEPATH += $$PWD/../KaldiGLCommon

# The DXGI table only needs <dxgiformat.h>, which the apitrace DXSDK mirror ships
# as a self-contained C header (no windows.h). Compiling it straight into the test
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
# The localization loader is the one YAML consumer in the tree, and it lives in the
# Sandbox for the same reason: no library may depend on a parser.
SOURCES += ../Sandbox/LocalizationYaml.cpp
# The scene is where a theme meets a widget, so the themed-render checks need it too.
SOURCES += ../Sandbox/GuiScene.cpp

SOURCES += ../KaldiGLCommon/GlContextConfig.cpp
# The device provider composes the context provider with the executor policy keys.
SOURCES += ../KaldiGLCommon/GlDeviceConfig.cpp

# SPIR-V -> GLSL is exactly what the GL backends do with Lotte's output. Compiling it
# into the test binary proves the "one Vulkan blob for every backend" pipeline end to
# end without creating a GL context.
SOURCES += ../KaldiGLCommon/GlSpirvShader.cpp
LIBS += -lspirv-cross-core -lspirv-cross-glsl

!win32 {
    DEFINES += KALDID3D_FORMAT_TESTS
    INCLUDEPATH += $$PWD/../extern/DXSDK/Include
    SOURCES += ../KaldiD3DCommon/D3DUtil.cpp
}

# ─────────────────────────────────────────────────────────────────────────────
# WGSL -> SPIR-V at build time
#
# WGSL is the project's authoring language: the assets under `shaders/` are
# compiled to SPIR-V here with `naga-cli`, and the tests hand those blobs to the
# same SPIR-V -> GLSL cross-compiler the OpenGL backends use. That keeps "one
# shader language, every backend" a build-time, verified fact instead of a claim
# in a README.
#
# This mirrors the WasmJit test harness, which compiles AssemblyScript sources
# into .wasm modules with `QMAKE_EXTRA_COMPILERS` and loads them at run time.
# The binary is built by the NagaBridge subproject
# (`build/<config>/naga-cli/release/naga`); override it from the command line:
#     qmake UnitTests.pro NAGA=/usr/bin/naga
#
# `--keep-coordinate-space` is not cosmetic. naga-cli enables Naga's
# `ADJUST_COORDINATE_SPACE` writer flag by default, while the runtime bridge
# clears it, because `Gfx::ClipSpaceConventions` already maps clip space for each
# backend and a second flip draws the GUI upside down. Both paths have to produce
# the same shader, so both pass the same choice. `--spirv-version 1.0` pins the
# target to the Vulkan 1.0 floor the engine promises.
# ─────────────────────────────────────────────────────────────────────────────
SHADER_BUILD_DIR = $$OUT_PWD/shaders

!exists($$NAGA_CLI) {
    warning("$$NAGA_CLI does not exist yet; the NagaBridge subproject builds it (or pass NAGA=/path/to/naga)")
}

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


INCLUDEPATH += $$PWD/..
INCLUDEPATH += $$PWD

# The documentation checks (tests/DocumentationTests.cpp) read the Markdown note tree
# from the source directory, so they need its absolute path: a path resolved from the
# working directory would depend on where the test binary is started from.
DEFINES += UNITTESTS_SOURCE_ROOT=\\\"$$PWD/..\\\"

SOURCES += \
    tests/AssetRuntimeTests.cpp \
    tests/BackendConfigTests.cpp \
    tests/BitStreamTests.cpp \
    tests/CompressionTests.cpp \
    tests/ClipSpaceConventionsTests.cpp \
    tests/ConfigTests.cpp \
    tests/CssStyleTests.cpp \
    tests/CursorTests.cpp \
    tests/DocumentationTests.cpp \
    tests/FontRoundTripTests.cpp \
    tests/FormatTranslationTests.cpp \
    tests/GuiSliderTests.cpp \
    tests/GuiViewportTests.cpp \
    tests/GuiWidgetTests.cpp \
    tests/HarukaStreamerRingTests.cpp \
    tests/HttpTests.cpp \
    tests/ImageCodecTests.cpp \
    tests/KaldiCommandBufferTests.cpp \
    tests/KaldiDispatchSwitchTests.cpp \
    tests/KaldiDispatchTests.cpp \
    tests/KaldiGuiRendererTests.cpp \
    tests/KaldiHalTests.cpp \
    tests/LocalizationTests.cpp \
    tests/NagaBridgeTests.cpp \
    tests/NativeWindowTests.cpp \
    tests/NetClockRpcTests.cpp \
    tests/NetPredictionInterpolationTests.cpp \
    tests/NetReplicationPipelineTests.cpp \
    tests/NetReplicationTests.cpp \
    tests/NetSessionTests.cpp \
    tests/NetSnapshotTests.cpp \
    tests/NetTransportTests.cpp \
    tests/NoiseTests.cpp \
    tests/PlatformWrappersTests.cpp \
    tests/ProceduralAtlasTests.cpp \
    tests/EmbeddedShaderTests.cpp \
    tests/ShaderAssetTests.cpp \
    tests/SoundPlaybackTests.cpp \
    tests/StreamBufferTests.cpp \
    tests/TextRenderingTests.cpp \
    tests/ThemeDefinitionTests.cpp \
    tests/ThemedWidgetTests.cpp \
    tests/UdpTransportTests.cpp \
    tests/WriteableTexture2DTests.cpp

HEADERS += \
    support/DispatchProbe.hpp \
    support/TestSupport.hpp

DISTFILES += \
    README.md \
    shaders/triangle.vert.wgsl \
    shaders/triangle.frag.wgsl \
    shaders/compute.comp.wgsl
