# Level Formats Post-Mortem {#doc_level_formats}

*Lessons from four clean-room level plugins (Bsp, Jkl, Build, Daggerfall), the traps we hit, and what they imply for a future hybrid map format*

Status: study - This note collects what building four clean-room level
plugins and their Sandbox scenes taught us about spatial partitioning, culling, streaming, and
modern PBR integration. It opens no engine work: as [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §3
and [`ASSET_STREAMING.md`](ASSET_STREAMING.md) establish, **maps remain a game concern, not an
engine concern**.

## 1. Why four plugins, and why none of them live in Lotte

Lotte provides the rendering and asset substrate (`ForwardPass`, `ShadowPass`, `CascadeShadowAtlas`,
`SkyboxPass`, `IblPrefilterPass`, `HdrChain`, `Euph::Asset::ResourceRegistry`,
`Lotte::Asset::GpuAssetStreamer`), while **how a world is partitioned and streamed** is owned by
the game — or, in this tree, by optional plugins under `Plugins/` ([`PLUGINS.md`](PLUGINS.md)).

To test Lotte's substrate against every classic spatial-partitioning family, we built four
clean-room C++20 plugins with zero third-party dependencies, all rendering through the **same**
skybox, GPU-prefiltered IBL, 3-cascade directional shadows, and HDR post-processing pipeline
(SSAO, bloom, ACES tonemapping, FXAA, dithering):

| Plugin | Format / Game | Spatial Family | Visibility Method | Streaming |
|---|---|---|---|---|
| \ref mod_bsp (`Plugins/Bsp`) | IBSP 46/47 (Quake 3 / RTCW) | 3D Binary Space Partition | Frustum + precomputed PVS bit matrix | Static whole-level upload |
| \ref mod_jkl (`Plugins/Jkl`) | Sith `.jkl`/`.gob`/`.mat`/`.cmp` (Jedi Knight) | True 3D Convex Sectors | Runtime recursive 3D portal-frustum clipping | On-demand `.gob` directory reads |
| \ref mod_build (`Plugins/Build`) | Build `.MAP` v7 / `.ART` / `.GRP` (Duke 3D) | 2.5D Sectors (concave + holes + slopes) | Runtime recursive portal-frustum clipping | Static per-map upload (`.GRP` via PhysFS) |
| \ref mod_daggerfall (`Plugins/Daggerfall`) | `WOODS.WLD` / `PAL.PAL` / `TEXTURE.XXX` | 2D Cell Grid (`1000 × 500`) | Per-cell `Elv::Util::Frustum` culling | True disk-backed cell streaming + eviction via `EuphAssetRuntime` & `GpuAssetStreamer` |

## 2. What each architecture teaches about rendering

### 2.1 BSP + PVS (`Plugins/Bsp`)
- **One static vertex buffer + one per-frame dynamic index buffer** is the right GPU shape for
  baked worlds: drawing per node creates thousands of tiny draw calls, while a single static mesh
  throws away the tree. Batching visible triangles by `(texture, lightmap)` gives minimal draw
  calls with full tree culling.
- **Leaf partition boxes are not surface boxes.** A leaf's AABB in an IBSP file is the spatial
  partition cell, whereas a wall listed in `leafSurfaces` can span far outside that cell. Growing
  leaf boxes with their drawable surfaces' bounds (and propagating bottom-up into node boxes)
  eliminates walls popping in and out at frustum edges.
- **Precomputed PVS assumes a constrained player.** A free camera clipping into thin void cells
  inside walls or along trench rims gets a valid (`cluster >= 0`) but wrong PVS row that hides
  distant geometry beyond `pvsNearRadius`. Unioning the PVS rows of all non-solid leaves whose
  partition boxes lie within a small `pvsProbeRadius` around the eye solves cluster poisoning
  without disabling PVS.
- **Format completeness matters visually.** Skipping `Patch` (biquadratic Bezier grids) and
  `models[1..]` (brush submodels) leaves clean geometric holes in corners and doorways, and
  ignoring `.shader` scripts leaves terrain sheets untextured and sky shells opaque when BSP
  `surfaceFlags` omit the skip bits.

### 2.2 True 3D Sectors & Portals (`Plugins/Jkl`)
- **Zero visibility bake.** A `.jkl` world needs no offline PVS compiler: starting from the eye's
  sector (`sectorAt`), recursive 3D portal-frustum clipping (adding eye-to-portal-edge inward
  planes at each doorway) naturally prunes unseen rooms across arbitrary multi-story 3D geometry.
- **Text vs binary trade-offs.** `.jkl` is human-readable ASCII, which made clean-room parsing
  and debugging effortless, while `.gob` keeps asset lookup O(1) without loading 58 MiB archives
  into RAM.
- **Coordinate & UV conventions.** `.jkl` UVs are stored in texels rather than `[0, 1]`, so
  material dimensions `(width, height)` must be decoded *before* building the vertex buffer.

### 2.3 2.5D Sectors & Portals (`Plugins/Build`)
- **2D loops need real triangulation.** Unlike convex 3D sectors, Build sectors can be arbitrarily
  concave and contain nested hole loops (pillars, islands). Bridging hole loops into the outer
  boundary (sorted rightmost-first) followed by ear-clipping handles every room cleanly.
- **Room-over-room breaks naive 2D sector lookup.** In Duke 3D (`E1L1` Hollywood Holocaust), the
  rooftop sector overlaps the alleyway/cinema below in `(x, y)` and connects via a teleporter,
  not a red-wall portal. Falling back to a 2D-only sector match when the free camera flies into
  the vertical void gap between stacked rooms snaps the camera into a disconnected sector and
  drops the entire street to skybox.
- **Parallax sky portals need the higher ceiling.** When two adjacent outdoor sectors both have
  parallax sky ceilings at different heights, clamping the portal top to the lower ceiling clips
  adjacent skyscrapers when looking up; dual-parallax portals must stay open to the higher sky.

### 2.4 Streaming 2D Cell Grids (`Plugins/Daggerfall`)
- **Bounded memory for continent-scale worlds.** Indexing only the `WOODS.WLD` header and compact
  macro elevation map once, then streaming `5 × 5` detail blocks on demand within `loadRadius` and
  evicting beyond `evictRadius`, keeps memory strictly `O(radius²)` regardless of world size.
- **Boundary stitching must be exact.** Bilinearly interpolating shared 4-corner macro heights and
  tapering per-cell detail perturbations to zero on cell borders guarantees zero cracks between
  adjacent streamed cells without needing inter-cell skirt geometry.
- **Direct integration with the engine's asset runtime.** Routing per-cell vertex blobs and
  terrain textures through `Euph::Asset::ResourceRegistry` + `ResidencyManager` +
  `Lotte::Asset::GpuAssetStreamer` puts cell streaming under explicit CPU and GPU byte budgets
  with automatic deferred upload payload retention and clean handle teardown.

## 3. Pitfalls and traps to avoid

Every bug below actually happened during this series and is recorded so it is never hit twice:

1. **Render-pass fixed-function state is not a stack.** The GUI menu/HUD leaves
   `depthTestEnabled = false` and `depthWriteEnabled = false` on the Kaldi command stream.
   `BspScene::render()` initially omitted `SetDepthStencilState`, `SetBlendState`, and
   `SetRasterizerState`, causing every batch to paint in texture-index submission order with no
   Z-buffer (terrain painting over walls, boxes rendering inside-out). Every 3D scene pass must
   explicitly set opaque depth-tested state before drawing and reset it before fullscreen post
   resolves.
2. **Deferred Kaldi uploads require payload lifetime.** `ResourceFactory::createBuffer(..., ptr)`
   records a pointer that is read when the command buffer executes. Building `MeshData` as a
   stack-local in `DaggerfallScene::uploadCell()` caused dangling reads (missing cells and
   stretched strips). Either retain the backing storage alongside the buffer or route uploads
   through `Lotte::Asset::GpuAssetStreamer` (which retains `std::shared_ptr<void>` in
   `GpuCommandBatch::retainedPayloads`).
3. **`ResourceRegistry::setState` enforces the state machine.** Direct `Known -> Resident`
   transitions are rejected (`FailureReason::InvalidTransition`), silently leaving assets
   non-resident so `GpuAssetStreamer` skips every upload. Synchronous/procedural assets must step
   through `Requested -> LoadingIO -> Decoding -> Resident`.
4. **World-unit scale governs lighting, shadows, and SSAO.** Each legacy format uses a different
   metre scale (IBSP ≈ 32 units/m, Sith ≈ 0.1 units/m, Build ≈ 512 XY / 8192 Z units/m, Daggerfall
   metres). Near/far clip planes, cascade split distance, shadow `normalBias`, SSAO `worldRadius`
   / `bias`, fog density, and camera `moveSpeed` must all be scaled consistently or shadows acne
   out and SSAO either vanishes or blackens whole rooms.
5. **Grazing portal planes flip sign.** When building eye-to-portal-edge clip planes, if the eye
   is nearly coplanar with the portal quad (`|dot(portalNormal, eye - center)| <= eps`) or
   straddling the portal box, cross-product orientation can flip due to floating-point grazing and
   cull the entire room ahead. Pass parent clip planes through unchanged when the eye is close to
   the portal plane.
6. **Check texture/UV table conventions against real data.** IBSP `lightmapUv` is already
   normalized `[0, 1]` (dividing by 128 collapsed it); Daggerfall `TEXTURE.XXX` uncompressed rows
   have a fixed 256-byte stride regardless of width, and record `0` of `TEXTURE.302` is water, not
   grass; Build `.ART` tiles are stored column-major and require transposition.

## 4. Which map architecture fits which game genre

| Genre | Best Spatial Family | Why |
|---|---|---|
| Arena / corridor FPS, tight indoor multiplayer | **BSP + PVS** (or baked occlusion) | Instant O(1) visibility lookup for dense, static indoor sightlines; easy collision brushes. |
| Vertical sci-fi, 6-DoF, dynamic doors / breakable walls | **3D Sector-Portal** | True 3D multi-story culling with zero PVS bake; opening/closing a door is just toggling a portal flag. |
| Stylized retro shooters, fast level iteration | **2.5D Sector-Portal** | Ultra-fast authoring of rooms, stairs, slopes and moving floors; small memory footprint. |
| Open-world RPGs, survival, flight/driving | **Streaming 2D Cell Grid** | Bounded memory for vast worlds, natural per-cell mod overrides, trivial streaming/eviction. |
| Destructible / builder worlds | **3D Chunked Voxel Grid** | Uniform local remeshing per chunk without rebuilding global trees or portals. |

## 5. Designing our own format: the Hybrid Cell-Grid + Sector/Portal model

The proposed idea — **a 2D cell grid where each cell is a self-contained Doom/Duke3D/Jedi-Knight-sized
mini-level (sector-portal or BSP), streaming the active cell plus its surrounding ring** — is a
very strong architecture for a **moddable open-world RPG**.

### 5.1 Square vs. Hexagonal cells
- **Hexagonal grid:** Uniform distance to all 6 neighbors (no diagonal corner outliers), and a
  1-ring active neighborhood is **7 cells** instead of 9 (22% fewer cells loaded). The trade-off
  is friction everywhere else: heightmaps, lightmaps, terrain splat textures, quadtrees/LODs, and
  editor snapping are all naturally rectangular, so hex cells require custom coordinate math and
  irregular edge stitching.
- **Square grid (recommended default):** Trivial `(floor(x / S), floor(z / S))` indexing, native
  alignment with heightmap grids, shadow cascades, mipmapped terrain textures, and standard 2D
  editor tooling.

### 5.2 Interior representation: Sector-Portal over BSP inside each cell
For a **moddable** game, **3D sector-portal** beats BSP inside each cell:
- **No multi-minute PVS bake:** Modders can edit a cell and test it immediately without running a
  whole-map visibility compiler.
- **Dynamic state is free:** Opening a gate, collapsing a wall, or toggling a weather shutter just
  enables/disables a portal edge.
- **Cross-cell portals:** A doorway or cave mouth sitting on the edge of cell `(cx, cz)` can link
  directly to a named portal in `(cx + 1, cz)` when the neighbor is resident, and fall back to an
  impostor/fog wall if not yet streamed in.

For ordinary 1:1 buildings, towns, and continuous dungeons, prefer **shared-space CPU
portal-frustum visibility culling** over warp portals so shadows, physics, audio, and `HdrChain`
post-processing stay single-pass and seamless. Keep stencil or render-to-texture warp portals
strictly as an **opt-in special case** (mirrors, magical doorways, or non-Euclidean "bigger on
the inside" interiors); Lotte exposes the general-purpose stencil, active-pass composition, and
multi-portal seams for that case without coupling the engine to any map format
(\ref doc_mirrors).

### 5.3 Moddability & engine integration
- **One cell = one override unit:** Storing each cell as its own `.epak` entry (for example
  `world/cells/c_+012_-004.lcell`) means two mods editing different towns or dungeons never
  conflict, and load order is just archive mount order ([`ASSET_STREAMING.md`](ASSET_STREAMING.md)).
- **Shared substrate:** Each cell streams through `Euph::Asset::ResourceRegistry` +
  `ResidencyManager` + `Lotte::Asset::GpuAssetStreamer`, using canonical engine mesh/material
  payloads ([`ASSET_PIPELINE.md`](ASSET_PIPELINE.md)) — keeping the engine 100% map-format
  agnostic while giving the game bounded streaming, portal culling inside dense towns/dungeons,
  and seamless exterior horizons.

## 6. References

- [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) — canonical engine formats and why map formats belong
  to games, not the engine.
- [`ASSET_STREAMING.md`](ASSET_STREAMING.md) — CPU/GPU residency budgets, `.epak` archives, and
  streaming boundaries.
- [`PLUGINS.md`](PLUGINS.md) — plugin layout and build wiring.
- [`REUSE.md`](REUSE.md) — reuse-before-invention rules followed by all four plugins.
- [`graphics/CULLING.md`](graphics/CULLING.md) — `Elv::Util::Frustum`, `Aabb`, and the engine's
  culling conventions.
- [`graphics/MIRRORS.md`](graphics/MIRRORS.md) — opt-in mirror/warp-portal helpers and the
  general-purpose stencil and active-pass composition seams.
- \ref mod_bsp, \ref mod_jkl, \ref mod_build, \ref mod_daggerfall — module status pages for the
  four level plugins.
