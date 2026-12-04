TEMPLATE = lib
TARGET = Lotte
CONFIG += shared c++2a
CONFIG -= qt

DEFINES += MH_LOTTE_EXPORT
INCLUDEPATH += $$PWD/..
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Euphemy -lEuphemy
# There is **no shader compiler in this library** (`offline-shaders-experiment`).
# Every module Lotte ships is compiled, validated and optimized at build time by the
# ShaderGen subproject and linked here as a `const std::uint32_t` array
# (`GFX/LteEmbeddedShader.hpp`). That is why no shader compiler library appears in
# this file: `dxc`, `naga` and SPIRV-Tools are build-time tools on the host, not
# dependencies of the library.
# `docs/graphics/SHADERS.md` records the decision and `docs/graphics/OFFLINE_SHADERS.md`
# the experiment that led to it.

# Kaldi is used by Lotte as a header-only dependency. Do not add -lKaldi
# or libKaldi here; there is no Kaldi library target to link against.
#
# utfcpp (https://github.com/nemtrif/utfcpp) is likewise header-only and is
# consumed as <utf8cpp/utf8.h> from the system include path, so no -l or
# separate INCLUDEPATH is required.

# The Assimp dependency is to be reconsidered in the future.
# We MIGHT create tooling that converts assimp-importable assets into our own bespoke format.
# Might. No guarantees. Still, to be considered, to keep the library lean.
LIBS += -lassimp


# CSS support for MML is optional. libcss (NetSurf) is a C library needed by one
# module only, and `Text/LteCssStyle.cpp` compiles to nothing without the define,
# so the library keeps building on hosts that do not have it installed. The vendored
# checkout under extern/netsurf is preferred over the host's copy; see the .pri.
include($$PWD/../extern/netsurf/netsurf.pri)


SOURCES += \
    Asset/LteAssimpIO.cpp \
    Asset/LteAssimpMesh.cpp \
    Asset/LteGpuAssetStreamer.cpp \
    Conf/LteBackendConfig.cpp \
    GFX/LteClipSpaceConventions.cpp \
    GFX/LteKaldiContext.cpp \
    GFX/LteOcclusion.cpp \
    GFX/LteLightClusters.cpp \
    GFX/LtePipeline.cpp \
    GFX/LteResourceFactory.cpp \
    GFX/LteMeshData.cpp \
    GFX/LteMeshFormat.cpp \
    GFX/LtePingPong.cpp \
    GFX/LteColorGrading.cpp \
    GFX/LteRenderTarget.cpp \
    GFX/LteCamera.cpp \
    GFX/LteForwardPass.cpp \
    GFX/LteMeshUpload.cpp \
    GFX/LteSkinPalette.cpp \
    GFX/LteVertexFormat.cpp \
    GFX/LteEmbeddedShader.cpp \
    GFX/LteFrameGraph.cpp \
    GFX/LteWriteableTexture2D.cpp \
    Gui/LteControlPaint.cpp \
    Gui/LteCursor.cpp \
    Gui/LteFocusRouter.cpp \
    Gui/LteGuiRenderable.cpp \
    Gui/LteGuiRootNode.cpp \
    Gui/LteTexturedWidget.cpp \
    Gui/LteWidget.cpp \
    Gui/LteKaldiGuiRenderer.cpp \
    Gui/LteThemeDefinition.cpp \
    Gui/LteSlider.cpp \
    Gui/LteGuiViewport.cpp \
    Gui/LteThemeCss.cpp \
    Gui/LteLabel.cpp \
    Gui/LteButton.cpp \
    Gui/LteCheckBox.cpp \
    Gui/LteScrollBar.cpp \
    Gui/LteScrollArea.cpp \
    Gui/LteSplitter.cpp \
    Gui/LteToolTip.cpp \
    Gui/LteTreeView.cpp \
    Gui/LteDockPanel.cpp \
    Gui/LteAnchorPanel.cpp \
    Gui/LteLayoutPanel.cpp \
    Gui/LteLayoutPass.cpp \
    Gui/LteDial.cpp \
    Gui/LteTabber.cpp \
    Gui/LteDialog.cpp \
    Gui/LteComboBox.cpp \
    Gui/LteListBox.cpp \
    Gui/LteListView.cpp \
    Gui/LteMenu.cpp \
    Gui/LteMenuMergeCoordinator.cpp \
    Gui/LteMenuCommandRouter.cpp \
    Gui/LteCheckedListBox.cpp \
    Gui/LteBinding.cpp \
    Gui/LteSkinDraw.cpp \
    Gui/LtePopupHost.cpp \
    Gui/LteProgressBar.cpp \
    Gui/LteGroupBox.cpp \
    Gui/LteTextInput.cpp \
    Gui/LteSpinBox.cpp \
    Material/LteMaterialModel.cpp \
    Material/LteSurfaceScript.cpp \
    Procedural/LteGuiAtlas.cpp \
    Procedural/LteGuiMaterials.cpp \
    Procedural/LteMaterialLibrary.cpp \
    Procedural/LteSurfaceCanvas.cpp \
    Text/LteCssStyle.cpp \
    Text/LteFontAtlas.cpp \
    Text/LteFontRepository.cpp \
    Text/LteHtmlEntities.cpp \
    Text/LteMarkupColour.cpp \
    Text/LteMarkupStack.cpp \
    Text/LteMml.cpp \
    Text/LteRichText.cpp \
    Text/LteTextLayout.cpp \
    Text/LteTextRenderer.cpp \
    Text/LteWordBreak.cpp

