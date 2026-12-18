#include "IconSetJson.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>

namespace Sandbox {

namespace {

using nlohmann::json;
using namespace Lotte::Procedural;

std::string lower(std::string_view value)
{
	std::string result(value);
	std::transform(result.begin(), result.end(), result.begin(),
		       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return result;
}

bool readIconStyle(std::string_view name, IconStyle& style)
{
	const std::string key = lower(name);
	if (key == "flat") style = IconStyle::Flat;
	else if (key == "mini") style = IconStyle::Mini;
	else if (key == "compact") style = IconStyle::Compact;
	else if (key == "glyph") style = IconStyle::Glyph;
	else if (key == "cube") style = IconStyle::Cube;
	else return false;
	return true;
}

const char* iconStyleName(IconStyle style)
{
	switch (style) {
	case IconStyle::Flat: return "flat";
	case IconStyle::Mini: return "mini";
	case IconStyle::Compact: return "compact";
	case IconStyle::Glyph: return "glyph";
	case IconStyle::Cube: return "cube";
	}
	return "flat";
}

IconLayerRole readRole(std::string_view name)
{
	const std::string key = lower(name);
	if (key == "plate") return IconLayerRole::Plate;
	if (key == "accent") return IconLayerRole::Accent;
	if (key == "overlay") return IconLayerRole::Overlay;
	if (key == "detail") return IconLayerRole::Detail;
	if (key == "cut") return IconLayerRole::Cut;
	return IconLayerRole::Glyph;
}

IconFillMode readFill(std::string_view name)
{
	const std::string key = lower(name);
	if (key == "solid") return IconFillMode::Solid;
	if (key == "radialgradient" || key == "radial") return IconFillMode::RadialGradient;
	if (key == "metallicbevel" || key == "metallic") return IconFillMode::MetallicBevel;
	if (key == "emissivecore" || key == "emissive") return IconFillMode::EmissiveCore;
	if (key == "material") return IconFillMode::Material;
	return IconFillMode::VerticalGradient;
}

IconBlendMode readBlend(std::string_view name)
{
	const std::string key = lower(name);
	if (key == "additive") return IconBlendMode::Additive;
	if (key == "screen") return IconBlendMode::Screen;
	return IconBlendMode::Normal;
}

IconPattern readPattern(std::string_view name)
{
	const std::string key = lower(name);
	IconPattern pattern = IconPattern::None;
	if (key.find("contour") != std::string::npos) pattern = pattern | IconPattern::Contours;
	if (key.find("diagonal") != std::string::npos) pattern = pattern | IconPattern::Diagonals;
	if (key.find("spoke") != std::string::npos) pattern = pattern | IconPattern::Spokes;
	return pattern;
}

bool readVector2(const json& value, glm::fvec2& out)
{
	if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())
		return false;
	out = glm::fvec2(value[0].get<float>(), value[1].get<float>());
	return true;
}

} // namespace

IconSetParseResult parseIconSetJson(std::string_view source)
{
	IconSetParseResult result;
	json document;
	try {
		document = json::parse(source.begin(), source.end());
	} catch (const std::exception& error) {
		result.problems.push_back(std::string("icon set: invalid JSON: ") + error.what());
		return result;
	}
	if (!document.is_object()) {
		result.problems.push_back("icon set: the document is not an object");
		return result;
	}
	bool fatal = false;
	if (!document.contains("format") || !document["format"].is_string()
	    || document["format"].get<std::string>() != "lotte.icon-set") {
		result.problems.push_back("icon set: expected \"format\": \"lotte.icon-set\"");
		fatal = true;
	}
	if (!document.contains("version") || !document["version"].is_number_integer()) {
		result.problems.push_back("icon set: missing integer \"version\"");
		fatal = true;
	} else if (document["version"].get<std::int64_t>() != 1) {
		result.problems.push_back("icon set: unsupported version");
		fatal = true;
	}
	if (document.contains("name") && document["name"].is_string())
		result.manifest.name = document["name"].get<std::string>();
	if (!document.contains("icons") || !document["icons"].is_array()) {
		result.problems.push_back("icon set: \"icons\" must be an array");
		fatal = true;
	}
	if (fatal) return result;
	for (const json& item : document["icons"]) {
		if (!item.is_object()) {
			result.problems.push_back("icon set: icon entry is not an object");
			continue;
		}
		IconSetIcon icon;
		if (item.contains("name") && item["name"].is_string())
			icon.name = item["name"].get<std::string>();
		if (icon.name.empty()) {
			result.problems.push_back("icon set: icon entry has no name");
			continue;
		}
		if (item.contains("reference") && item["reference"].is_string())
			icon.reference = item["reference"].get<std::string>();
		if (item.contains("style") && item["style"].is_string()
		    && !readIconStyle(item["style"].get<std::string>(), icon.style))
			result.problems.push_back("icon set: unknown style on '" + icon.name + "'");
		if (item.contains("size") && item["size"].is_number_integer()
		    && item["size"].get<std::int64_t>() > 0)
			icon.size = item["size"].get<std::uint32_t>();
		if (item.contains("palette") && item["palette"].is_string()) {
			IconPaletteName palette = IconPaletteName::Slate;
			if (parseIconPaletteName(item["palette"].get<std::string>(), palette))
				icon.palette = palette;
			else
				result.problems.push_back("icon set: unknown palette on '" + icon.name + "'");
		}
		if (item.contains("glyph") && item["glyph"].is_string()) {
			IconSetLayer layer;
			layer.glyph = item["glyph"].get<std::string>();
			icon.layers.push_back(std::move(layer));
		}
		if (item.contains("layers") && item["layers"].is_array()) {
			for (const json& layerValue : item["layers"]) {
				if (!layerValue.is_object()) continue;
				IconSetLayer layer;
				if (layerValue.contains("glyph") && layerValue["glyph"].is_string())
					layer.glyph = layerValue["glyph"].get<std::string>();
				if (layerValue.contains("role") && layerValue["role"].is_string())
					layer.role = layerValue["role"].get<std::string>();
				if (layerValue.contains("fill") && layerValue["fill"].is_string())
					layer.fill = layerValue["fill"].get<std::string>();
				if (layerValue.contains("blend") && layerValue["blend"].is_string())
					layer.blend = layerValue["blend"].get<std::string>();
				if (layerValue.contains("pattern") && layerValue["pattern"].is_string())
					layer.pattern = layerValue["pattern"].get<std::string>();
				if (layerValue.contains("offset")) {
					glm::fvec2 offset;
					if (readVector2(layerValue["offset"], offset)) layer.offset = offset;
				}
				if (layerValue.contains("scale") && layerValue["scale"].is_number())
					layer.scale = layerValue["scale"].get<float>();
				if (layerValue.contains("rotation") && layerValue["rotation"].is_number())
					layer.rotation = layerValue["rotation"].get<float>();
				if (layerValue.contains("grow") && layerValue["grow"].is_number())
					layer.grow = layerValue["grow"].get<float>();
				if (layerValue.contains("opacity") && layerValue["opacity"].is_number())
					layer.opacity = layerValue["opacity"].get<float>();
				if (layerValue.contains("flipX") && layerValue["flipX"].is_boolean())
					layer.flipX = layerValue["flipX"].get<bool>();
				if (layerValue.contains("flipY") && layerValue["flipY"].is_boolean())
					layer.flipY = layerValue["flipY"].get<bool>();
				IconGlyph glyph;
				if (parseIconGlyph(layer.glyph, glyph) || layer.glyph == "none"
				    || layer.glyph == "plate_square") {
					icon.layers.push_back(std::move(layer));
				} else {
					result.problems.push_back("icon set: unknown glyph '" + layer.glyph
								  + "' on '" + icon.name + "'");
				}
			}
		}
		result.manifest.icons.push_back(std::move(icon));
	}
	result.ok = true;
	return result;
}

std::string iconSetJson(const IconSetManifest& manifest)
{
	json document;
	document["format"] = "lotte.icon-set";
	document["version"] = 1;
	document["name"] = manifest.name;
	json icons = json::array();
	for (const IconSetIcon& icon : manifest.icons) {
		json entry;
		entry["name"] = icon.name;
		entry["reference"] = icon.reference;
		entry["style"] = iconStyleName(icon.style);
		entry["size"] = icon.size;
		entry["palette"] = iconPaletteName(icon.palette);
		json layers = json::array();
		for (const IconSetLayer& layer : icon.layers) {
			json value;
			value["glyph"] = layer.glyph;
			value["role"] = layer.role;
			value["fill"] = layer.fill;
			value["blend"] = layer.blend;
			value["pattern"] = layer.pattern;
			value["offset"] = json::array({ layer.offset.x, layer.offset.y });
			value["scale"] = layer.scale;
			value["rotation"] = layer.rotation;
			value["grow"] = layer.grow;
			value["opacity"] = layer.opacity;
			value["flipX"] = layer.flipX;
			value["flipY"] = layer.flipY;
			layers.push_back(std::move(value));
		}
		entry["layers"] = std::move(layers);
		icons.push_back(std::move(entry));
	}
	document["icons"] = std::move(icons);
	return document.dump(2) + "\n";
}

std::vector<IconDemoEntry> buildIconSetEntries(const IconSetManifest& manifest,
					       IconPayloads& payloads,
					       const IconCatalogueTheme& theme)
{
	std::vector<IconDemoEntry> entries;
	entries.reserve(manifest.icons.size());
	for (const IconSetIcon& icon : manifest.icons) {
		IconDemoEntry entry;
		entry.name = icon.name;
		entry.reference = icon.reference;
		entry.settings = iconRenderSettings(icon.style);
		entry.settings.size = icon.size;
		const IconPalette palette = theme.palette != nullptr ? *theme.palette
								    : iconPalette(icon.palette);
		entry.spec.palette = palette;
		if (theme.bevelFraction > 0.0f)
			entry.settings.bevelWidth = theme.bevelFraction;
		for (const IconSetLayer& layer : icon.layers) {
			IconGlyph glyph = IconGlyph::None;
			parseIconGlyph(layer.glyph, glyph);
			const IconSdfImage* image = nullptr;
			if (layer.glyph == "plate_square") {
				image = &payloads.analytic("plate_square",
					roundedBox(glm::fvec2(0.05f), glm::fvec2(0.95f), 0.06f));
			} else {
				image = &payloads.glyph(glyph);
			}
			IconLayerSpec spec;
			spec.field = image->view();
			spec.role = readRole(layer.role);
			spec.offset = layer.offset;
			spec.scale = layer.scale;
			spec.rotation = layer.rotation;
			spec.grow = layer.grow;
			spec.flipX = layer.flipX;
			spec.flipY = layer.flipY;
			spec.style = iconLayerStyle(spec.role, palette, entry.settings);
			spec.style.fill = readFill(layer.fill);
			spec.style.blend = readBlend(layer.blend);
			spec.style.pattern = readPattern(layer.pattern);
			spec.style.opacity = layer.opacity;
			entry.spec.layers.push_back(std::move(spec));
		}
		entries.push_back(std::move(entry));
	}
	return entries;
}

} // namespace Sandbox

