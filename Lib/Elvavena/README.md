\page mod_elvavena Elvavena

# Elvavena

![Mascot](Elvavena.jpg)

Elvavena is the foundational utility library of MhLib. Every other module builds on
it: it owns the shared I/O device abstraction, the generic containers and allocators,
the dynamic-library and event-loop helpers, and the serialization primitives that the
higher layers reuse instead of reimplementing.

**Status: implemented, with the networking foundation through M4 + the M5 reference
pipeline, the minimal HTTP core, the platform I/O seam, and the session security and
NAT-traversal seams.** The library is usable today. It is a shared library with
twenty-four compiled translation units; the rest of its surface is header-only.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Elvavena` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_UTIL_EXPORT` while building, `MH_UTIL_API` for consumers |
| Dependencies | C++20 standard library, POSIX `dl` (for `DynamicLibrary`) |
| Consumer hook | `include(Lib/Elvavena/Elvavena.pri)` adds the include path and `-lElvavena` |

Compiled units: `Io/ElvDataSerializationSchema.cpp`, `Io/ElvIoDeviceProxy.cpp`,
`Io/ElvVersionedArchive.cpp`, `Io/ElvPackageManifest.cpp`, `Io/ElvPackageLinker.cpp`,
`Net/ElvNetReplicationSchema.cpp`, `Net/ElvNetReplicationPolicy.cpp`, `Net/ElvNetSession.cpp`,
`Net/ElvHttp.cpp`, `Input/ElvInputMapping.cpp`, `Util/Core/ElvDynamicLib.cpp`,
`Util/Core/ElvRng.cpp`, `Util/Concurrency/ElvEventLoop.cpp`, `Util/Concurrency/ElvJobGraph.cpp`,
`Util/Concurrency/ElvPollingEventLoop.cpp`, `Util/Concurrency/ElvThreadPool.cpp`,
`Util/Math/ElvFrustum.cpp`, `Util/Runtime/ElvCrashReport.cpp`, `Util/Runtime/ElvLogging.cpp`, `Util/Runtime/ElvLaunchOptions.cpp`,
`Util/Runtime/ElvProfiler.cpp`, `Util/Runtime/ElvSettings.cpp`, `Util/Serialization/ElvUuid.cpp`,
`Util/Serialization/r128.c`.
Everything else is inline/template code in headers.

## Implemented

### `Io/` - the device abstraction shared by higher layers

