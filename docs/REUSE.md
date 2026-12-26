# Reuse before invention {#doc_reuse}

*The rule against a second copy of what the tree already has*

Status: policy note - It governs every module: before a container,
a conversion, a geometry helper, a sampler or an interpolation rule is added, this note says
what has to be searched, what has to be written down, and when a new type is legitimately the
right answer. §7 is the inventory that makes the search cheap: every public header in Elvavena
and Euphemy, and the question each one answers. Audience: anyone adding a public type - and
every reviewer of such a diff.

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
| binary/endian header parsing, serialization, or synthetic test payload bytes | `DataStream`, `MemoryDevice`, `ConstBufferDevice`, `StaticBufferWrapper`, `BitReader`/`BitWriter`, `convert_endian` | `ElvDataStream.hpp`, `EuphMemoryDevice.hpp`, `EuphConstBufferDevice.hpp`, `EuphBufferDevice.hpp`, `ElvBitStream.hpp`, `ElvEndianness.hpp` |
| a container of texels, samples or bytes | `Image2D`, `DecodeTarget`, `Frame`, `Palette`, `WriteableTexture2D` | `Lib/Euphemy/Media/Image`, `Lib/Lotte/GFX` |
| a pixel format, channel packing, byte↔float conversion | `PixelFormat`, `PixelRGBA`, `PixelGreyscale`, `fromKernel`, `toKernel`, `pixelByteSize` | `EuphPixelFormat.hpp`, `EuphImageType.hpp` |
| a image/volume stride or dimension | `ImageDimensions`, `recalculateStride` | `EuphImage.hpp` |
| interpolation, weights, sampling with edge rules | `blerp`, `tlerp`, `BilinearWeights`, `TrilinearWeights`, `bilinearSample`, `trilinearSample` | `ElvInterpolation.hpp` |
| iteration over a grid or a volume | `over_2d_span`, `over_2d_span_mut`, `over_2d_spans` | `ElvSpanHelpers.hpp` |
| a bounding volume, a ray test, a frustum, a spatial index | `Aabb`, `Sphere`, `Frustum`, `classify`, `cullByFrustum`, `SpatialHash` | `ElvBounds.hpp`, `ElvFrustum.hpp`, `ElvSpatialHash.hpp` |
| a UUID, a random source, a fixed stack, an arena | `ElvUuid`, `ElvRng`, `ElvFixedStack` | `Lib/Elvavena/Util` |
| noise, fBm, a waveform | `EuphNoise`, `Waveform` | `Lib/Euphemy/Util`, `Lib/Lotte/Procedural` |
| a Kaldi capability, format or enum | `HalCapabilities`, `TextureFormat`, `KaldiOperation.hpp` | `Kaldi` |

Two cheap and reliable moves: the module `README.md` table (it lists every header and what it
contains), and a `grep` for the *verb* you are implementing (`allocate`, `convert`, `sample`,
`stride`, `clamp`) rather than the noun you are introducing.

The third move is the fastest, and it is the reason this note has a §7: read the inventory of
every header in Elvavena and Euphemy, one line each. A need is either in that table - use the row
- or it genuinely is not, and the header you write has to say so.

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

`Lib/Euphemy/Media/Image/EuphClut.hpp` is the worked example, and the incident that produced this
note is in §5. A header without the table is not necessarily wrong; a header that *needed* one
and does not have it is the failure this note exists to stop.

The table is for a header whose *choice* is non-obvious - where a caller might plausibly have
used two different existing types. A header whose entry in the §7 inventory already answers the
question needs no table of its own; the inventory is the tree-wide version of the same statement,
and duplicating it per header would be the kind of copy this note is about.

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

The same question was then asked of `Lib/Lotte/Procedural` and `Lib/Lotte/GFX`, and the answer is
mixed - which is exactly why the audit is written down instead of assumed.

**What already follows the rule:** the procedural recipes use `Euph::Util::Noise`
(`latticeGradientFbm2D`, `smoothStep`) rather than their own noise, the atlas blit uses
`Elv::Util::fromUnorm8`/`toUnorm8`, and the export path produces a real
`Euph::Media::Image::DecodeTarget`. No second hash, no second fBm, no second colour type.

**What does not:**

| Lotte | Already exists | Cost of the duplicate |
|---|---|---|
| `Gfx::Rgba8Image` (`std::vector<std::uint8_t>` + `width`/`height` + `* 4` indexing) | `Euph::Media::Image::Image2D<PixelRGBA_U8>` | a fourth "image" type in the tree; every byte index is hand-multiplied and every consumer re-derives the stride |
| `Gfx::toRgba8(DecodeTarget)` living in `Lib/Lotte/GFX/LteImageConvert.hpp` | nothing yet in Euphemy - so this is a **new converter in the wrong module**, not a duplicate | a pure image-format concern owned by the renderer, which then grows format knowledge it should not have |
| `Procedural::toDecodeTarget(Rgba8Image)` | `Euph::Media::Image::fromImageToDecodeTarget(Image2D<...>)` | a second image-to-decode-target bridge |
| the canvas' private `toByte(value)` | `Elv::Util::toUnorm8`, and `PixelRGBA_U8::fromKernel`/`fromKernelDithered` | the final write silently skips the **dithered** quantisation the pixel type exists to provide |

**What was done about it**, in dependency order - one change, not four:

1. `Lib/Euphemy/Media/Image/EuphImageConvert.{hpp,cpp}` now owns the conversion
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

### 5.3 The two unorm encoders (fixed)

`ElvNormDenorm.hpp` owns "value becomes a normalized float and back" and came first.
`ElvMathUtil.hpp` later grew `toUnorm8`/`fromUnorm8` for 8-bit channels. Two headers, one
conversion, and - worse than redundancy - the two disagreed:

| Written | Already existed | What the duplicate got wrong |
|---|---|---|
| `fromUnorm8(byte)` as `value * (1.0f / 255.0f)` | `fnormalize(std::uint8_t)`, which computes exactly that from `recMaxF` | nothing - it was a byte-for-byte second copy of the formula |
| `toUnorm8(value)` as `clamp01(value) * 255 + 0.5f` | `fdenormalize<std::uint8_t>` | the opposite problem: the existing one had **no clamp and no rounding**, so `fromKernel` truncated every channel half a step dark, and `1.5f * 255` left the type's range entirely - undefined behaviour that wrapped white to near-black on the HDR path |

The tempting fix - make the general encoder round, and delete `toUnorm8` - would have broken the
*dithered* path: `Elv::Util::OrderedDither` adds a sub-step offset and relies on truncation to
place its threshold in the fractional part. Rounding to nearest moves every sample half a step
and dissolves the pattern.

**What was done**, so both callers keep the behaviour they need and only one implementation exists:

1. `ElvNormDenorm.hpp` gained `Rounding::{Truncate, Nearest}`, with `Truncate` as the default (the
   historical behaviour and what dithering expects).
2. `_fnorm_fdenorm<T>::denormalize` now **clamps** `[-1, 1]` before scaling for integral targets -
   saturating instead of wrapping - and honours the rounding policy. The `float`/`double`/`half`
   specialisations stay identity and stay unclamped, because HDR radiance above 1 is data.
3. `ElvMathUtil::toUnorm8` forwards with `Rounding::Nearest`; `fromUnorm8` uses
   `_fnorm_fdenorm<std::uint8_t>::recMaxF` so the `255` exists once. Both are documented as
   spellings, not encoders.
4. `UnitTests '[elvavena][math][normdenorm]'` asserts the two spellings agree with the owner, pins
   truncate-versus-nearest per value, and pins saturation at both ends.

The lesson generalises: when the "duplicate" is *almost* the original, the difference is the part
worth keeping, and the fix is to make the difference a parameter of the owner rather than a second
function in a second header.

### 5.4 The atlas packer (extended, not forked)

