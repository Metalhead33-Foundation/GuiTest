# Texture compression {#doc_texture_compression}

*S3TC/BCn, ETC, ASTC: one format table, three containers, four backends*

Status: note (revision 1 — 2026-12-01). It documents the block-compression surface as it now
exists: which formats Euphemy names, how a container is read into them, and what each graphics API
can actually do with the result. Audience: whoever loads a compressed texture, and whoever wonders
why a format that "obviously" exists is still `0` in one backend.

## 1. The format table is the contract

`Euphemy/Media/Image/EuphImageType.hpp` owns every block format, and `Kld::TextureFormat` is a
`typedef` of it, so there is exactly one enum in the tree. Three decisions in that file matter:

- **BC1/BC2/BC3 alias DXT1/DXT3/DXT5.** They are the same formats under two naming conventions, so
  `B_BC1 == B_DXT1` rather than a second id that would have to be translated. Code that speaks BCn
  and code that speaks DXTn agree by construction.
- **The new ids start above `SPECIAL_TYPE_START`** (`BLOCK_TYPE_START = 0x90`). Every predicate
  that tests bit `0x80` to decide "is this a standard colour format" keeps answering no, which is
  what keeps the client-format translators correct without touching them.
- **`blockCompressionLayout()` is the single table** of block extent and byte size, and
  `compressedLevelByteSize()` derives a mip level from it. The DDS, PKM and ASTC readers, the GL,
  Vulkan and Direct3D translators and the tests all consult those two functions. Duplicating the
  knowledge is how an 8-byte BC4 block ends up uploaded as a 16-byte BC5 one.

| Family | Formats | Notes |
|---|---|---|
| S3TC (DXTn) | BC1, BC2, BC3 | 8 or 16 bytes per 4x4 block; the oldest family |
| BPTC | BC4, BC5, BC6H, BC7 | RGTC single/dual channel, HDR (BC6H), LDR RGBA (BC7) |
| ETC | ETC1, ETC2 (RGB, RGB+A1, RGBA) | 4x4, 8 or 16 bytes; ETC2 is mandatory in ES 3.0 |
| EAC | R11, RG11 (UNORM and SNORM) | ETC's single/dual channel corner |
| ASTC | fourteen 2D LDR footprints | 16 bytes per block regardless of footprint |

ASTC's "format" *is* its footprint: one bitstream, fourteen legal block shapes. That is why the
enum carries `B_ASTC_8x8` rather than `B_ASTC`, and why the `.astc` reader derives the format from
the header instead of from a codec id.

Every family with an sRGB spelling has one here (`B_BC7S`, `B_ETC2_SRGB8`, `B_ASTC_SRGB_8x8`, ...),
because the encoder had to choose the transfer function at compression time. `isSrgbFormat()`
answers that question without a second table.

## 2. Containers

Three readers produce these formats. None of them decompresses: the block payload is handed to the
caller unchanged, because a GPU that supports the format should never be shown RGBA8 in between.

### DDS (`EuphDDS.hpp`)

A 128-byte legacy header, an optional 20-byte DX10 header, then the surfaces. Two consequences
drive the reader:

- the legacy header can name only DXT1/3/5 (and BC4/BC5 through vendor FourCCs), so **BC6H, BC7 and
  the sRGB variants exist only in the DX10 header**;
- the DX10 header adds `arraySize` and a resource dimension, which is what separates a cubemap from
  six unrelated slices.

`inspect()` resolves the whole layout - format, mips, array size, faces, depth, payload size -
*without* reading the surface data, and rejects a file whose headers promise more bytes than it
holds. `decode()` then emits one frame per surface in a documented order:

```text
frame = ((slice * faceCount + face) * mipCount + mip)      (volumes: mip-major, then z)
```

Two header quirks are handled rather than assumed:

- **`DDSD_MIPMAPCOUNT` is advisory.** When it is clear, the reader grows the mip count only as far
  as the remaining bytes pay for, instead of assuming a full chain (which would reject a
  legitimate single-level file).
- **`dwPitchOrLinearSize` is not the payload size.** The payload is computed from the block table;
  the header field is ignored for block formats, where it is documented as the top level's size and
  is frequently wrong in the wild.

### PKM (`EuphPKM.hpp`)

