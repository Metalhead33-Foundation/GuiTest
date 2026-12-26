\page mod_euphemy Euphemy

# Euphemy

![Mascot](Euphemy.jpg)

Euphemy is the media and platform layer of MhLib. It builds on Elvavena and provides
concrete I/O devices, image, audio and video codecs, `.epak` archives and variant resolution,
save storage, TLS/HTTPS/AEAD/STUN networking, platform event pollers and file watchers,
localization, the INI-style configuration format, an optional set of PMR arenas, and the
CPU-side asset streaming runtime.

**Status: implemented, with a few known gaps.** All subsystems below have working code
and compiled translation units. The gaps are listed at the end of this file.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Euphemy` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_EUPH_EXPORT` while building, `MH_EUPH_API` for consumers |
| Consumer hook | `include(Lib/Euphemy/Euphemy.pri)` adds the include path and `-lEuphemy` |
| Internal dependency | Elvavena (`-lElvavena`) |
| External libraries | libsndfile, libsamplerate, libopenmpt, libpng16, gif, turbojpeg, libwebp (+decoder/demux/mux), zstd, zlib, snappy, PhysFS, OpenSSL (`ssl`, `crypto`), OpenMP, `dl`; optional `liburing`, `libvpx` + `libopus` (`pkg-config vpx opus`, `MH_EUPH_HAS_WEBM_CODECS`) |

## Implemented

### `Io/` - concrete device and filesystem implementations

| Header | Contents |
|---|---|
| `EuphFile.hpp` | `File` (POSIX/Win32 file device), `MemoryMappedFile`, `Filesystem` (`Elv::Io::System` implementation) |
| `EuphPlatformDependentFileBase.hpp` | Shared platform file-base class used by the file devices |
| `EuphBufferDevice.hpp` / `EuphConstBufferDevice.hpp` | Growable buffer-backed device and read-only const-buffer device |
| `EuphMemoryDevice.hpp` / `EuphPmrMemoryDevice.hpp` | In-memory device backed by `std::vector` or a PMR resource |
| `EuphMemoryMapped.hpp` | File mapping primitive (`MemoryMapped` base class over a descriptor) |
| `EuphNullDevice.hpp` | Sink/discard device |
| `EuphRandomDevice.hpp` | Random-byte source device |
| `EuphSaveStorage.hpp` / `.cpp` | `resolveUserDataDirectory` (XDG, macOS Library, Windows AppData, Android internal storage) and `SaveStorage`: atomic temp-file + `fsync` + rename save slots with `ESAV` CRC-32C envelope, quotas, slot enumeration, and `Elv::Io::VersionedArchive` helpers |
| `EuphStdfileWrapper.hpp` | Adapts `FILE*` / standard streams to `Elv::Io::Device` |
| `EuphTempFile.hpp` | Temporary-file creation (`mkstemp`, `O_TMPFILE`, ...) and RAII cleanup |
| `EuphTlsDevice.hpp` / `.cpp` | OpenSSL 3.x `TlsDevice` (`Elv::Io::Device`) wrapping any borrowed device via custom `BIO_METHOD`, supporting TLS 1.2/1.3, file or in-memory PEM certs/CA, SNI + hostname/IP verification, and ALPN |
| `EuphSocket.hpp` | Sockets as `Elv::Io::Device`: address families, TCP/UDP, connect/bind/listen/accept, opaque `Elv::Net::Endpoint` conversion, non-blocking datagram send/receive. Owns WinSock lifetime and frees `addrinfo` |
| `EuphZstd.hpp` / `.cpp` | `ZstdCompressor` (write proxy) and `ZstdDecompressor` (read proxy) |
| `EuphZlib.hpp` / `.cpp` | `ZlibCompressor` (write proxy) and `ZlibDecompressor` (read proxy) over a standard zlib stream (header + DEFLATE + Adler-32); used by KTX2 scheme 3 |
| `EuphSnappy.hpp` / `.cpp` | `SnappyCompressor` (write proxy) and `SnappyDecompressor` (read proxy) over a small chunked container (`"SNPY"` magic, per-chunk compressed/uncompressed sizes) |
| `EuphCryptoProxyDevice.hpp` | `CryptoWriteDeviceProxy` / `CryptoReadDeviceProxy` plus the `CipherType` enum (OpenSSL-backed) |
| `EuphPackageArchive.hpp` / `.cpp` | The `.epak` container (`docs/ASSET_STREAMING.md` §4): `PackageArchiveWriter` (Zstd chunks, raw fallback, dedupe of identical files, optional ChaCha20-Poly1305 encryption of every chunk and the TOC - major 2 - embedded `ElvVersionedArchive` manifest, TOC, footer), `PackageArchiveReader` (manifest, entries, chunk table, `openEntryDevice`, `decodeChunk`), `PackageArchiveEntryDevice`, `PackageArchiveSource`/`PackageArchiveDeviceSource`, `PackageArchiveStatus` |
| `EuphPackageArchivePhysFs.hpp` / `.cpp` | The `epak` `PHYSFS_Archiver`: `registerPackageArchiveArchiver()` / `unregisterPackageArchiveArchiver()`, `setPackageArchiveKeyProvider()` for an encrypted archive, read-only (`PHYSFS_ERR_READ_ONLY`), one duplicated `PHYSFS_Io` per file handle |
| `EuphPackageVariant.hpp` / `.cpp` | `PackageVariantResolver`, `describePackageVariant`, `TextureTargetProfile`, `PackageVariantProfile`: resolves platform, graphics-API and texture-compression-family `.epak` variants via `variant.*` manifest fields and subpath fallbacks without changing the archive wire format |
| `PhysFS.hpp` | `PhysFS` namespace wrapper around the PhysFS virtual filesystem |

