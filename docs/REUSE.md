# Reuse before invention {#doc_reuse}

*The rule against a second copy of what the tree already has*

Status: policy note (revision 1 — 2026-12-01). It governs every module: before a container,
a conversion, a geometry helper, a sampler or an interpolation rule is added, this note says
what has to be searched, what has to be written down, and when a new type is legitimately the
right answer. Audience: anyone adding a public type - and every reviewer of such a diff.

A codebase does not rot because it lacks abstractions. It rots because it grows **second
copies** of the ones it had: a byte buffer next to an image type, a hand-written stride next
to a pixel format, a lerp ladder next to an interpolation header. Each copy is locally
reasonable and globally fatal, because from then on every fix has to be applied twice and one
of the two will be missed.

## 1. The rule

**No new type may answer a question the tree already answers, unless the header says why the
existing answer does not apply.**

The rule has two halves and both are binding:

1. **Search before writing.** The search is not "did I see this type before"; it is a defined
   list (§2), and it takes minutes.
2. **Write the finding down, in the header, next to the type.** A `@section <type>_reuse`
   table that names each need, the existing type that serves it, and what would otherwise have
   been reinvented (§4). A reviewer reads that table instead of re-doing the search.

Where the existing type is *almost* right, the answer is to **extend it there** - a new
overload, a new pixel type, a new helper in the module that owns it - not to fork it into the
caller. A fork moves the bug surface into a module that nobody looks at.

## 2. The search, concretely

Before writing a type, look for the **shape**, not the name. The names in this tree are
honest but not predictable, and the useful hit usually has a different name from the one in
the author's head.

| Shape you are about to write | Search for | Where it usually lives |
|---|---|---|
| a container of texels, samples or bytes | `Image2D`, `DecodeTarget`, `Frame`, `Palette`, `WriteableTexture2D` | `Euphemy/Media/Image`, `Lotte/GFX` |
| a pixel format, channel packing, byte↔float conversion | `PixelFormat`, `PixelRGBA`, `PixelGreyscale`, `fromKernel`, `toKernel`, `pixelByteSize` | `EuphPixelFormat.hpp`, `EuphImageType.hpp` |
| a image/volume stride or dimension | `ImageDimensions`, `recalculateStride` | `EuphImage.hpp` |
| interpolation, weights, sampling with edge rules | `blerp`, `tlerp`, `BilinearWeights`, `TrilinearWeights`, `bilinearSample`, `trilinearSample` | `ElvInterpolation.hpp` |
| iteration over a grid or a volume | `over_2d_span`, `over_2d_span_mut`, `over_2d_spans` | `ElvSpanHelpers.hpp` |
| a bounding volume, a ray test, a frustum | `Aabb`, `Sphere`, `Frustum`, `classify`, `cullByFrustum` | `ElvBounds.hpp`, `ElvFrustum.hpp` |
| a UUID, a random source, a fixed stack, an arena | `ElvUuid`, `ElvRng`, `ElvFixedStack` | `Elvavena/Util` |
| noise, fBm, a waveform | `EuphNoise`, `Waveform` | `Euphemy/Util`, `Lotte/Procedural` |
| a Kaldi capability, format or enum | `HalCapabilities`, `TextureFormat`, `KaldiOperation.hpp` | `Kaldi` |

Two cheap and reliable moves: the module `README.md` table (it lists every header and what it
contains), and a `grep` for the *verb* you are implementing (`allocate`, `convert`, `sample`,
`stride`, `clamp`) rather than the noun you are introducing.

## 3. When a new type is right

Four cases justify one, and each of them is an argument the header has to make, not a feeling:

1. **Different ownership or lifetime.** A non-owning view (`std::span`, a `ImageView`) next to
   an owning container is not duplication; it is the same data with a different contract.
2. **Layering.** `Elvavena` cannot depend on `Euphemy`, and `Kaldi` cannot depend on `Lotte`.
   If the type you need lives on the wrong side of a dependency edge, a local one is correct -
   and the header says so, so that the day the edge disappears the duplicate is deleted.
3. **A strictly narrower contract.** When the general type's invariants are *wrong* for your
   case (it allows states your algorithm cannot handle), wrapping it narrowly is better than
   adding preconditions to the general one.
4. **A layout the general type cannot express**, with a measurement or a documented reason -
   structure-of-arrays versus array-of-structures, a hot loop that needs contiguous payloads.
   "It felt faster" is not case four.

Everything else is case zero: a second copy.

## 4. What the header has to contain

```text
 * @section <type>_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | <what you needed> | <the type that serves it> | <the thing you did not write> |
 *
 * <one sentence: extend the existing type here, or the argued exception from §3>
```

`Euphemy/Media/Image/EuphClut.hpp` is the worked example, and the incident that produced this
note is in §5. A header without the table is not necessarily wrong; a header that *needed* one
and does not have it is the failure this note exists to stop.

## 5. The incidents, written down so they are not repeated

### 5.1 The colour LUT (fixed)

The colour-LUT type (`EuphClut`) was first written as a self-contained class: a
`std::pmr::vector<std::byte>`, a `kVoxelBytes = 4` constant, a `value * 255 + 0.5` conversion,
a `std::byte*` + width + height atlas parameter, and an eight-term lerp ladder for the
trilinear sample.

Every one of those already had an owner in the same directory or one header deeper:

