TEMPLATE = app

# Manual playground application: see README.md. Builds on the shared libraries only.
CONFIG += console c++2a release
CONFIG -= qt

QMAKE_CFLAGS_RELEASE   += -O3
QMAKE_CXXFLAGS_RELEASE += -O3

TARGET = Sandbox

# Standalone QMake consumer of the CMake-built MhLib libraries, plugins, WasmJIT core,
# and host tools (`cmake --preset release && cmake --build build/cmake-release`).
isEmpty(MHLIB_BUILD_DIR): MHLIB_BUILD_DIR = $$clean_path($$PWD/../build/cmake-release)
!exists($$MHLIB_BUILD_DIR/mhlib-consumer.pri): error("Cannot find $$MHLIB_BUILD_DIR/mhlib-consumer.pri — configure and build MhLib with CMake first.")
include($$MHLIB_BUILD_DIR/mhlib-consumer.pri)
# `--headless` reads the window back with XGetImage, which is how a captured frame is made.
unix:!macx: LIBS += -lX11

# QuickJS is supplied by `Plugins/Scripting/Scripting.pri` (`QuickJs.pri`), which prefers
# shared `quickjs-ng` via pkg-config and falls back to `QUICKJS_PREFIX` (`/usr/local`).

# Lotte's dependencies come in through the library; nothing here compiles shaders at
# run time any more. The offline-shader rule below calls `dxc` from PATH (override with
# `qmake Sandbox.pro DXC=/path/to/dxc`), which is the same external tool the `ShaderGen`
# subproject uses for Lotte's own modules - no compiler is vendored in this tree.

# nlohmann_json is the theme/procedural data parser. It is deliberately only linked
# here (and in UnitTests): no library of ours may depend on a JSON parser, and no
# algorithm works on JSON directly - the loaders in this directory parse into the
# plain structs of `Lotte::Gui::ThemeDefinition`.
# libyaml fills the same role for the localization documents: `Euph::Loc::Localization`
# is a plain key/value table, and `LocalizationYaml.cpp` is what reads a file into it.
CONFIG += link_pkgconfig
PKGCONFIG += nlohmann_json yaml-0.1

INCLUDEPATH += $$PWD/../Lib
INCLUDEPATH += $$PWD/..

