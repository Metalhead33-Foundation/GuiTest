# Texture compression {#doc_texture_compression}

*S3TC/BCn, ETC, ASTC, KTX2: one format table, containers, four backends*

Status: note (revision 3 — 2026-12-15). It documents the block-compression surface as it now
exists: which formats Euphemy names, how DDS/PKM/ASTC/KTX 2.0 are read into them, what each
graphics API can actually do with the result, and where the Basis Universal half of KTX 2.0 /
`KHR_texture_basisu` still stops. Audience: whoever loads a compressed texture, and whoever
wonders why a format that "obviously" exists is still `0` in one backend.

## 1. The format table is the contract

`Lib/Euphemy/Media/Image/EuphImageType.hpp` owns every block format, and `Kld::TextureFormat` is a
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

Three implemented readers produce these formats. None of them decompresses: the block payload is
handed to the caller unchanged, because a GPU that supports the format should never be shown RGBA8
in between. KTX 2.0 is a fourth, much broader container and is documented as a gap in §4.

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

### KTX 2.0 (`EuphKTX2.hpp`)

KTX 2.0 is a binary container rather than one compression format. The reader validates the
12-byte identifier and 80-byte little-endian header, the per-mip level index, the Data Format
Descriptor (DFD) and optional Key/Value Data (KVD), then resolves levels through the same format
table the other readers use. Supported supercompression schemes are `0` (none), `2` (Zstandard
through `Euph::Io::ZstdDecompressor`) and `3` (ZLIB through `Euph::Io::ZlibDecompressor`); the
reader emits one `DecodeTarget` frame
per array slice/face/mip (`((slice * faceCount + face) * mipCount + mip)`, with uncompressed
volume slices mip-major) and preserves the block payload unchanged.

The container half is deliberately separated from the universal-texture half:

- scheme `1` (BasisLZ) and `vkFormat == VK_FORMAT_UNDEFINED` with an `ETC1S` or `UASTC` DFD model
  are refused with a message naming the missing Basis Universal transcoder;
- 3D block-compressed textures are refused (3D block formats remain out of scope);
- `KTXorientation` other than `rd`, `KTXswizzle` other than `rgba`, malformed DFD/KVD tables and
  truncated levels are refused rather than guessed at.

The existing per-API coverage table below therefore applies unchanged to a direct-format KTX2
level; a Basis Universal KTX2 file is recognised and refused, not misread.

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
`Lib/KaldiGLCommon/GlVendorFormats.hpp` supplies them and maps each dialect's spelling onto one
`KALDIGL_ASTC_*` name - and documents how to regenerate instead.

`GlCapabilities::supportsTextureCompression` therefore answers a wider question than it used to:
"can this context take compressed uploads at all", checked across all four extension families. A
caller with a specific format in hand asks `translateToInternalFormat` whether it is non-zero, which
is precise where the capability flag is only indicative.

## 4. KTX 2.0, `KHR_texture_basisu` and KTX-frag

### 4.1 Current support: container reader, no transcoder

The container reader is implemented in `Lib/Euphemy/Media/Image/EuphKTX2.hpp/.cpp`: header, level
index, DFD/KVD validation and schemes `0`/`2`/`3` for direct GPU or uncompressed formats, with
mips, arrays and cubemaps. The rest of the universal-texture path is still absent:

- `Euph::Media::Image::Format` / `Kld::TextureFormat` has no ETC1S or UASTC intermediate format,
  and no Basis transcode-target representation;
- `Lib/Lotte/Asset/LteGltfIO.cpp` maps the fastgltf MIME enum `image/ktx2` to the string
  `"image/ktx2"`; it now gates `KHR_texture_basisu` explicitly (a required extension, or a
  texture whose only source is Basis, returns `GltfImportStatus::UnsupportedExtension`), while
  a document that lists the extension as used and retains a core `texture.source` fallback still
  imports. It still does not enable fastgltf's `KHR_texture_basisu` extension flag or retain a
  Basis image as a usable texture source;
- the Sandbox decoder calls `decodeImagePayload` for PNG/JPEG/TGA and has no KTX2 path;
- there is no Basis Universal transcoder (ETC1S/UASTC/BasisLZ) in the tree; those KTX2 files are
  refused by name.

