# Asset streaming {#doc_asset_streaming}

*Where the engine's responsibility for assets ends and a game's world begins*

Status: boundary study (revision 5 — 2026-12-24). This note answers one design question:
should a generic engine own a *world-data format*? It records the boundary the tree follows,
the runtime pieces that already cross it, what a game owns instead, and why the question of
serialising a scene graph is deliberately deferred.

Revision 5 completes the container. **Encryption** is in as major 2 (`PackageArchiveWriter::setEncryptionKey`/`setEncryptionSalt`, `PackageArchiveReader::open(source, key)`, the `KeyRequired` status, `setPackageArchiveKeyProvider` for PhysicsFS, `AssetPacker --password`/`--key`); **identical files share their chunks** (128-bit FNV-1a plus size, `deduplicatedFiles()`); the packer reads **zip64** and `.tar.gz`/`.tar.zst`; and `[epak]` grew to eleven cases - the encrypted round trip and its refusals, dedupe, a counting source that proves a read touches one chunk, path validation, the big-endian header/footer bytes with a pinned hash of a whole container, a Lotte `.lvis` payload inside an archive, and two threads reading one mounted archive. The nonce uses the chunk-table index rather than the sketched `(fileIndex, chunkIndex)`: a shared chunk has no unique file index.

Revision 4 lands the container §4 described. `Lib/Euphemy/Io/EuphPackageArchive.hpp/.cpp` is
the reader and writer, `EuphPackageArchivePhysFs.hpp/.cpp` the `epak` `PHYSFS_Archiver` that
mounts one, and `Tools/AssetPacker` (\ref mod_assetpacker) the packer that turns a directory,
`.zip` or `.tar` into an `.epak`; `UnitTests '[epak]'` pins the round trip, the raw-chunk
fallback, determinism, the entry device, every refusal status and a real PhysicsFS mount, and
a directory, its tar and its zip pack to byte-identical containers.

Revision 3 answered the question §7 carried: a concrete consumer does need a generic chunk
layer, and §4 fixes its shape - a read-only container, working name **`.epak`**, that is at
once a PhysFS archive (`PHYSFS_registerArchiver`) and a carrier for an unchanged
`ElvVersionedArchive` manifest (package name, version, dependencies). (The fuller design
card, with the byte tables and the rejected alternatives, is kept in the private research tree
and not part of this reference.)

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| add a world, level or map format to the engine | §2, §3 |
| decide whether a feature belongs in Lotte, Euphemy or the game | §2 |
| add a streaming asset store or a GPU upload path | §3 (what already exists) |
| design or read the package container (`.epak`) | §4 |
| design how a game's cells, chunks or maps are loaded | §5, §6 |
| decide whether a scene graph should be serialisable | §2, §6, §7 |
| wonder what remains undecided | §7 |
| know what is deliberately excluded | §8 |

The short answer: **game-world semantics belong to the application; the engine owns the
generic CPU asset runtime, the GPU upload/residency bridge, and renderer runtime payloads.**
There is no engine-owned `World` schema and no engine-owned world file format.

## 2. The boundary

A world file is not one thing. It mixes three layers with different owners:

| Layer | Owner | Examples |
|---|---|---|
| Game world model and policy | application or game module | cells and their neighbours, RTS map tiles, racing track segments, turn-based scenario regions, gameplay entities, spawn markers, quests, AI/nav data, save state, authoring JSON and its compiler |
| Renderer runtime payloads | engine renderer (Lotte) | drawable instances and transforms, mesh/material/texture handles, cameras, lights, `IrradianceProbeGrid`/`LightgridField`, `FogVolumeScene`, `SkyShell`, portals and mirrors, occluders, culling bounds, LOD inputs |
| Asset substrate | engine runtime (Elvavena, Euphemy, Lib/Lotte/Asset) | package manifests and dependency resolution, versioned archive fields, CPU residency and reference counts, dependency-ordered async read/decode, Zstd and optional encryption device wrappers, GPU buffer/texture upload, budgets and eviction |

A runtime scene graph is an engine **rendering** concept: the renderer needs a list of
instances and features for the frame it is drawing. That is different from a persistent world
format. The renderer consumes a scene; the game owns where that scene came from and how it
is partitioned on disk.