| Written | Already existed |
|---|---|
| `std::pmr::vector<std::byte>` with `* 4` indexing | `std::pmr::vector<PixelRGBA_U8>` |
| `value * 255 + 0.5` / `/ 255` | `PixelRGBA_U8::fromKernel` / `toKernel` |
| `std::byte*` + width + height | `Image2D<PixelRGBA_U8>` + `ImageDimensions` |
| the lerp ladder | `Elv::Util::TrilinearWeights<float>` |

The duplicates were not merely redundant, they were *worse*: the hand-rolled encoder ignored
the dithering path the pixel type already had, the raw-pointer atlas lost the row stride, and
the ladder hard-coded one interpolation order instead of using the one the image sampler uses
for its bilinear case. All four were replaced.

### 5.2 The Lotte GUI/procedural image path (fixed)

The same question was then asked of `Lotte/Procedural` and `Lotte/GFX`, and the answer is
mixed - which is exactly why the audit is written down instead of assumed.

**What already follows the rule:** the procedural recipes use `Euph::Util::Noise`
(`latticeGradientFbm2D`, `smoothStep`) rather than their own noise, the atlas blit uses
`Elv::Util::fromUnorm8`/`toUnorm8`, and the export path produces a real
`Euph::Media::Image::DecodeTarget`. No second hash, no second fBm, no second colour type.

**What does not:**

| Lotte | Already exists | Cost of the duplicate |
|---|---|---|
| `Gfx::Rgba8Image` (`std::vector<std::uint8_t>` + `width`/`height` + `* 4` indexing) | `Euph::Media::Image::Image2D<PixelRGBA_U8>` | a fourth "image" type in the tree; every byte index is hand-multiplied and every consumer re-derives the stride |
| `Gfx::toRgba8(DecodeTarget)` living in `Lotte/GFX/LteImageConvert.hpp` | nothing yet in Euphemy - so this is a **new converter in the wrong module**, not a duplicate | a pure image-format concern owned by the renderer, which then grows format knowledge it should not have |
| `Procedural::toDecodeTarget(Rgba8Image)` | `Euph::Media::Image::fromImageToDecodeTarget(Image2D<...>)` | a second image-to-decode-target bridge |
| the canvas' private `toByte(value)` | `Elv::Util::toUnorm8`, and `PixelRGBA_U8::fromKernel`/`fromKernelDithered` | the final write silently skips the **dithered** quantisation the pixel type exists to provide |

**What was done about it**, in dependency order - one change, not four:

1. `Euphemy/Media/Image/EuphImageConvert.{hpp,cpp}` now owns the conversion
   (`isRgba8Convertible`, `toRgba8(DecodeTarget) -> Image2D<PixelRGBA_U8>`), and Lotte's header
   is reduced to the alias plus a throwing wrapper.
2. `Gfx::Rgba8Image` is **gone**: it is a `using` for `Image2D<PixelRGBA_U8>`, and every site
   (`LteCursor`, `LteSurfaceCanvas`, `LteGuiAtlas`, `LteWriteableTexture2D`, `LteFontAtlas`,
   `Sandbox/GuiScene`, `Sandbox/GameSystem`, `Sandbox/ThemeDemo`, `ProceduralAtlasTests`,
   `ThemedWidgetTests`) now names that type.
3. `Procedural::toDecodeTarget` delegates to `fromImageToDecodeTarget`; the canvas writes
   through the typed pixel instead of byte arithmetic; the atlas blit composites in kernel
   space (`toKernel`/`fromKernel`), which also means the 8-bit quantisation is the pixel
   type's.

**One latent bug had to be fixed first**, and it is the reason this was not a rename: the
field list of `PixelRGBA` was copied from `PixelBGRA`, so a `PixelRGBA_U8` claimed
`Format::RGBA8U` while storing B,G,R,A. A typed image therefore uploaded with red and blue
swapped. The fields are R,G,B,A in memory now, which is what the format id promises and what
`Image2D<PixelRGBA_U8>` needs to be the thing Lotte stores.

## 6. What this rule is not

It is not a ban on new abstractions, and it is not "always prefer the general type". A
`Clut` that returned `Image2D` would force the 3D case through a 2D container; a `Camera` that
reused `ClipSpaceConventions` *and* `Elv::Util::Frustum` (which it does) is reuse; a `Camera`
that had grown its own plane extraction would be the failure. The distinction is whether the
existing type answers the question or merely resembles it.

## 7. References

- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the comment policy these `@section` blocks obey,
  and the `[docs]` checks that keep the note tree consistent.
- [`PROCEDURAL.md`](PROCEDURAL.md) — the other policy notes of the same kind: the JSON and
  enum rules, and one provider per concept.
- [`Euphemy/Media/Image/EuphClut.hpp`](../Euphemy/Media/Image/EuphClut.hpp) — the worked
  `@section euph_clut_reuse` table of §4.
- [`Elvavena/Util/ElvInterpolation.hpp`](../Elvavena/Util/ElvInterpolation.hpp) — `blerp`,
  `tlerp`, the weight structs and the clamped-edge samplers that a caller should not rewrite.
- [`Euphemy/Media/Image/EuphImage.hpp`](../Euphemy/Media/Image/EuphImage.hpp) — `Image2D`,
  its dimensions, its painter and its sampler.
- [`UnitTests/tests/ClutTests.cpp`](../UnitTests/tests/ClutTests.cpp) — the test that now
  builds atlases with the module's own `Image2D::setPixel` instead of a private byte loop.

