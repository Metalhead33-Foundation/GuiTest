\page mod_unittests UnitTests

# UnitTests

`UnitTests` is the project's automated test suite (`TARGET = UnitTests`), built on **Catch2**. It
exists to prove that data survives round-trips through the libraries: a font face written by
FontPacker and read by Lotte, an image encoded and decoded again, a payload compressed with zstd or
Snappy, a configuration written as text and parsed back. Those are the invariants that silently rot
when a format or a codec changes.

The manual, human-driven scenarios live in [`../Sandbox`](../Sandbox/README.md).

**Status: implemented and passing.** 291 test cases / 13373 assertions covering the
asset runtime, compression, image codecs, the font containers, configuration,
bit-level packet coding, the networking foundation (transport/session/clock/RPC,
snapshots, field deltas, interpolation, prediction, lockstep and the reference
pipeline), the minimal HTTP parser/client/server, the platform wrappers and a
localhost UDP smoke test, plus the graphics side: the **embedded** shader table
(SPIR-V validation plus SPIR-V -> GLSL cross-compilation), the programmatic SPIR-V
assembler and its node graph (`[spirv]`), the
Vulkan/DXGI format tables, backend configuration clamping (including the GL
executor policy keys), the SDL window-handle extraction, the Kaldi HAL capability
fallbacks, the Kaldi command-dispatch layer (both the computed-goto and the
`switch` structure), the object-oriented recording facade
(`Lib/Kaldi/KldCommandBuffer.hpp`), the GUI render-tree/widget/theme contract, and the
documentation tree itself (`[docs]`).

## Shader assets

The suite is built around **offline** shaders: nothing in this tree compiles a shader at
run time any more, so the tests check what a build actually produced.

- `tests/graphics/shaders/EmbeddedShaderTests.cpp` checks what the build embedded: every module
  validates as Vulkan 1.0 SPIR-V with SPIRV-Tools (the same library the generator
  validates with), cross-compiles to GLSL with SPIRV-Cross, and the six names the GUI
  and text renderers ask for are present.
- `shaders/*.wgsl` are compiled to `.spv` **at build time** by `UnitTests.pro`, using
  `QMAKE_EXTRA_COMPILERS` exactly like the WasmJit test harness compiles AssemblyScript
  to `.wasm`; `tests/graphics/shaders/ShaderAssetTests.cpp` then loads those blobs from the build tree and
  feeds them to the SPIR-V -> GLSL cross-compiler. WGSL is the *second* authoring
  language, so this rule needs `naga` - a **host tool on `PATH`**, not a vendored one.
  When a host has no `naga`, `UnitTests.pro` skips the rule and compiles the WGSL-only
  assets out with `KALDI_TEST_HAS_WGSL_SHADERS`, so the rest of the suite still runs;
  `qmake UnitTests.pro NAGA=/path/to/naga` points it at another binary.
- The HLSL half of the *toolchain* is covered by the embedded modules above: `ShaderGen`
  drives `dxc` at build time, and a broken `.hlsl` file fails the build before a test runs.
- `shaders/provenance/` holds the **same three probes in every language the provenance
  study measured**: HLSL, GLSL, WGSL, Slang and LLVM IR. `UnitTests.pro` compiles each of
  them with each producer the host has (`dxc`, `glslang` in both modes, `naga`, `slangc`,
  `llc`, `llvm-spirv`) into `build/.../UnitTests/shaders/provenance/`, and
  `tests/graphics/shaders/ShaderProvenanceTests.cpp` checks the artefacts against
  [`docs/graphics/SHADER_PROVENANCE.md`](../docs/graphics/SHADER_PROVENANCE.md): module
  version, source language, capabilities, the reflected `(set, binding)`, and the
  SPIR-V -> GLSL 4.50 / ESSL 3.20 / HLSL SM 5.0 translations, all in process.
  Every producer is optional exactly like `naga`; `qmake DXCPATH=/path/to/dxc` (and
  `GLSLANG`, `SLANGC`, `LLC`, `LLVMSPIRV`) points a rule elsewhere.