| Header | Contents |
|---|---|
| `ElvIoDevice.hpp` | `Mode`, `SeekOrigin`, the `DeviceLike` concept, the abstract `Device` (read/write/seek/tell/size/eof/flush/isValid/getMode), and the `pDevice`/`sDevice`/`uDevice` aliases |
| `ElvIoDeviceProxy.hpp` | `BufferedDeviceProxy`, `BufferedReadDeviceProxy`, `BufferedWriteDeviceProxy` |
| `ElvIoSystem.hpp` | Abstract `System` filesystem interface (open, exists, enumerate, mkdir, remove, separator, ...) |
| `ElvDataStream.hpp` | Endian-templated `DataStream<IoType>` with `operator<<`/`operator>>` for scalars, strings (null-inclusive `uint32` length, matching FontPacker), STL containers/maps (`uint32` counts), `std::optional`/`std::monostate`, plus bounds-checked ULEB128/SLEB128 readers (Wasm-style byte-length and overflow limits on decode) |
| `ElvStreamBuffer.hpp` | `DeviceStreamBuffer<CharT, Traits>` - a `std::basic_streambuf` over one `Device`: buffered read/write with a putback area, device/stream seek synchronisation, `tellg()`/`tellp()` answered from `Device::tell()`, and bulk transfers that bypass the buffer. Only `char` is supported: a wider character type needs a transcoding layer, which a byte device cannot provide, so the template says so with a `static_assert` instead of misbehaving |
| `ElvIoAsync.hpp` | `AsyncResult<T>`, `AsyncOperationCanceled`, and the `Async<Executor>` adapter (`read`, `write`, `seek`, `size`, `flush`, `readAll`, `*Then` callback variants, cancellation via `std::stop_token`) |
| `ElvBitStream.hpp` | MSB-first `BitWriter`/`BitReader`: bit-packed integers, zig-zag signed values, LEB128 varints, IEEE-754 float/half fields, quantized floats, byte alignment, bounds/error state. Non-throwing and allocation-free; complements the byte-oriented `DataStream` |
| `ElvEventPoller.hpp` | Portable readiness seam: `NativeHandle`, `EventMask`, `PollFlags`, `PollEvent`, and the abstract `EventPoller` (`add`/`modify`/`remove`/`wait`). epoll/kqueue/WSAPoll implementations and the `select(2)` fallback (`SelectPoller`) live in Euphemy |
| `ElvEventLoopWakeup.hpp` | Portable wakeup seam used by `PollingEventLoop`; concrete eventfd/pipe/socket-pair implementations live in Euphemy |
| `ElvAsyncCompletion.hpp` | Backend-neutral `AsyncCompletion` record shared by io_uring and IOCP wrappers |
| `ElvVersionedArchive.hpp` | `VersionedArchiveWriter`/`VersionedArchiveReader` with magic, format major/minor, package name, interned name table, dependencies (`name` + `version`), framed typed fields and `ArchiveStatus` error reporting; `[runtime][archive]` |
| `ElvPackageManifest.hpp` | `PackageVersion`, `PackageDependency`, `PackageManifest`, `writePackageManifest`/`readPackageManifest`, semantic version parsing/ranges (`parsePackageVersion`, `versionInRange`) inside a `VersionedArchive`; `[runtime][manifest]` |
| `ElvPackageLinker.hpp` | `PackageResolver` dependency-first resolution with missing/cycle/version diagnostics and `PackageLinker` field lookup; `[runtime][packagelink]` |

### `Net/` - transport-agnostic networking foundation

The networking layer follows the same seam as the device layer: Elvavena owns the
protocol and the interfaces; the OS socket implementation lives in Euphemy.

