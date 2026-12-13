TEMPLATE = app

# Manual playground application: see README.md. Builds on the shared libraries only.
CONFIG += console c++2a
CONFIG -= qt

TARGET = Sandbox

# Link to our local libraries
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Euphemy -lEuphemy
LIBS += -L$$OUT_PWD/../Lotte -lLotte
LIBS += -L$$OUT_PWD/../Haruka -lHaruka
# The window layer: one abstract class, one backend per windowing system, and a factory that
# picks between them at build time. `.pri` adds the include path and `-lSepha`.
include($$PWD/../Sepha/Sepha.pri)
# `--headless` reads the window back with XGetImage, which is how a captured frame is made.
unix:!macx: LIBS += -lX11

# mozjs / SpiderMonkey is a temporary dependency!
# pkg-config --libs --cflags mozjs-153
QMAKE_CXXFLAGS += -isystem /usr/include/mozjs-153
LIBS += -lmozjs-153
INCLUDEPATH += -I/usr/include/nspr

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

INCLUDEPATH += $$PWD/..

SOURCES += main.cpp sandbox.cpp \
    AppSystem.cpp \
    BspLevel.cpp \
    SceneView.cpp \
    GameSystem.cpp \
    GuiScene.cpp \
    Headless.cpp \
    IconDemo.cpp \
    LocalizationYaml.cpp \
    ThemeDemo.cpp \
    ThemeJson.cpp \
    JS/JsCore.cpp \
    JS/JsException.cpp \
    JS/JsUtil.cpp \
    JS/Wrappers/Audio/JsAudioPlayer.cpp \
    JS/Wrappers/Audio/JsSound.cpp \
    JS/Wrappers/GUI/JsGuiCheckBox.cpp \
    JS/Wrappers/GUI/JsGuiComboBox.cpp \
    JS/Wrappers/GUI/JsGuiMenuBar.cpp \
    JS/Wrappers/GUI/JsGuiSplitter.cpp \
    JS/Wrappers/GUI/JsGuiLabel.cpp \
    JS/Wrappers/GUI/JsGuiTextInput.cpp \
    JS/Wrappers/GUI/JsGuiLayout.cpp \
    JS/Wrappers/GUI/JsGuiSlider.cpp \
    JS/Wrappers/GUI/JsGuiWrappers.cpp \
    JS/Wrappers/Io/JsIO.cpp \
    JS/Wrappers/Localization/JsLocalization.cpp \
    JS/Wrappers/System/JsSystem.cpp \
    JS/Wrappers/Util/JsRandom.cpp
HEADERS += sandbox.hpp \
    AppSystem.hpp \
    BspLevel.hpp \
    SceneView.hpp \
    AudioLock.hpp \
    GameSystem.hpp \
    GuiScene.hpp \
    Headless.hpp \
    IconDemo.hpp \
    Log.hpp \
    LocalizationYaml.hpp \
    ThemeDemo.hpp \
    ThemeJson.hpp \
    ScriptHost.hpp \
    JS/JsCore.hpp \
    JS/JsException.hpp \
    JS/JsUtil.hpp \
    JS/Wrappers/Audio/JsAudioPlayer.hpp \
    JS/Wrappers/Audio/JsSound.hpp \
    JS/Wrappers/GUI/JsGuiCheckBox.hpp \
    JS/Wrappers/GUI/JsGuiComboBox.hpp \
    JS/Wrappers/GUI/JsGuiMenuBar.hpp \
    JS/Wrappers/GUI/JsGuiSplitter.hpp \
    JS/Wrappers/GUI/JsGuiLabel.hpp \
    JS/Wrappers/GUI/JsGuiTextInput.hpp \
    JS/Wrappers/GUI/JsGuiLayout.hpp \
    JS/Wrappers/GUI/JsGuiSlider.hpp \
    JS/Wrappers/GUI/JsGuiWrappers.hpp \
    JS/Wrappers/Io/JsIO.hpp \
    JS/Wrappers/Localization/JsLocalization.hpp \
    JS/Wrappers/System/JsSystem.hpp \
    JS/Wrappers/Util/JsRandom.hpp

# The Sandbox renders its cursor images from `cursors/`; qmake's file_copies
# feature mirrors them into the build directory next to the executable, so the
# working directory of a run-from-build-dir launch finds `cursors/*.png`.
CONFIG += file_copies
cursorImages.files = $$files($$PWD/cursors/*.png)
cursorImages.path = $$OUT_PWD/cursors
COPIES += cursorImages
js_scripts.files = $$files($$PWD/scripts/*.js)
js_scripts.path = $$OUT_PWD/scripts
COPIES += js_scripts
# Modules live in subdirectories of `scripts/`, and `require('audio/sound')` resolves
# through the resource root (`/scripts/audio/sound.js`). One copy rule per directory
# keeps that structure; a recursive glob would flatten it into `scripts/`.
js_lib_scripts.files = $$files($$PWD/scripts/lib/*.js)
js_lib_scripts.path = $$OUT_PWD/scripts/lib
COPIES += js_lib_scripts
js_audio_scripts.files = $$files($$PWD/scripts/audio/*.js)
js_audio_scripts.path = $$OUT_PWD/scripts/audio
COPIES += js_audio_scripts
js_ui_scripts.files = $$files($$PWD/scripts/ui/*.js)
js_ui_scripts.path = $$OUT_PWD/scripts/ui
COPIES += js_ui_scripts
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
    scripts/main.js \
    scripts/lib/localization.js \
    scripts/lib/layout.js \
    scripts/audio/sound.js \
    scripts/ui/screens.js \
    scripts/ui/menu.js \
    scripts/ui/settings.js \
    scripts/ui/menu-bar.js \
    shaders/offline_smoke.hlsl


# --- relink when a shared library changes ------------------------------------------------
#
# `LIBS += -lLotte` tells the linker where to look; it does not make `libLotte.so` a prerequisite
# of the binary. A rebuilt library therefore left this executable untouched, and the result was not
# a failed build but a silently mixed one: an old binary ran against a new library whose widget
# layouts had changed, and the volume sliders stopped responding because their calls landed on
# members that had moved. These prerequisites are the missing edge.
unix: PRE_TARGETDEPS += \
    $$OUT_PWD/../Elvavena/libElvavena.so \
    $$OUT_PWD/../Euphemy/libEuphemy.so \
    $$OUT_PWD/../Lotte/libLotte.so \
    $$OUT_PWD/../Haruka/libHaruka.so \
    $$OUT_PWD/../Sepha/libSepha.so
