#include <Lotte/Asset/LteVisemeMap.hpp>

namespace Lotte {
namespace Asset {

const VisemeBinding* VisemeMap::find(std::string_view viseme) const noexcept
{
	for (const VisemeBinding& binding : visemes) {
		if (binding.viseme == viseme)
			return &binding;
	}
	return nullptr;
}

bool parseVisemeMap(std::istream& input, VisemeMap& output,
					std::vector<Lotte::Material::ScriptDiagnostic>* diagnostics)
{
	(void)input;
	(void)output;
	//! TODO: read the text (docs/ASSET_PIPELINE.md §2.4). Until then the map is a draft whose
	//! shape is in the header, and saying so is the honest answer - a silent empty map would make
	//! a face that never moves look like a face whose map was read.
	if (diagnostics != nullptr) {
		Lotte::Material::ScriptDiagnostic diagnostic;
		diagnostic.line = 0;
		diagnostic.message = "the .lvmap reader is not written yet (docs/ASSET_PIPELINE.md §2.4)";
		diagnostics->push_back(std::move(diagnostic));
	}
	return false;
}

bool writeVisemeMap(std::ostream& output, const VisemeMap& map)
{
	(void)output;
	(void)map;
	//! TODO: write `face` and one `viseme { ... }` block per binding (the draft layout in the
	//! header). Not written yet; nothing is emitted and the caller is told so.
	return false;
}

} // namespace Asset
} // namespace Lotte
