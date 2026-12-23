# Asset streaming {#doc_asset_streaming}

*Where the engine's responsibility for assets ends and a game's world begins*

Status: boundary study (revision 2 — 2026-12-22). This note answers one design question:
should a generic engine own a *world-data format*? It records the boundary the tree follows,
the runtime pieces that already cross it, what a game owns instead, and why the question of
serialising a scene graph is deliberately deferred. It opens no implementation by itself.

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| add a world, level or map format to the engine | §2, §3 |
| decide whether a feature belongs in Lotte, Euphemy or the game | §2 |
| add a streaming asset store or a GPU upload path | §3 (what already exists) |
| design how a game's cells, chunks or maps are loaded | §4, §5 |
| decide whether a scene graph should be serialisable | §2, §5, §6 |
| wonder what remains undecided | §6 |
| know what is deliberately excluded | §7 |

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

## 4. Application-side defaults

When a game or Sandbox needs a world, these are the working defaults agreed for this tree.
They are **application or tooling policy**, not engine schema:

| Concern | Default |
|---|---|
| Storage granularity | directory of per-cell or per-chunk files plus a manifest, or per-chunk archives listed by a manifest; a single monolithic world file is rejected |
| Container | compose existing archive/package primitives (Option A: a generic chunk table on the versioned package/archive layer if a concrete consumer needs it); keep glTF/GLB for scene and mesh interchange |
| Probe/lighting payload | `IrradianceProbeGrid` is the chosen representation for any renderer probe payload codec |
| Compression and encryption | Zstd per chunk through `EuphZstd`; optional post-compression encryption through `EuphCryptoProxyDevice`; threshold and key policy belong to the game/tool pipeline |
| Coordinates | renderer convention follows glTF: metres, right-handed, Y-up; large-world origin rebasing and cell coordinates are game policy |
| Threading | worker threads through an application-owned `Elv::Util::ThreadPool` driving `StreamingScheduler`; GPU batches are recorded and committed on the render thread through `GpuAssetStreamer` |
| Authoring | JSON (or another textual source) compiled by a game/tool into cooked chunks and a manifest; the engine does not define a world JSON schema |

## 5. Rules for future work

1. **No `WorldData` format in core.** Do not add a `LteWorldFormat`, a `WorldDescription` schema
   or an engine world JSON schema to Elvavena, Euphemy or Lotte.
2. **Extend the generic substrate, not a world type.** If a concrete consumer proves a missing
   generic capability (for example chunk ranges with a length/codec/CRC table, or a
   manifest-driven group of files), add it to the generic archive/package or asset runtime
   layer and test it with non-world assets too.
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

## 6. Open questions

| Question | State |
|---|---|
| Does a concrete consumer need a generic chunk table on the package/archive layer now? | not yet; extend Option A only when a real asset group needs range/mmap access beyond the current field model |
| Which renderer payloads deserve first-class engine codecs? | start with `IrradianceProbeGrid`; add fog/sky/portal/occluder codecs only when a game needs to ship them |
| Where does the reference world model live? | Sandbox or a game module; JSON schema and cell policy are game-owned |
| How are frames scheduled between `StreamingScheduler` and `GpuAssetStreamer`? | application owns the frame loop and thread pool; render-thread batches only |
| Should a scene graph be serialisable/deserialisable? | deliberately deferred; no core scene format or save/load API until a concrete consumer establishes layer ownership |
| Who drives scene paging and residency? | open: the `ScenePagedNode`/`ScenePageProvider` seam is synchronous provider plumbing with no eviction, and the asynchronous half would be an `Euph::Asset::StreamingScheduler` / `Lotte::Gfx::GpuAssetStreamer` consumer (roadmap §10.1); no page table belongs in a file format |

## 7. Deliberately excluded

- No engine world file, world JSON schema, cell/partition semantics, gameplay entity or
  marker serialisation, quest/trigger/nav data, or save-game format.
- No core scene-graph serialization/deserialization format or save/load API in this revision;
  the question is deliberately deferred (see §2).
- No second CPU streaming runtime or second GPU upload queue beside the existing ones.
- No new mesh/texture container; glTF, `LteMeshFormat` and the existing image/KTX2 paths stay
  the interchange and payload containers.
- No editor or world compiler in the engine; those are game/tooling deliverables.
- No prompt or script logic in asset records.

## 8. References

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
  versioned archive and package manifest/dependency primitives.
- `Lib/Lotte/GFX/LteWorldData.hpp`, `Lib/Lotte/Material/LteProbeGrid.hpp` — renderer runtime payloads
  and probe sampling.