### Scene graph serialization: deliberately deferred

`Lib/Lotte/Scene` is a **middleware** layer, not a world model. It sits between the low-level
renderer vocabulary (meshes, materials, textures, shaders, `SceneTransform`/`SceneStaticMesh`/
`SceneMorphNode`, camera and light nodes, `SceneDrawList`) and the high-level policies a game
brings (ECS/entity systems, Doom/Quake-style BSP or Build-style sectors, Elder Scrolls-style
cells and grids, streaming policy, gameplay state). It is glue: it answers “what does the
renderer need this frame”, not “what exists in the game world”.

That makes “should a scene be serialisable?” a real question without an obvious yes. A
serialized scene graph would either:

- duplicate game-world semantics under an engine-owned schema, making every genre pay for
  rules it does not use; or
- encode a **renderer runtime snapshot** (nodes, transforms, material/mesh references, morph
  weights, lights, bounds, derived state) that is closer to a cooked cache than to an
  authoring format, with no single owner for handles, versions and streaming policy.

**Decision in this revision: defer the answer.** Do not add a scene serialization API, scene
file format or `SceneDescription` save/load path to core Lotte, Euphemy or Elvavena now. A
future need must be argued per layer: game worlds and cells stay game-owned; individual
renderer payloads stay separately versioned helpers (rule 3 below); and if a reusable cooked
scene snapshot is ever justified, it belongs to an optional tooling/game framework with no
world schema and no serialized GPU handles. The full asset-format and tooling direction lives
in [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md).

### Why the four genres settle it

| Genre | What the game defines | What the engine still provides |
|---|---|---|
| Open-world action RPG | cell grid, streaming radius, neighbour set, external actor references, persistence | async chunk reads, cache budgets, GPU upload, renderer features |
| Real-time strategy | map/tile layout, fog-of-war, entity simulation and visibility policy | chunk reads, texture upload, culling and renderer passes |
| Turn-based strategy | scenario or region data; often loaded all at once | ordinary asset loading, renderer features |
| Car racing | track segments or spline sections, checkpoints, streaming order along the track | async loading, GPU residency, renderer features |

The shared need is “load and unload arbitrary referenced chunks and render these features”.
The differences are precisely the world schema, so putting a single world schema in the engine
would make every genre pay for rules it does not use. Published games also show how varied
the policy can be: page-based disc streaming, current/previous/next neighbourhoods, a
radius around the player, or grid cells are all valid choices for the same engine substrate.

## 3. What exists today (do not duplicate)

This inventory is the reuse check required by [`REUSE.md`](REUSE.md): a new world or asset type
must first say why these do not answer it.

