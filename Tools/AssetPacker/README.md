\page mod_assetpacker AssetPacker

# AssetPacker

*The offline packer that turns a directory, a `.zip` or a `.tar` into one `.epak` archive*

**Status: Implemented.**

`Tools/AssetPacker` is the packaging stage of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md)
§1 and the packer half of [`docs/ASSET_STREAMING.md`](../../docs/ASSET_STREAMING.md) §4: it reads
whatever a modder already has (a folder, or its zip/tar export) and writes the engine's package
container through `Euph::Io::PackageArchiveWriter`. The container's manifest is an ordinary
`Elv::Io::VersionedArchive` stream - package name, version, dependencies - so the game reads it
with the existing `VersionedArchiveReader` and orders mounts with `Elv::Io::PackageResolver`.
Runtime mounting is `Euph::Io::registerPackageArchiveArchiver()` (`EuphPackageArchivePhysFs.hpp`).

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `AssetPacker.pro` (`console`, no Qt) |
| Links | Euphemy (`EuphPackageArchive.cpp`, hence libzstd), Elvavena (`VersionedArchive`, `ElvChecksum`), zlib for zip deflate |
| Consumer hook | `Project.pro` subdir `AssetPacker`, `depends = Euphemy` - a tool, never in `libLotte` |
| Status | build-time only: the engine ships the reader and the archiver, not the packer |

## Implemented

| File | What it holds |
|---|---|
| `main.cpp` | The command line: options, manifest construction, `PackageArchiveWriter` loop, the report, `--verify` |
| `InputSources.hpp` / `.cpp` | Reading the inputs: recursive directory walk, zip (central directory, stored + deflate, zip64 refused), tar (ustar prefix, GNU long names, PAX `path=`); paths normalised and sorted, duplicates refused |

```sh
AssetPacker <input> <output.epak> [options]
  --name <package>       package name in the manifest (default: the input's stem)
  --version <n>          package version (default 1)
  --depend <name>=<n>    a declared dependency, repeatable
  --level <n>            Zstd level (default: the maximum, ZSTD_maxCLevel())
  --chunk-size <bytes>   uncompressed bytes per chunk (default 65536)
  --mtime <seconds>      modTime stored per entry (default 0: a deterministic pack)
  --verify               re-open the archive and check every file's fnv1a64
```

Two packs of the same tree produce the same bytes on one tool build: entries are sorted by path,
`modTime` defaults to 0, and the compression level is fixed. `AssetPacker` reports the file and
chunk counts and the uncompressed/on-disk sizes; `--verify` reads the archive back through the
runtime reader and compares each entry's hash.

## TODOs and known gaps

- [ ] Zip64 inputs (an archive over 4 GiB, or one with more than 65535 entries) are refused with a
      sentence rather than read.
- [ ] No incremental or patch archive: an `.epak` is written once from its inputs. A game that wants
      delta packages would extend `PackageArchiveWriter`, not a second container.
- [ ] `.tar.gz`/`.tar.zst` are not decompressed; the input is a plain `.tar`.
- [ ] Encryption is not in the container at all (see [`ASSET_STREAMING.md`](../../docs/ASSET_STREAMING.md)
      §4); a game that wants spoiler protection would need the container's next major version.
