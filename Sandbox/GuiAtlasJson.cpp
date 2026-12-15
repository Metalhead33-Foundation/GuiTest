#include "GuiAtlasJson.hpp"
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/EuphFile.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <set>
#include <stdexcept>
#include <utility>

namespace Sandbox {

namespace {

using nlohmann::json;

bool readRect(const json& value, std::uint32_t& x, std::uint32_t& y, std::uint32_t& width,
		std::uint32_t& height)
{
	if (!value.is_array() || value.size() != 4) return false;
	if (!value[0].is_number_integer() || !value[1].is_number_integer()
		|| !value[2].is_number_integer() || !value[3].is_number_integer()) {
		return false;
	}
	if (value[0].get<std::int64_t>() < 0 || value[1].get<std::int64_t>() < 0
		|| value[2].get<std::int64_t>() < 0 || value[3].get<std::int64_t>() < 0) return false;
	x = value[0].get<std::uint32_t>();
	y = value[1].get<std::uint32_t>();
	width = value[2].get<std::uint32_t>();
	height = value[3].get<std::uint32_t>();
	return true;
}

bool readSlice(const json& value, Lotte::Procedural::GuiAtlasSlice& slice)
{
	if (!value.is_array() || value.size() != 4) return false;
	std::int64_t values[4] = {};
	for (std::size_t index = 0; index < 4; ++index) {
		if (!value[index].is_number_integer()) return false;
		values[index] = value[index].get<std::int64_t>();
		if (values[index] < 0) return false;
	}
	slice.left = static_cast<std::uint32_t>(values[0]);
	slice.top = static_cast<std::uint32_t>(values[1]);
	slice.right = static_cast<std::uint32_t>(values[2]);
	slice.bottom = static_cast<std::uint32_t>(values[3]);
	return true;
}

} // namespace

std::string guiAtlasManifestJson(const Lotte::Procedural::GuiAtlas& atlas,
		const Lotte::Gui::ThemeAtlasDefinition& definition,
		std::vector<std::string>* problems, const Lotte::Gui::GuiThemeRecipe* recipe)
{
	if (problems != nullptr) {
		const std::vector<std::string> validation = Lotte::Procedural::validateGuiAtlas(atlas);
		problems->insert(problems->end(), validation.begin(), validation.end());
	}
	const Euph::Media::Image::ImageDimensions dimensions = atlas.image.getDimensions();
	json document;
	document["format"] = "lotte.gui-atlas";
	document["version"] = 1;
	document["alias"] = definition.alias;
	document["width"] = dimensions.width;
	document["height"] = dimensions.height;
	if (definition.source == Lotte::Gui::ThemeAtlasSource::Procedural) {
		document["recipe"] = Lotte::Gui::themeAtlasRecipeName(definition.recipe);
		document["seed"] = definition.proceduralSeed;
		document["scale"] = definition.proceduralScalePercent;
	}
	if (!definition.css.empty()) document["css"] = definition.css;
	std::set<Lotte::Procedural::GuiAtlasPart> usedParts;
	if (recipe != nullptr) {
		for (std::size_t index = 0; index < recipe->elements.size(); ++index) {
			const auto& element = recipe->elements[index];
			if (!element.has_value()) continue;
			for (const Lotte::Gui::GuiRecipeVariant& variant : element->variants) {
				Lotte::Procedural::GuiAtlasPart part = Lotte::Procedural::GuiAtlasPart::Panel;
				std::string problem;
				if (!Lotte::Gui::resolveGuiRecipe(variant, part, &problem)) {
					if (problems != nullptr) problems->push_back("theme recipe '"
						+ std::string(Lotte::Gui::themeElementName(static_cast<Lotte::Gui::ThemeElement>(index)))
						+ "': " + problem);
					continue;
				}
				usedParts.insert(part);
				if (atlas.find(part) == nullptr && problems != nullptr) {
					problems->push_back("gui atlas: recipe needs part '"
						+ std::string(Lotte::Procedural::guiAtlasPartName(part)) + "' which was not generated");
				}
			}
		}
	}
	json parts = json::array();
	for (const Lotte::Procedural::GuiAtlasRect& rectangle : atlas.parts) {
		json entry;
		entry["part"] = Lotte::Procedural::guiAtlasPartName(rectangle.part);
		entry["rect"] = json::array({ rectangle.x, rectangle.y, rectangle.width,
			rectangle.height });
		if (!rectangle.slice.isEmpty()) {
			entry["slice"] = json::array({ rectangle.slice.left, rectangle.slice.top,
				rectangle.slice.right, rectangle.slice.bottom });
		}
		const bool exportOnly = recipe != nullptr ? usedParts.count(rectangle.part) == 0 : rectangle.exportOnly;
		if (exportOnly) entry["exportOnly"] = true;
		if (rectangle.flipHorizontal || rectangle.flipVertical) {
			entry["flip"] = rectangle.flipHorizontal && rectangle.flipVertical ? "both"
				: (rectangle.flipHorizontal ? "horizontal" : "vertical");
		}
		if (rectangle.tileHorizontal || rectangle.tileVertical) {
			entry["tile"] = rectangle.tileHorizontal && rectangle.tileVertical ? "both"
				: (rectangle.tileHorizontal ? "horizontal" : "vertical");
		}
		if (rectangle.sliceMirrorHorizontal || rectangle.sliceMirrorVertical) {
			entry["sliceMirror"] = rectangle.sliceMirrorHorizontal && rectangle.sliceMirrorVertical ? "both"
				: (rectangle.sliceMirrorHorizontal ? "horizontal" : "vertical");
		}
		parts.push_back(std::move(entry));
	}
	document["parts"] = std::move(parts);
	return document.dump(2) + "\n";
}

GuiAtlasManifestParseResult parseGuiAtlasManifest(std::string_view source)
{
	GuiAtlasManifestParseResult result;
	json document;
	try {
		document = json::parse(source.begin(), source.end());
	} catch (const std::exception& error) {
		result.problems.push_back(std::string("gui atlas manifest: invalid JSON: ") + error.what());
		return result;
	}
	if (!document.is_object()) {
		result.problems.push_back("gui atlas manifest: the document is not an object");
		return result;
	}
	bool fatal = false;
	if (!document.contains("format") || !document["format"].is_string()
		|| document["format"].get<std::string>() != "lotte.gui-atlas") {
		result.problems.push_back("gui atlas manifest: expected \"format\": \"lotte.gui-atlas\"");
		fatal = true;
	}
	if (!document.contains("version") || !document["version"].is_number_integer()) {
		result.problems.push_back("gui atlas manifest: missing integer \"version\"");
		fatal = true;
	} else if (document["version"].get<std::int64_t>() != 1) {
		result.problems.push_back("gui atlas manifest: unsupported version " +
			document["version"].dump());
		fatal = true;
	}
	if (document.contains("alias") && document["alias"].is_string()) {
		result.alias = document["alias"].get<std::string>();
	}
	if (document.contains("recipe") && document["recipe"].is_string()) {
		result.recipe = document["recipe"].get<std::string>();
	}
	if (document.contains("css") && document["css"].is_string()) {
		result.css = document["css"].get<std::string>();
	}
	if (document.contains("seed") && document["seed"].is_number_integer()) {
		result.seed = document["seed"].get<std::uint32_t>();
	}
	if (document.contains("scale") && document["scale"].is_number_integer()) {
		result.scale = document["scale"].get<std::uint32_t>();
	}
	if (document.contains("width")) {
		if (!document["width"].is_number_integer()
			|| document["width"].get<std::int64_t>() <= 0) {
			result.problems.push_back("gui atlas manifest: \"width\" must be positive");
			fatal = true;
		} else {
			result.width = document["width"].get<std::uint32_t>();
		}
	}
	if (document.contains("height")) {
		if (!document["height"].is_number_integer()
			|| document["height"].get<std::int64_t>() <= 0) {
			result.problems.push_back("gui atlas manifest: \"height\" must be positive");
			fatal = true;
		} else {
			result.height = document["height"].get<std::uint32_t>();
		}
	}
	if (!document.contains("parts") || !document["parts"].is_array()) {
		result.problems.push_back("gui atlas manifest: missing \"parts\" array");
		result.ok = false;
		return result;
	}
	std::vector<Lotte::Procedural::GuiAtlasPart> seen;
	for (const json& entry : document["parts"]) {
		if (!entry.is_object() || !entry.contains("part") || !entry["part"].is_string()
			|| !entry.contains("rect")) {
			result.problems.push_back("gui atlas manifest: a part entry needs \"part\" and \"rect\"");
			fatal = true;
			continue;
		}
		const std::string partName = entry["part"].get<std::string>();
		Lotte::Procedural::GuiAtlasPart part = Lotte::Procedural::GuiAtlasPart::Count;
		if (!Lotte::Procedural::parseGuiAtlasPart(partName, part)) {
			// Future-compatible: keep loading known parts, surface the unknown name for tools.
			result.problems.push_back("gui atlas manifest: unknown part '" + partName
				+ "' (ignored)");
			continue;
		}
		Lotte::Procedural::GuiAtlasRect rect;
		if (!readRect(entry["rect"], rect.x, rect.y, rect.width, rect.height)
			|| rect.width == 0 || rect.height == 0) {
			result.problems.push_back("gui atlas manifest: part '" + partName
				+ "' has an invalid rectangle");
			fatal = true;
			continue;
		}
		if (result.width != 0 && result.height != 0) {
			if (rect.x > result.width || rect.y > result.height
				|| rect.width > result.width - rect.x
				|| rect.height > result.height - rect.y) {
				result.problems.push_back("gui atlas manifest: part '" + partName
					+ "' lies outside the image");
				fatal = true;
				continue;
			}
		}
		if (entry.contains("slice")) {
			if (!readSlice(entry["slice"], rect.slice)) {
				result.problems.push_back("gui atlas manifest: part '" + partName
					+ "' has an invalid slice");
				fatal = true;
				continue;
			}
			if (!rect.slice.fits(rect.width, rect.height)) {
				result.problems.push_back("gui atlas manifest: part '" + partName
					+ "' has nine-slice bands larger than its rectangle");
				fatal = true;
				continue;
			}
		}
		if (entry.contains("exportOnly")) rect.exportOnly = entry["exportOnly"].is_boolean() && entry["exportOnly"].get<bool>();
		if (entry.contains("flip") && entry["flip"].is_string()) {
			const std::string flip = entry["flip"].get<std::string>();
			if (flip == "horizontal" || flip == "both") rect.flipHorizontal = true;
			if (flip == "vertical" || flip == "both") rect.flipVertical = true;
		}
		if (entry.contains("tile") && entry["tile"].is_string()) {
			const std::string tile = entry["tile"].get<std::string>();
			if (tile == "horizontal" || tile == "both") rect.tileHorizontal = true;
			if (tile == "vertical" || tile == "both") rect.tileVertical = true;
		}
		if (entry.contains("sliceMirror") && entry["sliceMirror"].is_string()) {
			const std::string mirror = entry["sliceMirror"].get<std::string>();
			if (mirror == "horizontal" || mirror == "both") rect.sliceMirrorHorizontal = true;
			if (mirror == "vertical" || mirror == "both") rect.sliceMirrorVertical = true;
		}
		if (std::find(seen.begin(), seen.end(), part) != seen.end()) {
			result.problems.push_back("gui atlas manifest: duplicate part '" + partName + "'");
			fatal = true;
			continue;
		}
		seen.push_back(part);
		rect.part = part;
		result.parts.push_back(rect);
	}
	result.ok = !fatal;
	return result;
}

bool writeGuiAtlasManifestFile(const std::string& hostPath, const std::string& jsonText,
		std::string& error)
{
	Euph::Io::File file(hostPath.c_str(), Elv::Io::Mode::WRITE);
	if (!file.isValid()) {
		error = "could not open '" + hostPath + "' for writing";
		return false;
	}
	if (file.write(jsonText.data(), 1, jsonText.size()) != jsonText.size()) {
		error = "short write to '" + hostPath + "'";
		return false;
	}
	if (!file.flush()) {
		error = "could not flush '" + hostPath + "'";
		return false;
	}
	return true;
}

std::string guiAtlasSidecarManifestPath(std::string_view imagePath)
{
	std::string path(imagePath);
	const std::size_t slash = path.find_last_of("/\\");
	const std::size_t dot = path.find_last_of('.');
	if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
		path.resize(dot);
	}
	path += ".json";
	return path;
}

