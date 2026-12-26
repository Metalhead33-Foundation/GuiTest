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
| `Util/EuphNoise.hpp` / `.cpp` | Deterministic 1D/2D noise: white, value, Perlin, bilinear Perlin, simplex, sum-of-sines, plus the normalize/remap helpers and an allocation-free hashed lattice for per-pixel texture work in both flavours: value noise (`latticeNoise2D`, `latticeFbm2D`) and gradient noise (`latticeGradient2D`, `latticeGradientFbm2D`), the latter rotating every octave so the lattices cannot stack their ridges into hatching. `smoothStep` is the one easing every recipe ramps through. The structured pattern hashes are `cellRandom2D` and its 3D sibling `cellRandom3D` (the Lotte hashed-alpha stipple hashes two lattice scales of an object-space position with it). Seeded entry points are templates over `Elv::Util::SeededRandomEngine` - the plain call stays `std::mt19937`, and `whiteNoise<Elv::Util::Rng>(out, seed)` asks for the Elvavena generator - random entry points take a callable, and the degenerate cases the legacy code divided by or read past are clamped and documented. The two Voronoi shapes live here too: explicit-point/sector ramps (`voronoi1D`, `voronoi2D`, `sectorVoronoi*`), and the wrapping tile grid whose one traversal fills `VoronoiSample` (`F1`, `F2`, nearest-point index) for `voronoiDistance`/`voronoiBorder`/`voronoiCellIndices` - the cell index is what turns the field into a tile map. A small pattern section covers the *structured* textures a brick, a calibration grid or a star field needs: `cellRandom2D` (one value per cell), `checker2D` and `gridMask2D` (with fill overloads), `waveform`/`sineWave`/`triangleWave`/`sawtoothWave`/`squareWave` and `wavePattern1D`. Phase is measured in turns, and a degenerate cell size, thickness or duty cycle returns a defined picture instead of dividing by it |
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

"Where does my non-blocking work go?" has three answers in this tree, and the choice is made once
per process rather than per call:

| Mechanism | When | What it costs |
|---|---|---|
| `io_uring` (`Platform::IoUring`) | kernel ≥ 5.1, liburing linked, and `io_uring_setup` not refused by seccomp | nothing until the queue dies; then everything |
| worker pool (`Platform::createIoThreadPool`) | otherwise | one thread per in-flight operation |
| readiness poller (`Platform::createEventPoller`) | when the work is *readiness*, not completion | cannot watch regular files at all |

`Platform::selectAsyncIoBackend()` answers the first two - `IoUring` or `ThreadPool` - once, so a
Docker deployment whose seccomp profile blocks the ring is a decision rather than a surprise on
the first request. `Elv::Io::Async<Executor>` accepts either: the helpers are generic over
`Elv::Util::AsyncExecutor`, which `ThreadPool` implements and the ring wrapper does not need to,
so swapping backends changes one template argument.

`Platform::createEventPoller()` answers the third, with its own fallback chain: the platform's
native poller (epoll, kqueue, WSAPoll), then `select(2)` via `EuphSelectPoller`, which exists
everywhere. An explicit `PollerBackend` request is answered literally; `Auto` is the one that
promises a poller.

Six of the ring's operations change how a completion stream has to be read, and it is worth
saying once here rather than in each caller:

- **Multishot accept and receive** report every event under the same user data and keep `more` set
  while the request is armed, so one submission serves a whole stream. Closing the listener ends
  nothing visible (no final completion arrives); a receive that hits end-of-stream reports a
  zero-length completion without `more`, which is the signal to re-arm. Multishot saves
  submissions, not recycling: every data completion still consumes one provided buffer, so a
  long-lived receive republishes as it consumes or stalls with `-ENOBUFS`.
- **Fixed-file accepts** put the connection in a table slot instead of the descriptor space. The
  allocating form reports the slot it chose, the explicit form reports 0 because the caller named
  it, and a full table ends the request with `-ENFILE`. From then on the slot is addressed with
  `IOSQE_FIXED_FILE` (`submitRecvFixedFile`, `submitSendFixedFile`) and freed with
  `submitCloseDirect` - `close()` on a slot number closes whatever descriptor happens to carry it.
- **Link chains** make the next request conditional on the last: a failed head completes its
  dependent as `-ECANCELED` without running it, while `linkLastQueued(true)` (hard link) runs the
  chain anyway. That is what turns read-then-write into one atomic step.
- **Zero-copy sends** produce *two* completions per submission: the send result, then a
  notification that the kernel has released the buffer. The notification is posted even when the
  send failed (`AF_UNIX`, for one, has no zero-copy path and answers `-EOPNOTSUPP`), so the result
  completion decides success and a caller that counts one completion per submission desynchronises.
- **Bundles** consume as many provided buffers as the data needs and report *bytes* in `result` -
  not the buffer count the kernel header comment describes - with the first buffer id alongside.
  `bundledBufferCount()` converts, which is exact because buffers are filled in order and only the
  last one may be partial.