| Existing piece | What it already owns | What it deliberately does not own |
|---|---|---|
| [`Lib/Euphemy/Asset/EuphAssetRuntime.hpp`](../Lib/Euphemy/Asset/EuphAssetRuntime.hpp) | `AssetCatalog` (ids, paths, dependency edges), `DependencyGraph` (cycle/missing checks, load order), `ResourceRegistry` (generation-checked handles, flags, costs, CPU payloads), `ResidencyManager` (budgets, pinning, eviction), `StreamingScheduler` (dependency-ordered read, decode and commit on a caller-owned thread pool) | no concrete I/O or codecs (callbacks supply them), no GPU knowledge, no serialization, no world or cell semantics |
| [`Lib/Lotte/Asset/LteGpuAssetStreamer.hpp`](../Lib/Lotte/Asset/LteGpuAssetStreamer.hpp) | `GpuAssetStreamer` over a Euphemy `ResourceRegistry`: upload/destroy queues, buffer and texture recording into move-only `GpuCommandBatch` objects, GPU byte budgets, pins/strong refs, mip clamping, commit/fail/eviction transitions | no CPU catalog or dependency policy, no world schema, no renderer feature-specific upload format beyond its payload hooks |
| [`Lib/Haruka/IO/HrAudioBudget.hpp`](../Lib/Haruka/IO/HrAudioBudget.hpp) | `AudioMemoryBudget` (`AudioAssetStreamer` alias) over the same Euphemy `ResourceRegistry`/`ResidencyManager`: it derives from `std::pmr::memory_resource` so every Haruka buffer/container allocated through its optional `AudioMemoryBudget* budget` parameter is charged to both `CpuBytes` and `AudioBytes`, giving audio and non-audio one CPU RAM ceiling; `AudioMemoryReservation` remains the explicit lease API, and `makeSoundBuffer`/streamers use the PMR path | no codec or file decoding, no GPU budget, no world semantics; decoder-internal raw allocations remain the codec's responsibility |
| [`Lib/Euphemy/Io/EuphPackageArchive.hpp`](../Lib/Euphemy/Io/EuphPackageArchive.hpp), [`EuphPackageArchivePhysFs.hpp`](../Lib/Euphemy/Io/EuphPackageArchivePhysFs.hpp) | the `.epak` container of §4: `PackageArchiveWriter`/`Reader`, `PackageArchiveEntryDevice`, chunk table and TOC, and the `epak` `PHYSFS_Archiver` | world semantics, a second manifest format, writing from the game |
| [`Lib/Elvavena/Io/ElvVersionedArchive.hpp`](../Lib/Elvavena/Io/ElvVersionedArchive.hpp), [`ElvPackageManifest.hpp`](../Lib/Elvavena/Io/ElvPackageManifest.hpp), [`ElvPackageLinker.hpp`](../Lib/Elvavena/Io/ElvPackageLinker.hpp) | self-describing versioned archive with tagged scalar/string fields; package name, semantic version and dependency ranges; `PackageResolver` load order and `PackageLinker` field lookup | large binary chunk streaming and alignment tables; world semantics |
| [`Lib/Euphemy/Io/EuphFile.hpp`](../Lib/Euphemy/Io/EuphFile.hpp), [`EuphMemoryMapped.hpp`](../Lib/Euphemy/Io/EuphMemoryMapped.hpp), [`EuphZstd.hpp`](../Lib/Euphemy/Io/EuphZstd.hpp), [`EuphCryptoProxyDevice.hpp`](../Lib/Euphemy/Io/EuphCryptoProxyDevice.hpp), and `Lib/Elvavena/Io/ElvIoAsync.hpp` | file and memory-mapped devices, Zstd streams, transparent encrypt/decrypt device proxies, async device reads/writes with cancellation | game-specific chunk manifests, world formats, key management policy |
| [`Lib/Lotte/GFX/LteWorldData.hpp`](../Lib/Lotte/GFX/LteWorldData.hpp), [`LteProbeGrid.hpp`](../Lib/Lotte/Material/LteProbeGrid.hpp), `LtePortalConsumer.hpp`, `LteReflection.hpp`, `LteOcclusion.hpp` | renderer runtime data and math: `LightgridField`, `FogVolumeScene`, `SkyShell`, `IrradianceProbeGrid` and trilinear sampling, portal/mirror consumers, occlusion depth structures | any persistent world file, partition policy or gameplay entity model |
| [`Lib/Lotte/Asset/LteGltfIO.hpp`](../Lib/Lotte/Asset/LteGltfIO.hpp), `LteMeshFormat.hpp` | scene/mesh interchange and mesh chunk precedent, with runtime node transforms and bounds | a level or world format |

Two consequences follow directly:

- A world loader must not introduce a second CPU streaming scheduler or a second GPU upload
  queue next to `EuphAssetRuntime` and `GpuAssetStreamer`; it supplies loaders, decoders and
  payloads to those, or extends them where the missing capability is genuinely generic.
- A renderer feature codec for one runtime payload (for example a probe grid or fog volume)
  is not a world format. It may be a small versioned chunk helper, uploaded through the same
  GPU path.

## 4. The archive container (`.epak`)

The chunk layer the inventory in §3 leaves out (a "chunk table and alignment table" that
`VersionedArchive` deliberately does not own) and that §6 rule 2 says to add here has a shape:
a **read-only container** whose manifest *is* an `ElvVersionedArchive` stream and which mounts
through PhysFS as an archiver (`PHYSFS_registerArchiver`, PhysFS 3.2, which this tree links
along with zstd and OpenSSL). It is **`.epak`**: magic `EPAK` at the front, `KAPE` at the tail,
`major = 1, minor = 0`, implemented in `Lib/Euphemy/Io/EuphPackageArchive.hpp/.cpp` (reader,
writer, `PackageArchiveEntryDevice`, limits, statuses) and `EuphPackageArchivePhysFs.hpp/.cpp`
(`registerPackageArchiveArchiver()`, one duplicated `PHYSFS_Io` per file handle), packed by
`Tools/AssetPacker` (\ref mod_assetpacker) and pinned by `UnitTests '[epak]'`. The layout below
is what those headers implement, in the shape [`BINARY_FORMATS.md`](BINARY_FORMATS.md) asks for.

