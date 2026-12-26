# Foundations: I/O, config, saves {#doc_tutorial_foundations}

*Elvavena and Euphemy in practice: DataStream, PhysFS, .epak archives, configuration, localization, saves, and runtime services*

Status: guide - Audience: developers integrating \ref mod_elvavena and \ref mod_euphemy.
Every example below follows the repository's reuse and binary-I/O contracts (\ref doc_reuse,
\ref doc_binary_formats).

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Endian-safe binary codecs with `Elv::Io::DataStream` and `BitWriter`/`BitReader` |
| §3 | Virtual filesystems with `PhysFS::System`, `.epak` archives, and variant selection |
| §4 | Configuration (`Configuration`), live cvars (`RuntimeSettings`), and `Localization` |
| §5 | Crash-safe atomic saves with `SaveStorage` and `VersionedArchive` |
| §6 | Jobs, event loops, file watching, logging, profiling, crash reports, and memory arenas |
| §7 | References |

## 2. Binary I/O with `DataStream` and `BitStream`

Never hand-roll byte-shift helpers (`readLe32`, `writeBe16`, or `memcpy` integer codecs). Always
pair `Elv::Io::DataStream` with an explicit endianness over an `Elv::Io::Device`:

| Buffer need | Existing device |
|---|---|
| Existing file, socket, or archive stream | `Elv::Io::Device&` directly |
| Growable writable buffer / test payload | `Euph::Io::MemoryDevice` |
| Fixed-size stack header (zero heap allocation) | `Euph::Io::StaticBufferWrapper` |
| Read-only `std::span` of `const std::byte` | `Euph::Io::ConstBufferDevice` |

```cpp
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <array>
#include <cstdint>

struct Header {
    std::array<char, 4> magic { 'M', 'H', 'D', '1' };
    std::uint32_t version = 1u;
    float scale = 1.0f;
};

std::vector<std::byte> encodeHeader(const Header& h)
{
    Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
    Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> stream(dev);
    stream << h.magic << h.version << h.scale;
    return dev.getBuffer();
}

Header decodeHeader(std::span<const std::byte> bytes)
{
    Euph::Io::ConstBufferDevice dev(bytes);
    Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
    Header h;
    stream >> h.magic >> h.version >> h.scale;
    return h;
}
```

Watch the two classic `DataStream` gotchas:

1. **Default endianness is `Big`.** Always spell out `Elv::Util::Endian::Little` or
   `Elv::Util::Endian::Big`.
2. **Arrays vs containers.** `std::array` and `std::span` transfer raw bytes; `std::vector`,
   `std::string`, and `std::string_view` write a `uint32_t` length prefix (plus trailing NUL for
   strings). For bit-packed wire protocols, use `Elv::Io::BitWriter` and `Elv::Io::BitReader`
   (`ElvBitStream.hpp`); for single in-place byte swaps, use `Elv::Util::convert_endian`.

See \ref doc_binary_formats for the magic/version/checksum/compression checklist for new formats.

## 3. Mounting assets with `PhysFS` and `.epak`

Game data is read through `Elv::Io::System` — in practice `PhysFS::System`, which overlays
loose directories, `.zip`/`.pk3`/`.grp` packs, and MhLib's `.epak` container into one virtual
root:

```cpp
#include <Euphemy/Io/EuphPackageArchivePhysFs.hpp>
#include <Euphemy/Io/PhysFS.hpp>

void mountGameData(const char* argv0, const char* pakPath)
{
    PhysFS::System::init(argv0);
    Euph::Io::registerPackageArchiveArchiver();
    // Optional: Euph::Io::setPackageArchiveKeyProvider(...) for encrypted major-2 packs.

    PhysFS::System io;
    io.mount(pakPath, "/", true); // true = append to search path
    // Later reads go strictly through io.openUnique("/textures/ui.png", Elv::Io::Mode::READ).
}
```

When shipping platform- or GPU-specific texture sets (BCn on desktop, ETC2/ASTC on mobile),
use `Euph::Io::PackageVariantResolver` with `TextureTargetProfile` and `PackageVariantProfile`
(`EuphPackageVariant.hpp`) to pick the matching `.epak` without altering the archive wire format.
See \ref doc_asset_streaming for the full `.epak` container layout and encryption design.

## 4. Configuration, live cvars and localization

Keep persistent settings, live developer commands, and translated strings strictly separate:

