#ifndef LTESCENERESOURCE_HPP
#define LTESCENERESOURCE_HPP
/**
 * @file LteSceneResource.hpp
 * @brief Shared CPU-side mesh and material resources referenced by scene nodes.
 *
 * @section lte_scene_resource_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | mesh geometry and submeshes | `Gfx::MeshData` (`GFX/LteMeshData.hpp`) | a second mesh container |
 * | material description/state | `Material::MaterialDescription` (`Material/LteMaterialModel.hpp`) | a second material model |
 * | GPU upload/cache | `Gfx::UploadedMesh` / `ResourceFactory` in `LteSceneRender` | a scene-owned GPU cache |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <memory>
#include <string>
#include <cstdint>

namespace Lotte {
namespace Scene {

/** @brief Shared mesh payload; the render cache owns the uploaded GPU buffers. */
struct SceneMeshResource {
	std::string name;
	std::shared_ptr<const Gfx::MeshData> mesh;
	std::uint64_t revision = 1;

	[[nodiscard]] bool isValid() const noexcept
	{
		return mesh && mesh->vertexCount() > 0u && mesh->indexCount() > 0u;
	}
};

/** @brief Shared material payload; textures are resolved by the render cache. */
struct SceneMaterial {
	std::string name;
	std::shared_ptr<const Material::MaterialDescription> description;
	std::uint64_t revision = 1;

	[[nodiscard]] bool isValid() const noexcept
	{
		return description != nullptr;
	}
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENERESOURCE_HPP