| Header | Contents |
|---|---|
| `ElvNetTypes.hpp` | `PeerId`, `ChannelId`, `Tick`, `NetSequence`, `NetError`, `SessionState`, `ChannelReliability`, `SendOptions`, opaque aligned `Endpoint` + hash, `NetEndian` |
| `ElvNetSequence.hpp` | Wrap-safe 16-bit sequence comparison and a 64-entry `AckBitfield` |
| `ElvDatagramTransport.hpp` | Abstract non-blocking datagram transport (`sendTo`, `receiveFrom`, `resolve`, `localEndpoint`, `maxDatagramSize`) |
| `ElvLoopbackTransport.hpp` | Deterministic virtual wire with configurable latency, jitter, loss and duplication; seeded RNG for replayable tests |
| `ElvNetProtocol.hpp` | Packet header, handshake and fragment layouts; magic/version validation; bit-level encoding helpers |
| `ElvNetFragment.hpp` | Bounded reassembly of one fragmented message |
| `ElvNetCongestion.hpp` | `CongestionController` seam, `NullCongestion`, per-peer `FixedRateCongestion` token bucket, and `AdaptiveCongestion` (`AdaptiveCongestionConfig`: AIMD rate control + RFC 6298 RTT/RTO estimation) |
| `ElvNetSession.hpp` / `.cpp` | Poll-driven session: handshake with retry, per-channel reliability, ack windows, fragmentation, heartbeat/timeout, ack/loss tags, event sink, `PeerTelemetry`/`ChannelTelemetry` metrics (`peerTelemetry`, `resetTelemetry`), and an optional `SessionSecurity*` seam for handshake authorization and datagram sealing. Owns no thread and no tick loop |
| `ElvNetSecurity.hpp` | Abstract `SessionSecurity` seam (`authenticate`, `seal`, `open`, `onPeerRemoved`) for per-peer encryption/authentication without changing the session; concrete ciphers/key agreement live in Euphemy or the embedder |
| `ElvNetNatTraversal.hpp` | Abstract `NatTraversal` seam (`discoverReflexive`, `allocateRelay`, `probeCandidate`) plus `NullNatTraversal`; concrete STUN/TURN/ICE services belong to Euphemy or the application |
| `ElvNetClockSync.hpp` | `ClockSample`, EWMA `ClockEstimator` (lowest-RTT sample wins) and `TickClock` time/tick conversion |
| `ElvNetRpc.hpp` | Typed RPC argument codecs, `RpcRegistry` (typed binding, type-erased dispatch), `RpcEncoder`, `RpcDispatcher`, `RpcPolicy`, routing-target enum |
| `ElvNetId.hpp` | 20-bit index + 12-bit generation `NetId` and recycling `NetIdAllocator`; stale handles fail |
| `ElvNetReplicationSchema.hpp` / `.cpp` | `ComponentDefinition`, `ComponentOps`, `FieldDeltaOps`, `EntityKindDefinition`, validated `ComponentRegistry`, schema hash; object-schema and trivial-POD codecs |
| `ElvNetReplicationRegistry.hpp` | Non-owning `EntityRecord` slots, component pointers/mask, spawn/destroy, generation-checked lookup, iteration |
| `ElvNetInterest.hpp` | Batch `InterestManager` hook plus `ReplicateAllInterest` and `OwnerInterest` defaults |
| `ElvNetSnapshot.hpp` | Spawn/update/despawn snapshot framing, byte-framed component payloads, ack-tag baseline promotion/rejection, interest-filtered writes, zero-copy reader payload views |
| `ElvNetInterpolation.hpp` | `InterpolationOps`, arithmetic and explicit schema-field interpolation, generic tick `JitterBuffer`, snapshot payload jitter buffer |
| `ElvNetPrediction.hpp` | Ordered input queues, delayed input buffer, checksum history, `PredictionSession` mismatch detection, `replayInputs` |
| `ElvNetLockstep.hpp` | All-peers-ready input collector, per-peer checksum exchange, first divergent tick |
| `ElvNetReplicationPipeline.hpp` | Reference per-peer server writers with interest filtering/ack routing, client receive/jitter buffer |
| `ElvNetReplicationPolicy.hpp` / `.cpp` | `ReplicationRole`, `RoleTable` (roles/owner + `maySendRpc` authority check), `ReplicationScheduler` (spawned/priority/starvation order under a byte budget) and `BunchCoalescer` (order-preserving bunch packing, oversize rejection); `[net][roles]`, `[net][budget]`, `[net][coalesce]` |
| `ElvInputMapping.hpp` / `.cpp` | `InputDevice`, `InputBinding`, `InputEvent`, `InputMap`: contexts stack, button/axis actions, tap/hold/double-tap thresholds, conflict listing and `serialize`/`deserialize`; `[input][mapping]` |
| `Util/Runtime/ElvLogging.hpp` / `.cpp`, `Util/Runtime/ElvSettings.hpp` / `.cpp`, `Util/Runtime/ElvLaunchOptions.hpp` / `.cpp` | `LogSeverity`, `LogRecord`, `LogSink`/`MemoryLogSink`/`CallbackLogSink`, `LogBus` with per-sink severity/category filters, `ProgressReporter`, `SubsystemCommands`; `SettingFlag`/`SettingValue`/`SetResult`, `RuntimeSettings` (flags, latch, cheats, archive save/load, `--name=value` overrides) and `Console` (`set`/`get`/`list`/`help` + registered commands); `LaunchOptions`, `parseUrlOptions`, `parseLaunchOptions`, `formatLaunchOptions`, `urlEncode`/`urlDecode` and `applyLaunchOptions` layered onto `RuntimeSettings`; `[log][sinks]`, `[log][progress]`, `[log][hooks]`, `[runtime][settings]`, `[runtime][console]`, `[runtime][url]` |
| `ElvNetFieldDelta.hpp` | Schema-driven fixed-field delta codec for `FieldDeltaOps`; changed-field mask plus raw changed bytes |
| `ElvHttp.hpp` / `.cpp` | Minimal HTTP/1.1 method/header/request/response types, parser and serializer; `Content-Length` framing, limits, HEAD body suppression, explicit incomplete/error status, and the optional `HttpBodyCodec` seam for chunked transfer, content coding or JSON body serialization |