bool readVirtualTextQuiet(Elv::Io::System& io, const std::string& path, std::string& text)
{
	try {
		Elv::Io::uDevice device = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!device || !device->isValid()) return false;
		text = device->readAllAsString<char>();
		return !text.empty();
	} catch (const std::exception&) {
		return false;
	}
}

LoadedGuiAtlas loadGuiAtlasFiles(Elv::Io::System& io, const std::string& imagePath,
		const std::string& manifestPath)
{
	LoadedGuiAtlas result;
	try {
		Elv::Io::uDevice device = io.openUnique(imagePath.c_str(), Elv::Io::Mode::READ);
		if (!device || !device->isValid())
			throw std::runtime_error("the image could not be opened");
		Euph::Media::Image::DecodeTarget decoded;
		Euph::Media::Image::PNG::decode(*device, decoded);
		result.atlas.image = Lotte::Gfx::toRgba8(decoded);
	} catch (const std::exception& error) {
		result.problems.push_back("atlas image '" + imagePath + "': " + error.what());
		return result;
	}
	const Euph::Media::Image::ImageDimensions dimensions = result.atlas.image.getDimensions();
	if (dimensions.width == 0 || dimensions.height == 0) {
		result.problems.push_back("atlas image '" + imagePath + "' has no pixels");
		return result;
	}
	result.ok = true;
	if (manifestPath.empty()) return result;
	std::string manifestText;
	if (!readVirtualTextQuiet(io, manifestPath, manifestText)) {
		result.problems.push_back("atlas manifest '" + manifestPath + "' could not be read");
		return result;
	}
	const GuiAtlasManifestParseResult manifest = parseGuiAtlasManifest(manifestText);
	result.problems.insert(result.problems.end(), manifest.problems.begin(),
		manifest.problems.end());
	if (!manifest.ok) return result;
	if (manifest.width != 0 && manifest.height != 0
		&& (manifest.width != dimensions.width || manifest.height != dimensions.height)) {
		result.problems.push_back("atlas manifest '" + manifestPath
			+ "' dimensions do not match the image");
		return result;
	}
	result.atlas.parts = manifest.parts;
	result.manifestLoaded = true;
	return result;
}

} // namespace Sandbox