```cpp
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <Euphemy/Config/EuphConfiguration.hpp>
#include <Euphemy/Localization/EuphLocalization.hpp>

Euph::Conf::Configuration config;
config.parse(iniText); // sectioned key=value text
const int width = config.get<int>("Graphics", "iWidth", 1280);
config.set("Audio", "fMasterVolume", 0.8f);

Elv::Util::RuntimeSettings settings;
Elv::Util::Console console(settings);

Euph::Loc::Localization loc;
loc.insert("hud_ammo", "Ammo: $cur$ / $max$");
loc.overlay(englishFallback); // fills only missing keys in the active language
const std::string caption = loc.formatText("hud_ammo", { { "cur", "12" }, { "max", "30" } });
```

Unknown localization keys return the key itself (`"missing_key"`), making untranslated captions
immediately visible in screenshots and headless dumps.

## 5. Crash-safe atomic saves

Never overwrite a player's save file in place. `Euph::Io::SaveStorage` resolves OS-standard
writable directories (XDG on Linux, Application Support on macOS, AppData on Windows, internal
storage on Android), writes to a temporary file, calls `fsync`, wraps the payload in a 12-byte
`ESAV` CRC-32C envelope, enforces slot quotas, and atomically renames it into place:

```cpp
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphSaveStorage.hpp>

const std::string saveDir = Euph::Io::resolveUserDataDirectory(
    "MyGame", Euph::Io::UserDataDirectoryKind::SaveData);
if (saveDir.empty()) {
    throw std::runtime_error("Invalid application identifier for save directory");
}

Euph::Io::SaveStorage saves(saveDir);
// Write structured versioned data inside the atomic ESAV envelope:
Euph::Io::MemoryDevice payload(Elv::Io::Mode::READ_WRITE);
Elv::Io::VersionedArchiveWriter writer(payload, "savegame", 1u, 0u);
// ... write framed fields ...
writer.finish();
const Euph::Io::SaveStorageStatus status = saves.writeSlot("slot_01", payload.getBuffer());
```

On load, `SaveStorageStatus::Corrupted` distinguishes a damaged CRC/envelope from
`SaveStorageStatus::NotFound`.

## 6. Concurrency, telemetry, safety and memory arenas

`Elvavena` and `Euphemy` ship the day-to-day runtime building blocks so games never add ad-hoc
copies:

| Need | API | Notes |
|---|---|---|
| Thread pool & DAG jobs | `Elv::Util::ThreadPool`, `JobGraph`, `parallelFor` | Dependency fences and affinity pins |
| Event reactor & hot-reload | `Euph::Platform::createPollingEventLoop`, `FileWatcher` | `inotify` / `kqueue` / `ReadDirectoryChangesW` |
| Readiness vs completion I/O | `EventPoller` (`epoll`/`kqueue`/`WSAPoll`/`select`), `IoUring`, `Iocp` | Runtime probe; see \ref doc_platform |
| Structured logging | `Elv::Util::LogBus`, `MemoryLogSink`, `CallbackLogSink` | Attach UI consoles or file writers |
| Frame/zone profiling | `Elv::Util::Profiler`, `ProfileZone` | Exports Chrome `trace_event` JSON |
| Fatal crash diagnostics | `Elv::Util::CrashReporter` | Captures stack, log tail, settings, manifest |
| Deterministic IDs & RNG | `Elv::Util::Rng`, `Uuid`, `Snowflake` | `Uuid::tryParse` is non-throwing |
| Exception-safe cleanup | `ScopeGuard`, `ELV_SCOPE_EXIT`, `DeferStack` | `DeferStack` never allocates (LIFO) |
| Opt-in PMR arenas | `Euph::MemoryManager::initialize(PoolSizes)` | Allocates nothing until called |

> **Tip:** Pass explicit `PoolSizes` to `Euph::MemoryManager::initialize()`; its defaults reserve
> roughly 512 MiB across `SCRATCH`, `AUDIO`, `VIDEO`, and `SCRIPT`.

## 7. References

- \ref doc_binary_formats — rules for new binary payloads, endianness, and versioning.
- \ref doc_asset_streaming — `.epak` container, encryption, and PhysFS archiver design.
- \ref doc_reuse — full inventory of existing `Elvavena` and `Euphemy` headers.
- \ref doc_platform — `EventPoller` readiness vs `IoUring`/`Iocp` completion contracts.
- \ref doc_sdk_roadmap — engine-vs-game boundaries and cross-platform CI validation items.
- \ref mod_elvavena, \ref mod_euphemy, \ref mod_assetpacker — module status and TODOs.