Consequently a `.ktx2` image in a glTF document still cannot be decoded through the direct
Basis path. The extension contract is enforced, however: if the document lists
`KHR_texture_basisu` in `extensionsRequired`, the importer returns
`GltfImportStatus::UnsupportedExtension` naming the missing transcoder; if it appears only in
`extensionsUsed` and the core `texture.source` carries a PNG/JPEG fallback, the fallback is used.
A texture whose only source is Basis is refused by name rather than silently skipped.

### 4.2 What KTX 2.0 actually is

KTX 2.0 is a binary container, not one compression format. Its 12-byte identifier is the ASCII
`KTX 20` signature followed by `0x0D 0x0A 0x1A 0x0A`; all fields are little-endian. The header
carries `vkFormat`, `typeSize`, `pixelWidth`, `pixelHeight`, `pixelDepth`, `layerCount`,
`faceCount`, `levelCount`, `supercompressionScheme`, and the byte offsets/lengths of the Data
Format Descriptor (DFD), Key/Value Data (KVD) and Supercompression Global Data (SGD). After the
header comes a level index with one `(byteOffset, byteLength, uncompressedByteLength)` triple per
mip level, then the DFD blocks, sorted KVD pairs, optional SGD, and the mip images. A single file
can therefore carry mip chains, 2D arrays, cubemaps and 3D textures; `levelCount == 0` means one
level. The DFD is authoritative for format/channel/colour-space interpretation and
`KTXorientation` / `KTXswizzle` metadata may request flipping or channel swizzling on upload.
The current backend translators have no entry point for this header or DFD; adding KTX2 means a
new reader plus a mapping from DFD/vkFormat to the existing `Format` table, not a new GPU format
for every KTX file.

`supercompressionScheme` is applied independently to each mip level and has these defined ids:

| Id | Scheme | Payload |
|---|---|---|
| `0` | None | Raw or GPU block-compressed level bytes |
| `1` | BasisLZ | ETC1S slice data plus BasisLZ global data |
| `2` | Zstandard | Zstd-compressed level bytes (RFC 8478) |
| `3` | ZLIB | Deflate/Zlib-compressed level bytes (RFC 1950) |

The other ranges are reserved. Scheme `0` and `2`/`3` can carry ordinary GPU-compressed or
uncompressed texels; schemes `1` and UASTC-with-Basis features are intermediate universal
formats and must be transcoded before sampling. Supporting KTX2 is therefore two separate
projects: a container/DFD reader (`0`/`2`/`3`, direct GPU formats) and a Basis Universal
transcoder (`1` ETC1S and UASTC, with target selection per backend).

### 4.3 `KHR_texture_basisu`

`KHR_texture_basisu` (ratified, glTF 2.0) adds a `source` property on the `textures` object:

```text
textures[i].source                              -> core PNG/JPEG image, optional fallback
textures[i].extensions.KHR_texture_basisu.source -> image index of a KTX v2 image
```

For GLB the KTX2 image uses `images[].mimeType = "image/ktx2"`; for `.gltf` it is a URI to a
`.ktx2` file. The image must be a **2D KTX v2** image with Basis Universal supercompression. The
normative restrictions that matter to an importer are:

- ETC1S uses `supercompressionScheme = 1` (BasisLZ) and a DFD with `KHR_DF_MODEL_ETC1S` channels;
  UASTC uses scheme `0` (None) or `2` (Zstandard) and `KHR_DF_MODEL_UASTC` channels;
- dimensions must be multiples of 4;
- colour data must declare BT.709 primaries and sRGB transfer, while non-colour data must declare
  unspecified primaries and linear transfer in the DFD;
- `KTXswizzle` must be `rgba` or absent, and `KTXorientation` must be `rd` or absent;
- premultiplied alpha must not be flagged unless the material requires it;
- if the sampler uses mipmap minification (or no sampler is defined) the KTX2 file should contain
  a full mip pyramid, otherwise the engine may have to generate the missing levels at runtime.

