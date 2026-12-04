# Branches and the salvage from them {#doc_salvage}

`AssetStreamingMkII` (this branch) is a rewrite. Two older trees hold work that is
still worth keeping:

| Tree | Branch | Role |
|---|---|---|
| `/home/legacy/programok/System/GuiTest-legacy` | `master` | The original MhLib monolith: `GL/`, `Renderer/`, `Text/`, `Widget/`, `System/`, `MhLib/`. |
| `/home/legacy/programok/System/GuiTest-legacy2` | `NewBeginning` | A partial rewrite with `GFX/`, `GUI/`, `MhLib/Text/`, `JS/`. |

This file is the decision log for what was carried over. The rule applied
throughout: **salvage concepts, not implementations.** Where an implementation did
not transfer cleanly, the header documents what the replacement must do and why the
old code could not be reused; where only data transferred (tables, DSP kernels), it
was copied verbatim.

## Deliberately not salvaged

| Area | Reason |
|---|---|
| JavaScript runtime (`JS/*`) | Out of scope for the library. |
| Object-oriented OpenGL wrappers (`GL/*`, `GFX/GL/*`, `NativeGfxApi/*`) | Kaldi replaces them with a data-oriented HAL. Backends are deferred. |
| Native GPU API backends (`Kaldi*` implementations) | Deferred; only the Kaldi contract and facade are used. |
| Software renderer (`Renderer/Software/*`) | Superseded; its algorithms are not needed by the GUI/text work. |
| FreeType font pipeline (`Text/Font.cpp` rasterization, `FontRepository`) | Lotte uses preprocessed FontPacker faces (`Lotte/Text/LteFontFace.hpp`) and does not link FreeType. |
| Texture atlas (`MhHardwareAcceleratedFont`) | No atlas exists yet; `Lotte/Text/LteFontAtlas.hpp` records the contract it must satisfy. |
| `System/*` (application/game systems, SDL audio output, FPS counter) | Application layer, not library. |
| Third-party `GUI/sigslot.h` | Replaced by `Elvavena/Util/ElvSignal.hpp` (see below). |

## Salvaged into `Haruka`

| Old source | New location | Notes |
|---|---|---|
| `MhLib/Media/AdvancedAudio/MhAudioEffect.hpp` | `Haruka/FX/HrkAudioEffect.hpp` | `Effect` contract. One virtual call per block; the layout requirement is a query (`getRequiredInterleaving()`) instead of a bare boolean. |
| `MhLib/Media/AdvancedAudio/FX/SampleLevelEffect.*` | `Haruka/FX/HrkSampleLevelEffect.hpp` | Was one **virtual call per sample**; now a template over an inlinable functor. |
| `MhLib/Media/AdvancedAudio/FX/MhClampEffect.*` | `Haruka/FX/HrkClampEffect.hpp` | Algorithm unchanged; the `maximumLevel = 0` division-by-zero default is fixed. |
| `MhLib/Media/AdvancedAudio/FX/MhCrushEffect.*` | `Haruka/FX/HrkCrushEffect.hpp` | Algorithm unchanged; `maxLevel` renamed to `steps` because that is what it is. |
| `MhLib/Media/AdvancedAudio/MhAudioEffectSlot.*` | `Haruka/FX/HrkEffectSlot.hpp` / `.cpp` | Rewritten as a `ProxyPlayable`. `std::deque` → contiguous `std::pmr::vector`; cached layout requirement; cascade dry/wet semantics; no infinite pull loop; both interleaved and planar output. |
| `MhLib/Media/AdvancedAudio/FX/MhConvolver.*` + `fftconvolver::IrBuffer` | `Haruka/FX/HrkConvolver.hpp` / `.cpp` + `HrkImpulseResponse.hpp` | Uses Euphemy's `FFTConvolver` wrapper; the IR type is Haruka's own. Missing IRs now raise instead of dereferencing null. |
| `MhLib/Media/AdvancedAudio/FX/MhImpulseGenerator.*` | `Haruka/FX/HrkImpulseGenerator.hpp` / `.cpp` | Same Blackman-windowed-sinc design; `M_PI` → `std::numbers::pi`; degenerate arguments are rejected instead of producing zero-length kernels. |