### `Net/` - concrete transports over the platform sockets

| Header | Contents |
|---|---|
| `EuphUdpTransport.hpp` | `UdpTransport` implements `Elv::Net::DatagramTransport` over `Euph::Io::Socket`: unbound client sockets, server bind with ephemeral ports, non-blocking receive and `resolve`/`localEndpoint`, plus `UdpSecurityPolicy` (`handshake`/`seal`/`open`) as the transport-level datagram protection seam |
| `EuphHttpClient.hpp` / `.cpp` | Minimal blocking HTTP client over TCP or connected UDP; one socket per request, `Content-Length` framing, sync result and executor-friendly `requestAsync`, `Signal<HttpFailure>`, and `HttpClientOptions` `transport`/`bodyCodec` seams |
| `EuphHttpServer.hpp` / `.cpp` | Minimal TCP/UDP server scaffold; bind/listen, read one request, delegate to a pure-virtual `HttpRequestHandler`, serialize the response and close; `HttpServerHooks` (`onConnection`, `upgradeConnection`, `decodeRequest`, `authorise`, `decorateResponse`, `keepAlive`) plus `HttpServerOptions::bodyCodec` |
| `EuphHttpConnection.hpp` / `.cpp` | Shared blocking read/write helpers over any `Elv::Io::Device` (socket or upgraded stream), timeout configuration and HTTP parser progress |
| `EuphHttpCodecs.hpp` / `.cpp` | `makeChunkedHttpBodyCodec` (RFC 9112 chunked encode/decode with trailers and `Content-Length` fallback), `shouldKeepAlive` / `makeKeepAliveHook`, `makeHttpsClientTransport`, and `makeHttpsServerUpgrade` |
| `EuphNetSecurity.hpp` / `.cpp` | OpenSSL 3.x `AeadCipher` (`ChaCha20-Poly1305` / `AES-256-GCM`), sliding 64-bit `ReplayWindow`, X25519 + HKDF-SHA256 key derivation, `AeadSessionSecurity` (`Elv::Net::SessionSecurity`), and `makeAeadUdpSecurityPolicy` (`UdpSecurityPolicy`) |
| `EuphStunNatTraversal.hpp` / `.cpp` | RFC 5389 STUN wire codec over `Elv::Io::DataStream<Elv::Util::Endian::Big>` (IPv4/IPv6 `XOR-MAPPED-ADDRESS` & `MAPPED-ADDRESS`), `StunNatTraversal` (`Elv::Net::NatTraversal`) reflexive discovery, and UDP hole-punching `probeCandidate` |

