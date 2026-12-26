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

# --- text shaping and segmentation ------------------------------------------------------
#
# HarfBuzz (`media-libs/harfbuzz`) shapes text from the OpenType tables stored in
# a version 4+ `WODF` face (`LteFontFace.hpp` / `LteShaping.hpp`). libunibreak
# (`dev-libs/libunibreak`) supplies the UAX#29 word and UAX#14 line break
# opportunities (`LteWordBreak.hpp`, `LteTextLayout.hpp`). SheenBidi is vendored
# in `extern/SheenBidi` and compiled into the library by its `.pri`: it performs
# the UAX#9 bidirectional analysis behind `LteBidi.hpp`.
# `docs/text/FONT_SHAPING.md` owns the design and the dependency list.
CONFIG += link_pkgconfig
PKGCONFIG += harfbuzz libunibreak
include($$PWD/../../extern/sheenbidi.pri)


# CSS support for MML is optional. libcss (NetSurf) is a C library needed by one
# module only, and `Text/LteCssStyle.cpp` compiles to nothing without the define,
# so the library keeps building on hosts that do not have it installed. The vendored
# checkout under extern/netsurf is preferred over the host's copy; see the .pri.
include($$PWD/../../extern/netsurf/netsurf.pri)


SOURCES += \
    Asset/LteAnimationMetadata.cpp \
    Asset/LteClipFormat.cpp \
    Asset/LteModelFormat.cpp \
    Asset/LteMorphFormat.cpp \
    Asset/LteRecordFormat.cpp \
    Asset/LteSkeletonFormat.cpp \
    Asset/LteSkinFormat.cpp \
    Asset/LteVisemeFormat.cpp \
    Asset/LteVisemeMap.cpp \
    Scene/LteSceneNode.cpp \
    Scene/LteSceneTraversal.cpp \
    Scene/LteScenePicking.cpp \
    Scene/LteSceneAnimation.cpp \
    Scene/LteSceneRender.cpp \
    Scene/LteScenePaging.cpp \
    Scene/LteSceneStreaming.cpp \
    Scene/LteSceneTerrain.cpp \
    Scene/LteSceneParticles.cpp \
    Scene/LteSceneManipulator.cpp \
    Scene/LteSceneVolume.cpp \
    Scene/LteSceneSkin.cpp \
    Scene/LteScenePose.cpp \
    Scene/LteSceneVisibility.cpp \
    GFX/LteMorphUpload.cpp \
    GFX/LteDecalMeshPass.cpp \
    GFX/LteDebugDraw.cpp \
    GFX/LtePortalConsumer.cpp \
    GFX/LteTessellationPass.cpp \
    GFX/LteHiZTrace.cpp \
    GFX/LteDepthHierarchy.cpp \
    GFX/LteOccluderPass.cpp \
    GFX/LteDeferredDetail.cpp \
    GFX/LteDeferredPass.cpp \
    Gui/Controls/LteAssetPicker.cpp \
    Material/LteLegacyOracle.cpp \
    Gui/Core/LtePropertyModel.cpp \
    Gui/Core/LtePropertyTransaction.cpp \
    Gui/Controls/LtePropertyGrid.cpp \
    Asset/LteGpuAssetStreamer.cpp \
    Conf/LteBackendConfig.cpp \
    GFX/LteClipSpaceConventions.cpp \
    GFX/LteKaldiContext.cpp \
    GFX/LteOcclusion.cpp \
    GFX/LteLightClusters.cpp \
    GFX/LteClusterPass.cpp \
    GFX/LteSsao.cpp \
    GFX/LteSkybox.cpp \
    GFX/LteIblPrefilter.cpp \
    GFX/LteTransmission.cpp \
    GFX/LteInstancing.cpp \
    GFX/LtePipeline.cpp \
    GFX/LtePipelineCache.cpp \
    GFX/LteResourceFactory.cpp \
    GFX/LteMeshData.cpp \
    GFX/LteMorphTarget.cpp \
    GFX/LteShadowMap.cpp \
    GFX/LteShadowCascades.cpp \
    GFX/LtePostChain.cpp \
    GFX/LteReflection.cpp \
    GFX/LteFroxelFog.cpp \
    GFX/LteVolume.cpp \
    GFX/LteTaa.cpp \
    GFX/LteBlur.cpp \
    GFX/LteDualKawase.cpp \
    GFX/LteWboitPass.cpp \
    GFX/LteOutlinePass.cpp \
    GFX/LteDofPass.cpp \
    GFX/LteBokehDof.cpp \
    GFX/LteAutoExposure.cpp \
    GFX/LteShellPass.cpp \
    GFX/LteGrass.cpp \
    GFX/LteWaterPass.cpp \
    GFX/LteMotionBlurPass.cpp \
    GFX/LteParticles.cpp \
    GFX/LteGpuCulling.cpp \
    GFX/LteOcean.cpp \
    GFX/LteProbeUpdate.cpp \
    GFX/LteRadianceCascades.cpp \
    GFX/LteDecals.cpp \
    GFX/LteBezier.cpp \
    GFX/LteLensFlare.cpp \
    GFX/LteGodRays.cpp \
    GFX/LteFlares.cpp \
    GFX/LteWorldData.cpp \
    GFX/LteWorldDataFormat.cpp \
    GFX/LteLod.cpp \
    Procedural/LteMaterialGpu.cpp \
    Procedural/LteIconGpu.cpp \
    Procedural/LteIconGpuRenderer.cpp \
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
    GFX/LteFrameGraphExecutor.cpp \
    GFX/LteImageDecode.cpp \
    GFX/LteWriteableTexture2D.cpp \
    Gui/Core/LteControlPaint.cpp \
    Gui/Core/LteCursor.cpp \
    Gui/Core/LteFocusRouter.cpp \
    Gui/Core/LteGuiRenderable.cpp \
    Gui/Core/LteGuiLayoutFormat.cpp \
    Gui/Core/LteGuiRootNode.cpp \
    Gui/Core/LteTexturedWidget.cpp \
    Gui/Core/LteWidget.cpp \
    Gui/Controls/LteTextureView.cpp \
    Gui/Core/LteKaldiGuiRenderer.cpp \
    Gui/Core/LteThemeDefinition.cpp \
    Gui/Core/LteThemeRecipe.cpp \
    Gui/Controls/LteSlider.cpp \
    Gui/Controls/LteAbstractSlider.cpp \
    Gui/Core/LteDpiScale.cpp \
    Gui/Core/LteThemeContrast.cpp \
    Gui/Core/LteThemeColorScheme.cpp \
    Gui/Core/LteTween.cpp \
    Gui/Core/LteUiSound.cpp \
    Gui/Core/LteValidation.cpp \
    Gui/Core/LteDataObject.cpp \
    Gui/Core/LteDragDrop.cpp \
    Gui/Core/LteUiDispatcher.cpp \
    Gui/Core/LteTimer.cpp \
    Gui/Core/LteApplicationContext.cpp \
    Gui/Core/LteMessageFilter.cpp \
    Gui/Core/LteFormHost.cpp \
    Gui/Core/LteGuiViewport.cpp \
    Gui/Core/LteHudLayout.cpp \
    Gui/Core/LteScreenStack.cpp \
    Gui/Core/LteWindowDesktop.cpp \
    Gui/Core/LteInputPrompts.cpp \
    Gui/Core/LteWorldHud.cpp \
    Gui/Core/LteThemeCss.cpp \
    Gui/Controls/LteLabel.cpp \
    Gui/Controls/LteLabelAnimation.cpp \
    Gui/Controls/LteWidgetAnimation.cpp \
    Gui/Controls/LteWindowFrame.cpp \
    Gui/Controls/LteItemSlot.cpp \
    Gui/Controls/LteRadialMenu.cpp \
    Gui/Controls/LteCompassStrip.cpp \
    Gui/Controls/LteTacticalMap.cpp \
    Gui/Controls/LteResourceBar.cpp \
    Gui/Controls/LteModelPreview.cpp \
    Gui/Controls/LteDialogueView.cpp \
    Gui/Controls/LteGameOptions.cpp \
    Gui/Controls/LteNodeGraphCanvas.cpp \
    Gui/Controls/LteButton.cpp \
    Gui/Controls/LteCheckBox.cpp \
    Gui/Controls/LteScrollBar.cpp \
    Gui/Controls/LteScrollArea.cpp \
    Gui/Controls/LteSplitter.cpp \
    Gui/Controls/LteToolTip.cpp \
    Gui/Controls/LteTreeView.cpp \
    Gui/Controls/LteTreeModelAdapter.cpp \
    Gui/Core/LteDockPanel.cpp \
    Gui/Core/LteAnchorPanel.cpp \
    Gui/Core/LteLayoutPanel.cpp \
    Gui/Core/LteLayoutPass.cpp \
    Gui/Core/LteLayoutTransaction.cpp \
    Gui/Core/LteFlowLayout.cpp \
    Gui/Core/LteTableLayout.cpp \
    Gui/Core/LteTextMeasureCache.cpp \
    Gui/Controls/LteDial.cpp \
    Gui/Controls/LteTabber.cpp \
    Gui/Controls/LteDialog.cpp \
    Gui/Controls/LteComboBox.cpp \
    Gui/Controls/LteAutoComplete.cpp \
    Gui/Controls/LteErrorProvider.cpp \
    Gui/Controls/LteFormValidator.cpp \
    Gui/Controls/LteListBox.cpp \
    Gui/Models/LteItemModel.cpp \
    Gui/Models/LteProxyModel.cpp \
    Gui/Controls/LteListView.cpp \
    Gui/Controls/LteGrid.cpp \
    Gui/Access/LteAccessible.cpp \
    Gui/Controls/LteMenu.cpp \
    Gui/Controls/LteMenuMergeCoordinator.cpp \
    Gui/Controls/LteMenuCommandRouter.cpp \
    Gui/Controls/LteCheckedListBox.cpp \
    Gui/Models/LteBinding.cpp \
    Gui/Models/LteSelectionModel.cpp \
    Gui/Models/LteSelectionScope.cpp \
    Gui/Models/LteHierarchicalSelection.cpp \
    Gui/Core/LteSkinDraw.cpp \
    Gui/Controls/LtePopupHost.cpp \
    Gui/Controls/LteProgressBar.cpp \
    Gui/Controls/LteLoadingScreen.cpp \
    Gui/Controls/LteGroupBox.cpp \
    Gui/Controls/LteTextArea.cpp \
    Gui/Controls/LteTextInput.cpp \
    Gui/Controls/LteSpinBox.cpp \
    Material/LteAtmosphere.cpp \
    Material/LteEnvironment.cpp \
    Material/LteProbeGrid.cpp \
    Material/LteLtc.cpp \
    Material/LteMaterialModel.cpp \
    Material/LteSurfaceScript.cpp \
    Procedural/LteGuiAtlas.cpp \
    Procedural/LteGuiMaterials.cpp \
    Procedural/LteIconGlyphs.cpp \
    Procedural/LteIconRenderer.cpp \
    Procedural/LteIconSdf.cpp \
    Procedural/LteAtlasAllocator.cpp \
    Procedural/LteRectPacking.cpp \
    Procedural/LteShelfPack.cpp \
    Procedural/LteSurfaceCanvas.cpp \
    Text/LteBidi.cpp \
    Text/LteCssStyle.cpp \
    Text/LteFontFace.cpp \
    Text/LteRichDocument.cpp \
    Text/LteShaping.cpp \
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
    Asset/LteAnimationMetadata.hpp \
    Asset/LteClipFormat.hpp \
    Asset/LteModelFormat.hpp \
    Asset/LteMorphFormat.hpp \
    Asset/LteRecordFormat.hpp \
    Asset/LteSkeletonFormat.hpp \
    Asset/LteSkinFormat.hpp \
    Asset/LteVisemeFormat.hpp \
    Asset/LteVisemeMap.hpp \
    Scene/LteSceneTypes.hpp \
    Scene/LteScenePhysics.hpp \
    Scene/LteSceneResource.hpp \
    Scene/LteSceneNode.hpp \
    Scene/LteSceneTraversal.hpp \
    Scene/LteScenePicking.hpp \
    Scene/LteSceneAnimation.hpp \
    Scene/LteSceneRender.hpp \
    Scene/LteScenePaging.hpp \
    Scene/LteSceneStreaming.hpp \
    Scene/LteSceneTerrain.hpp \
    Scene/LteSceneParticles.hpp \
    Scene/LteSceneManipulator.hpp \
    Scene/LteSceneVolume.hpp \
    Scene/LteSceneSkin.hpp \
    Scene/LteScenePose.hpp \
    Scene/LteSceneVisibility.hpp \
    GFX/LteMorphUpload.hpp \
    GFX/LteDecalMeshPass.hpp \
    GFX/LteDebugDraw.hpp \
    GFX/LtePortalConsumer.hpp \
    GFX/LteTessellationPass.hpp \
    GFX/LteHiZTrace.hpp \
    GFX/LteDepthHierarchy.hpp \
    GFX/LteOccluderPass.hpp \
    GFX/LteDeferredDetail.hpp \
    GFX/LteDeferredPass.hpp \
    Gui/Controls/LteAssetPicker.hpp \
    Material/LteLegacyOracle.hpp \
    Gui/Core/LteLabelEdit.hpp \
    Gui/Core/LtePropertyModel.hpp \
    Gui/Core/LtePropertyTransaction.hpp \
    Gui/Controls/LtePropertyGrid.hpp \
    Asset/LteGpuAssetStreamer.hpp \
    Conf/LteBackendConfig.hpp \
    GFX/LteClipSpaceConventions.hpp \
    GFX/LteImageConvert.hpp \
    GFX/LteKaldiContext.hpp \
    GFX/LteLightClusters.hpp \
    GFX/LteClusterPass.hpp \
    GFX/LteSsao.hpp \
    GFX/LteSkybox.hpp \
    GFX/LteIblPrefilter.hpp \
    GFX/LteTransmission.hpp \
    GFX/LteMesh.hpp \
    GFX/LteMeshData.hpp \
    GFX/LteMorphTarget.hpp \
    GFX/LteShadowMap.hpp \
    GFX/LteShadowStability.hpp \
    GFX/LteShadowCascades.hpp \
    GFX/LteScreenSpace.hpp \
    GFX/LteInstancing.hpp \
    GFX/LteMeshFormat.hpp \
    GFX/LtePingPong.hpp \
    GFX/LteColorGrading.hpp \
    GFX/LtePostChain.hpp \
    GFX/LteReflection.hpp \
    GFX/LteFroxelFog.hpp \
    GFX/LteVolume.hpp \
    GFX/LteTaa.hpp \
    GFX/LteBlur.hpp \
    GFX/LteDualKawase.hpp \
    GFX/LteWboitPass.hpp \
    GFX/LteOutlinePass.hpp \
    GFX/LteDofPass.hpp \
    GFX/LteBokehDof.hpp \
    GFX/LteAutoExposure.hpp \
    GFX/LteShellPass.hpp \
    GFX/LteGrass.hpp \
    GFX/LteWaterPass.hpp \
    GFX/LteMotionBlurPass.hpp \
    GFX/LteParticles.hpp \
    GFX/LteLod.hpp \
    GFX/LteGpuCulling.hpp \
    GFX/LteOcean.hpp \
    GFX/LteProbeUpdate.hpp \
    GFX/LteRadianceCascades.hpp \
    GFX/LteDecals.hpp \
    GFX/LteBezier.hpp \
    GFX/LteLensFlare.hpp \
    GFX/LteGodRays.hpp \
    GFX/LteFlares.hpp \
    GFX/LteWorldData.hpp \
    GFX/LteWorldDataFormat.hpp \
    Procedural/LteMaterialGpu.hpp \
    Procedural/LteIconGpu.hpp \
    Procedural/LteIconGpuRenderer.hpp \
    GFX/LteRenderTarget.hpp \
    GFX/LteRenderSurface.hpp \
    GFX/LteCamera.hpp \
    GFX/LteForwardPass.hpp \
    GFX/LteMeshUpload.hpp \
    GFX/LteSkinPalette.hpp \
    GFX/LteVertexFormat.hpp \
    GFX/LteOcclusion.hpp \
    GFX/LtePipeline.hpp \
    GFX/LtePipelineCache.hpp \
    GFX/LteRenderStateCache.hpp \
    GFX/LteResourceFactory.hpp \
    GFX/LteEmbeddedShader.hpp \
    GFX/LteFrameGraph.hpp \
    GFX/LteFrameGraphExecutor.hpp \
    GFX/LteImageDecode.hpp \
    GFX/LteWriteableTexture2D.hpp \
    Gui/Core/LteControlPaint.hpp \
    Gui/Core/LteCursor.hpp \
    Gui/Core/LteGuiRenderable.hpp \
    Gui/Core/LteGuiLayoutFormat.hpp \
    Gui/Core/LteGuiRootNode.hpp \
    Gui/Core/LteDpiScale.hpp \
    Gui/Access/LteAccessible.hpp \
    Gui/Core/LteThemeContrast.hpp \
    Gui/Core/LteThemeColorScheme.hpp \
    Gui/Core/LteValidation.hpp \
    Gui/Core/LteDataObject.hpp \
    Gui/Core/LteDragDrop.hpp \
    Gui/Core/LteUiDispatcher.hpp \
    Gui/Core/LteTimer.hpp \
    Gui/Core/LteApplicationContext.hpp \
    Gui/Core/LteMessageFilter.hpp \
    Gui/Core/LteFormHost.hpp \
    Gui/Core/LteTexturedWidget.hpp \
    Gui/Core/LteTheme.hpp \
    Gui/Core/LteWidget.hpp \
    Gui/Core/LteGuiRenderCache.hpp \
    Gui/Core/LteGuiRenderer.hpp \
    Gui/Core/LteGuiTransform.hpp \
    Gui/Core/LteTween.hpp \
    Gui/Core/LteUiSound.hpp \
    Gui/Controls/LteTextureView.hpp \
    Gui/Core/LteGuiVertex.hpp \
    Gui/Core/LteKaldiGuiRenderer.hpp \
    Gui/Core/LteThemeDefinition.hpp \
    Gui/Core/LteThemeRecipe.hpp \
    Gui/Controls/LteSlider.hpp \
    Gui/Controls/LteAbstractSlider.hpp \
    Gui/Core/LteGuiViewport.hpp \
    Gui/Core/LteHudLayout.hpp \
    Gui/Core/LteScreenStack.hpp \
    Gui/Core/LteWindowDesktop.hpp \
    Gui/Core/LteInputPrompts.hpp \
    Gui/Core/LteWorldHud.hpp \
    Gui/Core/LteThemeCss.hpp \
    Gui/Core/LteKeyEvent.hpp \
    Gui/Controls/LteLabel.hpp \
    Gui/Controls/LteLabelAnimation.hpp \
    Gui/Controls/LteWidgetAnimation.hpp \
    Gui/Controls/LteWindowFrame.hpp \
    Gui/Controls/LteItemSlot.hpp \
    Gui/Controls/LteRadialMenu.hpp \
    Gui/Controls/LteCompassStrip.hpp \
    Gui/Controls/LteTacticalMap.hpp \
    Gui/Controls/LteResourceBar.hpp \
    Gui/Controls/LteModelPreview.hpp \
    Gui/Controls/LteDialogueView.hpp \
    Gui/Controls/LteGameOptions.hpp \
    Gui/Controls/LteNodeGraphCanvas.hpp \
    Gui/Controls/LteButton.hpp \
    Gui/Controls/LteCheckBox.hpp \
    Gui/Core/LteRangeValue.hpp \
    Gui/Controls/LteScrollBar.hpp \
    Gui/Controls/LteScrollArea.hpp \
    Gui/Controls/LteSplitter.hpp \
    Gui/Controls/LteToolTip.hpp \
    Gui/Controls/LteTreeView.hpp \
    Gui/Controls/LteTreeModelAdapter.hpp \
    Gui/Core/LteDockPanel.hpp \
    Gui/Core/LteAnchorPanel.hpp \
    Gui/Core/LteLayoutPanel.hpp \
    Gui/Core/LteLayoutPass.hpp \
    Gui/Core/LteLayoutTransaction.hpp \
    Gui/Core/LteFlowLayout.hpp \
    Gui/Core/LteTableLayout.hpp \
    Gui/Core/LteTextMeasureCache.hpp \
    Gui/Controls/LteTabber.hpp \
    Gui/Controls/LteDialog.hpp \
    Gui/Controls/LteComboBox.hpp \
    Gui/Controls/LteAutoComplete.hpp \
    Gui/Controls/LteErrorProvider.hpp \
    Gui/Controls/LteFormValidator.hpp \
    Gui/Core/LteFocusRouter.hpp \
    Gui/Controls/LteListBox.hpp \
    Gui/Controls/LteListView.hpp \
    Gui/Controls/LteGrid.hpp \
    Gui/Controls/LteMenu.hpp \
    Gui/Controls/LteMenuMergeCoordinator.hpp \
    Gui/Controls/LteMenuCommandRouter.hpp \
    Gui/Controls/LteCheckState.hpp \
    Gui/Controls/LteCheckedListBox.hpp \
    Gui/Models/LteBinding.hpp \
    Gui/Models/LteItemModel.hpp \
    Gui/Models/LteProxyModel.hpp \
    Gui/Models/LteSelectionModel.hpp \
    Gui/Models/LteSelectionScope.hpp \
    Gui/Models/LteHierarchicalSelection.hpp \
    Gui/Core/LteSkinDraw.hpp \
    Gui/Controls/LtePopupHost.hpp \
    Gui/Controls/LteDial.hpp \
    Gui/Controls/LteProgressBar.hpp \
    Gui/Controls/LteLoadingScreen.hpp \
    Gui/Controls/LteGroupBox.hpp \
    Gui/Controls/LteTextArea.hpp \
    Gui/Controls/LteTextInput.hpp \
    Gui/Controls/LteSpinBox.hpp \
    Material/LteMaterialModel.hpp \
    Material/LteShading.hpp \
    Material/LteMaterialSurface.hpp \
    Material/LteShell.hpp \
    Material/LteWater.hpp \
    Material/LteTransmission.hpp \
    Material/LteLighting.hpp \
    Material/LteLtc.hpp \
    Material/LteAtmosphere.hpp \
    Material/LteDetail.hpp \
    Material/LteEnvironment.hpp \
    Material/LteProbeGrid.hpp \
    Material/LteTransparency.hpp \
    Material/LteSurfaceScript.hpp \
    Procedural/LteGuiAtlas.hpp \
    Procedural/LteGuiAtlasParts.hpp \
    Procedural/LteGuiMaterials.hpp \
    Procedural/LteIconGlyphs.hpp \
    Procedural/LteIconRenderer.hpp \
    Procedural/LteIconSdf.hpp \
    Procedural/LteAtlasAllocator.hpp \
    Procedural/LteRectPacking.hpp \
    Procedural/LteSdf.hpp \
    Procedural/LteShelfPack.hpp \
    Procedural/LteSurfaceCanvas.hpp \
    LteKld.hpp \
    Text/LteBidi.hpp \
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
    Text/LteShaping.hpp \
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
    ../docs/text/FONT_SHAPING.md \
    ../docs/text/MML_CSS.md \
    ../docs/text/index.md \
    Lotte.pri \
    README.md \
    Material/LteLtcTableData.inc \
    GFX/LteSmaaTableData.inc \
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
SHADERGEN = $$clean_path($$OUT_PWD/../../Tools/ShaderGen/ShaderGen)
win32: SHADERGEN = $$SHADERGEN.exe
# A `wgsl` entry in the manifest is compiled with the `naga` found on PATH: the tree
# vendors no compiler any more. `NAGA=/path/to/naga` on the qmake command line
# overrides it; without one, an HLSL-only manifest still builds (that is Lotte's own).
NAGA_CLI = naga
!isEmpty(NAGA): NAGA_CLI = $$NAGA
# The stamp is spelled as a bare file name, not `$$OUT_PWD/LotteShaders.cpp`. The recipe runs in
# `$$OUT_PWD`, so the name means the same file - and qmake only rewrites an absolute build-directory
# path to the bare name when the file *already exists* at qmake time. In a clean build directory it
# therefore produced `.../LotteShaders.cpp` as the object's prerequisite but
# `LotteShaders.cpp` as the extra target, and make stopped with "no rule to make target". A plain
# file name is the same in both states, which also keeps the one-target property the comment below
# is about: the object rule, the link rule and the extra target all name `LotteShaders.cpp`.
SHADER_STAMP = LotteShaders.cpp
SHADERGEN_DEBUG_FLAG =
!isEmpty(SHADER_DEBUG):!equals(SHADER_DEBUG, 0) {
    SHADERGEN_DEBUG_FLAG = --debug-info
}