`docs/networking/NETCODE.md` records the layer boundaries, the wire contract and the remaining
milestones. `docs/networking/PLATFORM.md` records the event-poller/completion-wrapper split and
the two ring-buffer contracts.

Session encryption/authentication and NAT traversal are defined here as seams
(`ElvNetSecurity.hpp`, `ElvNetNatTraversal.hpp`); their concrete implementations belong to
Euphemy or the embedding application, the same split as `Elv::Io::Device`. The connection
token remains an anti-spoofing identity hint, not a security mechanism.

### `Util/` - containers, allocators, algorithms and runtime helpers

| Area | Headers |
|---|---|
| Allocators / memory | `ElvAlexandrescuResource.hpp` (alignment-correct PMR bridge over Alexandrescu allocators), `ElvAllocatorBasic.hpp` (allocator concept and smart-pointer adapters), `ElvBitmapAllocator.hpp`, `ElvFreelist.hpp` (`FixedFreeListAllocator`, `ContiguousFreeListAllocator`, `FreelistMemoryManager`), `ElvStackAllocator.hpp`, `ElvHeapArray.hpp`, `ElvChunkyArray.hpp`, `ElvIntrusiveArray.hpp`, `ElvIdPool.hpp` (thread-safe ID recycling) |
| Containers | `ElvBinaryTree.hpp`, `ElvContainerBasic.hpp`, `ElvDoubleBufferedVector.hpp`, `ElvFixedStack.hpp` (fixed-capacity frame stack whose `push` returns the frame and whose `pushScope` pops it), `ElvRingBuffer.hpp` (fixed-capacity optional-slot history buffer), `ElvContiguousRingBuffer.hpp` (streaming contiguous read/write spans; the extracted Haruka streamer buffer), `ElvStringhashMap.hpp`, `ElvThreadsafeContainer.hpp`, `ElvThreadsafeQueue.hpp`, `ElvObserv.hpp` (observer pattern) |
| Geometry / culling | `ElvBounds.hpp` (`Aabb`, `Obb`, `Capsule`, `Sphere`, `Plane`, the three-state `Visibility` answer, and box/sphere/OBB/capsule overlap helpers), `ElvBvh.hpp` (`Bvh`: flat rebuildable/refittable binary BVH with box, frustum and nearest-child-first ray queries), `ElvRay.hpp` (`Ray`, `RayHit`, `TriangleRayHit`, Möller–Trumbore `intersectTriangle`, and slab/quadratic/OBB/capsule intersection tests), `ElvFrustum.hpp` (`Frustum` from a view-projection matrix for both clip-depth conventions, box/sphere classification, `clipBoxVisible` - the padded clip-space box vote the GPU culler transcribes, keeping behind-eye boxes conservatively - and `cullByFrustum` - a template over the candidate type that finds `classify` by ADL, so a project type needs no adapter), `ElvSpatialHash.hpp` (`SpatialHash`/`SpatialCell`: uniform-grid broad phase over `Aabb`s with deterministic, unique, ascending candidate queries) |
| Algorithms / math | `ElvFixedPoint.hpp` (+ `ElvFixedPointStr.hpp`, the free-function spellings of its exact decimal conversion), `ElvFixedPointMath.hpp`, `r128.h` (the vendored 64.64 arithmetic the spin box can offer), `ElvInterpolation.hpp` (`lerp`/`blerp`/`tlerp`, the weight structs, and the clamped `bilinearSample`/`trilinearSample` grid samplers), `ElvFft.hpp` (`isPowerOfTwo`, `FftDirection`, `fft1D`/`fft2D`: the in-place radix-2 FFT over `glm::fvec2`, unnormalised both ways), `ElvMathUtil.hpp` (`div_ceil`, `clamp01`, `toUnorm8`/`fromUnorm8`, `smoothStep`, `exponentialSmooth`), `ElvLuminance.hpp` (`rec709Luminance`, the one Rec. 709 luma dot product), `ElvNormDenorm.hpp`, `ElvDither.hpp`, `ElvBlueNoise.hpp` (deterministic blue-noise-style threshold/dither), `ElvEdgeFunction.hpp`, `ElvFuzzy.hpp` (fuzzy logic), `ElvSpanHelpers.hpp`, `ElvIntegralIterator.hpp`, `ElvContinuousIterator.hpp`, `ElvEndianness.hpp`, `ElvChecksum.hpp` (CRC-32C and FNV-1a for stable wire checksums) |
| Identity / random | `ElvRng.hpp` (`Rng` — the `MhRNG` recurrence, modelling the standard engine vocabulary — plus the `UniformRandomEngine`/`SeededRandomEngine` concepts every seeded API is templated on), `ElvUuid.hpp` (128-bit identifiers, text parsing, time+random layouts, streaming and hashing), `ElvSnowflake.hpp` (64-bit time-ordered identifiers with the epoch as a template parameter and `constexpr` field decoders) |
| Strings | `ElvStringUtil.hpp` (`trim`/`trimLeft`/`trimRight`/`trimCopy`, `asciiLower`/`asciiUpper`/`asciiLowerChar`/`asciiUpperChar`, `equalsIgnoreCaseAscii`; the shared ASCII trim/case owner) |
| Runtime / platform | `ElvCrashReport.hpp` (`CrashReporter`/`CrashContext` stack-trace capture, `LogBus`/`RuntimeSettings`/`PackageManifest` dump, and POSIX/Win32 fatal signal handlers), `ElvDynamicLib.hpp` (`dlopen`/`LoadLibrary` wrapper), `ElvEventLoop.hpp` (single background command thread with `enqueue`/`enqueueAsync`/`enqueueSync`), `ElvJobGraph.hpp` (`JobGraph`/`JobCounter`/`parallelFor` DAG task graph with dependency fences and affinity pins over `ThreadPool`), `ElvPollingEventLoop.hpp` (command pump + `EventPoller`/wakeup reactor, function-pointer readiness handlers, per-handle one-shot/repeating timers and `std::stop_token` cancellation that wakes an in-flight poll wait), `ElvProfiler.hpp` (`Profiler`/`ProfileZone`/`ProfileSink` CPU/frame zone profiler, counter bus and Chrome `trace_event` JSON exporter), `ElvThreadPool.hpp`, `ElvAsyncExecutor.hpp` (executor concept), `ElvSignal.hpp` (`Signal`/`Connection`/`ScopedConnection` — the in-tree replacement for the third-party `sigslot.h`), `ElvException.hpp`, `ElvUtilGlobals.hpp` (API visibility macros, `DEFINE_PTR`/`DEFINE_CLASS`/`DEFINE_STRUCT`) |
| RAII / scope cleanup | `ElvScopeGuard.hpp` (`ScopeGuard<Fn>`, `ScopeExitMode`, `makeScopeGuard`/`atScopeExit`, and the `ELV_SCOPE_EXIT` / `ELV_SCOPE_FAIL` / `ELV_SCOPE_SUCCESS` macros; failure/success modes use `std::uncaught_exceptions`), `ElvDeferStack.hpp` (`DeferStack`: fixed-capacity, non-allocating LIFO cleanup thunks in caller-owned storage; `defer`, LIFO `dismiss`, `runAll`) |
| Third-party | `half.hpp` - vendored half-float implementation |