Ericsson's container for ETC: a **twelve**-byte header (magic, ASCII version, big-endian codec,
width, height), then blocks. Version 2 adds a per-level `width/height` table, which is the only way
to carry a mip chain. The fixed part is twelve bytes and not sixteen - treating it as sixteen makes
every version 2 file look as though its first level is a pair of zero-sized extents.

### ASTC (`EuphASTC.hpp`)

Sixteen bytes (magic `0x5CA1AB13`, block dimensions, three 24-bit little-endian extents), then
blocks. There is no sRGB flag in the container, so the reader takes it as a parameter rather than
guessing: `decode(device, target, true)` yields the sRGB variant of the header's footprint.

## 3. Per-API coverage

The formats exist in the engine regardless of what a backend can upload. A translator that cannot
express a format returns `0` (GL), `VK_FORMAT_UNDEFINED` (Vulkan) or `DXGI_FORMAT_UNKNOWN` (D3D),
which is the contract the ARGB layouts already had: *the format exists, this API cannot take it*.

| Family | Desktop GL | OpenGL ES | Vulkan | Direct3D 11/12 |
|---|---|---|---|---|
| S3TC | yes (`GL_EXT_texture_compression_s3tc`) | extension (`EXT`/`ANGLE`) | yes | yes |
| BC4/BC5 | yes (core 3.0) | **no** | yes | yes |
| BC6H/BC7 | yes (core 4.2) | **no** | yes | yes |
| ETC1 | **no** | extension (`OES_compressed_ETC1_RGB8`) | **no** | **no** |
| ETC2/EAC | yes (core 4.3) | yes (core 3.0) | yes | **no** |
| ASTC | extension (`KHR_texture_compression_astc_ldr`) | yes (core 3.2) | yes | **no** |

Two notes on the GL column. The ETC2/EAC and BPTC enums come from glad's core 4.3 header; the ASTC
ones do not, because the generated loader was built without the KHR extension. Rather than
regenerate the loader for constants that have not changed since the extension was published,
`KaldiGLCommon/GlVendorFormats.hpp` supplies them and maps each dialect's spelling onto one
`KALDIGL_ASTC_*` name - and documents how to regenerate instead.

`GlCapabilities::supportsTextureCompression` therefore answers a wider question than it used to:
"can this context take compressed uploads at all", checked across all four extension families. A
caller with a specific format in hand asks `translateToInternalFormat` whether it is non-zero, which
is precise where the capability flag is only indicative.

## 4. What is deliberately absent

- **No encoder.** DDS, PKM and ASTC are read, not written; the tree has no BC7 or ASTC compressor
  and does not pretend to. External tools produce the files.
- **No transcoding.** An ETC2 file on a desktop that only has S3TC is refused, not converted. A
  transcode is a different, much larger piece of work than a container reader.
- **No 3D block formats.** ASTC 3D footprints are out of scope; the DDS reader does handle
  uncompressed volumes by emitting one frame per depth slice.

## References

- [`index.md`](index.md) - the graphics node this note belongs to.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §5 (asset and texture pipeline), §7 (deferred
  work).
- [`MATERIALS.md`](MATERIALS.md) - the samplers that read these textures.
- `Euphemy/Media/Image/EuphImageType.hpp` - the format enum, the block table and the family tests.
- `Euphemy/Media/Image/EuphDDS.hpp`, `EuphPKM.hpp`, `EuphASTC.hpp` - the three container readers.
- `KaldiGLCommon/GlVendorFormats.hpp` - the ASTC constants glad does not carry.
- `UnitTests/tests/graphics/CompressedTextureTests.cpp` and `UnitTests/tests/kaldi/FormatTranslationTests.cpp` - the tables
  and the rejection paths, executable.
- Microsoft, *DDS pixel format* and *DDS header* -
  <https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dds-pixelformat>,
  <https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dds-header>
- Wikipedia, *S3 Texture Compression*, *Ericsson Texture Compression*, *Adaptive Scalable Texture
  Compression* - <https://en.wikipedia.org/wiki/S3_Texture_Compression>,
  <https://en.wikipedia.org/wiki/Ericsson_Texture_Compression>,
  <https://en.wikipedia.org/wiki/Adaptive_scalable_texture_compression>
- Khronos, *KHR_texture_compression_astc_ldr* -
  <https://registry.khronos.org/OpenGL/extensions/KHR/KHR_texture_compression_astc_ldr.txt>
