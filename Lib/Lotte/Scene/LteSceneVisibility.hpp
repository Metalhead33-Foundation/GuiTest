#ifndef LTESCENEVISIBILITY_HPP
#define LTESCENEVISIBILITY_HPP
/**
 * @file LteSceneVisibility.hpp
 * @brief Anti-portals and a generic 3D sector-portal visibility graph for `Lotte::Scene`.
 *
 * @section lte_scene_visibility_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | bounding boxes and half-spaces | `Elv::Util::Aabb`, `Elv::Util::Plane` (`ElvBounds.hpp`) | a second box or plane type |
 * | camera frustum planes | `Elv::Util::Frustum` (`ElvFrustum.hpp`) | a second frustum extractor |
 * | occlusion gate seam | `Gfx::OcclusionGate`, `Gfx::OcclusionVerdict` (`GFX/LteOcclusion.hpp`) | a separate gate interface |
 * | scene node identity | `SceneNodeId` (`LteSceneTypes.hpp`) | a parallel entity handle |
 *
 * Unlike `Plugins/Build` and `Plugins/Jkl` (which parse format-specific map files), this header
 * provides the format-agnostic visibility graph and anti-portal volume occluder that any game or
 * level loader can populate and hand straight to `SceneCullSettings`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Convex world-space polygon acting as an analytic occluder ("anti-portal"). */
struct MH_LOTTE_API AntiPortal {
	std::string name;                ///< Optional diagnostic name.
	std::vector<glm::vec3> vertices; ///< Convex world-space polygon corners (at least 3).
	bool doubleSided = true;         ///< When true, occludes from either side of the polygon.
	bool enabled = true;             ///< Disabled anti-portals are ignored during @ref AntiPortalSet::prepare.

	/**
	 * @brief Constructs a rectangular anti-portal quad from a centre, axes and half-extents.
	 * @param centre Quad centre in world space.
	 * @param rightAxis World-space right direction (need not be normalized).
	 * @param upAxis World-space up direction (need not be normalized).
	 * @param halfExtent Half-width along @p rightAxis and half-height along @p upAxis.
	 * @param doubleSided Whether both sides occlude.
	 * @param name Optional label.
	 * @return A four-corner convex anti-portal polygon.
	 */
	[[nodiscard]] static AntiPortal fromQuad(const glm::vec3& centre, const glm::vec3& rightAxis,
			const glm::vec3& upAxis, glm::vec2 halfExtent, bool doubleSided = true,
			std::string name = {});

	/**
	 * @brief Axis-aligned world bounds enclosing all vertices.
	 * @return The enclosing `Aabb`, or an empty box when @ref vertices is empty.
	 */
	[[nodiscard]] Elv::Util::Aabb bounds() const noexcept;
};

/** @brief View-dependent occluded shadow frustum built from one @ref AntiPortal. */
struct MH_LOTTE_API AntiPortalVolume {
	/// @brief Inward-pointing half-spaces: near cap plane followed by edge planes from the eye.
	std::vector<Elv::Util::Plane> planes;

	/// @brief True when the volume holds a near cap plus at least three edge planes.
	[[nodiscard]] bool isValid() const noexcept { return planes.size() >= 4u; }

	/**
	 * @brief Conservatively tests whether every corner of @p box lies inside the occluded region.
	 * @param box World-space bounding box.
	 * @return True only when all eight corners lie on the positive side of every plane.
	 */
	[[nodiscard]] bool occludes(const Elv::Util::Aabb& box) const noexcept;
};

/** @brief Collection of world-space anti-portals prepared per camera eye position. */
class MH_LOTTE_API AntiPortalSet {
public:
	/**
	 * @brief Appends an anti-portal to the set.
	 * @param portal Anti-portal polygon to store.
	 * @return Index of the newly added entry.
	 */
	std::size_t add(AntiPortal portal);
	/// @brief Removes all anti-portals and prepared shadow volumes.
	void clear() noexcept;
	/**
	 * @brief Enables or disables an existing anti-portal.
	 * @param index Entry index returned by @ref add.
	 * @param enabled New enabled flag.
	 */
	void setEnabled(std::size_t index, bool enabled) noexcept;
	/// @brief Total number of stored anti-portals.
	[[nodiscard]] std::size_t count() const noexcept { return portals_.size(); }
	/// @brief Number of valid shadow volumes prepared by the last @ref prepare call.
	[[nodiscard]] std::size_t activeVolumeCount() const noexcept { return volumes_.size(); }
	/**
	 * @brief Builds shadow frustum volumes behind every enabled anti-portal for @p eye.
	 * @param eye World-space camera eye position.
	 */
	void prepare(const glm::vec3& eye);
	/**
	 * @brief Reports whether any active anti-portal shadow volume completely encloses @p box.
	 * @param box World-space bounding box.
	 * @return True when @p box is proven hidden behind at least one anti-portal.
	 */
	[[nodiscard]] bool isOccluded(const Elv::Util::Aabb& box) const noexcept;

private:
	std::vector<AntiPortal> portals_;
	std::vector<AntiPortalVolume> volumes_;
};