## By design, not gaps

These are deliberate boundaries rather than missing work; the concrete halves live in
Euphemy or the embedder, following the same seam pattern as `Elv::Io::Device`:

- **No concrete devices in Elvavena.** There is no concrete `Elv::Io::Device` or
  `Elv::Io::System` implementation here; files, sockets, compression and encryption
  devices live in Euphemy (`EuphFile`, `EuphSocket`, `EuphZlib`, `EuphCryptoProxyDevice`,
  ...). Elvavena only defines the interfaces and the generic proxies.
- **`DataStream` and `ElvDataSerializationSchema` are binary primitives.** The schema has
  no version negotiation or reflection; higher layers define their own stream operators
  where a bespoke format is needed.
- **`ContiguousRingBuffer` and `RingBuffer` are intentionally separate.** The first
  exposes contiguous read/write spans for streaming; the second stores optional slots for
  histories and supports move-only/non-default-constructible types. Keep both unless a
  future design can preserve both contracts in one type.
- **`IoUring` is optional by build and runtime.** liburing is linked only when present,
  and Docker/Android/ChromeOS may disable `io_uring_setup` even when it is linked.
  `IoUring::isValid()`/`runtimeAvailable()` and `selectAsyncIoBackend()` expose the
  fallback: epoll/kqueue/WSAPoll/`select` for readiness and
  `Elv::Io::Async<ThreadPool>` for blocking file work.