The transport is intentionally thin. Protocol state (reliability, fragmentation,
heartbeats) lives in `Lib/Elvavena/Net/ElvNetSession.*`; session encryption/authentication
and NAT traversal are seams there (`ElvNetSecurity.hpp`, `ElvNetNatTraversal.hpp`), with
this module providing opt-in OpenSSL AEAD/X25519 (`EuphNetSecurity`) and RFC 5389 STUN
(`EuphStunNatTraversal`) implementations while TURN/ICE remain embedder concerns.
The HTTP client/server stay minimal by default, while `EuphTlsDevice` and `EuphHttpCodecs`
supply opt-in TLS/HTTPS, chunked transfer and keep-alive hooks through `HttpBodyCodec`,
`HttpServerHooks` and `HttpClientOptions::transport` (routing and JSON serialization remain
caller-owned).

### `Platform/` - event pollers and completion wrappers

| Header | Contents |
|---|---|
| `EuphEventPollerFactory.hpp` | `createEventPoller()` selects epoll on Linux, kqueue on Apple/BSD and WSAPoll on Windows, falling back to `select(2)` when the preferred backend cannot be created; an explicit backend request is answered literally. `selectAsyncIoBackend()` and `createIoThreadPool()` give the completion fallback, and `createPollingEventLoop()` wires a native poller + wakeup |
| `EuphEpollPoller.hpp` / `.cpp` | `EpollPoller` implements `Elv::Io::EventPoller`: add/modify/remove, level/edge/one-shot flags, poll timeout and event-token mapping |
| `EuphKqueuePoller.hpp` / `.cpp` | `KqueuePoller` maps read/write filters, `EV_CLEAR`/`EV_ONESHOT` and EOF/error flags to the same seam; unavailable stub elsewhere |
| `EuphWSAPollPoller.hpp` / `.cpp` | `WSAPollPoller` implements the same seam for Windows sockets; non-Windows builds provide an unavailable stub |
| `EuphSelectPoller.hpp` / `.cpp` | `SelectPoller` is the portable `select(2)` fallback (level-triggered, `FD_SETSIZE` handle limit); `Auto` uses it when the preferred backend cannot be created |
| `EuphEventLoopWakeup.hpp` / `.cpp` | `WakeupEvent` uses eventfd/pipe on POSIX and a loopback UDP pair on Windows; `createWakeupEvent()` returns null when unsupported |
| `EuphFileWatcher.hpp` / `.cpp` | `FileWatcher` (`inotify` on Linux, `kqueue` snapshot diff on macOS/BSD, overlapped `ReadDirectoryChangesW` on Windows; exposes `Elv::Io::NativeHandle`) and `AssetHotReloader` mapping changed paths back to `Euph::Asset::AssetId` |
| `EuphIoUring.hpp` / `.cpp` | `IoUring` RAII wrapper over liburing: NOP/read/write/accept/connect/poll/timeout, registered fixed buffers, batched completion wait and runtime availability probe. Compiled only against liburing when detected; otherwise stubbed with `-ENOSYS` |
| `EuphIocp.hpp` / `.cpp` | `Iocp` RAII wrapper over Windows I/O completion ports: associate handles, post packets, batched wait. Overlapped accept/connect/send/receive are caller-submitted operations delivered through the port |