```text
+--------------------------------------------------------------+ 0  (16 bytes)
| Header: magic 'EPAK', major, minor, flags (0), reserved,     |
|         chunkSize (65536)                                    |
+--------------------------------------------------------------+ 16
| Data: file chunks of chunkSize uncompressed bytes, Zstd      |
|       frames or stored raw, contiguous, in TOC order         |
+--------------------------------------------------------------+ chunkTableOffset
| Chunk table: u32 per chunk - bit 31 = stored raw,            |
|              bits 0..30 = on-disk length                     |
+--------------------------------------------------------------+ manifestOffset
| Manifest: an ElvVersionedArchive stream - package name,      |
|           version, dependencies, tagged fields - unchanged   |
+--------------------------------------------------------------+ tocOffset
| TOC: one Zstd frame - entryBytes, entryCount, entries,       |
|      UTF-8 path pool                                         |
+--------------------------------------------------------------+ fileSize - 52  (52 bytes)
| Footer: chunkTableOffset, totalChunks, entryCount,           |
|         manifestOffset/Size, TOC offset/sizes, CRC-32C,      |
|         magic 'KAPE'                                         |
+--------------------------------------------------------------+ fileSize
```

| Rule | Detail |
|---|---|
| Byte order | every container scalar big-endian through `DataStream<Endian::Big>`; the manifest inside keeps its own big-endian framing and is copied as a byte region |
| Hashes | `Elv::Util::fnv1a64` for the per-entry path and content hashes and `Elv::Util::crc32c` for the footer - both already exist in `ElvChecksum.hpp`; no new hash is introduced |
| Chunk integrity | the Zstd frames carry their frame content checksum (`ZSTD_c_checksumFlag`), so the decoder verifies every chunk; there is no second per-chunk CRC field |
| Random access | the on-disk offset of a chunk is the prefix sum of the lengths before it from the end of the header (16 bytes, or 32 in major 2); the reader computes the whole array once at open, so no `dataOffset` is stored twice |
| Entry | `pathHash`, `uncompressedHash`, `uncompressedSize`, `modTime` (0 = unspecified, so a pack is deterministic), `pathOffset`, `pathLength`, `firstChunkIndex`, `chunkCount` - 48 bytes, and the TOC's own `entryBytes` stride is what a later minor grows |
| Raw fallback | a chunk whose compressed form is not smaller is stored raw (bit 31 of its length word): PNG, Opus and BC7 are already compressed |
| Dedupe | two files with identical bytes share one run of chunks (identity: 128-bit FNV-1a plus the size, settled in memory by the writer), so `firstChunkIndex` is not a file id |
| Reader order | header, footer (magic, CRC, the size identities that also reject trailing garbage), the manifest slice through `VersionedArchiveReader`, the chunk table, then the TOC; the manifest alone answers "which package, which version, which dependencies" without decompressing anything |
| Read-only | `openWrite`, `openAppend`, `remove` and `mkdir` refuse with `PHYSFS_ERR_READ_ONLY` (PhysicsFS wants the pointers to exist); each opened file gets `io->duplicate()`, its own Zstd decompression context and one `chunkSize` buffer, and `seek` only moves a cursor |
| Encryption (major 2) | `flags` bit 0 and a 32-byte header (a 16-byte salt after the 16-byte one): every chunk and the TOC are ChaCha20-Poly1305 AEAD frames, the 16-byte tag appended and counted in the stored length, the nonce `salt[0..4]` plus the chunk's u64 chunk-table index (the TOC uses `~0ull`). The manifest stays clear, so a package's name and dependencies read without a key. No cipher id, IV or key id in the file ([`BINARY_FORMATS.md`](BINARY_FORMATS.md) §5): the key is the host's - `PackageArchiveKeyProvider` under PhysicsFS (the archiver has no `userdata`), `--password` (PBKDF2-HMAC-SHA256 with the header salt) or `--key` in `AssetPacker` |
| Where the code lives | `ZSTD_*` and `PHYSFS_*` are Euphemy's dependencies - `Lib/Elvavena/Elvavena.pro` links nothing - so the container codec, the archiver and the bounded `Elv::Io::Device` slice that feeds `VersionedArchiveReader` belong in `Lib/Euphemy/Io`, next to `EuphZstd.hpp` and `PhysFS.hpp`; the manifest is the shipped Elvavena type, unchanged; the packer is a tool |