- **`PollingEventLoop` timers and cancellation use the standard vocabulary.** Timers are
  per-handle one-shot or fixed-interval (`addTimer`/`cancelTimer`/`cancelTimers`), and
  `cancellationToken()` returns a `std::stop_token`; `cancel()`/`stop()` notify the wakeup
  handle through a `std::stop_callback`, so an in-flight poll wait returns at once. No
  custom cancellation type exists or is needed.
- **Encryption/authentication and NAT traversal are seams, not implementations.**
  `SessionSecurity` and `NatTraversal` define the contracts; concrete ciphers, key
  agreement, STUN/TURN/ICE, matchmaking and relay services belong to Euphemy or the
  embedding application. Euphemy's `UdpSecurityPolicy` is the transport-level datagram
  seam. The connection token is anti-spoofing, not security.
- **HTTP is a wire-format core with extension slots.** TLS, chunked transfer, keep-alive,
  routing, URL decoding and JSON/body serialization are not implemented by default, but
  they are implementable without changing `ElvHttp`: `HttpBodyCodec` (`decode`/`encode`)
  covers chunked transfer, compression or JSON bodies; `HttpServerHooks` covers
  `onConnection`, `upgradeConnection` (TLS or another `Elv::Io::Device`), `decodeRequest`
  (URL decoding), `authorise`, `decorateResponse` and `keepAlive`; `HttpClientOptions`
  `bodyCodec` and `transport` cover the client side; `HttpRequestHandler` is the
  routing/application seam.
- **`Sandbox` is a manual playground, not a coverage gate.** Headers without a Sandbox
  scenario (`ElvAllocatorBasic.hpp`, `ElvBinaryTree.hpp`, `ElvContainerBasic.hpp`,
  `ElvDither.hpp`, `ElvEdgeFunction.hpp`, `ElvFft.hpp`, `ElvFuzzy.hpp`, `ElvObserv.hpp`,
  `ElvStringhashMap.hpp`, `ElvThreadsafeContainer.hpp`, `ElvThreadsafeQueue.hpp`,
  `ElvScopeGuard.hpp`, `ElvDeferStack.hpp`) are not gaps; a scenario will use them when
  one needs them. Their contracts live in their headers: scope-guard callables must not
  throw, `dismiss()`/`activate()` are the only state changes, and `DeferStack` requires
  LIFO dismissal and never allocates (a full stack returns an invalid token).
- **Tests live in the shared `UnitTests` target.** `Rng`, `Uuid`, `Snowflake`,
  `FixedStack` and the interpolation/grid-sampling additions are covered by
  `UnitTests '[elvavena]'`; there is no per-module test binary by repository design. The
  contracts worth remembering are in the headers: `Uuid::tryParse` is the non-throwing
  entry point (`fromString` throws), a `Snowflake` needs distinct `(datacenter, worker)`
  pairs per process, and a `FixedStack` frame reference must not outlive its `pop`.