`EventPoller` is readiness (which handle is ready); `IoUring`/`Iocp` are completion
(one record per submitted operation). They are separate because forcing a completion
API into a readiness interface loses the operation result and buffer ownership model.
`liburing` is optional in the qmake project; Docker, Android and ChromeOS can also
disable `io_uring_setup` at runtime, so callers must fall back to epoll/kqueue/WSAPoll/`select`
for readiness or `Elv::Io::Async<ThreadPool>` for blocking file work.

### `Media/Image/` - image containers and codecs

| Header | Contents |
|---|---|
| `EuphImageType.hpp` | `Format` enum, `ImageView`, `TextureFiltering`, `AlphaBlending`, `Wrap`, and the block-compression table: BCn/ETC/EAC/ASTC ids, `blockCompressionLayout()`, `compressedLevelByteSize()`, `isBlockCompressed()`, `isSrgbFormat()` - one source of truth for the readers, the backends and the tests |
| `EuphPixelFormat.hpp` | Typed pixel structs (`PixelRGBA`, `PixelRGB565`, `PixelARGB4444`, ...) and the `PixelConcept` |
| `EuphImage.hpp` | `ImageDimensions`, `Image2D<Pixel>`, `PalettedImage2D<Pixel>`, `AnyImage2D` variant, conversion helpers to/from `DecodeTarget` |
| `EuphImageDecodeTarget.hpp` | Decoder-facing `Palette`, `Frame`, `DecodeTarget` (mip/frame list, palette, animation flag, delay) |
| `EuphImageConvert.hpp` / `.cpp` | `toRgba8(DecodeTarget) -> Image2D<PixelRGBA_U8>` and `isRgba8Convertible` - the one owner of the "decoded image becomes RGBA8" conversion (R8/RG/RGB/BGR/RGBA/BGRA in), which used to live in Lotte as a second image type |
| `EuphClut.hpp` / `.cpp` | `Clut` - a 3D colour lookup table (colour grading) as a blue-major `PixelRGBA_U8` cube: the 2D tile-atlas → volume mapping (`fromAtlas`), the inverse (`toAtlas`), and a trilinear `sample()` that reuses `Elv::Util::TrilinearWeights` so the CPU reference matches the shader |
| `EuphStandardColour.hpp` | `StandardColourEnum` and the name-to-colour map |
| `EuphPNG.hpp` / `.cpp` | PNG decode **and** encode (libpng); indexed images keep `tRNS` palette alpha |
| `EuphJPEG.hpp` / `.cpp` | JPEG decode **and** encode (turbojpeg, buffer and device overloads) |
| `EuphTGA.hpp` / `.cpp` | TGA decode **and** encode, including extension information |
| `EuphWEBP.hpp` / `.cpp` | WebP decode **and** encode (buffer and device overloads) |
| `EuphGIF.hpp` / `.cpp` | GIF **decode only** |
| `EuphDDS.hpp` / `.cpp` | DDS **decode only**: legacy and DX10 headers, BC1-BC7 including the sRGB variants, arrays, cubemaps, volumes; `inspect()` reports the layout before a byte of payload is read |
| `EuphPKM.hpp` / `.cpp` | PKM reader for ETC1/ETC2/EAC: twelve-byte big-endian header, and the version 2 level table that carries a mip chain |
| `EuphASTC.hpp` / `.cpp` | Stand-alone `.astc` reader: the header names its own block footprint (fourteen legal 2D shapes); sRGB is a decode parameter because the container does not record it |
| `EuphKTX2.hpp` / `.cpp` | KTX 2.0 container reader: validated header/level index/DFD/KVD, schemes 0/2/3 (none/Zstd/ZLIB via `EuphZstd`/`EuphZlib`), direct GPU and uncompressed formats, mips/arrays/cubemaps, plus `BasisFormat` (`None`/`Etc1s`/`Uastc`), `inspectContainer()`, `registerBasisTranscoder()`, `hasBasisTranscoder()`, and `decode(..., preferredTargetFormat)`. BasisLZ/ETC1S/UASTC are refused by name when no host transcoder callback is registered |