At runtime the engine transcodes ETC1S/UASTC into a platform-supported block format (BC, ETC2,
ASTC or BC7 depending on the backend), or to uncompressed RGBA8 when no acceptable transcode
target exists. The extension recommends ETC1S for colour and UASTC for non-colour data, and says
UASTC non-colour should fall back to RGBA8 rather than a low-quality block target when BC7/ASTC
are unavailable. Notice that this is precisely the "no transcoding" absence in §5: KTX2 support
requires a transcoder whose output format is chosen from the backend's per-API coverage table.

### 4.4 KTX-frag is not a texture format

The KTX Fragment URI specification (`KTX-frag` 1.0.1) is an HTTP/URI addressing scheme, not a
container or a compression codec. Query or fragment parameters select ranges of a KTX resource:
`m` for mip levels, `a` for array layers (and temporal frames via KTXanimData), `f` for cube
faces, and `xyzwhd` for spatial rectangles, in both queries and fragments. It exists so a Web
client can request subparts of a KTX2 resource without downloading the whole file. It does not
change the offline upload path above; a future HTTP streaming reader would parse those
parameters into range requests, while the GPU still receives KTX2 payloads through §4.2/§4.3.

### 4.5 What implementation would need

Before KTX2 can be claimed as supported, the minimum work is:

1. a strict KTX2 reader for the header, level index, DFD/KVD/SGD validation and bounds checks;
2. mapping of supported `vkFormat`/DFD values to `Euph::Media::Image::Format` (and rejecting the
   formats no backend can upload);
3. decompression for Zstandard/ZLIB and, if universal textures are in scope, BasisLZ global-data
   parsing plus UASTC/ETC1S block decoding/transcoding to the backend's target formats;
4. honouring `KTXorientation`, `KTXswizzle`, sRGB/linear DFD transfer and mip presence;
5. glTF `KHR_texture_basisu` import (including fallback versus `extensionsRequired` failure) and
   texture-source resolution in `GltfTexture`/`LteGltfIO`;
6. backend tests, including a KTX2 fixture with mips/arrays/cubemaps and a transcoded
   non-colour normal/roughness map.

## 5. What is deliberately absent

- **No encoder.** DDS, PKM and ASTC are read, not written; the tree has no BC7 or ASTC compressor
  and does not pretend to. External tools produce the files.
- **No transcoding.** An ETC2 file on a desktop that only has S3TC is refused, not converted. A
  transcode is a different, much larger piece of work than a container reader; this is also why
  `KHR_texture_basisu` is still only documented in §4.
- **No Basis Universal transcoder.** The KTX2 container, DFD and Zstd/ZLIB supercompression are
  implemented, but scheme `1` (BasisLZ) and ETC1S/UASTC DFD models need a transcoder and are
  refused by name; `assets` carrying `KHR_texture_basisu` must not be reported as supported.
- **No 3D block formats.** ASTC 3D footprints are out of scope; the DDS reader does handle
  uncompressed volumes by emitting one frame per depth slice.

## References

- [`index.md`](index.md) - the graphics node this note belongs to.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §5 (asset and texture pipeline), §7 (deferred
  work).
- [`MATERIALS.md`](MATERIALS.md) - the samplers that read these textures.
- `Lib/Euphemy/Media/Image/EuphImageType.hpp` - the format enum, the block table and the family tests.
- `Lib/Euphemy/Media/Image/EuphDDS.hpp`, `EuphPKM.hpp`, `EuphASTC.hpp` - the three implemented container readers.
- `Lib/Lotte/Asset/LteGltfIO.cpp` - the glTF MIME table and the current absence of `KHR_texture_basisu` handling.
- `Lib/KaldiGLCommon/GlVendorFormats.hpp` - the ASTC constants glad does not carry.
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
- Khronos, *KTX File Format Specification, version 2.0* -
  <https://registry.khronos.org/KTX/specs/2.0/ktxspec.v2.html>
- Khronos, *KTX Fragment URI specification 1.0.1* -
  <https://registry.khronos.org/KTX/specs/2.0/ktx-frag.html>
- Khronos, *KHR_texture_basisu* -
  <https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_texture_basisu/README.md>