The GUI atlas had its layout rule in `LteShelfPack.hpp` and the renderer was about to need the
same question answered at run time ("where does this glyph go, and where does the freed space
come back from?"). The tempting shape was a second packer next to the first - a `RectPacker`
beside `ShelfPack`, with its own scoring constants and its own guillotine split.

What was done instead, in the order §1 asks for:

| Written | Already existed |
|---|---|
| a placement record with x/y/width/height per request | `ShelfPlacement` (`LteShelfPack.hpp`) |
| a "best fit" score ladder | the survey's rule names, now owned by `LteRectPacking.hpp` as `RectPackHeuristic` |
| a guillotine split decision | `rectPackSplitIsHorizontal()`, called by both the offline packer and the runtime allocator |
| a second shelf loop | the shelf family of `packRectangles()`; `shelfPack()` is now its next-fit configuration |

`LteAtlasAllocator.hpp` adds only what a static packer cannot have (the free operation, the
dynamic policies, the mip/uv rules). It reuses the scoring and split arithmetic through the two
functions `LteRectPacking.hpp` exports for that purpose, which is why "best area fit" has one
implementation and not two.

### 5.5 The hand-rolled endian readers and writers (fixed)

Across `Lib/` (`ElvVersionedArchive.cpp`, `EuphSaveStorage.cpp`, `EuphSnappy.cpp`,
`EuphWaveMetadata.cpp`, `GlProgramCache.cpp`, `VkPipelineCache.cpp`) and ten `UnitTests/` files
(`BspTests.cpp`, `JklTests.cpp`, `RecordFormatTests.cpp`, `HarukaAdvancedAudioTests.cpp`,
`SoundPlaybackTests.cpp`, `PackageArchiveTests.cpp`, `WaveMetadataTests.cpp`,
`CompressedTextureTests.cpp`, `Ktx2Tests.cpp`, `FontRoundTripTests.cpp`), private helpers kept
reappearing under names like `readLe32`, `writeLe32`, `appendU16`, `appendU32`, `putLE32`,
`readWord` and `writeWord`.

All sixteen files were refactored to use `Elv::Io::DataStream<Elv::Util::Endian::Little>` or
`Elv::Io::DataStream<Elv::Util::Endian::Big>` over `Elv::Io::Device&`,
`Euph::Io::MemoryDevice`, `Euph::Io::StaticBufferWrapper`, `Euph::Io::ConstBufferDevice` (or local
`DeviceLike` adapters inside `Elvavena`, which sits below `Euphemy`), and `Elv::Util::convert_endian`
where only an in-place word swap is needed.

Why it kept happening: the old §7.1 line for `ElvDataStream.hpp` emphasized LEB128 varints,
`AGENTS.md` did not name `DataStream` explicitly, and nothing rejected a new `readLe32` in CI.
All three are now fixed, alongside a workspace skill
(`.agents/skills/mhlib-reuse-and-binary-io/SKILL.md`) and an automated `[docs][reuse]` check in
`UnitTests/tests/meta/DocumentationTests.cpp` that fails whenever a hand-rolled endian helper
function or lambda is added under `Lib/`, `Plugins/`, `Sandbox/`, or `UnitTests/`.

## 6. What this rule is not

It is not a ban on new abstractions, and it is not "always prefer the general type". A
`Clut` that returned `Image2D` would force the 3D case through a 2D container; a `Camera` that
reused `ClipSpaceConventions` *and* `Elv::Util::Frustum` (which it does) is reuse; a `Camera`
that had grown its own plane extraction would be the failure. The distinction is whether the
existing type answers the question or merely resembles it.

## 7. The inventory: every public type in Elvavena and Euphemy

§2 gives the *shapes* to search for, which only helps if you already suspect a type exists. This
section removes the suspicion: it lists **every header in the two foundation modules**, and in one
clause each, the question its types answer. It was built by reading the headers, not by guessing
from their names.

Read it top to bottom before writing a container, a conversion, a byte source or an iterator. If
a need appears here, the answer is the row - and if it *almost* fits, §1 says extend it there.

### 7.1 The ones that keep getting reinvented

Every row below has been written from scratch at least once since this note's first revision. The
middle column is what to reach for; the right column is what the next agent will write instead,
so a reviewer can recognise it on sight.

| Header | Use it when | What gets written instead |
|---|---|---|
| [`ElvDataStream.hpp`](../Lib/Elvavena/Io/ElvDataStream.hpp) | endian-aware binary serialization (`DataStream<Endian::Little>` / `DataStream<Endian::Big>`) for scalars, floats, raw `std::array`/`std::span`, length-prefixed strings/containers, and ULEB128/SLEB128 varints over any `Io::Device` or `DeviceLike` | `readLe32`/`writeLe32`/`appendU16`/`appendU32`/`putLE*`/`readWord`/`writeWord`, a private `while (byte & 0x80)` loop, or `reinterpret_cast` through a byte cursor |
| [`ElvDither.hpp`](../Lib/Elvavena/Util/Math/ElvDither.hpp) | a value must be quantised with an ordered pattern, or alpha stippled | a new 4x4 Bayer matrix, or `if (alpha > 0.5)` |
| [`ElvDynamicLib.hpp`](../Lib/Elvavena/Util/Core/ElvDynamicLib.hpp) | you load a plugin or a system library, or pin one that is already loaded so its teardown hooks cannot outlive its code (`retainLoadedModule`) | raw `dlopen`/`LoadLibrary` plus a hand-rolled handle guard |
| [`ElvFft.hpp`](../Lib/Elvavena/Util/Math/ElvFft.hpp) | you need a radix-2 1D/2D complex FFT over `glm::fvec2` samples, or the power-of-two test | a private Cooley-Tukey loop, a direct DFT, or the audio `audiofft` library on renderer data |
| [`ElvFixedPoint.hpp`](../Lib/Elvavena/Util/Math/ElvFixedPoint.hpp) | you need deterministic fixed-point arithmetic | a `float` scaled by 1000 and called "fixed point" |
| [`ElvFixedStack.hpp`](../Lib/Elvavena/Util/Containers/ElvFixedStack.hpp) | you need scratch frames with LIFO lifetime and no allocation | a `std::vector` plus a saved index |
| [`ElvInputMapping.hpp`](../Lib/Elvavena/Input/ElvInputMapping.hpp) | `InputDevice`, `InputActionKind`, `InputBinding`, `InputEvent`, `InputActionValue`, `InputMap` | how do I bind keys, mouse and gamepad input to named actions in contexts? |
| [`ElvIntegralIterator.hpp`](../Lib/Elvavena/Util/Containers/ElvIntegralIterator.hpp) | you loop over a count (channels, samples, slots) | an `int` loop with an invented index typedef |
| [`ElvLaunchOptions.hpp`](../Lib/Elvavena/Util/Runtime/ElvLaunchOptions.hpp) | `LaunchOptions` | how do I parse launch URL/command-line options into typed values? |
| [`ElvLogging.hpp`](../Lib/Elvavena/Util/Runtime/ElvLogging.hpp) | `LogSeverity`, `LogRecord`, `LogSink`, `MemoryLogSink`, `CallbackLogSink`, `LogBus`, `ProgressState`, `ProgressReporter`, `SubsystemCommands` | how do I route log records, progress and subsystem commands without a logging library? |
| [`ElvLuminance.hpp`](../Lib/Elvavena/Util/Math/ElvLuminance.hpp) | `rec709Luminance` | a `0.2126 r + 0.7152 g + 0.0722 b` in every caller |
| [`ElvMathUtil.hpp`](../Lib/Elvavena/Util/Math/ElvMathUtil.hpp) | `clamp01`, `toUnorm8`, `fromUnorm8`, `smoothStep`, `exponentialSmooth`, `div_ceil` | a private `clamp`, a `* 255 + 0.5`, a hand-rolled smoothstep, a per-frame lerp weight |
| [`ElvNormDenorm.hpp`](../Lib/Elvavena/Util/Math/ElvNormDenorm.hpp) | a value becomes a normalized float, or a float becomes a quantised value | `/ 255` and `* 255` inside a pixel or colour type |
| [`ElvSpanHelpers.hpp`](../Lib/Elvavena/Util/Containers/ElvSpanHelpers.hpp) | you iterate a 2D/3D span, transform in place, or wrap a raw range | nested loops with `y * width + x` |
| [`ElvStringUtil.hpp`](../Lib/Elvavena/Util/Core/ElvStringUtil.hpp) | you trim whitespace, fold ASCII case, or compare case-insensitively | a private `trim` loop or `std::tolower` lambda |
| [`half.hpp`](../Lib/Elvavena/Util/Math/half.hpp) | you need IEEE binary16 conversion | a private `float2half`/`half2float` ladder |
| [`ElvThreadsafeContainer.hpp`](../Lib/Elvavena/Util/Containers/ElvThreadsafeContainer.hpp) | one member needs a mutex | a `std::mutex` member plus a `lock_guard` at every call site |
| [`EuphFile.hpp`](../Lib/Euphemy/Io/EuphFile.hpp) | you need a file, a mapped file or a filesystem query | a raw `FILE*`/`std::ifstream` inside a loader |
| [`EuphMemoryDevice.hpp`](../Lib/Euphemy/Io/EuphMemoryDevice.hpp) | you need a *writable* in-memory byte sink | a `std::vector<std::byte>` plus a cursor variable |
| [`EuphBufferDevice.hpp`](../Lib/Euphemy/Io/EuphBufferDevice.hpp) | you need a read-only view over bytes that already exist, or a chunked growable buffer | a `const std::byte*` + size pair, or a second byte-vector type |
| [`EuphConstBufferDevice.hpp`](../Lib/Euphemy/Io/EuphConstBufferDevice.hpp) | a parser needs a read-only `std::span` as a device | a `std::string_view`, or a copy just to get a `Device` |
| [`EuphImageDecodeTarget.hpp`](../Lib/Euphemy/Media/Image/EuphImageDecodeTarget.hpp) | you are writing a decoder's output (palette, frames, stride) | a bespoke `struct { std::vector<uint8_t>; int width, height; }` |
| [`EuphImage.hpp`](../Lib/Euphemy/Media/Image/EuphImage.hpp) | you need a 2D pixel container, its stride, or sampling | a `std::vector<uint8_t>` indexed with `* 4` |
| [`EuphPixelFormat.hpp`](../Lib/Euphemy/Media/Image/EuphPixelFormat.hpp) | you store, convert or dither a pixel | per-channel byte arithmetic in the caller |
| [`EuphVirtualMemory.hpp`](../Lib/Euphemy/Memory/EuphVirtualMemory.hpp) | you need anonymous address space: reserve, commit, guard, discard, release | a private `mmap`/`VirtualAlloc` wrapper, per caller, with its own macro names |

Two of these are also the **owners** the rest of the tree points at: `ElvNormDenorm.hpp` for every
`[0, 1]` conversion (and `toUnorm8`/`fromUnorm8` are forwarders, not a second encoder), and
`EuphPixelFormat.hpp` for every pixel layout. A new `encodeByte`/`decodeByte` anywhere is the
failure this section exists to catch.


### 7.2 Lib/Elvavena/Io

| Header | Types | Question it answers |
|---|---|---|
| [`ElvAsyncCompletion.hpp`](../Lib/Elvavena/Io/ElvAsyncCompletion.hpp) | `AsyncCompletion` | how does one completion record look across io_uring and IOCP? |
| [`ElvBitStream.hpp`](../Lib/Elvavena/Io/ElvBitStream.hpp) | `BitWriter`, `BitReader`, `BitStreamStatus` | how do I pack fields into bits and read them back? |
| [`ElvDataSerializationSchema.hpp`](../Lib/Elvavena/Io/ElvDataSerializationSchema.hpp) | `DataType`, `TypeDefinition`, `ObjectDefinition`, `ObjectField`, `CompositeOps` | how does a generic codec know a struct's wire layout? |
| [`ElvDataStream.hpp`](../Lib/Elvavena/Io/ElvDataStream.hpp) | `DataStream`, `ULEB128`, `SLEB128`, `readULEB128`/`writeULEB128`, `readSLEB128`/`writeSLEB128` | how do I read/write endian-encoded binary scalars, raw arrays/spans, containers, or varints over a device? |
| [`ElvEventLoopWakeup.hpp`](../Lib/Elvavena/Io/ElvEventLoopWakeup.hpp) | `EventLoopWakeup` | how does another thread wake a polling loop? |
| [`ElvEventPoller.hpp`](../Lib/Elvavena/Io/ElvEventPoller.hpp) | `EventPoller`, `EventMask`, `PollEvent`, `PollFlags`, `NativeHandle`, `EventDuration` | what is the readiness interface every backend implements? |
| [`ElvIoAsync.hpp`](../Lib/Elvavena/Io/ElvIoAsync.hpp) | `Async`, `AsyncResult`, `AsyncOperationCanceled`, `ByteVector` | how do I read/write a `Device` asynchronously and cancel it? |
| [`ElvIoDevice.hpp`](../Lib/Elvavena/Io/ElvIoDevice.hpp) | `Device`, `Mode`, `SeekOrigin` | what is the byte source/sink that readers and writers take? |
| [`ElvIoDeviceProxy.hpp`](../Lib/Elvavena/Io/ElvIoDeviceProxy.hpp) | `BufferedReadDeviceProxy`, `BufferedWriteDeviceProxy`, `BufferedDeviceProxy` | how do I stop a parser doing one-byte reads? |
| [`ElvIoSystem.hpp`](../Lib/Elvavena/Io/ElvIoSystem.hpp) | `System` | where is process-wide I/O initialised (WSAStartup and friends)? |
| [`ElvPackageLinker.hpp`](../Lib/Elvavena/Io/ElvPackageLinker.hpp) | `PackageResolver`, `PackageLinker` | how do I resolve package dependencies and read fields from one package archive? |
| [`ElvPackageManifest.hpp`](../Lib/Elvavena/Io/ElvPackageManifest.hpp) | `PackageVersion`, `PackageDependency`, `PackageManifest`, `writePackageManifest`, `readPackageManifest`, `parsePackageVersion`, `versionInRange` | how does a package declare its name, version and dependencies inside an archive? |
| [`ElvStreamBuffer.hpp`](../Lib/Elvavena/Io/ElvStreamBuffer.hpp) | `DeviceStreamBuffer` | how do I use a `Device` with `std::istream`/`std::ostream`? |
| [`ElvVersionedArchive.hpp`](../Lib/Elvavena/Io/ElvVersionedArchive.hpp) | `VersionedArchiveWriter`, `VersionedArchiveReader`, `ArchiveStatus`, `ArchiveValue`, `ArchiveField`, `ArchiveDependency` | how do I write and read a versioned archive of tagged typed fields? |

### 7.3 Lib/Elvavena/Net

| Header | Types | Question it answers |
|---|---|---|
| [`ElvDatagramTransport.hpp`](../Lib/Elvavena/Net/ElvDatagramTransport.hpp) | `DatagramTransport` | what does a datagram transport have to implement? |
| [`ElvHttp.hpp`](../Lib/Elvavena/Net/ElvHttp.hpp) | `HttpParser`, `HttpRequest`, `HttpResponse`, `HttpLimits`, `HttpError`, `HttpBodyCodec` | how do I parse and serialise HTTP/1.1 without a library, and plug in a custom body codec? |
| [`ElvLoopbackTransport.hpp`](../Lib/Elvavena/Net/ElvLoopbackTransport.hpp) | `LoopbackNetwork`, `LoopbackTransport` | how do I test networking deterministically, in-process? |
| [`ElvNetClockSync.hpp`](../Lib/Elvavena/Net/ElvNetClockSync.hpp) | `ClockEstimator`, `TickClock`, `ClockSample` | how do I estimate RTT/offset and convert ticks to time? |
| [`ElvNetCongestion.hpp`](../Lib/Elvavena/Net/ElvNetCongestion.hpp) | `CongestionController`, `NullCongestion`, `FixedRateCongestion`, `AdaptiveCongestion`, `AdaptiveCongestionConfig` | how is the send rate and retransmission timer decided? |
| [`ElvNetFieldDelta.hpp`](../Lib/Elvavena/Net/ElvNetFieldDelta.hpp) | `schemaFieldDeltaOps`, `schemaFieldChanged` | how is a schema-described field delta-encoded? |
| [`ElvNetFragment.hpp`](../Lib/Elvavena/Net/ElvNetFragment.hpp) | `FragmentReassembler`, `FragmentStatus` | how do I reassemble one fragmented datagram sequence? |
| [`ElvNetId.hpp`](../Lib/Elvavena/Net/ElvNetId.hpp) | `NetId`, `NetIdAllocator`, `NetIdHash` | how is an entity id generation-checked and recycled? |
| [`ElvNetInterest.hpp`](../Lib/Elvavena/Net/ElvNetInterest.hpp) | `InterestManager`, `ReplicateAllInterest`, `OwnerInterest` | who is allowed to know about which entity? |
| [`ElvNetInterpolation.hpp`](../Lib/Elvavena/Net/ElvNetInterpolation.hpp) | `InterpolationOps`, `JitterBuffer`, `SnapshotJitterBuffer`, `SnapshotFrame` | how does a client smooth jittery snapshots? |
| [`ElvNetLockstep.hpp`](../Lib/Elvavena/Net/ElvNetLockstep.hpp) | `LockstepInputCollector`, `LockstepChecksumExchange` | how are lockstep inputs collected and checksums exchanged? |
| [`ElvNetNatTraversal.hpp`](../Lib/Elvavena/Net/ElvNetNatTraversal.hpp) | `NatTraversal`, `NatTraversal::Candidate`, `NullNatTraversal` | how do I discover reflexive/relayed endpoints and probe peer candidates? |
| [`ElvNetPrediction.hpp`](../Lib/Elvavena/Net/ElvNetPrediction.hpp) | `PredictionSession`, `InputQueue`, `InputDelayBuffer`, `ChecksumHistory` | how is client prediction rolled back? |
| [`ElvNetProtocol.hpp`](../Lib/Elvavena/Net/ElvNetProtocol.hpp) | `PacketHeader`, `HandshakeRequest`, `HandshakeAccept`, `FragmentHeader`, `PacketType` | what is on the wire, byte for byte? |
| [`ElvNetReplicationPolicy.hpp`](../Lib/Elvavena/Net/ElvNetReplicationPolicy.hpp) | `ReplicationRole`, `RoleAssignment`, `RoleTable`, `ReplicaCandidate`, `ScheduleResult`, `ReplicationScheduler`, `ReplicationUpdate`, `Bunch`, `BunchCoalescer` | who owns an entity, and how are replicated updates scheduled and coalesced? |
| [`ElvNetReplicationPipeline.hpp`](../Lib/Elvavena/Net/ElvNetReplicationPipeline.hpp) | `ReplicationServer`, `ReplicationClient` | how do the snapshot pieces plug into a server and a client? |
| [`ElvNetReplicationRegistry.hpp`](../Lib/Elvavena/Net/ElvNetReplicationRegistry.hpp) | `ReplicationRegistry`, `EntityRecord` | where do replicated entities and components live? |
| [`ElvNetReplicationSchema.hpp`](../Lib/Elvavena/Net/ElvNetReplicationSchema.hpp) | `ComponentRegistry`, `ComponentDefinition`, `EntityKindDefinition`, `FieldQuantization` | how is a component described well enough to replicate generically? |
| [`ElvNetRpc.hpp`](../Lib/Elvavena/Net/ElvNetRpc.hpp) | `RpcRegistry`, `RpcDispatcher`, `RpcEncoder`, `RpcCodec`, `RpcPolicy` | how do I send a typed call and dispatch it? |
| [`ElvNetSecurity.hpp`](../Lib/Elvavena/Net/ElvNetSecurity.hpp) | `SessionSecurity` | how do I authenticate a handshake and seal/open session datagrams? |
| [`ElvNetSequence.hpp`](../Lib/Elvavena/Net/ElvNetSequence.hpp) | `AckBitfield` | how do wrap-around sequence numbers compare, and how are acks packed? |
| [`ElvNetSession.hpp`](../Lib/Elvavena/Net/ElvNetSession.hpp) | `Session`, `SessionConfig`, `SessionEvents`, `PeerInfo`, `PeerTelemetry`, `ChannelTelemetry` | what is the poll-driven reliable datagram session? |
| [`ElvNetSnapshot.hpp`](../Lib/Elvavena/Net/ElvNetSnapshot.hpp) | `SnapshotWriter`, `SnapshotReader`, `SnapshotRecord`, `SnapshotComponentView` | how is a snapshot framed, delta-encoded and acked? |
| [`ElvNetTypes.hpp`](../Lib/Elvavena/Net/ElvNetTypes.hpp) | `PeerId`, `ChannelId`, `Tick`, `NetClock`, `Endpoint`, `NetError`, `SendOptions` | what is the shared vocabulary of `Elv::Net`? |

### 7.4 Lib/Elvavena/Util

| Header | Types | Question it answers |
|---|---|---|
| [`ElvAlexandrescuResource.hpp`](../Lib/Elvavena/Util/Memory/ElvAlexandrescuResource.hpp) | `AlexandrescuResource` | how do I expose the Alexandrescu allocator as a `pmr`-style resource? |
| [`ElvAllocatorBasic.hpp`](../Lib/Elvavena/Util/Memory/ElvAllocatorBasic.hpp) | `Blk`, `FallbackAllocator`, `SegregatorAllocator`, `AlexandrescuMemoryResource`, `PolyMorphicSmartPointerFactory` | what are the allocator building blocks (block, segregator, fallback chain)? |
| [`ElvAsyncExecutor.hpp`](../Lib/Elvavena/Util/Concurrency/ElvAsyncExecutor.hpp) | executor concept | what must an executor provide for the async utilities? |
| [`ElvBinaryTree.hpp`](../Lib/Elvavena/Util/Containers/ElvBinaryTree.hpp) | `BinaryTreeNode`, `BinaryTree` | where is the intrusive binary tree? |
| [`ElvBitmapAllocator.hpp`](../Lib/Elvavena/Util/Memory/ElvBitmapAllocator.hpp) | `BitmapAllocator`, `StaticBitmapAllocator` | how do I allocate and free numbered slots over a bitmap? |
| [`ElvBlueNoise.hpp`](../Lib/Elvavena/Util/Math/ElvBlueNoise.hpp) | `BlueNoiseDither` | how do I dither with a spatial blue-noise threshold? |
| [`ElvBounds.hpp`](../Lib/Elvavena/Util/Math/ElvBounds.hpp) | `Aabb`, `Obb`, `Capsule`, `Sphere`, `Plane`, `Visibility` | does this volume touch that one, and is it inside or partial? |
| [`ElvBvh.hpp`](../Lib/Elvavena/Util/Math/ElvBvh.hpp) | `Bvh` | how do I broad-phase mixed-scale AABBs with refit, frustum and ray queries? |
| [`ElvChecksum.hpp`](../Lib/Elvavena/Util/Serialization/ElvChecksum.hpp) | `Crc32C`, `Hash128`, `Fnv1a128` | which checksum is stable on the wire? |
| [`ElvChunkyArray.hpp`](../Lib/Elvavena/Util/Containers/ElvChunkyArray.hpp) | `UniqueChunkyArray`, `SharedChunkyArray` | how do I get deque-like storage whose elements never relocate? |
| [`ElvCommandQueue.hpp`](../Lib/Elvavena/Util/Concurrency/ElvCommandQueue.hpp) | `CommandQueue` | how do I queue work to run later, in submission order? |
| [`ElvContainerBasic.hpp`](../Lib/Elvavena/Util/Containers/ElvContainerBasic.hpp) | `ContainerCommon`, `VectorLike`, `MapLike`, `SequentialContainer` | how does a template state the container it needs? |
| [`ElvContiguousRingBuffer.hpp`](../Lib/Elvavena/Util/Containers/ElvContiguousRingBuffer.hpp) | `ContiguousRingBuffer` | how do I hand a kernel or a parser a contiguous span of a ring? |
| [`ElvContinuousIterator.hpp`](../Lib/Elvavena/Util/Containers/ElvContinuousIterator.hpp) | `continuous_iterator` | how is a chunked container iterated as one contiguous range? |
| [`ElvCrashReport.hpp`](../Lib/Elvavena/Util/Runtime/ElvCrashReport.hpp) | `CrashReporter`, `CrashContext`, `CrashCallback` | how do I capture stack traces, settings/manifest dumps, log tails and fatal signal handlers? |
| [`ElvDeferStack.hpp`](../Lib/Elvavena/Util/Core/ElvDeferStack.hpp) | `DeferStack` | how do I collect cleanups and run them LIFO without allocating? |
| [`ElvDither.hpp`](../Lib/Elvavena/Util/Math/ElvDither.hpp) | `OrderedDither`, `thresholdMatrix`, `stippleAlpha`, `LOOKUP` | how is a value dithered, or alpha stippled, on a 4x4 pattern? |
| [`ElvDoubleBufferedVector.hpp`](../Lib/Elvavena/Util/Containers/ElvDoubleBufferedVector.hpp) | `DoubleBufferedVector` | how do I swap "this frame" and "last frame" without copying? |
| [`ElvDynamicLib.hpp`](../Lib/Elvavena/Util/Core/ElvDynamicLib.hpp) | `DynamicLibrary` | how do I load a library and resolve a symbol portably? |
| [`ElvEdgeFunction.hpp`](../Lib/Elvavena/Util/Math/ElvEdgeFunction.hpp) | `edgeFunction`, `Vector2Like` | what is the 2D edge function a rasteriser is built on? |
| [`ElvEndianness.hpp`](../Lib/Elvavena/Util/Serialization/ElvEndianness.hpp) | `Endian`, `_endianness_swp` | is this host big-endian, and how do I swap? |
| [`ElvEventLoop.hpp`](../Lib/Elvavena/Util/Concurrency/ElvEventLoop.hpp) | `EventLoop` | what is the base loop for timers and callbacks? |
| [`ElvException.hpp`](../Lib/Elvavena/Util/Core/ElvException.hpp) | `Exception` | what exception do the modules throw? |
| [`ElvFixedPoint.hpp`](../Lib/Elvavena/Util/Math/ElvFixedPoint.hpp) | `fixed_point`, `fixed16`, `fixed32`, `fixed64`; `to_exact_string` / `from_exact_string` for an exact decimal round trip | how do I do arithmetic with an explicit fraction bit count? |
| [`ElvFixedPointStr.hpp`](../Lib/Elvavena/Util/Math/ElvFixedPointStr.hpp) | `to_exact_string`, `from_exact_string` (free-function spellings over `std::basic_string`) | how do I print or parse a fixed-point value exactly instead of as a `double`? |
| [`ElvFixedPointMath.hpp`](../Lib/Elvavena/Util/Math/ElvFixedPointMath.hpp) | `fixed_point_math`, `fixed_norm`, `fmath16`, `fmath32`, `fmath64` | where are sqrt/trig for fixed-point values? |
| [`r128.h`](../Lib/Elvavena/Util/Serialization/r128.h) | `R128`, `r128*` | where is 128-bit (64.64) arithmetic, for a value a 64-bit integer cannot hold? |
| [`ElvFixedStack.hpp`](../Lib/Elvavena/Util/Containers/ElvFixedStack.hpp) | `FixedStack` | how do I get frame scratch with LIFO lifetime and no allocation? |
| [`ElvFreelist.hpp`](../Lib/Elvavena/Util/Memory/ElvFreelist.hpp) | `FixedFreeListAllocator`, `StaticFreeListAllocator`, `DynamicFreeListAllocator`, `ContiguousFreeListAllocator`, `FreelistMemoryManager` | which free-list allocator fits this lifetime? |
| [`ElvFft.hpp`](../Lib/Elvavena/Util/Math/ElvFft.hpp) | `FftDirection`, `isPowerOfTwo`, `fft1D`, `fft2D` | how do I transform a row-major `glm::fvec2` grid in place, and is this length a power of two? |
| [`ElvFrustum.hpp`](../Lib/Elvavena/Util/Math/ElvFrustum.hpp) | `Frustum`, `ClipDepthRange`, `cullByFrustum`, `clipBoxVisible` (the padded clip-space box vote) | how do I extract planes, cull a span of volumes generically, or vote a box against the clip volume with an NDC margin? |
| [`ElvFuzzy.hpp`](../Lib/Elvavena/Util/Math/ElvFuzzy.hpp) | `fuzzy`, `FuzzyLogicalOperatorPolicy` | how do I compare floats with a tolerance, and combine those answers? |
| [`ElvHeapArray.hpp`](../Lib/Elvavena/Util/Memory/ElvHeapArray.hpp) | `UniqueHeapArray`, `SharedHeapArray` | how do I own a heap array whose size is only known at runtime? |
| [`ElvIdPool.hpp`](../Lib/Elvavena/Util/Containers/ElvIdPool.hpp) | `IdPool` | how do I hand out and recycle ids across threads? |
| [`ElvIntegralIterator.hpp`](../Lib/Elvavena/Util/Containers/ElvIntegralIterator.hpp) | `IntegralIterator`, `IntegralIterable` | how do I `for` over a count without inventing an index type? |
| [`ElvInterpolation.hpp`](../Lib/Elvavena/Util/Math/ElvInterpolation.hpp) | `Interpolation`, `BilinearWeights`, `TrilinearWeights`, `blerp`, `tlerp`, `bilinearSample`, `trilinearSample` | how do I interpolate values or sample an image with edge rules? |
| [`ElvIntrusiveArray.hpp`](../Lib/Elvavena/Util/Memory/ElvIntrusiveArray.hpp) | `IntrusiveArray`, `roundUpAlignment` | how do I share one ref-counted array slab between handles? |
| [`ElvJobGraph.hpp`](../Lib/Elvavena/Util/Concurrency/ElvJobGraph.hpp) | `JobGraph`, `JobCounter`, `JobId`, `JobAffinity`, `JobAffinityRunners`, `parallelFor` | how do I run a dependency DAG or parallel range over `ThreadPool` with affinity pins? |
| [`ElvLuminance.hpp`](../Lib/Elvavena/Util/Math/ElvLuminance.hpp) | `rec709Luminance` | what is the linear-RGB Rec. 709 luminance of a colour? |
| [`ElvMathUtil.hpp`](../Lib/Elvavena/Util/Math/ElvMathUtil.hpp) | `div_ceil`, `clamp01`, `toUnorm8`, `fromUnorm8`, `smoothStep`, `exponentialSmooth` | what are the small numeric helpers (and the unorm spellings that forward)? |
| [`ElvNormDenorm.hpp`](../Lib/Elvavena/Util/Math/ElvNormDenorm.hpp) | `Rounding`, `_fnorm_fdenorm`, `_dnorm_ddenorm`, `fnormalize`/`fdenormalize`, `dnormalize`/`ddenormalize`, `normalizing_cast` | how does a value become a normalized float and back, and how is it rounded? |
| [`ElvObserv.hpp`](../Lib/Elvavena/Util/Core/ElvObserv.hpp) | `Observer`, `Observable`, `Progress`, `NotifyPropertyChanged` | how do I notify dependents when a value changes? |
| [`ElvPollingEventLoop.hpp`](../Lib/Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp) | `PollingEventLoop` | how do I run a loop over an `EventPoller` with a wakeup handle? |
| [`ElvProfiler.hpp`](../Lib/Elvavena/Util/Runtime/ElvProfiler.hpp) | `Profiler`, `ProfileZone`, `ProfileSink`, `ProfileFrame`, `ProfileSample`, `ProfileCounter` | how do I profile scoped CPU zones, counters and frames and export Chrome `trace_event` JSON? |
| [`ElvRay.hpp`](../Lib/Elvavena/Util/Math/ElvRay.hpp) | `Ray`, `RayHit`, `intersect`, `intersects` | how do I represent a ray and test it against an `Aabb` or `Sphere`? |
| [`ElvSpatialHash.hpp`](../Lib/Elvavena/Util/Math/ElvSpatialHash.hpp) | `SpatialHash`, `SpatialCell`, `SpatialCellHash` | how do I get unique candidate indices for a query box without walking the whole scene? |
| [`ElvRingBuffer.hpp`](../Lib/Elvavena/Util/Containers/ElvRingBuffer.hpp) | `RingBuffer` | how do I keep the last N samples cheaply? |
| [`ElvRng.hpp`](../Lib/Elvavena/Util/Core/ElvRng.hpp) | `Rng`, engine concepts | which random generator does the tree use instead of `std::mt19937`? |
| [`ElvSettings.hpp`](../Lib/Elvavena/Util/Runtime/ElvSettings.hpp) | `SettingFlag`, `SettingType`, `SettingValue`, `RuntimeSettings`, `Console` | how do I declare typed runtime settings with latch/cheat/read-only rules and a console? |
| [`ElvScopeGuard.hpp`](../Lib/Elvavena/Util/Core/ElvScopeGuard.hpp) | `ScopeGuard`, `AtScopeExit`, `ScopeExitMode` | how do I run something when a scope exits, without a try/catch? |
| [`ElvSignal.hpp`](../Lib/Elvavena/Util/Core/ElvSignal.hpp) | `Signal`, `Connection`, `ScopedConnection` | how do I get signal/slot without Qt? (`[elvavena][signal]` pins the order, mutation during emission, the scoped lifetime and the reconnect-growth contract) |
| [`ElvSnowflake.hpp`](../Lib/Elvavena/Util/Serialization/ElvSnowflake.hpp) | `Snowflake`, `SnowflakeNoLock` | how do I make a time-ordered 64-bit id? |
| [`ElvSpanHelpers.hpp`](../Lib/Elvavena/Util/Containers/ElvSpanHelpers.hpp) | `span_wrappers`, `transform_wrappers`, `transform`, `over_2d_span`, `over_2d_span_mut`, `over_2d_spans` | how do I iterate a 2D span or transform a range in place? |
| [`ElvStackAllocator.hpp`](../Lib/Elvavena/Util/Memory/ElvStackAllocator.hpp) | `StaticStackAllocator`, `DynamicStackAllocator` | where is the bump/stack allocator? |
| [`ElvStringhashMap.hpp`](../Lib/Elvavena/Util/Containers/ElvStringhashMap.hpp) | `StringHash`, `UnorderedStrMap`, `StrMap` | how do I look a string up without allocating a `std::string`? |
| [`ElvStringUtil.hpp`](../Lib/Elvavena/Util/Core/ElvStringUtil.hpp) | `trim`, `trimLeft`, `trimRight`, `trimCopy`, `asciiLower`, `asciiUpper`, `asciiLowerChar`, `asciiUpperChar`, `equalsIgnoreCaseAscii` | how do I trim ASCII whitespace or fold/compare ASCII case without a local loop? |
| [`ElvThreadPool.hpp`](../Lib/Elvavena/Util/Concurrency/ElvThreadPool.hpp) | `ThreadPool` | where do I push work to run on a worker? |
| [`ElvThreadsafeContainer.hpp`](../Lib/Elvavena/Util/Containers/ElvThreadsafeContainer.hpp) | `threadsafe<T>` | how do I put a mutex around one member instead of around the call sites? |
| [`ElvThreadsafeQueue.hpp`](../Lib/Elvavena/Util/Containers/ElvThreadsafeQueue.hpp) | `ThreadsafeQueue` | what is the producer/consumer queue? |
| [`ElvUtilGlobals.hpp`](../Lib/Elvavena/Util/Core/ElvUtilGlobals.hpp) | `POINTER_TYPES` | how do I generate `pX`/`sX`/`wX`/`uX` aliases for a type? |
| [`ElvUuid.hpp`](../Lib/Elvavena/Util/Serialization/ElvUuid.hpp) | `Uuid`, `hash` | what is the 128-bit identifier type? |
| [`half.hpp`](../Lib/Elvavena/Util/Math/half.hpp) | `half_float::half` | where is the half-precision float type? |

### 7.5 Lib/Euphemy/Io

| Header | Types | Question it answers |
|---|---|---|
| [`EuphBufferDevice.hpp`](../Lib/Euphemy/Io/EuphBufferDevice.hpp) | `ReadOnlyBufferWrapper`, `StaticBufferWrapper`, `FlexibleArrayBuffer`, `UniqueChunkedArrayBuffer`, `SharedChunkedArrayBuffer` | how do I read bytes that already exist, or grow a byte buffer without relocating? |
| [`EuphConstBufferDevice.hpp`](../Lib/Euphemy/Io/EuphConstBufferDevice.hpp) | `ConstBufferDevice` | how do I wrap a `std::span<const T>` as a device for a parser? |
| [`EuphCryptoProxyDevice.hpp`](../Lib/Euphemy/Io/EuphCryptoProxyDevice.hpp) | `CryptoReadDeviceProxy`, `CryptoWriteDeviceProxy`, `CipherType` | how do I encrypt on write and decrypt on read without touching the caller? |
| [`EuphFile.hpp`](../Lib/Euphemy/Io/EuphFile.hpp) | `File`, `MemoryMappedFile`, `Filesystem` | how do I open a file, map one, or ask the filesystem a question? |
| [`EuphMemoryDevice.hpp`](../Lib/Euphemy/Io/EuphMemoryDevice.hpp) | `MemoryDevice` | where is the writable, growable in-memory byte sink? |
| [`EuphMemoryMapped.hpp`](../Lib/Euphemy/Io/EuphMemoryMapped.hpp) | `MemoryMapped` | how do I map a region and address it as bytes? |
| [`EuphNullDevice.hpp`](../Lib/Euphemy/Io/EuphNullDevice.hpp) | `NullDevice` | how do I discard writes or read zeroes on purpose? |
| [`EuphPackageArchive.hpp`](../Lib/Euphemy/Io/EuphPackageArchive.hpp) | `PackageArchiveWriter`, `PackageArchiveReader`, `PackageArchiveEntryDevice`, `PackageArchiveSource`, `PackageArchiveDeviceSource`, `PackageArchiveEntry`, `PackageArchiveStatus` | how do I write or read an `.epak` container (Zstd chunks, `VersionedArchive` manifest, TOC)? |
| [`EuphPackageArchivePhysFs.hpp`](../Lib/Euphemy/Io/EuphPackageArchivePhysFs.hpp) | `registerPackageArchiveArchiver`, `unregisterPackageArchiveArchiver`, `setPackageArchiveKeyProvider`, `PackageArchiveKeyProvider` | how do I mount an `.epak` through PhysicsFS? |
| [`EuphPackageVariant.hpp`](../Lib/Euphemy/Io/EuphPackageVariant.hpp) | `PackageVariantResolver`, `TextureTargetProfile`, `PackageVariantProfile`, `describePackageVariant` | how do I resolve platform/API/texture-variant `.epak` archives and entries? |
| [`EuphPlatformDependentFileBase.hpp`](../Lib/Euphemy/Io/EuphPlatformDependentFileBase.hpp) | `PlatformDependentFileBase`, `PlatformDependentFileHandleBase`, `TemporaryFileCreationMode` | where is the shared POSIX/Win32 file-handle plumbing? |
| [`EuphPmrMemoryDevice.hpp`](../Lib/Euphemy/Io/EuphPmrMemoryDevice.hpp) | `PmrMemoryDevice` | how do I back a memory device with a `pmr` resource? |
| [`EuphRandomDevice.hpp`](../Lib/Euphemy/Io/EuphRandomDevice.hpp) | `RandomDevice`, `RandomSource` | where do I read cryptographically random bytes? |
| [`EuphSaveStorage.hpp`](../Lib/Euphemy/Io/EuphSaveStorage.hpp) | `SaveStorage`, `SaveStorageConfig`, `SaveStorageStatus`, `SaveSlotInfo`, `UserDataDirectoryKind`, `resolveUserDataDirectory` | how do I resolve OS user-data directories and atomically persist CRC-32C-checked save slots? |
| [`EuphSnappy.hpp`](../Lib/Euphemy/Io/EuphSnappy.hpp) | `SnappyCompressor`, `SnappyDecompressor` | how do I wrap a stream in Snappy compression? |
| [`EuphSocket.hpp`](../Lib/Euphemy/Io/EuphSocket.hpp) | `Socket`, `SocketHandle`, `SocketLength`, `SocketState`, `SocketSystemInitializer`, `AddressFamily`, `SocketType` | where is the portable socket wrapper? |
| [`EuphStdfileWrapper.hpp`](../Lib/Euphemy/Io/EuphStdfileWrapper.hpp) | `StdfileWrapper` | how do I treat stdin/stdout/stderr as devices? |
| [`EuphTempFile.hpp`](../Lib/Euphemy/Io/EuphTempFile.hpp) | `TempFile`, `MemoryMappedTempFile` | how do I get a temporary file (or a mapped one) that cleans itself up? |
| [`EuphTlsDevice.hpp`](../Lib/Euphemy/Io/EuphTlsDevice.hpp) | `TlsDevice`, `TlsConfig`, `TlsRole`, `TlsMinVersion` | how do I wrap any `Elv::Io::Device` in an OpenSSL 3.x TLS stream? |
| [`EuphZstd.hpp`](../Lib/Euphemy/Io/EuphZstd.hpp) | `ZstdCompressor`, `ZstdDecompressor` | how do I wrap a stream in Zstd compression? |
| [`EuphZlib.hpp`](../Lib/Euphemy/Io/EuphZlib.hpp) | `ZlibCompressor`, `ZlibDecompressor` | how do I wrap a stream in standard zlib compression/decompression? |
| [`PhysFS.hpp`](../Lib/Euphemy/Io/PhysFS.hpp) | `Device`, `System` | how do I read from a PhysFS archive as a device? |

### 7.6 Lib/Euphemy/Media/Image

| Header | Types | Question it answers |
|---|---|---|
| [`EuphASTC.hpp`](../Lib/Euphemy/Media/Image/EuphASTC.hpp) | `read` | how do I read a stand-alone `.astc` container? |
| [`EuphClut.hpp`](../Lib/Euphemy/Media/Image/EuphClut.hpp) | `Clut` | how do I hold a 3D colour LUT and the 2D tile atlas it ships as? |
| [`EuphDDS.hpp`](../Lib/Euphemy/Media/Image/EuphDDS.hpp) | `read` | how do I read DDS, including its DX10/11 header? |
| [`EuphGIF.hpp`](../Lib/Euphemy/Media/Image/EuphGIF.hpp) | `GIF::decode` | how do I decode a GIF, frames and palette? |
| [`EuphImage.hpp`](../Lib/Euphemy/Media/Image/EuphImage.hpp) | `Image2D`, `PalettedImage2D`, `ImageDimensions`, `AnyImage2D` | where is the typed 2D pixel container, its stride and its sampler? |
| [`EuphImageConvert.hpp`](../Lib/Euphemy/Media/Image/EuphImageConvert.hpp) | `toRgba8`, `isRgba8Convertible` | how do I turn any decoded image into packed `RGBA8U`? |
| [`EuphImageDecodeTarget.hpp`](../Lib/Euphemy/Media/Image/EuphImageDecodeTarget.hpp) | `DecodeTarget`, `Frame`, `Palette` | what does an image decoder hand back? |
| [`EuphImageType.hpp`](../Lib/Euphemy/Media/Image/EuphImageType.hpp) | `Format`, `ImageView`, `BlockCompressionLayout`, `TextureFiltering`, `AlphaBlending`, `Wrap` | what are the format ids, views and sampling enums? |
| [`EuphWebmStream.hpp`](../Lib/Euphemy/Media/Video/EuphWebmStream.hpp) | `WebmDemuxer`, `VideoStreamDecoder`, `VideoFrame`, `AudioPcmPacket`, `VideoSyncClock`, `writeWebmStream` | how do I demux and decode royalty-free WebM VP8/VP9 video + Opus audio streams? |
| [`EuphJPEG.hpp`](../Lib/Euphemy/Media/Image/EuphJPEG.hpp) | `SubsamplingMethod` | how do I encode/decode JPEG, and choose subsampling? |
| [`EuphKTX2.hpp`](../Lib/Euphemy/Media/Image/EuphKTX2.hpp) | `KTX2::inspect`, `KTX2::decode`, `KTX2::formatFromVkFormat`, `KTX2::ImageInfo` | how do I read a KTX 2.0 container, and which schemes/formats are refused? |
| [`EuphPKM.hpp`](../Lib/Euphemy/Media/Image/EuphPKM.hpp) | `read` | how do I read a PKM (ETC1/ETC2/EAC) container? |
| [`EuphPNG.hpp`](../Lib/Euphemy/Media/Image/EuphPNG.hpp) | `PNG::decode`, `PNG::encode` | how do I encode/decode PNG? |
| [`EuphPixelFormat.hpp`](../Lib/Euphemy/Media/Image/EuphPixelFormat.hpp) | `PixelGreyscale`, `PixelRG`, `PixelRGB`, `PixelRGBA`, `PixelBGRA`, `PixelARGB`, `PixelRGB565`, ... | which pixel layout is this, and how does it convert to/from a kernel? |
| [`EuphStandardColour.hpp`](../Lib/Euphemy/Media/Image/EuphStandardColour.hpp) | `StandardColourEnum` | are there named standard colours, or do I hard-code RGBA tuples? |
| [`EuphTGA.hpp`](../Lib/Euphemy/Media/Image/EuphTGA.hpp) | `TGA::read`, `TGA::write`, `Version`, `ExtensionInformation` | how do I read or write a TGA? |
| [`EuphWEBP.hpp`](../Lib/Euphemy/Media/Image/EuphWEBP.hpp) | `WEBP::decode`, `WEBP::encode` | how do I encode/decode WebP? |

### 7.7 Lib/Euphemy/Media/Audio

| Header | Types | Question it answers |
|---|---|---|
| [`EuphAudioIterator.hpp`](../Lib/Euphemy/Media/Audio/EuphAudioIterator.hpp) | `ChannelIndex`, `SampleIndex`, `ChannelCount` | how do I loop over channels and samples with a typed index? |
| [`EuphConvolver.hpp`](../Lib/Euphemy/Media/Audio/EuphConvolver.hpp) | `FFTConvolver`, `TwoStageFFTConvolver` | how do I convolve with an impulse response (reverb)? |
| [`EuphModuleRenderer.hpp`](../Lib/Euphemy/Media/Audio/EuphModuleRenderer.hpp) | `ModuleRenderer` | how do I play a tracker module? |
| [`EuphResampler.hpp`](../Lib/Euphemy/Media/Audio/EuphResampler.hpp) | `SimpleResampler`, `FullResampler`, `CallbackResampler`, `ResampleType` | how do I resample audio, streaming or in one block? |
| [`EuphSoundClip.hpp`](../Lib/Euphemy/Media/Audio/EuphSoundClip.hpp) | `SoundClip` | what is a decoded, mixer-ready block of PCM? |
| [`EuphSoundFile.hpp`](../Lib/Euphemy/Media/Audio/EuphSoundFile.hpp) | `SoundFile`, `SoundFormat` | how do I decode an audio file into samples? |
| [`EuphWaveMetadata.hpp`](../Lib/Euphemy/Media/Audio/EuphWaveMetadata.hpp) | `WaveMetadata`, `WaveSampleLoop`, `WaveCuePoint`, `WaveLoopType`, `parseWaveMetadata` | how do I parse RIFF `smpl`, `cue `, and `LIST`/`adtl` loop and marker chunks? |

### 7.8 Lib/Euphemy/Asset, Config, Memory and Localization

| Header | Types | Question it answers |
|---|---|---|
| [`EuphAssetRuntime.hpp`](../Lib/Euphemy/Asset/EuphAssetRuntime.hpp) | `AssetCatalog`, `ResourceRegistry`, `DependencyGraph`, `ResidencyManager`, `StreamingScheduler`, `ResourceHandle`, `ResourceLease` | how do assets get catalogued, depended on, made resident and streamed? |
| [`EuphAssetTypes.hpp`](../Lib/Euphemy/Asset/EuphAssetTypes.hpp) | `AssetId`, `ResidencyState`, `ResidencyFlag`, `FailureReason`, `Compression`, `StreamPriority`, `AssetRecord` | what are the asset runtime's value types? |
| [`EuphConfiguration.hpp`](../Lib/Euphemy/Config/EuphConfiguration.hpp) | `Configuration`, `ConfigurationSection` | how do I read a configuration tree? |
| [`EuphConfigurationElement.hpp`](../Lib/Euphemy/Config/EuphConfigurationElement.hpp) | `ConfigurationElement`, `ConfigurationElementType`, `SizedString` | what is one typed configuration value? |
| [`EuphLib.hpp`](../Lib/Euphemy/Config/EuphLib.hpp) | `MH_EUPH_API` | where is the module's export/visibility macro? |
| [`EuphMemory.hpp`](../Lib/Euphemy/Memory/EuphMemory.hpp) | `MemoryManager`, `AllocatorSubsystem`, `PoolSizes` | where are the process-wide PMR arenas (optional, see the module README)? |
| [`EuphVirtualMemory.hpp`](../Lib/Euphemy/Memory/EuphVirtualMemory.hpp) | `AnonymousMappingKind`, `anonymousPageSize`, `reserveAnonymous`, `commitAnonymous`, `guardAnonymous`, `discardAnonymous`, `releaseAnonymous`, `mapAnonymous` | how do I reserve address space, commit part of it, and guard a page? |
| [`EuphLocalization.hpp`](../Lib/Euphemy/Localization/EuphLocalization.hpp) | `Localization` | how do I turn a key into translated text? |

### 7.9 Lib/Euphemy/Net, Platform and Util

| Header | Types | Question it answers |
|---|---|---|
| [`EuphHttpClient.hpp`](../Lib/Euphemy/Net/EuphHttpClient.hpp) | `HttpClient`, `HttpClientOptions`, `HttpResult` | how do I make one HTTP request over TCP or UDP? |
| [`EuphHttpCodecs.hpp`](../Lib/Euphemy/Net/EuphHttpCodecs.hpp) | `ChunkedCodecOptions`, `HttpsClientTransportOptions`, `makeChunkedHttpBodyCodec`, `shouldKeepAlive`, `makeKeepAliveHook`, `makeHttpsClientTransport`, `makeHttpsServerUpgrade` | how do I add RFC 9112 chunked transfer encoding, keep-alive policy and HTTPS/TLS factories to `HttpClient`/`HttpServer`? |
| [`EuphHttpConnection.hpp`](../Lib/Euphemy/Net/EuphHttpConnection.hpp) | `HttpConnection` | how do I read/write an HTTP message over a socket? |
| [`EuphHttpServer.hpp`](../Lib/Euphemy/Net/EuphHttpServer.hpp) | `HttpServer`, `HttpServerOptions`, `HttpRequestHandler`, `HttpServerHooks` | where is the small HTTP server scaffold? |
| [`EuphNetSecurity.hpp`](../Lib/Euphemy/Net/EuphNetSecurity.hpp) | `AeadCipher`, `ReplayWindow`, `X25519KeyPair`, `AeadKeyMaterial`, `AeadDirectionalKeys`, `AeadSessionSecurity`, `makeAeadUdpSecurityPolicy` | how do I protect `Session` or `UdpTransport` datagrams with OpenSSL AEAD, X25519 and replay checks? |
| [`EuphStunNatTraversal.hpp`](../Lib/Euphemy/Net/EuphStunNatTraversal.hpp) | `StunNatTraversal`, `StunNatTraversalConfig`, `StunMessage`, `encodeStunBindingRequest`, `encodeStunBindingResponse`, `decodeStunMessage` | how do I discover a reflexive endpoint via RFC 5389 STUN and send UDP hole-punch probes? |
| [`EuphUdpTransport.hpp`](../Lib/Euphemy/Net/EuphUdpTransport.hpp) | `UdpTransport`, `UdpSecurityPolicy` | what implements `Elv::Net::DatagramTransport` over UDP? |
| [`EuphEpollPoller.hpp`](../Lib/Euphemy/Platform/EuphEpollPoller.hpp) | `EpollPoller` | what is the Linux `EventPoller`? |
| [`EuphEventLoopWakeup.hpp`](../Lib/Euphemy/Platform/EuphEventLoopWakeup.hpp) | `WakeupEvent` | what is the platform wakeup primitive? |
| [`EuphEventPollerFactory.hpp`](../Lib/Euphemy/Platform/EuphEventPollerFactory.hpp) | `PollerBackend`, `AsyncIoBackend`, `createEventPoller`, `selectAsyncIoBackend` | which poller and async backend should this platform use? |
| [`EuphFileWatcher.hpp`](../Lib/Euphemy/Platform/EuphFileWatcher.hpp) | `FileWatcher`, `FileWatchEvent`, `FileWatchAction`, `AssetHotReloader` | how do I watch directories for changes and map modified files back to `AssetCatalog` IDs? |
| [`EuphIoUring.hpp`](../Lib/Euphemy/Platform/EuphIoUring.hpp) | `IoUring`, `IoUringOptions`, `FutexDomain` | what wraps io_uring? (the module README and `docs/networking/PLATFORM.md` say what it covers) |
| [`EuphIocp.hpp`](../Lib/Euphemy/Platform/EuphIocp.hpp) | `Iocp`, `IocpCompletion` | what wraps Windows I/O completion ports? |
| [`EuphKqueuePoller.hpp`](../Lib/Euphemy/Platform/EuphKqueuePoller.hpp) | `KqueuePoller` | what is the BSD/macOS `EventPoller`? |
| [`EuphSelectPoller.hpp`](../Lib/Euphemy/Platform/EuphSelectPoller.hpp) | `SelectPoller` | what is the portable `select(2)` floor? |
| [`EuphWSAPollPoller.hpp`](../Lib/Euphemy/Platform/EuphWSAPollPoller.hpp) | `WSAPollPoller` | what is the Windows `WSAPoll` poller? |
| [`EuphNeuronProgram.hpp`](../Lib/Euphemy/Util/EuphNeuronProgram.hpp) | `Program`, `Instruction`, `NeuronOpcode`, `Activation`, `Neuron` | how is a neuron network stored as a flat state array plus an instruction stream? |
| [`EuphNoise.hpp`](../Lib/Euphemy/Util/EuphNoise.hpp) | `Noise`, `Waveform`, `VoronoiSample`, `VoronoiSettings`, `Interpolation` | where are the deterministic noise, fBm and waveform generators? |

## 8. References

- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the comment policy these `@section` blocks obey,
  and the `[docs]` checks that keep the note tree consistent.
  enum rules, and one provider per concept.
- [`Lib/Euphemy/Media/Image/EuphClut.hpp`](../Lib/Euphemy/Media/Image/EuphClut.hpp) — the worked
  `@section euph_clut_reuse` table of §4.
- [`Lib/Elvavena/Util/Math/ElvInterpolation.hpp`](../Lib/Elvavena/Util/Math/ElvInterpolation.hpp) — `blerp`,
  `tlerp`, the weight structs and the clamped-edge samplers that a caller should not rewrite.
- [`Lib/Elvavena/Util/Math/ElvNormDenorm.hpp`](../Lib/Elvavena/Util/Math/ElvNormDenorm.hpp) — the single owner of
  "value becomes a normalized float and back", including the `Rounding` policy of §5.3.
- [`Lib/Elvavena/Util/Math/ElvMathUtil.hpp`](../Lib/Elvavena/Util/Math/ElvMathUtil.hpp) — the small numeric helpers,
  and the `toUnorm8`/`fromUnorm8` spellings that forward to `ElvNormDenorm`.
- [`Lib/Euphemy/Media/Image/EuphImage.hpp`](../Lib/Euphemy/Media/Image/EuphImage.hpp) — `Image2D`,
  its dimensions, its painter and its sampler.
- [`UnitTests/tests/graphics/ClutTests.cpp`](../UnitTests/tests/graphics/ClutTests.cpp) — the test that now
  builds atlases with the module's own `Image2D::setPixel` instead of a private byte loop.