/** @brief Adapts a prepared @ref AntiPortalSet to the `Gfx::OcclusionGate` seam. */
class MH_LOTTE_API AntiPortalGate final : public Gfx::OcclusionGate {
public:
	/**
	 * @brief Binds a non-owning @ref AntiPortalSet.
	 * @param set Prepared anti-portal set; may be null (reports `Unknown`).
	 */
	explicit AntiPortalGate(const AntiPortalSet* set = nullptr) noexcept;
	/**
	 * @brief Reports whether the bound set exists and has active shadow volumes.
	 * @return True when @ref test can classify boxes.
	 */
	[[nodiscard]] bool isReady() const noexcept override;
	/**
	 * @brief Tests a world-space box against the bound anti-portal volumes.
	 * @param bounds Candidate bounding box.
	 * @return `Occluded` if hidden, `Visible` otherwise, or `Unknown` when not ready.
	 */
	[[nodiscard]] Gfx::OcclusionVerdict test(const Elv::Util::Aabb& bounds) const override;

private:
	const AntiPortalSet* set_ = nullptr;
};

/// @brief Stable sector identifier inside a @ref SectorPortalGraph.
using SectorId = std::uint32_t;
/// @brief Sentinel representing no valid sector.
inline constexpr SectorId InvalidSectorId = ~SectorId { 0u };

/** @brief One directed convex doorway linking a @ref Sector to a neighbour sector. */
struct SectorPortal {
	SectorId targetSector = InvalidSectorId; ///< Destination sector reached through this portal.
	std::vector<glm::vec3> vertices;         ///< Convex world-space polygon corners (at least 3).
	glm::vec3 normal { 0.0f };               ///< Outward unit normal (computed if left zero).
	glm::vec3 centre { 0.0f };               ///< Polygon centroid (computed when registered).
	Elv::Util::Aabb bounds {};               ///< Enclosing world-space box (computed when registered).
	bool open = true;                        ///< Closed portals block traversal (e.g. shut doors).
	bool doubleSided = true;                 ///< When false, portals facing away from the eye are skipped.
};

/** @brief One convex/boxed cell in a @ref SectorPortalGraph. */
struct Sector {
	std::string name;                  ///< Optional diagnostic name.
	Elv::Util::Aabb bounds {};         ///< World-space bounds enclosing the sector.
	std::vector<SectorPortal> portals; ///< Outgoing portals to neighbour sectors.
	std::vector<SceneNodeId> nodes;    ///< Scene node ids assigned to this sector.
};

/** @brief Tightened inward-pointing clip-plane volume through which a sector was seen. */
struct SectorClipVolume {
	/// @brief Inward-pointing planes (camera near/far plus clipped portal edge planes).
	std::vector<Elv::Util::Plane> planes;
};

/** @brief Per-frame visibility answer produced by @ref SectorPortalGraph::cull. */
struct MH_LOTTE_API SectorVisibilityResult {
	SectorId eyeSector = InvalidSectorId;                    ///< Starting sector containing the eye.
	std::vector<SectorId> visibleSectors;                    ///< Unique reached sector ids.
	std::vector<std::uint8_t> sectorVisible;                 ///< Per-sector visibility bitset.
	std::vector<std::vector<SectorClipVolume>> sectorVolumes; ///< Per-sector active clip volumes.
	std::unordered_map<SceneNodeId, std::vector<SectorId>> nodeAssignments; ///< Copy of assigned nodes.
	std::uint32_t traversedPortals = 0u;                     ///< Portal transitions accepted.