# ─────────────────────────────────────────────────────────────────────────────
# mh.scripting/1 -> direct-QuickJS bindings (`Tools/ScriptingGen`)
# ─────────────────────────────────────────────────────────────────────────────
isEmpty(SCRIPTING_GEN_CLI): SCRIPTING_GEN_CLI = $$MHLIB_BUILD_DIR/Tools/ScriptingGen/ScriptingGen
SCRIPTING_GEN_DIR = $$OUT_PWD/generated
SCRIPTING_DESCRIPTORS = $$files($$PWD/JS/Descriptors/*.json)
INCLUDEPATH += $$SCRIPTING_GEN_DIR

scriptinggen_hpp.name = ScriptingGen header $$QMAKE_FILE_IN
scriptinggen_hpp.input = SCRIPTING_DESCRIPTORS
scriptinggen_hpp.output = $$SCRIPTING_GEN_DIR/${QMAKE_FILE_BASE}QuickJs.hpp
scriptinggen_hpp.commands = $$QMAKE_MKDIR $$SCRIPTING_GEN_DIR && $$SCRIPTING_GEN_CLI ${QMAKE_FILE_IN} --emit quickjs-hpp --output ${QMAKE_FILE_OUT}
scriptinggen_hpp.dependency_type = TYPE_C
scriptinggen_hpp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += scriptinggen_hpp

scriptinggen_cpp.name = ScriptingGen source $$QMAKE_FILE_IN
scriptinggen_cpp.input = SCRIPTING_DESCRIPTORS
scriptinggen_cpp.output = $$SCRIPTING_GEN_DIR/${QMAKE_FILE_BASE}QuickJs.cpp
scriptinggen_cpp.commands = $$QMAKE_MKDIR $$SCRIPTING_GEN_DIR && $$SCRIPTING_GEN_CLI ${QMAKE_FILE_IN} --emit quickjs-cpp --output ${QMAKE_FILE_OUT}
scriptinggen_cpp.variable_out = SOURCES
scriptinggen_cpp.dependency_type = TYPE_C
scriptinggen_cpp.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += scriptinggen_cpp

SOURCES += main.cpp sandbox.cpp \
    AppSystem.cpp \
    SceneView.cpp \
    GltfSceneView.cpp \
    BspScene.cpp \
    JklScene.cpp \
    BuildScene.cpp \
    DaggerfallScene.cpp \
    RenderSurfaceView.cpp \
    GameSystem.cpp \
    GuiScene.cpp \
    Headless.cpp \
    SoundPrepare.cpp \
    IconDemo.cpp \
    IconSetJson.cpp \
    IconGpuView.cpp \
    CursorJson.cpp \
    GuiAtlasJson.cpp \
    LocalizationYaml.cpp \
    ThemeDemo.cpp \
    ThemeJson.cpp \
    ThemeHotReloader.cpp \
    JS/Wrappers/GUI/JsGuiCheckBox.cpp \
    JS/Wrappers/GUI/JsGuiComboBox.cpp \
    JS/Wrappers/GUI/JsGuiMenuBar.cpp \
    JS/Wrappers/GUI/JsGuiModels.cpp \
    JS/Wrappers/GUI/JsGuiSplitter.cpp \
    JS/Wrappers/GUI/JsGuiLabel.cpp \
    JS/Wrappers/GUI/JsGuiTextInput.cpp \
    JS/Wrappers/GUI/JsGuiWidget.cpp \
    JS/Wrappers/GUI/JsGuiLayout.cpp \
    JS/Wrappers/GUI/JsGuiSlider.cpp \
    JS/Wrappers/GUI/JsGuiDial.cpp \
    JS/Wrappers/GUI/JsGuiWrappers.cpp \
    JS/Wrappers/System/JsSystem.cpp \
    JS/Wrappers/Util/JsRandom.cpp
HEADERS += sandbox.hpp \
    AppSystem.hpp \
    SceneView.hpp \
    GltfSceneView.hpp \
    SceneSurface.hpp \
    BspScene.hpp \
    JklScene.hpp \
    BuildScene.hpp \
    DaggerfallScene.hpp \
    RenderSurfaceView.hpp \
    AudioLock.hpp \
    SoundPrepare.hpp \
    GameSystem.hpp \
    GuiScene.hpp \
    Headless.hpp \
    IconDemo.hpp \
    IconSetJson.hpp \
    IconGpuView.hpp \
    CursorJson.hpp \
    GuiAtlasJson.hpp \
    Log.hpp \
    LocalizationYaml.hpp \
    ThemeDemo.hpp \
    ThemeJson.hpp \
    ThemeHotReloader.hpp \
    ScriptHost.hpp \
    JS/Wrappers/Audio/AudioHost.hpp \
    JS/Wrappers/GUI/GuiWidgetBridge.hpp \
    JS/Wrappers/GUI/JsGuiCheckBox.hpp \
    JS/Wrappers/GUI/JsGuiComboBox.hpp \
    JS/Wrappers/GUI/JsGuiMenuBar.hpp \
    JS/Wrappers/GUI/JsGuiModels.hpp \
    JS/Wrappers/GUI/JsGuiSplitter.hpp \
    JS/Wrappers/GUI/JsGuiLabel.hpp \
    JS/Wrappers/GUI/JsGuiTextInput.hpp \
    JS/Wrappers/GUI/JsGuiWidget.hpp \
    JS/Wrappers/GUI/JsGuiLayout.hpp \
    JS/Wrappers/GUI/JsGuiSlider.hpp \
    JS/Wrappers/GUI/JsGuiDial.hpp \
    JS/Wrappers/GUI/JsGuiWrappers.hpp \
    JS/Wrappers/Io/IoHost.hpp \
    JS/Wrappers/Localization/LocalizationHost.hpp \
    JS/Wrappers/System/JsSystem.hpp \
    JS/Wrappers/Util/JsRandom.hpp

# The Sandbox renders its cursor images from `cursors/`; qmake's file_copies
# feature mirrors them into the build directory next to the executable, so the
# working directory of a run-from-build-dir launch finds `cursors/*.png`.
CONFIG += file_copies
cursorImages.files = $$files($$PWD/cursors/*.png)
cursorImages.path = $$OUT_PWD/cursors
COPIES += cursorImages
# ─────────────────────────────────────────────────────────────────────────────
# TypeScript -> JavaScript
#
# `scripts/*.ts` is the source of truth. `tsc` transpiles it into native ES modules
# `JS::Core` loads, in the shadow build's `scripts/` directory; the source tree never
# gains a `.js` file. This is the same offline-tool model as the shader pipeline:
# `tsc` comes from PATH (or from a local `npm install` in this directory) and is never
# vendored. `qmake Sandbox.pro TSC=/path/to/tsc` overrides both choices.
#
# A custom target (not one rule per file) is deliberate: `tsc` type-checks the whole
# project in one pass, so one invocation must see every source and every handwritten
# `.d.ts` declaration.
# ─────────────────────────────────────────────────────────────────────────────
TSC = tsc
exists($$PWD/node_modules/.bin/tsc): TSC = $$PWD/node_modules/.bin/tsc
SANDBOX_TS_ROOT = $$PWD/scripts
SANDBOX_TS_OUTPUT = $$OUT_PWD/scripts
SANDBOX_TS_SOURCES = $$files($$SANDBOX_TS_ROOT/*.ts, true)
SANDBOX_TS_SOURCES += $$SANDBOX_TS_ROOT/tsconfig.json
sandbox_typescript.name = TypeScript $$SANDBOX_TS_ROOT
sandbox_typescript.target = $$SANDBOX_TS_OUTPUT/main.js
sandbox_typescript.depends = $$SANDBOX_TS_SOURCES
sandbox_typescript.commands = $$QMAKE_MKDIR $$SANDBOX_TS_OUTPUT && cd $$PWD && $$quote($$TSC) -p $$SANDBOX_TS_ROOT/tsconfig.json --outDir $$SANDBOX_TS_OUTPUT
sandbox_typescript.CONFIG += no_link target_predeps
QMAKE_EXTRA_TARGETS += sandbox_typescript
# `target_predeps` is a compiler-rule convention; an extra *target* needs the explicit
# edge, or make never builds `main.js` (the stale copy from an earlier build would run).
PRE_TARGETDEPS += $$SANDBOX_TS_OUTPUT/main.js
# Localization documents travel with the executable: the script reads them through
# PhysFS as `/localization/<language>/*.yml`. One copy rule per language keeps the
# directory structure, because `$$files()` on a recursive glob would flatten it and
# the loader looks the files up by language directory.
localization_english.files = $$files($$PWD/localization/english/*.yml)
localization_english.path = $$OUT_PWD/localization/english
COPIES += localization_english
gfx_fld.files = $$files($$PWD/gfx/*)
gfx_fld.path = $$OUT_PWD/gfx
COPIES += gfx_fld

# ─────────────────────────────────────────────────────────────────────────────
# Offline shader compilation
#
# `shaders/*.hlsl` is compiled to SPIR-V with `dxc` (external, on PATH) and written
# next to the executable, where `main.cpp` reads it at startup. HLSL is the primary
# authoring language of the tree and this is the same compiler `ShaderGen` drives, so
# a broken offline pipeline shows up here on every run. The flags pin the target to
# Vulkan SPIR-V 1.0, the floor every backend of this tree accepts.
# ─────────────────────────────────────────────────────────────────────────────
SANDBOX_SHADER_DIR = $$OUT_PWD/shaders
SANDBOX_SHADER_SOURCES = $$files($$PWD/shaders/*.hlsl)

isEmpty(DXC): DXC = dxc

sandbox_shader.name = HLSL $$QMAKE_FILE_IN
sandbox_shader.input = SANDBOX_SHADER_SOURCES
sandbox_shader.output = $$SANDBOX_SHADER_DIR/${QMAKE_FILE_BASE}.spv
sandbox_shader.commands = $$QMAKE_MKDIR $$SANDBOX_SHADER_DIR && $$DXC -spirv -T vs_6_0 -E main -fspv-target-env=vulkan1.0 -Fo ${QMAKE_FILE_OUT} ${QMAKE_FILE_IN}
sandbox_shader.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += sandbox_shader

DISTFILES += \
    README.md \
    JS/Descriptors/Audio.json \
    JS/Descriptors/IO.json \
    JS/Descriptors/Localization.json \
    package.json \
    scripts/main.ts \
    scripts/tsconfig.json \
    scripts/lib/localization.ts \
    scripts/lib/layout.ts \
    scripts/lib/module-path.ts \
    scripts/audio/sound.ts \
    scripts/ui/screens.ts \
    scripts/ui/menu.ts \
    scripts/ui/settings.ts \
    scripts/ui/graphics.ts \
    scripts/ui/models.ts \
    scripts/ui/menu-bar.ts \
    scripts/types/globals.d.ts \
    scripts/types/config.d.ts \
    scripts/types/localization.d.ts \
    scripts/types/io.d.ts \
    scripts/types/random.d.ts \
    scripts/types/system.d.ts \
    scripts/types/audio.d.ts \
    scripts/types/gui.d.ts \
    shaders/offline_smoke.hlsl


# Library and ScriptingGen PRE_TARGETDEPS are provided by mhlib-consumer.pri.