KTX 2.0's **container** and pluggable Basis Universal **transcoder seam** are implemented
(`EuphKTX2.hpp`). No Basis transcoder is vendored; callers register one via
`registerBasisTranscoder()`, or ETC1S/UASTC/BasisLZ inputs fail explicitly by name. See
`docs/graphics/TEXTURE_COMPRESSION.md` §4 for the split.

### `Media/Video/` - streaming video demux and decode

| Header | Contents |
|---|---|
| `EuphWebmStream.hpp` / `.cpp` | `WebmDemuxer`, `VideoStreamDecoder`, `VideoFrame` (I420 → `RGBA8U` `DecodeTarget` conversion), `AudioPcmPacket` (float PCM for Haruka), `VideoSyncClock`, and `writeWebmStream` over conditional `pkg-config vpx opus` (`MH_EUPH_HAS_WEBM_CODECS`) and `Elv::Io::DataStream` |

### `Media/Audio/` - audio codecs and DSP primitives

| Header | Contents |
|---|---|
| `EuphAudioIterator.hpp` | `ChannelCount`, `FrameCount`, `FrameIndex`, `SampleCount`, `SampleRate` and frame/sample conversion helpers |
| `EuphSoundClip.hpp` / `.cpp` | `SoundClip` - a whole sound file decoded into interleaved float frames, plus the one-shot conversions a mixer needs: `mapChannels()` (mono replicated, several channels averaged, otherwise a plain cyclic channel map, no pan law), `resample()` (libsamplerate in one pass) and `conformTo()` which does both. `SoundSource` throws on a format mismatch from the audio callback, so this is where a clip becomes playable |
| `EuphSoundFile.hpp` / `.cpp` | `SoundFile` - libsndfile wrapper with typed `read`/`write`, `readf`/`writef`, seeking, format query, metadata setters and `readWaveMetadata()`, plus the large `SoundFormat` enum |
| `EuphWaveMetadata.hpp` / `.cpp` | `WaveMetadata`, `WaveSampleLoop`, `WaveCuePoint`, `parseWaveMetadata` — shared RIFF `smpl`, `cue ` and `LIST`/`adtl` (`labl`/`note`/`ltxt`) parser used by `SoundFile` and `Hrk::parseWaveLoopInfo` |
| `EuphModuleRenderer.hpp` / `.cpp` | `ModuleRenderer` - libopenmpt-backed tracker/module rendering (MOD, S3M, XM, IT, ...); `isValid()` reports whether the stream parsed before playback calls |
| `EuphResampler.hpp` / `.cpp` | libsamplerate wrappers: `SimpleResampler`, `FullResampler`, `CallbackResampler`/`CallbackInterface`, `ResampleType` |
| `EuphConvolver.hpp` / `.cpp` | RAII wrappers over the vendored FFTConvolver: `AudioFFT`, `FFTConvolver`, `TwoStageFFTConvolver` |
| `FFTConvolver/` | Vendored third-party FFT convolution library (see its own README and COPYING) |

### `Config/` - configuration format

| Header | Contents |
|---|---|
| `EuphConfigurationElement.hpp` | `SizedString` (shared string pool), `ConfigurationElementType`, `ConfigurationElement` |
| `EuphConfiguration.hpp` | `ConfigurationSection` and `Configuration` (sectioned `key=value` text, parse from `std::istream`/`std::string`, typed get/set, stream output) |
| `EuphLib.hpp` | `MH_EUPH_API` export macro |

### `Localization/` - the translated string table

| Header | Contents |
|---|---|
| `EuphLocalization.hpp` / `.cpp` | `Localization` - a key/UTF-8-text table for one language: `insert()`, `merge()` (last file wins), `overlay()` (fills only the gaps of a fallback language), `find()`/`text()` with the key itself as the answer for an unknown key, and `format()`/`formatText()` substituting `$name$` placeholders (an unknown placeholder stays visible). No parser, no file access and no language negotiation: a loader in the application fills it, which is what keeps a YAML or JSON dependency out of this library |