HEADERS += \
    Asset/LteAssimpIO.hpp \
    Asset/LteAssimpMesh.hpp \
    Asset/LteGpuAssetStreamer.hpp \
    Conf/LteBackendConfig.hpp \
    GFX/LteClipSpaceConventions.hpp \
    GFX/LteImageConvert.hpp \
    GFX/LteKaldiContext.hpp \
    GFX/LteLightClusters.hpp \
    GFX/LteMesh.hpp \
    GFX/LteMeshData.hpp \
    GFX/LteMeshFormat.hpp \
    GFX/LtePingPong.hpp \
    GFX/LteColorGrading.hpp \
    GFX/LteRenderTarget.hpp \
    GFX/LteCamera.hpp \
    GFX/LteForwardPass.hpp \
    GFX/LteMeshUpload.hpp \
    GFX/LteSkinPalette.hpp \
    GFX/LteVertexFormat.hpp \
    GFX/LteOcclusion.hpp \
    GFX/LtePipeline.hpp \
    GFX/LteResourceFactory.hpp \
    GFX/LteEmbeddedShader.hpp \
    GFX/LteFrameGraph.hpp \
    GFX/LteWriteableTexture2D.hpp \
    Gui/LteControlPaint.hpp \
    Gui/LteCursor.hpp \
    Gui/LteGuiRenderable.hpp \
    Gui/LteGuiRootNode.hpp \
    Gui/LteTexturedWidget.hpp \
    Gui/LteTheme.hpp \
    Gui/LteWidget.hpp \
    Gui/LteGuiRenderCache.hpp \
    Gui/LteGuiRenderer.hpp \
    Gui/LteGuiVertex.hpp \
    Gui/LteKaldiGuiRenderer.hpp \
    Gui/LteThemeDefinition.hpp \
    Gui/LteSlider.hpp \
    Gui/LteGuiViewport.hpp \
    Gui/LteThemeCss.hpp \
    Gui/LteKeyEvent.hpp \
    Gui/LteLabel.hpp \
    Gui/LteButton.hpp \
    Gui/LteCheckBox.hpp \
    Gui/LteRangeValue.hpp \
    Gui/LteScrollBar.hpp \
    Gui/LteScrollArea.hpp \
    Gui/LteSplitter.hpp \
    Gui/LteToolTip.hpp \
    Gui/LteTreeView.hpp \
    Gui/LteDockPanel.hpp \
    Gui/LteAnchorPanel.hpp \
    Gui/LteLayoutPanel.hpp \
    Gui/LteLayoutPass.hpp \
    Gui/LteTabber.hpp \
    Gui/LteDialog.hpp \
    Gui/LteComboBox.hpp \
    Gui/LteFocusRouter.hpp \
    Gui/LteListBox.hpp \
    Gui/LteListView.hpp \
    Gui/LteMenu.hpp \
    Gui/LteMenuMergeCoordinator.hpp \
    Gui/LteMenuCommandRouter.hpp \
    Gui/LteCheckState.hpp \
    Gui/LteCheckedListBox.hpp \
    Gui/LteBinding.hpp \
    Gui/LteSkinDraw.hpp \
    Gui/LtePopupHost.hpp \
    Gui/LteDial.hpp \
    Gui/LteProgressBar.hpp \
    Gui/LteGroupBox.hpp \
    Gui/LteTextInput.hpp \
    Gui/LteSpinBox.hpp \
    Material/LteMaterialModel.hpp \
    Material/LteShading.hpp \
    Material/LteSurfaceScript.hpp \
    Procedural/LteGuiAtlas.hpp \
    Procedural/LteGuiAtlasParts.hpp \
    Procedural/LteGuiMaterials.hpp \
    Procedural/LteMaterialLibrary.hpp \
    Procedural/LteSdf.hpp \
    Procedural/LteSurfaceCanvas.hpp \
    LteKld.hpp \
    Text/LteFontAtlas.hpp \
    Text/LteFontFace.hpp \
    Text/LteFontRepository.hpp \
    Text/LteFontWeight.hpp \
    Text/LteHtmlEntities.hpp \
    Text/LteCssStyle.hpp \
    Text/LteMarkupColour.hpp \
    Text/LteMarkupStack.hpp \
    Text/LteMml.hpp \
    Text/LteRichText.hpp \
    Text/LteTextAttributes.hpp \
    Text/LteTextLayout.hpp \
    Text/LteTextRenderer.hpp \
    Text/LteUtf.hpp \
    Text/LteWordBreak.hpp \
    VectorGraphic/LteStoredVectorImage.hpp \
    LotteLib.hpp