- **Provided buffers** are only the caller's again when a completion does not set `bufferMore`;
  republishing early hands the same memory to two receives. Registering the ring *incrementally*
  (`IOU_PBUF_RING_INC`) changes the model: the kernel keeps a buffer and appends into it, each
  completion naming the same buffer with `bufferMore` set, and the completion carries no offset -
  `providedBufferUsed(id)` is the cursor that says where the new bytes start.

A completion queue cannot be polled, so `registerEventFd` is what lets a ring share a loop with
the sockets: the kernel increments the descriptor once per posted batch and the poller reports it
like any other handle, after which the loop reaps until `wait({}, 0)` returns zero.

That is the whole surface a server needs, and it is all in the wrapper: read/write (plain,
registered-buffer and fixed-file), open/socket/accept into the fixed-file table, `statx`,
`files_update`, closing or installing those slots, poll, timeout, `sendmsg`/`recvmsg` in their
zero-copy and bundle forms, provided-buffer rings including incremental consumption, link chains,
cancellation, futex waits and wakes, `waitid` for children, `msg_ring` for handing work to another
ring, `IORING_SETUP_SQPOLL`, and the event descriptor above. It is expressed in this tree's terms
rather than liburing's - a `FutexDomain` instead of futex2 bits, `AsyncCompletion` instead of a CQE
- so nothing here needs a raw `io_uring` header.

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
- [x] **Variant `.epak` resolution and KTX2 Basis Universal transcoder seam (`Io/`, `Media/Image/`).**
      Added `EuphPackageVariant.hpp` / `.cpp` (`PackageVariantResolver`,
      `describePackageVariant`, `TextureTargetProfile`) resolving platform/API/texture-family
      variants via `variant.*` manifest fields and subpath fallbacks without changing the `.epak`
      wire format, and extended `EuphKTX2.hpp` / `.cpp` with `BasisFormat` (`Etc1s`/`Uastc`),
      `inspectContainer()`, `registerBasisTranscoder()`, `hasBasisTranscoder()`, and
      `decode(..., preferredTargetFormat)` (retaining explicit refusal when no transcoder is
      registered; `[epak][variant]`, `[ktx2][basis]`, \ref doc_sdk_roadmap §4).
- [x] RIFF loop metadata: `EuphWaveMetadata.hpp` (`parseWaveMetadata` over byte spans and
      `Elv::Io::Device`) reads `smpl`, `cue `, and `LIST`/`adtl` (`labl`/`note`/`ltxt`) chunks,
      `SoundFile::readWaveMetadata()` exposes them, and `Hrk::parseWaveLoopInfo` delegates to the
      same implementation (`[euphemy][audio][riff]`, `[audio][wave]`).
- [x] Concrete netcode security, STUN and HTTPS/TLS over OpenSSL (`Net/`, `Io/`):
      `EuphNetSecurity.hpp` implements `AeadSessionSecurity` (`Elv::Net::SessionSecurity`) and
      `makeAeadUdpSecurityPolicy` (`UdpSecurityPolicy`) with X25519 key agreement, HKDF-SHA256,
      ChaCha20-Poly1305/AES-256-GCM AEAD sealing and a sliding 64-bit `ReplayWindow`
      (`[net][security][euphemy]`). `EuphStunNatTraversal.hpp` implements the RFC 5389 STUN wire
      codec over `Elv::Io::DataStream<Elv::Util::Endian::Big>`, reflexive-endpoint discovery and
      UDP hole-punching `probeCandidate` (`[net][stun][euphemy]`). `EuphTlsDevice.hpp` and
      `EuphHttpCodecs.hpp` provide an OpenSSL-backed `TlsDevice`, RFC 9112 chunked/keep-alive
      `HttpBodyCodec` and HTTPS client/server factories (`[net][http][tls][euphemy]`,
      \ref doc_sdk_roadmap §4).
- [x] Filesystem watcher for asset hot-reload (`Platform/`): `FileWatcher` (`inotify` on Linux,
      `kqueue` on BSD/macOS, `ReadDirectoryChangesW` on Windows) and `AssetHotReloader`
      (`EuphFileWatcher.hpp`, `[euphemy][platform][watcher]`) integrate with `EventPoller` and
      map modified files back to `AssetCatalog` IDs (\ref doc_sdk_roadmap §4).
- [x] **Royalty-free streaming video demux and decode (`Media/Video/`).** Added
      `EuphWebmStream.hpp` / `.cpp` (`WebmDemuxer`, `VideoStreamDecoder`, `VideoFrame` with
      I420 → `RGBA8U` `DecodeTarget` conversion, `AudioPcmPacket` float PCM output for Haruka,
      `VideoSyncClock`, and `writeWebmStream`) over conditional `pkg-config vpx opus`
      (`MH_EUPH_HAS_WEBM_CODECS`) and `Elv::Io::DataStream` (`[video][webm]`,
      \ref doc_sdk_roadmap §4).
- [x] Atomic user-data and save-slot persistence seam (`Io/`): `resolveUserDataDirectory` and
      `SaveStorage` (`EuphSaveStorage.hpp`, `[euphemy][save]`) provide OS user/profile directory
      resolution, atomic temp-file + `fsync` + rename commit, `ESAV` CRC-32C corruption checks,
      slot/total quotas, and `Elv::Io::VersionedArchive` round-tripping (\ref doc_sdk_roadmap §4).

