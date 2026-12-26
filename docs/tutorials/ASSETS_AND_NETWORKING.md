# Assets, levels and netcode {#doc_tutorial_assets_net}

*Offline asset conversion, .epak packing, CPU/GPU streaming, level format plugins, and transport-agnostic multiplayer*

Status: guide - Audience: developers moving from prototype files to shipped content bundles,
streamed worlds, retro/hybrid level loaders, and multiplayer sessions.

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Offline conversion (`AssetConverter`, `VoiceAnalyser`) and `.epak` packing (`AssetPacker`) |
| §3 | Async CPU/GPU streaming (`StreamingScheduler`, `GpuAssetStreamer`, `ScenePager`) |
| §4 | Using the clean-room level plugins (`Bsp`, `Jkl`, `Build`, `Daggerfall`) |
| §5 | Transport-agnostic multiplayer (`Elv::Net::Session`, AEAD, STUN, replication, HTTP) |
| §6 | References |

## 2. Offline asset pipeline and `.epak` shipping

Shipping raw glTF/OBJ/WAV trees slows load times and pushes third-party importer dependencies
into the runtime. Run the three offline tools during your build:

1. **Geometry, rigs, and materials (\ref mod_assetconverter):** converts glTF 2.0 and
   Assimp-readable files into canonical engine records — `.lmesh`, `.lmodel`, `.lss`, `.lskel`,
   `.lskin`, `.lmorph`, `.lanim` — and can export back for inspection.
2. **Dialogue lip-sync (\ref mod_voiceanalyser):** turns recorded speech (MP3/WAV/OGG) into a
   frozen `.lvis` viseme track via spectral FFT formants, LPC, amplitude envelope, or external
   Rhubarb Lip Sync; `AssetConverter expand-visemes` combines `.lvis` with a rig's `.lvmap` into
   an animation weights clip.
3. **Container packing (\ref mod_assetpacker):** packs a directory, `.zip`, or `.tar` into a
   deterministic `.epak` archive with an embedded `ElvVersionedArchive` manifest (package name,
   semantic version, dependencies), Zstd chunk compression, content deduplication, optional
   ChaCha20-Poly1305 encryption, and `--verify`.

For multi-platform releases, ship per-profile texture `.epak` variants (BCn, ETC2, ASTC) and
select them at boot with `Euph::Io::PackageVariantResolver` (\ref doc_texture_compression,
\ref doc_asset_streaming).

## 3. Runtime streaming and hot-reload

Connect Euphemy's CPU-only streaming runtime to Lotte's GPU uploader without coupling Euphemy to
Kaldi:

```text
PhysFS / .epak
  -> Euph::Asset::AssetCatalog + DependencyGraph (cycle & missing-dep validation)
  -> Euph::Asset::StreamingScheduler (async load -> decode -> commit)
  -> Euph::Asset::ResourceRegistry + ResidencyManager (pinning, budgets, eviction)
  -> Lotte::Asset::GpuAssetStreamer (records Kaldi uploads/destroys, commits handles)
  -> Lotte::Scene::ScenePager / StreamingScenePageProvider (world cell residency)
```

Notice the commit discipline: `GpuAssetStreamer` moves uploads into `RecordedUpload` when
commands are emitted and publishes live Kaldi handles only after the caller confirms the
backend accepted the batch. Pair `Euph::Platform::AssetHotReloader` with `FileWatcher` during
authoring to invalidate and re-upload modified assets live.

## 4. Level format plugins and hybrid worlds

Four zero-dependency clean-room level plugins live under `Plugins/` and demonstrate distinct
spatial-partitioning styles, each feeding `Lotte::Scene::SceneGraph` and the live HDR pipeline
in `Sandbox`:

| Plugin | Partitioning | Key classes | Renderer notes |
|---|---|---|---|
| \ref mod_bsp | IBSP v46/47 tree + PVS | `BspMap`, `BspShaderTable`, `BspCuller` | Tessellated Bezier patches, brush submodels, `polygonOffset` decals, stage-0 `blendFunc`/`alphaFunc` |
| \ref mod_jkl | True 3D sector-portal | `GobArchive`, `JklMap`, `JklCuller` | Mirrored adjoin side-of-plane culling, translucent water pass, color-keyed `.mat` alpha test |
| \ref mod_build | 2.5D sector-portal | `BuildMap`, `BuildArt`, `BuildCuller` | Concave/holed polygon triangulation, slopes, column-major `.ART` transpose |
| \ref mod_daggerfall | Streaming 2D cell grid | `DaggerfallWorld`, `DaggerfallGrid` | On-demand disk cell streaming, LRU eviction, per-cell frustum culling |

Read \ref doc_level_formats before designing a new world format: it documents the pitfalls hit
in each plugin and outlines the recommended **hybrid cell-grid plus sector-portal** layout for
original open-world games with detailed interiors.

## 5. Multiplayer with `Elv::Net` and `Euph::Net`

Like `Elv::Io::Device`, networking splits cleanly into a transport-agnostic protocol core in
\ref mod_elvavena and concrete OS sockets/crypto/STUN in \ref mod_euphemy — the same split used
across the rest of the runtime:

1. **Test deterministically first:** run client and server `Elv::Net::Session` instances over
   `Elv::Net::LoopbackTransport` with seeded latency, jitter, packet loss, and duplication.
2. **Switch to live UDP:** swap in `Euph::Net::UdpTransport` (plus `StunNatTraversal` for
   reflexive discovery / hole punching and `AeadSessionSecurity` for X25519 + ChaCha20-Poly1305
   or AES-256-GCM sealing).
3. **Choose your sync model:**
   - **Action / FPS:** `ReplicationPipeline` with `ComponentRegistry` schemas,
     `InterestManager`, `RoleTable` authority checks, `ReplicationScheduler` byte budgets,
     `BunchCoalescer`, `JitterBuffer` snapshot interpolation, and `PredictionSession` rollback.
   - **RTS / deterministic sim:** `Elv::Net::Lockstep` with per-peer input collection and
     checksum divergence detection.
4. **Congestion control:** plug in `AdaptiveCongestion` (AIMD + RFC 6298 RTT/RTO) or
   `FixedRateCongestion`.
5. **Web/patch/login APIs:** use `Euph::Net::HttpClient` / `HttpServer` with `EuphHttpCodecs`
   (TLS/HTTPS, chunked transfer, keep-alive) — see \ref doc_http.

See \ref doc_netcode for the packet layout, fragment bounds, and replication milestones.

## 6. References

- \ref doc_asset_pipeline — canonical formats and offline transformation strategy.
- \ref doc_asset_streaming — `.epak` layout, encryption, and residency design.
- \ref doc_binary_formats — rules for engine-owned binary payloads.
- \ref doc_level_formats — post-mortem of the four level plugins and hybrid architecture.
- \ref doc_plugins — adding or consuming plugins cleanly.
- \ref doc_texture_compression — DDS/PKM/ASTC/KTX2 and BCn/ETC/ASTC tables.
- \ref doc_netcode, \ref doc_http, \ref doc_platform — full networking specifications.
- \ref mod_assetconverter, \ref mod_assetpacker, \ref mod_voiceanalyser, \ref mod_bsp,
  \ref mod_jkl, \ref mod_build, \ref mod_daggerfall, \ref mod_elvavena, \ref mod_euphemy.