# `shadergen.target` stays the same bare name as @c SHADER_STAMP above, so make sees one target for
# the `SOURCES` entry, the object rule's prerequisite, the link rule and the recipe: a regenerated
# `LotteShaders.cpp` is noticed by both the object and the link, in the same pass. The recipe runs
# in `$$OUT_PWD`, so the relative name is that file.
shadergen.target = LotteShaders.cpp
shadergen.commands = $$shell_quote($$SHADERGEN) \
    $$shell_quote($$PWD/Shaders/shaders.manifest) $$shell_quote($$OUT_PWD) \
    --naga $$shell_quote($$NAGA_CLI) $$SHADERGEN_DEBUG_FLAG
shadergen.depends = $$SHADERGEN $$PWD/Shaders/shaders.manifest \
    $$files($$PWD/Shaders/*.hlsl) $$files($$PWD/Shaders/*.wgsl)
QMAKE_EXTRA_TARGETS += shadergen
PRE_TARGETDEPS += $$SHADER_STAMP

SOURCES += $$SHADER_STAMP
# `LteEmbeddedShader.cpp` includes the generated header, so the build directory is
# on the include path of this project only (it is not part of the public API).
INCLUDEPATH += $$OUT_PWD

# --- importers live in plugins -----------------------------------------------------------
#
# Lotte no longer links glTF or Assimp. The glTF 2.0 importer (`LteGltfIO`,
# `LteGltfMesh`, with its fastgltf/simdjson/simdutf dependencies) is `Plugins/Gltf`,
# and the Assimp bridges (`LteAssimpIO`, `LteAssimpMaterial`, `LteAssimpMesh`) are
# `Plugins/Assimp`. Both converge on the types that stay here - `Gfx::MeshData`,
# `Material::MaterialDescription`, the `Scene` types - which is the contract
# `docs/ASSET_PIPELINE.md` §3 names. `docs/PLUGINS.md` owns the plugin layout.

