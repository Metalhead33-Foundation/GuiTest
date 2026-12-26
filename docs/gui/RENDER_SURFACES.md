# Render surfaces {#doc_gui_render_surfaces}

*How a 3D scene or any other produced image reaches a widget without a paint callback, and
the GUI compositor that places it*

Status: guide - Audience: anyone adding a viewport, a live preview,
a cached icon or a full-screen scene that has to share a frame with the interface. It describes
the producer/presenter seam, the two placements of a surface, and the two rules that keep the
GUI batch intact.

## 1. Producer and presenter are separate

A **render surface** produces one sampleable image. It owns whatever the image needs - a colour
target, an optional depth target, a frame graph, a scene graph, effect passes - and records its
own rendering. `Sandbox::SceneSurface` (implemented by `GltfSceneView`, `BspScene`, and
`DaggerfallScene`) is the 3D scene producer; `Sandbox::IconGpuView` produces cached icon
images, and a future in-world screen can be another.

A **view** presents that image as a GUI leaf. `Lotte::Gui::TextureView` is the generic presenter:
it samples a `GuiTextureBinding`, applies a source window, a fit mode, a V flip and a tint, and
submits one `ColouredTexturedQuad`. It does not own a target and does not know whether the image
came from 3D, 2D, an icon atlas or a decoded PNG.

`Sandbox::RenderSurfaceView` is the small bridge between the two. It borrows a
`std::shared_ptr<Gfx::RenderSurface>`, sizes the target to the widget rectangle, and refreshes the
binding after a prepass. It deliberately lives in the Sandbox, not in `Lotte::Gui`: only the
playground should know both sides of that seam.

## 2. Two placements

| Placement | Use | Composition |
|---|---|---|
| **Root surface** | The 3D world fills the screen and the HUD is an overlay. | `SceneView::render()` and a full-window presentation happen before `GuiScene::render()`. There is no `Widget` and no z-index for the world. |
| **Nested surface** | A character preview, a minimap, a camera viewport or a 3D panel inside a 2D screen. | The surface renders to its own target; a `RenderSurfaceView`/`TextureView` is an ordinary GUI leaf at the panel's z-index. |
| **Cached texture** | Inventory icons, impostors and other images that do not animate. | A bake pass writes a texture/atlas once; a `TextureView` presents it. The live surface is not kept. |

The root placement is not "the widget with the smallest z-index". Putting the whole world into the
widget tree would couple it to layout, visibility, clipping, hit-testing and GUI scaling, and it
would still need a separate prepass to keep the render pass out of the GUI batch. The root is a
composition stage; the widget is for a rectangle inside the interface.

The nested placement is the inverse case and is exactly where a widget belongs: the image is one
piece of content, so the outer GUI z-order should decide what covers it.

## 3. The prepass rule

`GuiRenderer` batches. A render pass is a state change, not something that can be inserted between
two batches without consequences. A surface therefore **must not** call its own `render()` from a
widget's `render()`.

The order is:

1. render every visible live surface;
2. restore the default framebuffer and disable depth once, because a render pass leaves its target
   bound and the GUI does not write depth;
3. paint the GUI tree, whose views only sample the images already produced;
4. flush the GUI batch.

`GameSystem` does this explicitly. The root image is presented and flushed before the GUI; nested
views are prepared before `GuiScene::render()`. A cached view skips step 1 when its surface revision
has not changed.

## 4. 2D z-order and 3D depth are different domains

A `TextureView` is a flat image at one GUI z-index. Its surface may have an internal depth buffer,
but that depth does not participate in the outer z-order. Two surfaces cannot share 3D depth
through the GUI; if they belong to one scene, they must render into one surface or one frame graph.
Conversely, the GUI's z-index cannot decide which object inside a surface is visible.

This is a boundary, not a missing feature: a compositor is allowed to treat a finished image as
flat.

## 5. Resolution, HDR and cache

- The target is sized in real pixels from the widget rectangle after the `GuiViewport` mapping.
  A resize can replace the colour-image handle; a presenter must query `presentImage()` again.
- A surface exposes the **final LDR sampleable image**. HDR, bloom, depth of field and grading stay
  inside the surface; the GUI should not sample an intermediate HDR target without resolving it.
- A cached view is driven by the surface revision. Animated content stays live; static icons should
  be baked into a texture or atlas rather than keeping one framebuffer per item.

## 6. What remains deferred

This seam does not expose a JavaScript paint hook and does not add low-level 3D primitives to the
script module. A `TextureView` is a native content presenter; a future script API can expose a
high-level "show this surface/image" view, but the complete 2D primitive set, arbitrary custom
geometry and the 3D scene API remain separate work.

`docs/gui/DELEGATION.md` still applies: a composite has no paint callback. A surface view is a
native primitive, not a `render` hook implemented by a script.

## 7. References

- [`../graphics/RENDERING_ROADMAP.md`](../graphics/RENDERING_ROADMAP.md) - the render passes and
  frame-graph vocabulary a surface uses internally.
- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) - the widget tree, z-order and focus rules a presenter
  follows.
- [`DELEGATION.md`](DELEGATION.md) - why a composite has no paint callback.
- [`../../Lib/Lotte/README.md`](../../Lib/Lotte/README.md) - the module page listing `RenderSurface` and
  `TextureView`.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) - the note-tree policy this page follows.