The engine contains no user-visible string. A key follows `<area>_<subject>[_<detail>]`
(`menu_new_game`, `settings_volume_music`), which is what makes a `grep` for a caption
land on exactly one place.

### `Memory/` - optional PMR arenas and anonymous virtual memory

| Header | Contents |
|---|---|
| `EuphMemory.hpp` / `.cpp` | `AllocatorSubsystem` (`SCRATCH`, `AUDIO`, `VIDEO`, `SCRIPT`), `PoolSizes` defaults, and `MemoryManager`: explicit `initialize(PoolSizes)` / `initialize(Configuration&)`, `resource(AllocatorSubsystem)` returning a `std::pmr::memory_resource`, and a `std::pmr::get_default_resource()` fallback until initialized |
| `EuphVirtualMemory.hpp` / `.cpp` | `AnonymousMappingKind` (`Data`, `Stack`) and the anonymous-memory primitive: `anonymousPageSize`, `reserveAnonymous`, `commitAnonymous` (zero-filled pages), `guardAnonymous`, `discardAnonymous` (return the pages, keep the address), `releaseAnonymous`, `mapAnonymous` |

The arenas are opt-in. Nothing is allocated until `MemoryManager::initialize` is
called, there is no global configuration symbol, and the default pool sizes total
roughly 512 MiB, so callers should pass a `PoolSizes` value suited to their workload.
The resources are backed by `Elv::Util::FreelistMemoryManager` and bridged into PMR
through `Elv::Util::AlexandrescuResource`.

### `Util/` - noise and procedural fields

| File | What it implements |
|---|---|
| `Util/EuphNoise.hpp` / `.cpp` | Deterministic 1D/2D noise (white, value, Perlin, bilinear Perlin, simplex, sum-of-sines), allocation-free hashed lattice/fBm (`latticeNoise2D`, `latticeGradient2D`, `cellRandom2D`/`3D`), wrapping Voronoi (`VoronoiSample`, border/cell indices), and structured patterns (`checker2D`, `gridMask2D`, waveform helpers). Seeded calls accept `Elv::Util::SeededRandomEngine` (default `std::mt19937`), and degenerate parameters clamp safely instead of dividing by zero |
| `Util/EuphNeuronProgram.hpp` / `.cpp` | The data-oriented rewrite of the `Neuronics` neuron types: one flat `std::span<Neuron>` state array plus a five-opcode instruction stream (`Assign`, `WeightedSum`, `Activate`, `Random`, `Clamp`), executed allocation-free with a caller-owned `Elv::Util::Rng`; `fromFuzzy`/`toFuzzy` keep the `NeuronValue`/fuzzy bridge |

### `Asset/` - CPU-side asset streaming runtime

| Header | Contents |
|---|---|
| `EuphAssetTypes.hpp` | `AssetId`, `ResidencyState`, `FailureReason`, `ResidencyFlag`, `Compression`, `StreamPriority`, `AssetRecord` |
| `EuphAssetRuntime.hpp` / `.cpp` | `AssetCatalog`, `DependencyGraph` (cycle/missing-dependency detection), `ResourceRegistry` (typed, generation-checked handles and payloads), `ResidencyManager` (budgets, pinning, eviction), `StreamingScheduler` (dependency-aware async load -> decode -> commit) |

This layer is deliberately CPU-only: renderer/GPU residency is an integration concern,
implemented by Lotte's `GpuAssetStreamer`. The header documents the whole design in its
`@section`s (overview, pipeline, threading, object lifetime, payload ownership, known
limitations) and every public and private member; the residency state machine and its legal
transitions are documented on `ResidencyState` in `EuphAssetTypes.hpp`.

## By design, not gaps

These are settled decisions rather than missing work. They are listed because they read like gaps
until someone knows why:

- **GIF and DDS are decode-only.** There is no GIF or DDS encoder, and none is planned: a DDS
  writer without a block compressor writes uncompressed surfaces, which is a PNG with extra steps,
  and a GIF writer is a palette quantiser the tree does not need. Tools produce these files.