DISTFILES += \
    ../docs/graphics/CLUSTERED_LIGHTS.md \
    ../docs/graphics/CULLING.md \
    ../docs/graphics/FRAME_GRAPH.md \
    ../docs/text/MML_CSS.md \
    ../docs/text/index.md \
    Lotte.pri \
    README.md \
    Text/MML.md

# ---------------------------------------------------------------------------
# Offline shaders (`offline-shaders-experiment`)
#
# `ShaderGen` compiles `Shaders/shaders.manifest` with dxc (HLSL) or naga (WGSL,
# from PATH), validates and optimizes every module, and writes `LotteShaders.cpp` and
# `LotteShaders.hpp` into this build directory. This library then links the
# generated arrays, so a shipped Lotte needs no shader file and no compiler.
#
# The rule lives here rather than in Project.pro because the generated file is a
# source of *this* library; `Lotte.depends = ShaderGen ...` in Project.pro is what
# guarantees the tool exists before this project builds.
#
# The stamp is the generated file itself, so editing a `.hlsl` file, the manifest or
# the tool regenerates it, while an unchanged tree does not run dxc again.
# ---------------------------------------------------------------------------
SHADERGEN = $$clean_path($$OUT_PWD/../ShaderGen/ShaderGen)
win32: SHADERGEN = $$SHADERGEN.exe
# A `wgsl` entry in the manifest is compiled with the `naga` found on PATH: the tree
# vendors no compiler any more. `NAGA=/path/to/naga` on the qmake command line
# overrides it; without one, an HLSL-only manifest still builds (that is Lotte's own).
NAGA_CLI = naga
!isEmpty(NAGA): NAGA_CLI = $$NAGA
SHADER_STAMP = $$OUT_PWD/LotteShaders.cpp

shadergen.target = $$SHADER_STAMP
shadergen.commands = $$shell_quote($$SHADERGEN) \
    $$shell_quote($$PWD/Shaders/shaders.manifest) $$shell_quote($$OUT_PWD) \
    --naga $$shell_quote($$NAGA_CLI)
shadergen.depends = $$SHADERGEN $$PWD/Shaders/shaders.manifest \
    $$files($$PWD/Shaders/*.hlsl) $$files($$PWD/Shaders/*.wgsl)
QMAKE_EXTRA_TARGETS += shadergen
PRE_TARGETDEPS += $$SHADER_STAMP

SOURCES += $$SHADER_STAMP
# `LteEmbeddedShader.cpp` includes the generated header, so the build directory is
# on the include path of this project only (it is not part of the public API).
INCLUDEPATH += $$OUT_PWD

# --- glTF import: opt-in while the dependency question is open --------------------------
#
# `Asset/LteGltfIO.cpp` imports glTF 2.0 through [fastgltf](https://github.com/spnda/fastgltf),
# and fastgltf is not a self-contained static library: it links `simdjson` and `simdutf`, and
# the installed archive is 10.6 MB. Adopting three link-time dependencies into a graphics
# library is a decision that has been **deferred indefinitely**, so the importer is a switch
# and not a fact of the build:
#
#     qmake Lotte.pro GLTF=1          # then build as usual
#
# Without it, nothing here mentions fastgltf, `simdjson` or `simdutf`, and the library has no
# glTF code in it at all - the header stays, the translation unit does not. The switch exists
# because the importer is finished and tested: turning it on must be one word, not a port.
# `docs/graphics/MATERIALS.md` §6 owns the reasoning and the alternative (our own reader).
!isEmpty(GLTF) {
    SOURCES += Asset/LteGltfIO.cpp
    SOURCES += Asset/LteGltfMesh.cpp
    HEADERS += Asset/LteGltfIO.hpp
    HEADERS += Asset/LteGltfMesh.hpp
    # The CMake install of fastgltf puts the static library in `/usr/local/lib64`;
    # `FASTGLTF_LIBDIR` overrides that on a host which installs it elsewhere.
    !isEmpty(FASTGLTF_LIBDIR): LIBS += -L$$FASTGLTF_LIBDIR
    else: LIBS += -L/usr/local/lib64
    LIBS += -lfastgltf
    # fastgltf's own CMake package requires simdjson >= 5.3 and simdutf >= 9.3, and both are
    # consumed through pkg-config exactly like every other non-Qt dependency in this tree.
    CONFIG += link_pkgconfig
    PKGCONFIG += simdjson simdutf
}

