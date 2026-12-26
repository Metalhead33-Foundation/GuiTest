#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>

namespace Lotte {
namespace Gfx {

std::optional<LodMeshChain> loadLodMeshChain(const LodChain& chain,
		std::span<Elv::Io::Device* const> devices, std::string* errorOut)
{
	const auto fail = [errorOut](const std::string& reason) -> std::optional<LodMeshChain> {
		if (errorOut)
			*errorOut = reason;
		return std::nullopt;
	};
	if (devices.empty())
		return fail("loadLodMeshChain: no LOD mesh devices supplied");

	LodMeshChain result(chain);
	for (std::size_t i = 0; i < devices.size(); ++i) {
		Elv::Io::Device* device = devices[i];
		if (!device || !device->isValid())
			return fail("loadLodMeshChain: device at LOD " + std::to_string(i) + " is invalid");
		MeshReadResult read = readMesh(*device);
		if (!read.ok() || !read.mesh.has_value()) {
			return fail("loadLodMeshChain: failed to read LOD " + std::to_string(i) + ": "
				+ read.message);
		}
		result.addLevel(std::move(*read.mesh));
	}
	return result;
}

} // namespace Gfx
} // namespace Lotte