## Salvaged into `Lotte/Text`

| Old source | New location | Notes |
|---|---|---|
| `Text/MML.md` | `Lotte/Text/MML.md` | Verbatim specification. |
| `Text/MmlParser.*` (parser and tag tables) | `Lotte/Text/LteMml.hpp` / `.cpp` | Same tag tables and aliases. Stray `>` and `]` are no longer swallowed; unknown references are preserved. |
| `Text/MmlParser.cpp` (`NamedEscapes` table) | `Lotte/Text/LteHtmlEntities.cpp` | 2,124 entries copied verbatim into a `std::map<std::string_view, std::string_view>`. `#x` now means hexadecimal, `#` means decimal. |
| `MhLib/Util/ColourHelper.*` | `Lotte/Text/LteMarkupColour.cpp` | Hex/component/named colour parsing; the 300-entry colour table is replaced by Euphemy's `getStandardColour`. |
| `Text/RichTextProcessor.*` | `Lotte/Text/LteRichText.hpp` / `.cpp` | Same mutators, manipulators and `operator<<` chain. No font repository: runs carry a family name and size. Fixed: every attribute change flushes, `ChangeFont` no longer captures by reference. |
| `Text/RtProcessorStack.*` | `Lotte/Text/LteMarkupStack.hpp` / `.cpp` | The `pop*` depth logic was inverted in the original and is fixed. |
| `Text/Font.cpp` `Font::renderText` / `renderTextBlocks` | `Lotte/Text/LteTextLayout.hpp` / `.cpp` | The layout algorithm (bearings, measured line height, italic shear, decorations) without atlas or draw calls; `y` grows downwards, coordinates are pixels, and the pen sits on the baseline. Glyphs are placed from the *metric* box (`metricWidth`/`metricHeight`/`horiBearing*`), because FontPacker stretches that box onto the square SDF and leaves the raw bitmap fields empty. Kerning is applied per pair (units confirmed against FontPacker: pixels at the face's reference size). |
| `Text/Font.hpp` `TextRenderState`, `TextBlockUtf*` | `Lotte/Text/LteTextLayout.hpp`, `Lotte/Text/LteTextAttributes.hpp` | Cursor state split from per-run attributes; `reciprocalSize` and the per-block `Font*` dropped. |
| `std::wstring_convert`/`codecvt` usage in `RichTextProcessor` | `Lotte/Text/LteUtf.hpp` | Replaced by [utfcpp](https://github.com/nemtrif/utfcpp) (header-only system dependency) plus a sanitizing wrapper: undecodable bytes become U+FFFD instead of throwing. |
| `Renderer/Shared/GuiVertexTypes.hpp`, `GFX/Advanced/*GuiRenderer.hpp` (vertex structs) | `Lotte/Gui/Core/LteGuiVertex.hpp` | Descriptive member names, function-local static Kaldi descriptors (header-only). |
| `GFX/Advanced/MhHardwareAcceleratedFont.*` (concept) | `Lotte/Text/LteFontAtlas.hpp` | Atlas packing and UV mapping documented; `GlyphAtlasMapping` plus `appendGlyphQuads()` are implemented. |

## Salvaged into `Lotte` (graphics)

| Old source | New location | Notes |
|---|---|---|
| `MhLib/Media/GFX/MhMesh.hpp` | `Lotte/GFX/LteMesh.hpp` | `MeshView` (handles + layout + counts + ranges) replaces the abstract mesh classes; `MeshBuilder` owns the buffers and records uploads. |
| `GFX/Advanced/MhHardwareAcceleratedRenderCache.hpp` | `Lotte/Gui/Core/LteGuiRenderCache.hpp` | Four cache variants collapsed into one `GuiGeometryBatch`; owned `Lotte::Buffer` proxies instead of raw handles; explicit `Range` instead of a single `primitiveCount`. |
| `GUI/MhGuiRenderer.hpp`, `GFX/Advanced/MhHardwareAcceleratedGuiRenderer.*` | `Lotte/Gui/Core/LteGuiRenderer.hpp` | Primitive vocabulary and batching policy kept; the implementation is deliberately absent and documented as a gap. `uintptr_t texturePtr` → `GuiTextureBinding`. |
| `MhLib/Media/GFX/MhPipeline.hpp` | *not salvaged* | Too low-level: Kaldi already has `Pipeline`, binding layouts and `OpBind*` opcodes. Recorded as a non-goal instead of adding a wrapper that would duplicate the HAL. |
| `Renderer/Shared/GuiRenderer.hpp` (`GuiTest-legacy`) | *not salvaged* | Cruder than its `NewBeginning` equivalent, which is itself only partly reusable. |
| `/home/metalhead33/MEGA/…/Buzhum/Unreal/light.cpp` | `Lotte/GFX/LteLightClusters.hpp` / `.cpp`, `UnitTests/shaders/light_cluster.comp.wgsl`, `docs/graphics/CLUSTERED_LIGHTS.md` | The clustered forward-light assignment: a per-light AABB projected into the cluster grid, a half-open per-axis range, and an append per covered cell. The CPU pass is the reference and is tested (`[lotte][clusters]`); the GPU pass is a WGSL compute shader compiled offline by the same `naga` asset pipeline the other test shaders use. Fixed: clip-space depth needed a convention, the inclusive end index lost a cell, capacity overflow overwrote a light (now counted), and a volume crossing the eye plane vanished (now the whole grid). |

## Salvaged into `Elvavena`

| Old source | New location | Notes |
|---|---|---|
| `GUI/sigslot.h` (third-party) | `Elvavena/Util/ElvSignal.hpp` | `Signal<Args...>`, `Connection`, `ScopedConnection`. Same two ideas (fan-out plus lifetime-scoped connections) without the third-party header; emission walks a snapshot, so a slot may disconnect during emission. |
| `MhLib/Util/MhUUID.{hpp,cpp}` | `Elvavena/Util/ElvUuid.hpp` / `.cpp` | `Uuid`: 16 bytes, canonical text form, the legacy time+random layouts and stream operators. `charToHex` returned 0 for any non-hex character, so `"zzzz…"` parsed as the nil UUID; parsing is now `tryParse` (optional) and `fromString` (throws), with the hyphen positions checked. The nil tail of a short buffer is zero-padded instead of left uninitialised. The string form is **not** RFC 4122 (no version nibble), because the legacy layout never stamped one. |
| `MhLib/Util/MhSnowflake.hpp` | `Elvavena/Util/ElvSnowflake.hpp` | Same 41/5/5/12 layout and the same steady-clock base. The epoch is a template parameter with a `static_assert` instead of a silently wrong constant, `constexpr` field decoders (`epochMillisOf`, `workerIdOf`, `datacenterIdOf`, `sequenceOf`) were added, and a backwards clock jump waits instead of reusing a timestamp. `(datacenter, worker)` must still differ per process; `init` validates the range. |
| `MhLib/Util/MhRNG.{hpp,cpp}` | `Elvavena/Util/ElvRng.hpp` / `.cpp` | The legacy word recurrence, bit for bit, but the type now models the standard engine vocabulary (`result_type`, static `min`/`max`, `operator()`), so it drives `std::uniform_int_distribution`, `std::shuffle` and every Euphemy generator that used to name `std::mt19937`. The unused `RandomNumberGenerator` trait became two concepts (`UniformRandomEngine`, `SeededRandomEngine`). `generate(0)` and an inverted range return instead of dividing by zero; the weird `operator<<` on `std::deque` is gone. |
| `MhLib/Util/MhFixedStack.hpp` | `Elvavena/Util/ElvFixedStack.hpp` | `FixedStack<T, Capacity>` for frame stacks in recursive traversals. `push()` now **returns the frame** (the reason to use it: a `std::vector` reallocates and therefore invalidates the references a scene-graph walk hands out), `emplace` builds a frame in place, `pushScope()` is an RAII pop, and overflow throws instead of writing past the array. |

## Shared primitives pulled back into `Elvavena`

A later pass asked a different question from the salvage tables above: not "what was carried
over" but "what is implemented twice". The rule applied is the same one the tree already
uses for the allocators and the checksums - if two modules need the same primitive, it lives
in `Elvavena` and the callers include it instead of carrying a copy.

| Duplicate found | Where it was | Where it lives now |
|---|---|---|
| `lerp` | `Euphemy/Util/EuphNoise.cpp`, `Lotte/Procedural/LteGuiMaterials.cpp`, `Lotte/Procedural/LteSurfaceCanvas.cpp` | `Elv::Util::lerp` in `ElvInterpolation.hpp`; the call sites are `using` declarations, so there is no second formula |
| Bilinear corner weights and field sampling | `EuphNoise`'s `bilinearAverage`, `GuiField::sample` in `LteGuiMaterials.cpp`, the bilinear kernel of `Euphemy/Media/Image/EuphImage.hpp` | `Elv::Util::blerp`, `BilinearWeights` and the clamped `bilinearSample` grid sampler |
| Trilinear interpolation | Nowhere - and two volume-shaped call sites were about to grow one | `Elv::Util::tlerp`, `TrilinearWeights`, `trilinearSample` |
| `clamp01` | `Lotte/Gui/Controls/LteSlider.cpp`, `LteGuiMaterials.cpp`, `LteSurfaceCanvas.cpp` | `Elv::Util::clamp01` in `ElvMathUtil.hpp` |
| `value * 255 + 0.5` packing and `/ 255` unpacking | `LteThemeCss.cpp`, `LteGuiAtlas.cpp`, `LteCssStyle.cpp`, `LteMarkupColour.cpp`, `LteMarkupStack.cpp`, `LteRichText.cpp`, `LteCursor.cpp` | `Elv::Util::toUnorm8` / `fromUnorm8`, which also fixed the truncating variants |
| Hermite smoothstep | `EuphNoise.cpp` | `Elv::Util::smoothStep`; `Euph::Util::Noise::smoothStep` forwards to it, so the materials keep their API |

Deliberately left alone:

- `Lotte/Text/LteFontFace.hpp`'s `FixedPoint26_6` is the FontPacker *format* constant, not a
  fixed-point math type. Expressing it through `ElvFixedPoint.hpp` would make a wire format
  depend on a template's rounding rules, which is the opposite of what a format wants.
- `Sandbox/ThemeDemo.cpp` and the JS bridge still carry their own one-line colour clamps. The
  Sandbox is the playground (its own README says so) and is not part of the gate; rewriting it
  would blur the line between "example" and "library".
- `ElvFixedPointMath.hpp` and `ElvEdgeFunction.hpp` gained no new caller: `EuphImage` already
  used the edge function, and nothing in the tree does fixed-point *math*, so nothing was
  moved merely for symmetry.

## Consequences worth remembering

- Haruka now links Euphemy and Elvavena (`Haruka.pro`), because it exposes Euphemy's
  resampler, sound-file and convolution wrappers. `Project.pro` mirrors that in
  `Haruka.depends`.
- `Sandbox` links Haruka and exercises the new code paths: `testAudioEffects`,
  `testTextPipeline`, `testSignals` and `testGeometryBatches`.
- Anything marked `@warning` in a header is a contract without a backend: the Kaldi
  draw paths in `LteMesh.hpp` and `LteGuiRenderCache.hpp` are recorded but cannot be
  validated until a backend exists.

## References

- [`index.md`](index.md) — the documentation tree this note is a child of.
- \ref mod_elvavena, \ref mod_euphemy, \ref mod_haruka and \ref mod_lotte — the module
  pages that record the current state of each salvaged concept.
- \ref doc_mml — the MML specification, which was carried over verbatim.
- Git history of the `AssetStreamingMkII` branch — the commits that performed each
  salvage, which is where the per-file detail lives.