	/**
	 * @brief Reports whether @p sector was reached by the portal traversal.
	 * @param sector Sector identifier.
	 * @return True if @p sector is visible.
	 */
	[[nodiscard]] bool isSectorVisible(SectorId sector) const noexcept;
	/**
	 * @brief Reports whether @p box intersects any clip volume that reached @p sector.
	 * @param sector Sector identifier.
	 * @param box World-space bounding box.
	 * @return True if @p box is visible through at least one portal path into @p sector.
	 */
	[[nodiscard]] bool boxVisibleInSector(SectorId sector, const Elv::Util::Aabb& box) const noexcept;
	/**
	 * @brief Reports whether @p node is visible according to the sector assignments and clip volumes.
	 * @param node Scene node identifier.
	 * @param bounds Optional world bounds of @p node (empty skips the box-vs-volume test).
	 * @return True when @p node is unassigned (conservative) or visible in at least one assigned sector.
	 */
	[[nodiscard]] bool isNodeVisible(SceneNodeId node, const Elv::Util::Aabb& bounds = {}) const noexcept;
};

/** @brief Generic format-agnostic 3D sector-portal visibility graph. */
class MH_LOTTE_API SectorPortalGraph {
public:
	/**
	 * @brief Adds a new sector enclosing @p bounds.
	 * @param bounds World-space sector bounding box.
	 * @param name Optional label.
	 * @return Assigned @ref SectorId.
	 */
	SectorId addSector(const Elv::Util::Aabb& bounds, std::string name = {});
	/**
	 * @brief Adds a directed outgoing portal on @p fromSector.
	 * @param fromSector Source sector id.
	 * @param portal Portal description (centroid, bounds and zero normal are computed).
	 * @return True when the portal was accepted.
	 */
	bool addPortal(SectorId fromSector, SectorPortal portal);
	/**
	 * @brief Adds paired opposing portals connecting @p sectorA and @p sectorB.
	 * @param sectorA First sector id.
	 * @param sectorB Second sector id.
	 * @param polygon Shared convex doorway polygon in world space (at least 3 points).
	 * @param open Initial open state for both directions.
	 * @return True when both portals were added.
	 */
	bool addBidirectionalPortal(SectorId sectorA, SectorId sectorB,
			std::span<const glm::vec3> polygon, bool open = true);
	/**
	 * @brief Opens or closes one outgoing portal.
	 * @param sector Sector owning the portal.
	 * @param portalIndex Index into that sector's @ref Sector::portals list.
	 * @param open True to allow traversal, false to block it.
	 */
	void setPortalOpen(SectorId sector, std::size_t portalIndex, bool open) noexcept;
	/**
	 * @brief Associates a scene node with @p sector (a node may span multiple sectors).
	 * @param sector Sector id.
	 * @param node Scene node id.
	 */
	void assignNode(SectorId sector, SceneNodeId node);
	/**
	 * @brief Removes @p node from every sector assignment.
	 * @param node Scene node id.
	 */
	void removeNode(SceneNodeId node);
	/// @brief Removes all node assignments while keeping sectors and portals intact.
	void clearNodes() noexcept;
	/// @brief Clears all sectors, portals and node assignments.
	void clear() noexcept;
	/// @brief Number of sectors in the graph.
	[[nodiscard]] std::size_t sectorCount() const noexcept { return sectors_.size(); }
	/**
	 * @brief Returns read-only access to one sector.
	 * @param id Sector id.
	 * @return Pointer to the sector, or null when @p id is out of range.
	 */
	[[nodiscard]] const Sector* sector(SectorId id) const noexcept;
	/**
	 * @brief Finds the tightest-volume sector whose bounds contain @p point.
	 * @param point World-space query point.
	 * @return Matching @ref SectorId, or @ref InvalidSectorId when outside every sector.
	 */
	[[nodiscard]] SectorId sectorAt(const glm::vec3& point) const noexcept;
	/**
	 * @brief Traverses outgoing portals from the eye's sector, tightening clip planes per doorway.
	 * @param frustum Camera view frustum.
	 * @param eye World-space eye position.
	 * @param maxDepth Maximum portal recursion depth.
	 * @param antiPortals Optional prepared anti-portal set that can block portals.
	 * @return Self-contained visibility result usable with `SceneCullSettings::sectorVisibility`.
	 */
	[[nodiscard]] SectorVisibilityResult cull(const Elv::Util::Frustum& frustum,
			const glm::vec3& eye, std::uint32_t maxDepth = 16u,
			const AntiPortalSet* antiPortals = nullptr) const;

private:
	std::vector<Sector> sectors_;
	std::unordered_map<SceneNodeId, std::vector<SectorId>> nodeAssignments_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEVISIBILITY_HPP
