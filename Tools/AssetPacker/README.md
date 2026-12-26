\page mod_assetpacker AssetPacker

# AssetPacker

*The offline packer that turns a directory, a `.zip` or a `.tar` into one `.epak` archive*

**Status: Implemented.**

`Tools/AssetPacker` is the packaging stage of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md)
§1 and the packer half of [`docs/ASSET_STREAMING.md`](../../docs/ASSET_STREAMING.md) §4: it reads
whatever a modder already has (a folder, or its zip/tar export, plain or compressed) and writes
the engine's package container through `Euph::Io::PackageArchiveWriter`. The container's manifest
is an ordinary `Elv::Io::VersionedArchive` stream - package name, version, dependencies - so the
game reads it with the existing `VersionedArchiveReader` and orders mounts with
`Elv::Io::PackageResolver`. Runtime mounting is `Euph::Io::registerPackageArchiveArchiver()`
(`EuphPackageArchivePhysFs.hpp`).

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `AssetPacker.pro` (`console`, no Qt) |
| Links | Euphemy (`EuphPackageArchive.cpp`, hence libzstd and libcrypto), Elvavena (`VersionedArchive`, `ElvChecksum`), zlib for zip deflate and `.tar.gz` |
| Consumer hook | `Project.pro` subdir `AssetPacker`, `depends = Euphemy` - a tool, never in `libLotte` |
| Status | build-time only: the engine ships the reader and the archiver, not the packer |

## Implemented

| File | What it holds |
|---|---|
| `main.cpp` | The command line: options, manifest construction, the `--password`/`--key` key derivation, the `PackageArchiveWriter` loop, the report, `--verify` |
| `InputSources.hpp` / `.cpp` | Reading the inputs: recursive directory walk; zip (central directory, stored + deflate, zip64 end record and extended information); tar (ustar prefix, GNU long names, PAX `path=`), also `.tar.gz`/`.tgz` (zlib) and `.tar.zst` (libzstd); paths normalised and sorted, duplicates refused |

```sh
AssetPacker <input> <output.epak> [options]
  --name <package>       package name in the manifest (default: the input's stem)
  --version <n>          package version (default 1)
  --depend <name>=<n>    a declared dependency, repeatable
  --level <n>            Zstd level (default: the maximum, ZSTD_maxCLevel())
  --chunk-size <bytes>   uncompressed bytes per chunk (default 65536)
  --mtime <seconds>      modTime stored per entry (default 0: a deterministic pack)
  --password <text>      encrypt (major 2); key = PBKDF2-HMAC-SHA256, 100000 rounds, header salt
  --key <64 hex>         encrypt (major 2) with a 256-bit key given directly
  --verify               re-open the archive and check every file's fnv1a64
```

Two packs of the same tree produce the same bytes on one tool build: entries are sorted by path,
`modTime` defaults to 0, and the compression level is fixed. Files with identical bytes share
their chunks (the report counts them as `duplicate file(s) shared`). `--password`/`--key` produce
a major-2 archive - every chunk and the TOC sealed with ChaCha20-Poly1305, the manifest left clear
- and `--verify` takes the same option to open it again. `AssetPacker` reports the file and chunk
counts and the uncompressed/on-disk sizes.

## TODOs and known gaps

- [ ] No incremental or patch archive: an `.epak` is written once from its inputs. A game that wants
      delta packages would extend `PackageArchiveWriter`, not a second container.
- [ ] `--password` is a key derivation, not a memory-hard one: a weak password on a shipped archive
      is only as strong as 100000 PBKDF2 rounds make it (see `ASSET_STREAMING.md` §4 on what
      encryption here is and is not).
- [ ] No CLI flags for `EuphPackageVariant` (`variant.*` manifest metadata) yet; variant resolution
      already lives in `Lib/Euphemy/Io/EuphPackageVariant.{hpp,cpp}`.

## References

- [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) — packaging stage (§1).
- [`docs/ASSET_STREAMING.md`](../../docs/ASSET_STREAMING.md) — `.epak` container and encryption (§4).
- [`Lib/Euphemy/Io/EuphPackageVariant.hpp`](../../Lib/Euphemy/Io/EuphPackageVariant.hpp) —
  platform/graphics/texture variant resolution.
- [`Lib/Euphemy/Io/EuphPackageArchivePhysFs.hpp`](../../Lib/Euphemy/Io/EuphPackageArchivePhysFs.hpp) —
  runtime PhysFS mounting.