- **The asset runtime has no GPU knowledge.** Upload and eviction scheduling belong to Lotte
  (`Lib/Lotte/Asset/LteGpuAssetStreamer.hpp`); Euphemy stays on the CPU side of the boundary on purpose,
  so that the streaming runtime can be tested without a device.
- **The HTTP client/server stay one-request-per-connection by default.** Routing and automatic
  serialization are not built in, and production-facing services belong behind a reverse proxy.
  Opt-in TLS/HTTPS, chunked transfer and keep-alive implementations live in `EuphTlsDevice` and
  `EuphHttpCodecs`, wired through `HttpServerHooks` (`onConnection` for preflight,
  `upgradeConnection` for replacing the socket with a `Device` such as a TLS stream,
  `decodeRequest` for URL decoding, `authorise` for early rejection, `decorateResponse` for
  compression/CORS, `keepAlive` for connection reuse), `HttpBodyCodec`, and
  `HttpClientOptions::transport`.
- **`UdpTransport` is plaintext by default.** Authentication and encryption are a layer above the
  transport, not inside it, because DTLS and game-level handshakes have to agree with *their* peer
  about keys and rekeying. `UdpSecurityPolicy` is that layer's seam: `handshake` runs once from
  `beginSession()`, `seal` rewrites an outgoing datagram, and `open` returns `std::nullopt` for
  anything that fails its tag or replay check, which the transport then drops silently.
  Elvavena's `SessionSecurity` is the equivalent per-peer seam for any `DatagramTransport`; the
  session token itself remains an identity hint, never a security mechanism.

## Asynchronous I/O: three answers to the same question

| Mechanism | When | What it costs |
|---|---|---|
| `io_uring` (`Platform::IoUring`) | kernel >= 5.1, liburing linked, and `io_uring_setup` not refused by seccomp | nothing until the queue dies; then everything |
| worker pool (`Platform::createIoThreadPool`) | otherwise | one thread per in-flight operation |
| readiness poller (`Platform::createEventPoller`) | when the work is *readiness*, not completion | cannot watch regular files at all |

`Platform::selectAsyncIoBackend()` chooses between `IoUring` and `ThreadPool` once per
process; `Platform::createEventPoller()` selects the native readiness poller with a
`select(2)` fallback. See [`docs/networking/PLATFORM.md`](../../docs/networking/PLATFORM.md)
for the `io_uring` completion contracts (multishot, fixed-file tables, link chains,
zero-copy sends, bundles, incremental provided-buffer rings, and `registerEventFd`).

## TODOs and known gaps

- [ ] **[Deferred]** The `MemoryManager` arenas are optional and currently unused by the rest of
      the tree. Arena wiring into concrete consumers is deferred until memory or fragmentation
      profiling demonstrates a concrete need.
- [ ] **[Deferred]** The platform wrappers are only *executed* on Linux: epoll, `select`, the polling
      loop, io_uring (provided-buffer rings, multishot accept and receive, fixed-file tables, link
      chains, bundles, zero-copy sends, SQPOLL, futex/`waitid`/`msg_ring`) and the thread-pool
      fallback have tests; WSAPoll, IOCP and kqueue have not been run anywhere.
      `.github/workflows/platform-ci.yml` is the mechanism - it builds on Windows and FreeBSD and
      runs the platform suite on macOS and FreeBSD - but **native Windows, macOS, iOS, Android, and
      BSD validation remains deferred for the time being** (\ref doc_sdk_roadmap §8). Treat those
      backends as "compiles in principle" until a job goes green.
- [ ] **[Deferred]** The UDP transport's automated coverage is a Linux localhost smoke test
      (`UnitTests` tag `[net][socket]`). The WinSock branch, IPv6-specific paths and platform
      socket-option behaviour remain deferred until non-Linux CI runs (\ref doc_sdk_roadmap §8).