## TODOs and known gaps

The sources contain no explicit `TODO`/`FIXME` markers; the following are the actual
remaining limits of the current implementation:

- [ ] **[Deferred]** Broader WinSock/IPv6 socket-path coverage: the automated transport/HTTP coverage
      is a Linux localhost smoke test (`[net][socket]`, `[http][socket]`), so the WinSock branch and
      IPv6-specific paths are not exercised by CI yet. The readiness backends `kqueue` and `WSAPoll`
      (plus `IOCP`) compile on other platforms but remain **deferred** until non-Linux platform CI
      runs (\ref doc_sdk_roadmap §8); `select(2)` is implemented as the fallback in Euphemy
      (`SelectPoller`) and covered on Linux. `.github/workflows/platform-ci.yml` has not yet run on
      a Windows or BSD host.
- [x] Strict message ordering across fragmented reliable packets (`Net/ElvNetSession.cpp`):
      `ReliableOrdered` buffers reassembled fragmented messages by their starting sequence
      (`header.sequence - fragment.index`) and advances `nextExpected` by the message's
      fragment span, keeping fragmented and unfragmented messages in strict FIFO order
      (`[net][session][fragment]`).
- [x] Adaptive congestion control: `AdaptiveCongestion` (`Net/ElvNetCongestion.hpp`,
      `AdaptiveCongestionConfig`) adds per-peer AIMD send-rate adaptation and RFC 6298 RTT/RTO
      estimation (`[net][congestion][telemetry]`), alongside `NullCongestion` and
      `FixedRateCongestion`.
- [x] Structured per-peer network telemetry (`Net/`): `Session::peerTelemetry()` and
      `Session::resetTelemetry()` expose packets/bytes sent & received, per-channel breakdowns,
      acks, retransmits, losses, Ping/Pong + Ack RTT/jitter and loss rate
      (`[net][congestion][telemetry]`; \ref doc_sdk_roadmap §3).
- [x] Lightweight CPU/frame zone profiler and telemetry bus (`Util/Runtime/`): `ElvProfiler.hpp`
      provides scoped CPU zone macros (`ELV_PROFILE_ZONE`/`ELV_PROFILE_ZONE_CAT`), bounded
      per-frame `RingBuffer` history, numeric counter/gauge tracking, `ProfileSink` listeners and
      Chrome `trace_event` JSON export over `Elv::Io::Device` (`[elvavena][profiler]`;
      \ref doc_sdk_roadmap §3).
- [x] DAG task / job graph (`Util/Concurrency/`): `JobGraph`, `JobCounter`, `JobAffinityRunners`
      and `parallelFor` (`ElvJobGraph.hpp`, `[elvavena][jobs]`) provide parent/child dependency
      fences, cycle validation, range batching with configurable grain size, and
      main/render-thread affinity pins over `ThreadPool` (\ref doc_sdk_roadmap §3).
- [x] Crash and fatal-diagnostic seam (`Util/Runtime/`): `CrashReporter` and `CrashContext`
      (`ElvCrashReport.hpp`, `[elvavena][crash]`) add POSIX signal and Win32 SEH handlers,
      stack-trace capture, `LogBus` fatal posting + `MemoryLogSink` tail capture, and
      `RuntimeSettings`/`PackageManifest`/metadata dumps formatted for `Elv::Io::Device`
      (\ref doc_sdk_roadmap §3).
- [x] Narrow-phase and dynamic spatial primitives (`Util/Math/`): `Obb` and `Capsule` alongside
      `Aabb`/`Sphere` in `ElvBounds.hpp`, Möller–Trumbore `intersectTriangle` plus `Obb`/`Capsule`
      ray tests in `ElvRay.hpp`, and a rebuildable/refittable `Bvh` in `ElvBvh.hpp` alongside
      `ElvSpatialHash.hpp` (`[bounds][ray][bvh]`; \ref doc_sdk_roadmap §3).
