#ifndef EUPHPACKAGEARCHIVEPHYSFS_HPP
#define EUPHPACKAGEARCHIVEPHYSFS_HPP
/**
 * @file EuphPackageArchivePhysFs.hpp
 * @brief Mounts `.epak` containers as PhysicsFS archives (`PHYSFS_registerArchiver`).
 *
 * The glue between [`EuphPackageArchive.hpp`](EuphPackageArchive.hpp) and PhysicsFS: a
 * read-only `PHYSFS_Archiver` whose `openArchive` opens the container index, whose `openRead`
 * hands out a `PHYSFS_Io` over `PackageArchiveEntryDevice` (one duplicated `PHYSFS_Io` per file
 * handle, so two threads read two files without sharing a cursor), and whose `enumerate` and
 * `stat` answer from the in-memory TOC. `openWrite`, `openAppend`, `remove` and `mkdir` fail
 * with `PHYSFS_ERR_READ_ONLY` (PhysicsFS requires the pointers to exist): an `.epak` is the
 * output of `Tools/AssetPacker`, never of the game.
 *
 * The bounded `Device` slice the manifest is parsed through is this file's one adapter: Elvavena
 * cannot include `physfs.h` (`docs/REUSE.md` §3, layering), so it lives here.
 *
 * @section euph_package_archive_physfs_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the container index, entry device and chunk decode | `EuphPackageArchive.hpp` | a second reader |
 * | the archive's byte access | `PHYSFS_Io` (`seek`/`read`/`duplicate`/`destroy`) | a second archive cursor |
 * | module mounting and override priority | PhysicsFS (`PhysFS::System::mount`) | a VFS |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <array>
#include <cstddef>
#include <functional>
#include <string>

namespace Euph {
namespace Io {

/**
 * @brief Supplies the 256-bit key for an encrypted `.epak`; called once per mount.
 *
 * `PHYSFS_Archiver` has no `userdata` parameter (`docs/ASSET_STREAMING.md` §4), so the key
 * cannot be passed into `mount()`: the game installs this callback instead. It receives the
 * archive's name as PhysicsFS knows it (the path it was mounted from) and fills @p key.
 * @param archiveName Path or name the archive is being mounted from.
 * @param key Receives @ref PackageArchiveKeyBytes bytes; the callback returns false to refuse.
 * @return True when @p key holds a usable key.
 */
using PackageArchiveKeyProvider
	= std::function<bool(const std::string& archiveName,
			std::array<std::byte, PackageArchiveKeyBytes>& key)>;

/**
 * @brief Registers the `epak` archiver with PhysicsFS.
 * @return False when PhysicsFS refuses it (the system is not initialised, or it is registered already).
 * @note Call once after the PhysicsFS system is initialised; `PHYSFS_mount("x.epak", ...)` then works.
 */
[[nodiscard]] MH_EUPH_API bool registerPackageArchiveArchiver();
/**
 * @brief Removes the `epak` archiver again.
 * @return False when PhysicsFS reports a failure.
 */
[[nodiscard]] MH_EUPH_API bool unregisterPackageArchiveArchiver();
/**
 * @brief Installs the key provider the archiver calls for an encrypted archive.
 * @param provider Callback; an empty function clears it, so encrypted archives fail to mount.
 * @note Without a provider an encrypted archive fails with `PHYSFS_ERR_BAD_PASSWORD`; a provider
 *       that refuses, or returns a wrong key, fails the same way.
 */
[[nodiscard]] MH_EUPH_API bool setPackageArchiveKeyProvider(PackageArchiveKeyProvider provider);

} // namespace Io
} // namespace Euph
#endif // EUPHPACKAGEARCHIVEPHYSFS_HPP
