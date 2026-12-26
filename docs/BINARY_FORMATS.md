# Designing a binary format {#doc_binary_formats}

*The rules a new engine-owned binary payload follows*

Status: policy note - It is the companion to [`REUSE.md`](REUSE.md)
(which type), [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) (which file) and
[`ASSET_STREAMING.md`](ASSET_STREAMING.md) (where a game's world begins): those decide *what*
exists; this note decides how a new binary payload is shaped. It is written against the two
shipped precedents — `.lmesh` ([`LteMeshFormat.hpp`](../Lib/Lotte/GFX/LteMeshFormat.hpp)) and the
versioned archive ([`ElvVersionedArchive.hpp`](../Lib/Elvavena/Io/ElvVersionedArchive.hpp)) — and
the device layer both build on ([`ElvIoDevice.hpp`](../Lib/Elvavena/Io/ElvIoDevice.hpp),
[`ElvDataStream.hpp`](../Lib/Elvavena/Io/ElvDataStream.hpp)). Revision 2 fixes the §3.1 read
example — a `constexpr` magic cannot be streamed into — and spells out the fourth §6 shape: a
positional record that grows by `major` + `minor`. It opens no implementation by itself.

| If you are about to… | Read |
|---|---|
| add a new file extension or payload header | §1, §2 |
| write a loader that opens a path, a `FILE` or an `ifstream` | §3 |
| pick an endianness, a field width or a string encoding | §3 |
| decide what a count in the file is allowed to mean | §4 |
| add a compression flag, a codec id or an encryption field | §5 |
| decide how a format version may change | §6 |
| write the tests for a new format | §7 |
| know what is deliberately unspecified | §8 |

The short version: **a record on a `Device`, read and written through `DataStream` with an
explicit big-endian conversion, with a four-byte magic, a version, and no compression flag.**

## 1. Four preconditions

A format is earned, not declared. Before a header exists, these four have answers written down
(the `REUSE.md` §4 table for the first one):

| Precondition | Question the answer must answer |
|---|---|
| One concept, one owner | Which single C++ type models this at runtime, and in which module does it live? Two concepts in one file is two formats; a concept with two readers is a second `REUSE.md` case |
| A concrete consumer | Which code loads it today? A format with no consumer is a guess about the future |
| A conversion path | Which external source (glTF, Assimp, an image codec) or authoring input produces it, and which tool runs that conversion? See [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3 |
| A reuse answer | Why do `VersionedArchive`, `.lmesh`, the package manifest/linker or the asset runtime not already answer it? No answer means no new format |

**Binary is for bulk runtime data; a file a person edits is text.** `.lss` is textual on purpose
(diffable, reviewable, canonical writer): a surface or a theme does not become binary for
compactness. The binary form is the cooked form of something a tool produced, not an authoring
format.

## 2. The header, field by field

Every payload starts with the same skeleton. `.lmesh` is the shape to copy (its comment block
draws the exact layout, `@ref lte_mesh_file_compression` explains the one omission):

```text
u32  magic        four ASCII bytes, big-endian, for example 'LMSH' (0x4C4D5348)
u16  major        format major version (or `.lmesh`'s single `version` word)
u16  minor        format minor version, when the version shape of §6 is chosen
u16  flags        must be 0 (reserved)
...              name / counts / records
raw  payload      the bulk bytes, whose byte order is the payload's own (§3)
```

| Field | Rule | Precedent |
|---|---|---|
| magic | Exactly four ASCII bytes, declared as a `std::uint32_t` `constexpr` next to the version. Written through the endian-aware stream, so on disk it reads as its own letters in order. Not a palindrome, so a byte-swapped file is detectable | `MeshFileMagic` (`LMSH`), `ArchiveMagic` (`ELVA`), `BezierPatchFileMagic` (`LBP1`) |
| version | A `constexpr` next to the magic that says what this build writes and the only thing it reads, or the accepted range (§6) | `MeshFileVersion = 1`, `ArchiveFormatMajor = 1` |
| flags | Writer writes 0; reader rejects a non-zero value until the bit is defined. A new flag is a format decision, not an escape hatch (§6) | `.lmesh` `u16 flags`, "must be 0 (reserved)" |
| name | The stream's own string encoding: a `u32` element count **including** the trailing null, then the elements, then the null. UTF-8, no BOM, an identifier rather than localised text. Do not write a second length-prefixed string helper | `Elv::Io::DataStream` `operator<<` for `std::string`/`std::string_view` |
| counts | `u32`, validated before use (§4). A per-element count is how a reader calculates the payload without a size field | `.lmesh` `vertexCount`, `indexCount`, `submeshCount` |
| payload limit | A named `constexpr` the reader enforces before allocating | `MeshFilePayloadLimit` (512 MiB) |

Two traps are worth naming because they are easy to hit:

- **The magic is a `uint32_t`, not a `char[4]`.** `'LMSH'` is `0x4C4D5348`; a `DataStream<Big>`
  writes it as the bytes `LMSH`. Writing four chars through a separate path is how a file ends up
  with a magic that fails on the other endianness.
- **The string's `u32` counts the null.** Reading it as an element count without that `+ 1`
  produces an off-by-one slice, or an empty string for an empty count.

The header comment carries the layout block itself, as `LteMeshFormat.hpp` does: the format is
described in the header next to the constant, not only in a note.

## 3. Serialise through the device, never through a file

**No codec opens a file.** No `toFile`, no `fromFile`, no `save(path)`, no `load(path)`, no
`FILE*`, no `std::ifstream`/`std::ofstream`, no `std::filesystem::path` parameter on a payload
reader or writer. The codec takes `Elv::Io::Device&` and nothing else; the caller opens the
file (`Euphemy::Io::File`, `MemoryMappedFile`, `TempFile`), the socket, the archive entry or the
memory buffer and hands the device over.

The two shipped payloads already do this: `writeMesh(Elv::Io::Device&, const MeshData&)`,
`readMesh(Elv::Io::Device&)`, `VersionedArchiveWriter`/`VersionedArchiveReader` take
`Elv::Io::Device&`, and `DDS::inspect(Elv::Io::Device&)` does the same in Euphemy. What the rule
buys is the whole device inventory for free, with no codec change:

| Want | Device (`Lib/Euphemy/Io`) | Source |
|---|---|---|
| a file on disk | `File`, `MemoryMappedFile`, `Filesystem` | `EuphFile.hpp`, `EuphMemoryMapped.hpp` |
| a file in memory | `MemoryDevice`, `PmrMemoryDevice`, `ReadOnlyBufferWrapper`, `ConstBufferDevice` | `EuphMemoryDevice.hpp`, `EuphBufferDevice.hpp`, `EuphConstBufferDevice.hpp` |
| smaller bytes | `ZstdCompressor`/`ZstdDecompressor`, `SnappyCompressor`/`SnappyDecompressor`, `ZlibCompressor`/`ZlibDecompressor` | `EuphZstd.hpp`, `EuphSnappy.hpp`, `EuphZlib.hpp` |
| encrypted bytes | `CryptoWriteDeviceProxy`, `CryptoReadDeviceProxy` | `EuphCryptoProxyDevice.hpp` |
| a discard or a zero source | `NullDevice` | `EuphNullDevice.hpp` |
| stdio | `StdfileWrapper` | `EuphStdfileWrapper.hpp` |

A path-taking codec is also a codec that grows a second compression path: it cannot take the
zstd proxy without knowing about it, so it re-implements compression instead. This is the same
rule as [`ASSET_STREAMING.md`](ASSET_STREAMING.md) §6, one layer down.

### 3.1 The stream, and the endianness

Serialise every scalar through the stream with the endianness named *at the type*, not left to
the default and never left to the host:

```cpp
using MeshStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;
// writing: the constants go out as they stand
MeshStream out(device);
out << MeshFileMagic << MeshFileVersion << flags << mesh.name;
// reading: the magic and the version are compared, so they are read into locals first
MeshStream in(device);
std::uint32_t magic = 0;
std::uint16_t version = 0, readFlags = 0;
in >> magic >> version >> readFlags;
if (magic != MeshFileMagic) return {MeshFileStatus::BadMagic, "...", std::nullopt};
if (version != MeshFileVersion) return {MeshFileStatus::BadVersion, "...", std::nullopt};
```

A `constexpr` cannot be streamed into: `operator>>` takes a non-const reference, and a reader has
to compare the value against the constant anyway — that comparison is where `BadMagic` and
`BadVersion` come from.

Both `.lmesh` (`MeshStream` in `LteMeshFormat.cpp`) and the archive (`ArchiveStream` in
`ElvVersionedArchive.cpp`) spell out `Endian::Big`. `DataStream`'s default is already `Big`, but
the two precedents name it and a new format does too: `Endian::Native` is never written into a
file's contract, because then the file is not portable and the tests pass only on one host.
Big-endian on the wire is the house convention; a new format states its byte order in its header
comment.

What `DataStream` gives for free, and what therefore must not be written again:

| Need | Use | Note |
|---|---|---|
| a scalar with conversion | `operator<<`/`operator>>` for the fixed-width integers, `float`, `double`, `half_float::half`, `char16_t`/`char32_t` | writes in the stream's endianness |
| a string | `operator<<`/`operator>>` for `std::string`/`std::string_view` | the counted-with-null form (§2) |
| an optional or a pair | `std::optional<T>`, `std::pair<A, B>` overloads | presence flag, then the value |
| a range | `writeElements(first, last, writeSize)` / `readElementsInto` | bulk path only for single-byte elements or a `Native` stream; otherwise element by element |
| a vector or a map | the `VectorLike`/`MapLike` overloads | **trusted sizes only** — see §4 |
| a variable-length integer | `readULEB128`/`writeULEB128`, `Leb(value)` | only where reader and writer both agree to use it |

A record then either overloads `operator<<`/`operator>>` in its own namespace (nested records
compose through ADL, which is what the pair/optional overloads already assume) or keeps the
shipped shape of a free `writeX(Device&, const X&)`/`readX(Device&)` pair that builds a stream
internally and returns a status (§3.2). One of the two per format, not both for one record.

### 3.2 Errors: the stream does not check a short read

`DataStream::operator>>` returns `*this` unconditionally; it does not compare the device's
return count. A truncated file therefore yields a partially filled record and a stream that
looks fine. The format's reader must catch that, and the two precedents show the two acceptable
shapes:

| Shape | Used by | Contract |
|---|---|---|
| A status enum, a message, an `std::optional` payload | `.lmesh` (`MeshFileStatus`, `MeshReadResult`), `VersionedArchiveReader::status()`, `ArchiveStatus` | The caller logs the sentence and skips the file; no exception crosses a tool boundary |
| Throw `std::runtime_error` | Euphemy's image readers (`DDS::inspect`, `KTX2::inspect`) | A codec whose contract is already exception-based |

A new payload follows `.lmesh`: a status enum with named cases (`BadMagic`, `BadVersion` or
`UnsupportedVersion`, `BadLayout`, `Truncated`, `DeviceError`) and a result struct with `ok()`,
a one-sentence `message` and the payload on success. The status names are part of the header;
the message names the field and what was expected, and carries the wanted version on a version
failure.

### 3.3 Field widths and raw blobs

| Don't | Do |
|---|---|
| `int`, `long`, `size_t`, `bool` on the wire | `std::uint32_t`, `std::int32_t`, `std::uint16_t`, `std::uint8_t`; a boolean is a `u8` with `0`/`1` that the reader validates, because `operator<<(bool)` writes `sizeof(bool)`, a host property |
| an `enum class` cast to a byte | its underlying `std::uint8_t`/`std::uint16_t`, validated against the enum's own name table; a value the build does not know is a `BadLayout`, not a clamp. [`PROCEDURAL.md`](PROCEDURAL.md) §1: an enum owns one name table, and a string exists only at the file boundary |
| a whole C++ struct | field by field, or a packed byte blob whose layout the header specifies. `sizeof(struct)` carries padding and bitfield layout; `static_assert(sizeof)` is for an in-memory/GPU block (`MorphUniforms`), not for the wire |
| a `float` bit-cast into `uint32_t` by hand | `stream << value`; `half_float::half` is already a stream type |
| a `memcpy` of a raw blob into a typed array | the element loop, or a documented blob whose byte order is written down |

**A raw blob's byte order is the blob's responsibility, and it is stated.** `.lmesh` writes the
vertex blob in its channel formats (the layout describes the bytes, so the reader rebuilds the
layout and compares rather than trusting a stride) and writes the index blob big-endian word by
word. A reader that `memcpy`s a blob into `uint32_t[]` because "we are little-endian" is a bug
that ships and fails only on a big-endian port; if a blob must stay raw, its header comment
names the byte order and a test reads a hand-written byte sequence (§7).

## 4. Counts, limits and validation

The reader's job is to reject a broken file before it costs memory. Do the checks in this order:
magic, version, then every count against the bytes that remain and against a named payload
limit, and only then allocate.

| Rule | Why | Precedent |
|---|---|---|
| A count is untrusted input | On a decompressing device the file is the *output*; a four-byte count can claim gigabytes without the file being big | `DDS::inspect` rejects an over-promising header before `decode` allocates |
| Validate before `resize` | `DataStream`'s `vector` and `string` readers read a `u32` and resize to it immediately; the size has not been checked yet. Read the count yourself, check it, then read the elements | `MeshFilePayloadLimit` (512 MiB) is the ceiling `.lmesh` checks against |
| A count the remaining bytes cannot satisfy is `Truncated` | Not a large allocation; not a partially filled container | `.lmesh` `Truncated` |
| A header that disagrees with itself is `BadLayout` | `.lmesh` rebuilds the layout from the channel list and compares the stride; a file cannot describe a stride it does not have | `.lmesh` `BadLayout` |
| Unknown enum values are named, not clamped | A format that silently reads a newer value as an older one corrupts data quietly | `ArchiveStatus::BadTag`, `BadLayout` |
| Repair nothing, guess nothing | A reader that fixes up a file makes two writers' output indistinguishable | `.lmesh` reader |

On a proxy device `size()` may not describe the decompressed payload, so a reader should keep a
running byte budget against its own limit rather than trusting `size()` alone. A parser that
does one-byte stream reads should also document that a raw file wants
`Elv::Io::BufferedReadDeviceProxy`, which is the device-layer answer to "stop the parser doing
one-byte reads".

## 5. Compression and encryption are device layers

**No format has a compressed flag, a codec id, an uncompressed length, a cipher id, an IV or a
key id.** The payload is written exactly as if the device were a plain file; wrapping the device
is the whole mechanism. `.lmesh` states this as `@section lte_mesh_file_compression` and the
`[mesh]` tests pin the zstd composition.

| Want | Wrap the device in |
|---|---|
| a smaller file | `Euphemy::Io::ZstdCompressor` / `ZstdDecompressor` (or the Snappy / Zlib pair) |
| an encrypted file | `Euphemy::Io::CryptoWriteDeviceProxy` / `CryptoReadDeviceProxy` (`CipherType`, key) |

The consequences of doing it this way are the reason for the rule:

- **A `.lmesh.zst` is written exactly as a `.lmesh`.** The extension chooses the proxy at the
  call site; the file content never names the codec and the reader never guesses. The one
  requirement is that the reader knows which proxy to install, which is a file-name decision.
- **Two writers cannot disagree about which codec is canonical.** A format flag would have to
  pick one codec, then a second flag, then a codec-id table; the proxies already have one each.
- **Key policy is not the payload's business.** Key derivation, nonce discipline, rotation and
  key ids belong to the game or the package manifest. A payload that carries a key id has frozen
  one game's key management into a format.
- **A format that needs random access is not compressed as a whole.** That is not a reason to
  invent per-payload compression: either the record is small enough to decompress once, or the
  per-chunk ranges belong to the generic archive/chunk layer (see [`ASSET_STREAMING.md`](ASSET_STREAMING.md)
  §6 rule 2, and §4 for the container that owns it). A payload with an internal chunk table of codec + CRC is the second compression
  path this rule exists to refuse.

**Is `.lmesh` revised to be compressed or encrypted? No.** It already composes the zstd pair
(tested in `[mesh]`), and the crypto proxies wrap it the same way; adding a flag would fork the
wire from the device layer, break the existing `.lmesh.zst` composition and give the format a
codec table it does not need. A cook step that wants a smaller geometry file emits
`.lmesh.zst`; a distribution that wants it encrypted wraps the same device.

## 6. Versioning

| Rule | Detail |
|---|---|
| One major per reader | A reader accepts exactly its own major and reports the wanted version. `.lmesh` `MeshFileVersion = 1`; archive `ArchiveFormatMajor = 1`. A different major is `BadVersion` / `UnsupportedVersion`, not a best-effort read |
| The constant lives with the magic | `MeshFileMagic` + `MeshFileVersion`; `ArchiveMagic` + `ArchiveFormatMajor`. A literal `1` at a call site is the failure this rule is about |
| Never reorder or reuse a field | A field that changes meaning is a major bump. Narrowing a width is a major bump. Removing a field is a major bump (or keep reading and ignoring it until then) |
| Additive changes need a stated shape | Pick one of the three below and write it in the header; do not mix shapes |
| Deterministic output | No timestamps, host names, paths or tool versions in the payload. The same input produces byte-identical output, and a test pins it |

Four shapes are in use or available, and a new format picks one explicitly:

| Shape | How a new field arrives | Cost | In the tree |
|---|---|---|---|
| Fixed record, strict | A single `u16` version, bumped for every change; the reader knows only its own version | Simplest; an old reader refuses a newer file outright | `.lmesh` today (`u16 version`, `u16 flags`); `MeshFileVersion = 1` |
| Tagged fields | A field has a four-byte tag and a type; the reader skips a type it does not know | A name table and a tag per field; no random access through the body | [`ElvVersionedArchive.hpp`](../Lib/Elvavena/Io/ElvVersionedArchive.hpp) (major + per-package minor; `ArchiveStatus`) |
| Section table | A directory of `(fourCC, byteLength)`; unknown sections are skipped by length, known ones read in any order | A small directory; per-section lengths make skipping possible | Not implemented for any engine payload; if a container needs it, add it to the generic archive layer, not to a bespoke file (`ASSET_STREAMING.md` §6 rule 2) |
| Fixed record, major + minor | A new field is appended at the **end** of the record's positional field list and `minor` increments; a field is never inserted, reordered or removed. A reader accepts its own major and a minor up to its own, reads the fields it knows and ignores the trailing ones | Two more bytes and an append-only discipline; a reader reaches a newer minor only when the bytes it does not know can be skipped — the record is the payload and the reader stops at its own last field, or a length says where the record ends | Used by the shared `Asset/LteRecordFormat.hpp` frame (`major = 1, minor = 0`): asset records `.lskel` (`LSKL`), `.lskin` (`LSKN`), `.lmorph` (`LMRF`), `.lanim` (`LANM`), `.lvis` (`LVIS`) and `.lmodel` (`LMDL`, `Asset/LteModelFormat.hpp`); renderer world payloads `.lprobe` (`LPRB`), `.lfog` (`LFOG`) and `.lsky` (`LSKY`, `GFX/LteWorldDataFormat.hpp`); and binary GUI layouts `.lgui` (`LGUI`, `Gui/Core/LteGuiLayoutFormat.hpp`, written directly over `Elv::Io::DataStream<Big>`) |

If a new format expects additive fields, choose the shape **now** rather than retrofitting it
later: a single-version record whose body is positional cannot grow a field without a major
bump, and bolting a minor onto it after the fact is a second format wearing the first one's
magic. A `u16 major` + `u16 minor` header from day one costs two bytes and leaves the door open
— provided the header says what a minor permits: the append-only rule of the fourth shape, and
where a reader with an older minor stops. A `minor` that neither side can act on is decoration,
not a version.

A `flags` word is not the escape hatch for a new feature. `.lmesh`'s comment says it: *must be
0 (reserved)*; the writer writes 0 and the reader rejects a non-zero word until a bit is defined
in a major bump. A flag that changes how the body parses is a version; a flag that is only an
optimiser hint is a flag.

## 7. Tests every new format gets

| Test | What it pins | Precedent |
|---|---|---|
| Round trip through a memory device | The record after write then read equals the record before | `MeshFormatTests.cpp`, `[mesh]` |
| Round trip through `ZstdCompressor`/`ZstdDecompressor` | Device composition with no codec change | `[mesh]` |
| A foreign stream is refused by magic | `BadMagic`, not a partial read | `MeshFormatTests.cpp` |
| Every error status | Bad version, bad layout/enum, truncation at a boundary, a count the bytes cannot satisfy (and no large allocation) | `MeshFormatTests.cpp` |
| Deterministic bytes | Two writes are equal; a golden byte vector or a fixed hash pins the wire. Neither `.lmesh` nor the archive has this today; a new format starts with it | — |
| Endianness, not just a round trip | Decode a hand-written big-endian byte sequence. A round trip passes on one host even when both ends forgot the conversion | — |
| The shared model | The reader produces the same `MeshData` (or `MorphTargetSet`, ...) the importer produces, so a tool and the runtime agree on the value | [`MATERIALS.md`](graphics/MATERIALS.md) §8.3 |

The header comment is part of the deliverable: the layout block, the byte order, the version
statement and the status names live in the header [`DOCUMENTATION.md`](DOCUMENTATION.md) §6 asks
every header for, and the format's note (if any) links it rather than restating it.

## 8. The checklist

1. One concept, one owner type, one consumer, one conversion path — written down (`REUSE.md` §4).
2. Four-byte non-palindromic magic, `constexpr` next to the version constant.
3. Version word from day one, with the shape (§6) chosen and the header saying what the build
   writes and reads.
4. `flags` word written 0 and rejected when non-zero.
5. Every scalar through `Elv::Io::DataStream<Elv::Util::Endian::Big>`; fixed-width types; a
   boolean is a validated `u8`; no struct dumps.
6. Counts validated against the remaining bytes and a named payload limit, before `resize`.
7. Status enum + message + `std::optional` payload; every named case has a test.
8. Device in, device out: no path, no `FILE`, no `ifstream`, no `ofstream`.
9. No compression flag and no encryption field; the proxies compose.
10. Deterministic bytes and a golden byte vector; a zstd round trip; a hand-written endian case.
11. Header comment carries the layout block, byte order and version statement.
12. The note that lists the format points at the header, and the header points at the types it
    reuses (`REUSE.md` §4).

## 9. Deliberately not specified

- **No universal container and no schema language.** A payload's layout is a header comment the
  reader implements; `ElvDataSerializationSchema` exists for a generic codec that already knows a
  struct, and is not a file-format definition language.
- **No mandated compression or encryption.** The device layer owns both.
- **No JSON schema for a payload's descriptor.** That is tooling's, not the payload's.
- **No layout for animations, morphs, skeletons or world payloads here.**
  [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §2.3 inventories the frozen `major = 1, minor = 0`
  formats (`.lskel`, `.lskin`, `.lmorph`, `.lanim`, `.lvis`, `.lmodel`, `.lprobe`, `.lfog`,
  `.lsky` and binary `.lgui`); the authoritative wire layouts live in their owning headers.
  The `.epak` container is the generic chunk layer of [`ASSET_STREAMING.md`](ASSET_STREAMING.md)
  §4: the one place a chunk codec may be named.
- **No change to `.lmesh`, the archive or the image codecs.** This note is forward-looking; it
  records what the next format must do, not a revision of the ones that already pass.

## References

- [`index.md`](index.md) — the documentation root this note belongs to.
- [`REUSE.md`](REUSE.md) — the rule against a second copy of what the tree already has, and the
  header inventory a new format searches first.
- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) — canonical formats, the conversion pipeline and the
  animation/morph/skeleton study.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — the world/asset boundary and the generic
  archive/chunk layer that a section table would belong to.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the header comment policy the layout block obeys.
- [`PROCEDURAL.md`](PROCEDURAL.md) — the enum name-table rule a wire enum follows.
- `Lib/Lotte/GFX/LteMeshFormat.hpp` — the worked `.lmesh` layout, status enum and device composition.
- `Lib/Elvavena/Io/ElvVersionedArchive.hpp` — the tagged-field archive, its magic and major version.
- `Lib/Elvavena/Io/ElvIoDevice.hpp`, `Lib/Elvavena/Io/ElvDataStream.hpp` — the device seam and the
  endian-aware stream every payload goes through.
- `Lib/Euphemy/Io/EuphZstd.hpp`, `Lib/Euphemy/Io/EuphCryptoProxyDevice.hpp` — the compression and
  encryption proxies that replace format flags.
- `UnitTests/tests/graphics/mesh/MeshFormatTests.cpp` — the `.lmesh` round trip, the refusal
  paths and the zstd composition.