- The **Rust** probe (`shaders/provenance/rust/`) is the one **opt-in** producer: `cargo gpu
  build` resolves crates from crates.io and compiles `rustc_codegen_spirv` on first use, so
  it runs only when qmake is told to (`/usr/bin/qmake6 UnitTests.pro PROVENANCE_RUST=1`, or
  `RUST_GPU=1`). It is measured, not assumed:
  rust-gpu 0.11 emits SPIR-V 1.3 with `SPV_KHR_vulkan_memory_model`, so the module is valid
  at `vulkan1.1` and not at `vulkan1.0`, and `spirv-unknown-vulkan1.0` does not compile at
  all (`docs/graphics/SHADER_PROVENANCE.md` §5.6).
- **Some of those tests fail on purpose.** A producer that emits a module a Vulkan 1.0
  validator rejects is a finding of the study, not a regression here, so the case carries
  Catch2's `[!shouldfail]`: the suite stays green while the behaviour is broken, the case
  turns **red** when the behaviour is fixed (the prompt to update the note), and the run
  summary still shows the count (`4 failed as expected`). `./UnitTests/UnitTests
  "[provenance]"` runs the whole set; `-s` shows the assertions behind a known failure.

Revision 1 of this suite compiled HLSL assets with glslang so the HLSL path had a test;
that half disappeared when, after the run-time compiler was removed, the assets were
rewritten in WGSL and only WGSL was left - even though HLSL is the language `ShaderGen`
drives. The provenance probes restore HLSL and add the two languages the study compared
against it, so "which language can sing on this backend" is answerable by running the
suite. The shader pipeline itself is in
[`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md), which also explains why no
compiler is vendored.

## Build and run

```sh
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK ./UnitTests/UnitTests
```

`LD_LIBRARY_PATH` is required because the sibling libraries are not found through an rpath.
`KaldiVK` is on the path because the test binary links the Vulkan backend's translation layer
(`VkUtil`); it does not create a Vulkan device.

The suite exits non-zero when a check fails, so it can be used as a gate. Useful Catch2 arguments:

```sh
./UnitTests/UnitTests --list-tests          # names and tags
./UnitTests/UnitTests "[roundtrip]"        # only round-trip cases
./UnitTests/UnitTests "[net]"              # networking foundation (no OS sockets)
./UnitTests/UnitTests "[net][socket]"      # localhost UDP transport
./UnitTests/UnitTests "[ringbuffer]"       # contiguous streaming buffer + Haruka streamer
./UnitTests/UnitTests "[eventloop]"        # polling loop + epoll/eventfd integration
./UnitTests/UnitTests "[epoll]"            # Linux epoll readiness poller
./UnitTests/UnitTests "[kqueue]"           # kqueue availability/stub
./UnitTests/UnitTests "[uring]"            # io_uring availability path
./UnitTests/UnitTests "[iocp]"             # IOCP stub/Windows path
./UnitTests/UnitTests "[snapshot]"         # snapshot delta/baseline framing
./UnitTests/UnitTests "[interpolation]"    # jitter/schema interpolation
./UnitTests/UnitTests "[prediction]"       # input queues/checksum rollback
./UnitTests/UnitTests "[lockstep]"         # input collection/checksum exchange
./UnitTests/UnitTests "[pipeline]"         # per-peer replication server/client
./UnitTests/UnitTests "[http]"             # parser; "[http][socket]" also TCP/UDP
./UnitTests/UnitTests "[fielddelta]"       # snapshot field-level delta
./UnitTests/UnitTests "[shader]"           # WGSL/GLSL -> SPIR-V (+ SPIRV-Cross)
./UnitTests/UnitTests "[provenance]"       # the producer matrix, incl. 4 known failures
./UnitTests/UnitTests "[shadercache]"      # shader identity, cache layout, warm-run compile
./UnitTests/UnitTests "[format]"           # Vulkan/DXGI format tables
./UnitTests/UnitTests "[backend]"          # Kaldi backend configuration contract
./UnitTests/UnitTests "[nativewindow]"     # SDL -> native window handles
./UnitTests/UnitTests "[dispatch]"         # Kaldi dispatch (computed goto + switch)
./UnitTests/UnitTests "[capabilities]"     # HAL fallbacks + status helpers
./UnitTests/UnitTests "[docs]"             # the note tree, its tables, the module pages and their images
./UnitTests/UnitTests "[noise]"            # Euphemy noise: determinism, ranges, degenerate inputs
./UnitTests/UnitTests "[voronoi]"          # tile Voronoi: distances and cell indices vs brute force
./UnitTests/UnitTests "[procedural]"       # GUI atlas, materials, icon payloads, renderer, sheets
./UnitTests/UnitTests "[icon]"             # icon payload, renderer, cube, emblems, WODI in/out
./UnitTests/UnitTests "[catalogue]"        # claude's and grok's icon sheets (the --icons set)
./UnitTests/UnitTests "[widget]"           # a theme skin drives the rendered widget
./UnitTests/UnitTests "[theme]"            # theme schema, validation, DefinitionTheme
./UnitTests/UnitTests "[json]"             # the Sandbox theme loader (the only JSON consumer)
./UnitTests/UnitTests "Snappy*" -s         # one group, showing passing assertions
```

## Dependency: Catch2

Catch2 comes from the system installation - nothing is vendored. `UnitTests.pro` uses
`CONFIG += link_pkgconfig` with `PKGCONFIG += catch2-with-main`, which resolves to the framework
headers (`<catch2/...>`) plus `-lCatch2Main -lCatch2` (version 3.x, where `main()` is provided by the
library, so this module has no `main.cpp`).

If the pkg-config module is not available, point the build at the headers/libraries manually, or
build Catch2 as a single amalgamated header and replace the includes.

## Test suites

| File | Covers |
|---|---|
| `tests/asset/AssetRuntimeTests.cpp` | Residency state machine and its legal/illegal transitions; generation-checked handles; kind validation; strong references blocking destruction; eviction-request bookkeeping; budget measurement, pinning and victim selection; dependency-ordered loading; dependency-failure propagation (`DependencyFailed`); cancellation reported as `Canceled` with no payload installed; budget stalls (`budgetBlocked()`); queued-request admission control (`BudgetExceeded`) |
| `tests/elvavena/CompressionTests.cpp` | zstd and Snappy proxy devices round-trip payloads from 0 bytes to 200 kB; non-default Snappy chunk sizes; empty streams; foreign/truncated input is rejected; zstd checksum/level settings; zstd nested inside Snappy |
| `tests/euphemy/ImageCodecTests.cpp` | PNG and TGA encode -> decode reproduce the exact pixels of a 23x17 image; re-encoding a decoded PNG is byte-identical |
| `tests/graphics/ClutTests.cpp` | The colour-LUT loader: identity tables sample as identity, a tile atlas decodes blue slices in reading order (including a cube with more slices than one row of tiles), blue-major voxel order, malformed atlases rejected with a reason, a table round-trips through its own atlas, and a `DecodeTarget` goes through the module's own `fromDecodeTargetToImage` |
| `tests/graphics/GodRaysTests.cpp` | The screen-space light-shaft CPU reference (`sampleGodRay`, `godRayPixel`, `godRayDecayWeight`) and the `GodRaysPass` compute dispatch/barrier record |
| `tests/graphics/RenderTargetTests.cpp` | The render target as a command stream: two `CreateImage2D` (colour with attachment **and** sampled intent, depth), one `CreateFramebuffer` with both attachments, `BeginRenderPass` carrying the framebuffer/clear policy and `EndRenderPass` from the scope, load-vs-clear per pass, the zero-extent/invalid-target refusals, and the multisampled target path (`CreateMultisampledImage2D` colour/depth attachments, single-sample resolve images, `ResolveImage2D`, sample-count validation) |
| `tests/graphics/ColorGradingTests.cpp` | The tonemap/CLUT composite: exposure and clamping, every curve monotonic and bounded (with Reinhard's closed form pinned), the LUT blend/bypass rules, and the recorded pass - a pipeline whose binding layout is 2D scene + 3D LUT + sampler + block, then `BindPipeline`/`BindTexture`x2/`BindSampler`/`BindUniformBuffer`/`DrawTriangles(0, 3)` |
| `tests/graphics/PingPongTests.cpp` | The two-buffer pattern: read/write/swap on a generic storage type with no data moved, a texture pair that records two identical `CreateTexture2D`s and swaps handles, both destroys on drop, the image-size validation, and the zero-extent refusal |
| `tests/euphemy/NeuronProgramTests.cpp` | The neuron instruction stream: sequential ordering (constant then weighted sum), activation fixed points, clamp and the fuzzy round trip, deterministic `Random` per seed and range, and the validation/throw paths for a malformed program or a short state buffer |
| `tests/graphics/CameraTests.cpp` | `Lotte::Gfx::Camera`: the default view, `lookAt`, the frustum rejecting a box behind the eye / inside the near plane / past the far plane, the Vulkan-style y-mirror changing the picture but **not** the ray, screen rays fanning out from the eye, parallel orthographic rays, the projection under both clip depth conventions (near at clip `0` versus `-1`, matched against `glm::perspectiveRH_NO`/`orthoRH_NO`, with the picture, the frustum and the rays unchanged), and a degenerate projection clamping to finite values |
| `tests/text/FontRoundTripTests.cpp` | Lotte `PreprocessedFontFace` and `StoredVectorImage` through `Elv::Io::DataStream`, comparing every persisted field (metadata, metrics, kerning, SDF payload, mipmaps); `loadFontFace()` through both an `Elv::Io::System` double and an already-open `Elv::Io::Device`, plus `FontRepository::addFaceFrom{File,Device}()` |
| `tests/text/TextRenderingTests.cpp` | `FontRepository` family/weight resolution, lazy multi-page `FontAtlas` shelf packing and upload recording, and `TextRenderer` vertex output (per-vertex colour, weight-scaled threshold, MSDF mode, decoration quads, page runs) |
| `tests/euphemy/ConfigTests.cpp` | Configuration text round-trip for every typed value; default caching for missing keys; parsing a hand-written document; rejection of keys without a type prefix |
| `tests/kaldi/BackendConfigTests.cpp` | The Kaldi config contract end to end: GL provider defaults written with typed keys, key prefixes matching value types, clamping (`iGlSamples=999` -> 16), unknown enumerations falling back, missing sections keeping defaults, `.ini` serialize -> parse -> apply round-trip, per-purpose common defaults |
| `tests/elvavena/BitStreamTests.cpp` | MSB-first bit packing; mixed-width fields; full-range zig-zag signed values; varints; exact float/half bit patterns; quantized float clamping and degenerate ranges; buffer-full/exhausted errors; overlong varint rejection |
| `tests/kaldi/FormatTranslationTests.cpp` | Vulkan (`VkUtil`) and DXGI (`D3DUtil`) tables: formats that exist, formats the APIs cannot express, vertex formats, sampler/layout/stage masks, alignment helpers |
| `tests/gui/core/GuiWidgetTests.cpp` | GUI base contract: accumulated and stable z-index ordering with min/max tracking, `RootNode` ownership/iteration/removal, widget state-bit signals and hit testing, `TexturedWidget` per-state atlas selection and no-op click/hidden behaviour, and the abstract theme skin/text/metric interface |
| `tests/kaldi/KaldiCommandBufferTests.cpp` | The object-oriented facade without a device: one handle namespace across kinds with id recycling, shared `HandleStorage` across worker dispatchers, write-buffer-only recording, proxy create/destroy commands, move semantics, `mergeCommandBuffers` ordering, `DeferredDestroyQueue` mapping to the right destroy opcode, `submit()` handing the read buffer to a recording device |
| `tests/kaldi/KaldiParallelRecordingTests.cpp` | Renderer-shaped parallel recording: four worker threads sharing one `HandleStorage`, per-worker passes (buffers, texture, image, framebuffer, sampler, pipeline, render pass, draw), explicit merge ordering, cross-thread `DeferredDestroyQueue` retirement and a recording-device audit of create/destroy ids and command order |
| `tests/audio/HarukaAudioDeviceTests.cpp` | The PortAudio device contract on a host with or without a sound card: `portAudioAvailable()` is stable, construction never throws, an unusable device always reports why, the graph API survives on a device with no stream, and the reconnect policy (`autoReconnect`, stall timeout, reconnect count) is observable |
| `tests/audio/HarukaEffectsAndSpatialTests.cpp` | The umbrella header; biquad response families and planar channel state/validation; echo feedback taps; reverb IR determinism/decorrelation and convolution, algorithmic reverb tail/reset/gain/presets; `EffectSlot` makeup gain, automatic makeup and frame-by-frame wet ramps; Doppler formula, distance models, cones and velocity integration; host-supplied `BinauralRenderer`/`BinauralPanner` and `GeometricAcoustics` seams |
| `tests/audio/HarukaAdvancedAudioTests.cpp` | `.mhr` `MinPHR02`/`MinPHR03` parsing through `Elv::Io::DataStream`/`Device`/`System` (including malformed images), `HrtfRenderer` sample-rate rejection/deterministic/resettable rendering, LFO/Chorus/Flanger, Compressor, Equalizer, Distortion, RingModulator, extended Reverb parameters, two-tap Echo spread, listener gain/source-relative/cone-HF/air-absorption/room-rolloff controls and acoustic path fields, selectable impulse windows/double-precision biquads, and the `AudioAccelerator` seam |
| `tests/audio/HarukaAudioBudgetTests.cpp` | `AudioMemoryBudget` Euphemy `CpuBytes`/`AudioBytes` accounting and shared CPU ceiling, `AudioMemoryReservation` update/release, `makeSoundBuffer` sample-slab accounting, `RingBufferedStreamer` configure/resize accounting and PMR allocations from mixers, panners, effects and impulse responses |
| `tests/audio/HarukaStreamerRingTests.cpp` | Deterministic `RingBufferedStreamer` through a four-frame ring; interleaved and separate-channel output across repeated wraps |
| `tests/net/HttpTests.cpp` | Request/response serialization, incomplete/malformed/oversize parsing, HEAD suppression, TCP POST, TCP HEAD, `EventLoop` async request, UDP request/response, failure-signal emission; `HttpServerHooks` (`authorise` short-circuit, `decodeRequest`, `decorateResponse`, keep-alive with two pipelined requests on one socket), `upgradeConnection` replacing the socket with an `Elv::Io::Device`, `HttpClientOptions::transport` replacing the socket, and a chunked `HttpBodyCodec` round-trip through parser/serializer and client/server |
| `tests/platform/NativeWindowTests.cpp` | The `Kld::SystemWindowInfo` descriptor every backend is created from: the no-drawable and host-declared-unsupported cases, X11, Wayland (including the `wl_surface` vs `wl_egl_window` split and the EGL fallback), Win32/Android, and that the struct stays trivially copyable; plus the GL `ContextConfig`/`ContextApi` defaults |
| `tests/net/NetClockRpcTests.cpp` | RTT/offset estimation and smoothing, bounded sample history, tick/time conversion; typed RPC encode/dispatch, enums/blobs, unknown/malformed/denied calls and handler exceptions |
| `tests/net/NetPredictionInterpolationTests.cpp` | Jitter ordering/interpolation, schema field rules, snapshot jitter buffer, input/delay queues, checksum rollback, lockstep readiness and divergence |
| `tests/net/NetReplicationPipelineTests.cpp` | Per-peer `OwnerInterest` snapshots, ack routing, peer removal, client parse/jitter buffer |
| `tests/net/NetReplicationTests.cpp` | Generation-checked ID reuse, component/entity-kind validation, object-schema bit-stream round-trip, component masks, stale-handle rejection, interest filtering |
| `tests/net/NetSessionTests.cpp` | Two-session handshake and retry; reliable ordered delivery and ack tags; delivery over a 35% lossy link; fragmentation/reassembly; heartbeat timeout; graceful disconnect; unreliable channel delivery; input validation; `SessionSecurity` seal/open/authenticate, forged-datagram drop and handshake rejection |
| `tests/net/NetSnapshotTests.cpp` | Full spawn baseline, ack-gated deltas, changed/removed component masks, despawns, rejected tags, malformed magic/version/truncation; schema field-delta full/delta modes |
| `tests/net/NetTransportTests.cpp` | Wrap-safe sequence comparison and ack windows; CRC-32C/FNV-1a vectors; ring-buffer ordering, overwrite and move-only elements; endpoint value semantics; loopback latency, loss, duplication, oversize rejection and endpoint lifecycle; `NatTraversal` discovery/relay/probe seam with `NullNatTraversal` |
| `tests/platform/PlatformWrappersTests.cpp` | Contiguous ring-buffer spans/wrap/bulk copy/resize; event-poller factory; epoll pipe readiness with modify/remove; polling loop commands/readiness/wakeup; kqueue stub; io_uring NOP when available; IOCP unavailable stub; `select` readiness/timeout/limits and the `Auto` fallback; io_uring provided-buffer ring with `recvmsg`/`sendmsg`, a ring that drains after `entries` receives until a buffer is republished, incremental filling of one buffer with its cursor, one multishot accept serving two connections, a multishot receive over the ring, a zero-copy send with its notification and a failing zero-copy send that still notifies, an SQPOLL queue, a fixed-file table fed by both accept-direct forms (with the slot used for receive/send and freed with `close_direct`, and a full table ending the request with `-ENFILE`), an `openat_direct` slot read back with `statx` over the path, a socket created into a slot and installed back out as a descriptor, a slot rewritten with `files_update`, a link chain whose head failure cancels its dependent and a hard link that does not, cancellation by token including the `-ENOENT` when nothing is left to cancel, a `msg_ring` completion delivered into a second ring, futex wait/wake including the `-EAGAIN` fast path, a child reaped with `waitid`, an eventfd that wakes an `EventPoller`, and bundle receive/send; `selectAsyncIoBackend` and the worker-pool fallback |
| `tests/graphics/shaders/ShaderProvenanceTests.cpp` | The provenance study as tests: HLSL, GLSL, WGSL, Slang and LLVM probes compiled by every producer the host has, then checked against `docs/graphics/SHADER_PROVENANCE.md` - module version, source language, capabilities, reflected `(set, binding)`, and the GLSL 4.50 / ESSL 3.20 / HLSL SM 5.0 translations. Four cases are known failures (`[!shouldfail]`) and are expected to stay that way |
| `tests/graphics/shaders/EmbeddedShaderTests.cpp` | The offline shader table: every embedded module is valid Vulkan 1.0 SPIR-V (SPIRV-Tools), translates to GLSL (`#version` + `void main`), exposes a consistent `Kld::ShaderBinaryDescriptor`, and the names `KaldiGuiRenderer`/`TextRenderer` ask for exist; names are unique, an unknown name is `nullptr`/`std::out_of_range`, and a `Pipeline` built from two modules keeps their words |
| `tests/net/UdpTransportTests.cpp` | Localhost non-blocking UDP request/reply through `Euph::Net::UdpTransport` and `Euph::Io::Socket`, including ephemeral-port binding and source-endpoint capture; `UdpSecurityPolicy` seal/open round trip, `beginSession` idempotence, and a forged datagram dropped without an error |
| `tests/graphics/shaders/SpirvAsmModulesTests.cpp` | Milestones (i)-(iii) of `docs/graphics/SPIRV_ASM.md`: a do-nothing compute module, an SSBO-reading vertex module and a constant-colour fragment module are assembled in `uint32_t`, validated with SPIRV-Tools, reflected with SPIRV-Cross, translated by `GL::spirvToGlsl()` and handed to a null `Kld::Device` unchanged |
| `tests/graphics/shaders/SpirvGraphTests.cpp` | Milestone (iv): the node registry and its name tables, `validateGraph()`'s four findings, a three-node graph through JSON and back (`operator==`, plus byte-identical re-serialization) and the code generator refusing with a reason |
| `tests/meta/DocumentationTests.cpp` | The note tree: every note declares a `{#doc_...}` id and is listed in its folder index, every `\subpage` row resolves, every index page is listed in `docs/index.md` and has no `##` section of its own, every module README is a `\page mod_<folder>` page listed in `docs/modules/index.md`, page ids are unique, every title is at most 40 characters and carries no Markdown emphasis, `## References` is the last section of every note, and every image a note references exists with a base name Doxygen can copy without collision |

`DocumentationTests.cpp` reads the repository through the `UNITTESTS_SOURCE_ROOT` define that `UnitTests.pro` injects, so it never depends on the working directory and never looks at `extern/` or `build/`. It checks structure, not prose quality: the other half of the documentation gate is the `doxygen Doxyfile` render in `docs/DOCUMENTATION.md` §8. The image check exists because Doxygen emits an `<img>` tag for a Markdown image even when it cannot find the file, copies nothing and reports no warning — a moved or renamed mascot used to disappear from the site silently.

`support/TestSupport.hpp` holds the shared helpers: deterministic payload generators and
`readToEnd()`, which drains a decompressing proxy device (its `size()` reports the *compressed* size,
so the loop has to run until a read returns zero).

## Conventions

- One `TEST_CASE` per behaviour, with `[module][topic]` tags so groups can be filtered.
- Prefer `CHECK` for independent assertions and `REQUIRE` when the rest of the case would be
  meaningless after a failure.
- Use `CAPTURE()` inside loops over sizes so a failure names the input that broke.
- Tests must be deterministic and must not touch hardcoded machine paths: build inputs in memory
  (`Euph::Io::MemoryDevice`) and, if a fixture file is ever needed, read it from a path passed on the
  command line instead of a literal.
- New formats or codecs get a round-trip case here; exploratory scenarios belong in `Sandbox`.