Two consequences are worth naming. **The container is the one place allowed to name a codec**:
[`BINARY_FORMATS.md`](BINARY_FORMATS.md) §5 refuses a compressed flag on a *payload* and sends
random-access compression here instead, so the chunk codec (zstd) and the raw bit are the
container's business while `.lmesh`, `.lvis` or `.lmorph` inside it stay codec-agnostic. And
**mod order is not the archiver's job**: a mod loader reads each `mods/*.epak` manifest, hands
the dependency list to `Elv::Io::PackageResolver` and mounts the result in order through
`PhysFS::System::mount` - the resolver the package manifest already has, not a second one.

## 5. Application-side defaults

When a game or Sandbox needs a world, these are the working defaults agreed for this tree.
They are **application or tooling policy**, not engine schema:

| Concern | Default |
|---|---|
| Storage granularity | directory of per-cell or per-chunk files plus a manifest, or per-chunk archives listed by a manifest; a single monolithic world file is rejected |
| Container | compose existing archive/package primitives - the generic chunk container of §4 (`.epak`) is the package form; keep glTF/GLB for scene and mesh interchange |
| Probe/lighting payload | `IrradianceProbeGrid` is the chosen representation for any renderer probe payload codec |
| Compression and encryption | Zstd per chunk: through `EuphZstd` for a payload device, as the container's chunk frames (§4) inside an archive; optional post-compression encryption through `EuphCryptoProxyDevice`, with the key policy belonging to the game/tool pipeline |
| Coordinates | renderer convention follows glTF: metres, right-handed, Y-up; large-world origin rebasing and cell coordinates are game policy |
| Threading | worker threads through an application-owned `Elv::Util::ThreadPool` driving `StreamingScheduler`; GPU batches are recorded and committed on the render thread through `GpuAssetStreamer` |
| Authoring | JSON (or another textual source) compiled by a game/tool into cooked chunks and a manifest; the engine does not define a world JSON schema |

## 6. Rules for future work

1. **No `WorldData` format in core.** Do not add a `LteWorldFormat`, a `WorldDescription` schema
   or an engine world JSON schema to Elvavena, Euphemy or Lotte.
2. **Extend the generic substrate, not a world type.** If a concrete consumer proves a missing
   generic capability (for example chunk ranges with a length/codec/CRC table, or a
   manifest-driven group of files), add it to the generic archive/package or asset runtime
   layer and test it with non-world assets too - §4's container is where the chunk-table case
   landed.
3. **Keep renderer payloads separately versioned.** An `IrradianceProbeGrid`, fog volume or
   sky-shell codec may be supplied as an optional engine helper; it carries only that
   renderer record and never implies a surrounding level.
4. **Let the game own the first world model.** Put the first cells/chunks/actors/save model in
   Sandbox or a game module, built only from the primitives above. If two or more games later
   need the identical schema, promote it to an optional module or game framework — still not
   into core Lib/Elvavena/Euphemy/Lotte.
5. **Reuse check.** Before adding any streaming, residency or upload type, update the table in
   [`REUSE.md`](REUSE.md) with the finding against `EuphAssetRuntime`, `GpuAssetStreamer`,
   `VersionedArchive` and the package manifest/linker.
6. **No scene serialization in core while the question is deferred.** Do not add a scene file
   format, `SceneDescription` save/load API or serialized GPU-handle snapshot to `Lib/Lotte/Scene`
   without a concrete consumer and an explicit ownership decision. Game worlds stay game-owned;
   renderer payloads stay separately versioned helpers; cooked scene snapshots, if they are
   ever justified, belong to optional tooling/game framework code.

## 7. Open questions

| Question | State |
|---|---|
| Does a concrete consumer need a generic chunk table on the package/archive layer now? | yes: §4 fixes the shape of the generic chunk container (`.epak`: header, chunked data, a chunk-length table, an `ElvVersionedArchive` manifest, a TOC and a footer, mounted through a PhysFS archiver). Implemented: `EuphPackageArchive.hpp/.cpp`, the `epak` archiver of `EuphPackageArchivePhysFs.hpp/.cpp`, `Tools/AssetPacker` and `UnitTests '[epak]'` (revision 4) |
| Which renderer payloads deserve first-class engine codecs? | start with `IrradianceProbeGrid`; add fog/sky/portal/occluder codecs only when a game needs to ship them |
| Where does the reference world model live? | Sandbox or a game module; JSON schema and cell policy are game-owned |
| How are frames scheduled between `StreamingScheduler` and `GpuAssetStreamer`? | application owns the frame loop and thread pool; render-thread batches only |
| Should a scene graph be serialisable/deserialisable? | deliberately deferred; no core scene format or save/load API until a concrete consumer establishes layer ownership |
| Who drives scene paging and residency? | open: the `ScenePagedNode`/`ScenePageProvider` seam is synchronous provider plumbing with no eviction, and the asynchronous half would be an `Euph::Asset::StreamingScheduler` / `Lotte::Gfx::GpuAssetStreamer` consumer (roadmap §10.1); no page table belongs in a file format |

## 8. Deliberately excluded

- No engine world file, world JSON schema, cell/partition semantics, gameplay entity or
  marker serialisation, quest/trigger/nav data, or save-game format.
- No core scene-graph serialization/deserialization format or save/load API in this revision;
  the question is deliberately deferred (see §2).
- No second CPU streaming runtime or second GPU upload queue beside the existing ones.
- No new mesh/texture container; glTF, `LteMeshFormat` and the existing image/KTX2 paths stay
  the interchange and payload containers.
- No world schema inside the container: §4's `.epak` carries canonical payloads, cells, actors
  or saves unchanged, and decides nothing about what a game puts in them.
- No editor or world compiler in the engine; those are game/tooling deliverables.
- No prompt or script logic in asset records.

## 9. References

- [`index.md`](index.md) — the documentation root this note belongs to.
- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) — the asset transformation pipeline, canonical
  formats and the tooling-first direction.
- [`REUSE.md`](REUSE.md) — the reuse-before-invention rule and the header inventory.
- [`networking/PLATFORM.md`](networking/PLATFORM.md) — device, async I/O and streaming-buffer
  contracts.
- `Lib/Euphemy/Asset/EuphAssetRuntime.hpp` — CPU asset catalog, dependency, residency and
  streaming runtime.
- `Lib/Lotte/Asset/LteGpuAssetStreamer.hpp` — GPU upload, residency budget and command batch
  bridge.
- `Lib/Elvavena/Io/ElvVersionedArchive.hpp`, `ElvPackageManifest.hpp`, `ElvPackageLinker.hpp` —
  versioned archive and package manifest/dependency primitives (§4's manifest is exactly this
  stream, and `PackageResolver` is the mod load-order resolver).
- `Lib/Elvavena/Util/Serialization/ElvChecksum.hpp` — CRC-32C and FNV-1a, the footer and entry
  hashes §4 uses instead of a new hash.
- `Lib/Euphemy/Io/PhysFS.hpp`, `Lib/Euphemy/Io/EuphZstd.hpp` — the PhysFS system/device and the
  zstd proxies; §4's archiver and chunk codec live next to them (the proxies cannot seek, so the
  container calls libzstd directly).
- `Lib/Euphemy/Io/EuphPackageArchive.hpp`, `EuphPackageArchivePhysFs.hpp` — the container's reader
  and writer and the `epak` PhysicsFS archiver (§4, implemented in revision 4).
- `Tools/AssetPacker/README.md` — \ref mod_assetpacker, the offline packer (`directory`/`.zip`/
  `.tar` to `.epak`).
- `Lib/Lotte/GFX/LteWorldData.hpp`, `Lib/Lotte/Material/LteProbeGrid.hpp` — renderer runtime payloads
  and probe sampling.
