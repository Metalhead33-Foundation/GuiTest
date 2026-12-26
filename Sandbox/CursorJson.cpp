#include "CursorJson.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <exception>
#include <string>

namespace Sandbox {

CursorMetadataParseResult parseCursorMetadataJson(std::string_view text)
{
	using nlohmann::json;
	CursorMetadataParseResult result;
	json document;
	try {
		document = json::parse(text.begin(), text.end());
	} catch (const std::exception& error) {
		result.problems.push_back(std::string("cursor json: invalid JSON: ") + error.what());
		return result;
	}
	if (!document.is_object()) {
		result.problems.push_back("cursor json: root value must be an object");
		return result;
	}

	if (const auto it = document.find("anchor"); it != document.end()) {
		if (!it->is_string()) {
			result.problems.push_back("cursor json: 'anchor' must be a string");
		} else if (!Lotte::Gui::parseCursorAnchor(it->get<std::string>(), result.metadata.anchor)) {
			result.problems.push_back("cursor json: unknown anchor '" + it->get<std::string>() + "'");
		}
	}
	if (const auto it = document.find("crawl"); it != document.end()) {
		if (it->is_null()) {
			result.metadata.crawl.reset();
		} else if (!it->is_string()) {
			result.problems.push_back("cursor json: 'crawl' must be a string or null");
		} else {
			Lotte::Gui::CursorCrawlMode mode = Lotte::Gui::CursorCrawlMode::NoCrawl;
			if (!Lotte::Gui::parseCursorCrawlMode(it->get<std::string>(), mode)) {
				result.problems.push_back("cursor json: unknown crawl mode '" + it->get<std::string>() + "'");
			} else {
				result.metadata.crawl = mode;
			}
		}
	}
	if (const auto it = document.find("alphaCrawl"); it != document.end()) {
		if (!it->is_boolean()) {
			result.problems.push_back("cursor json: 'alphaCrawl' must be a boolean");
		} else {
			result.metadata.alphaCrawl = it->get<bool>();
		}
	}
	if (const auto it = document.find("alphaThreshold"); it != document.end()) {
		if (!it->is_number()) {
			result.problems.push_back("cursor json: 'alphaThreshold' must be a number");
		} else {
			result.metadata.alphaThreshold = std::clamp(it->get<float>(), 0.0f, 1.0f);
		}
	}
	if (const auto it = document.find("hotspot"); it != document.end()) {
		if (it->is_null()) {
			result.metadata.hotspotPixels.reset();
		} else if (!it->is_array() || it->size() != 2
				   || !(*it)[0].is_number() || !(*it)[1].is_number()) {
			result.problems.push_back("cursor json: 'hotspot' must be a [x, y] number pair or null");
		} else {
			result.metadata.hotspotPixels = glm::fvec2((*it)[0].get<float>(), (*it)[1].get<float>());
		}
	}
	if (const auto it = document.find("scale"); it != document.end()) {
		if (!it->is_number()) {
			result.problems.push_back("cursor json: 'scale' must be a number");
		} else {
			result.metadata.scale = it->get<float>();
		}
	}
	if (const auto it = document.find("visible"); it != document.end()) {
		if (!it->is_boolean()) {
			result.problems.push_back("cursor json: 'visible' must be a boolean");
		} else {
			result.metadata.visible = it->get<bool>();
		}
	}

	result.ok = result.problems.empty();
	return result;
}

std::string writeCursorMetadataJson(const Lotte::Gui::CursorMetadata& metadata)
{
	using nlohmann::json;
	json document;
	document["anchor"] = Lotte::Gui::cursorAnchorName(metadata.anchor);
	if (metadata.crawl.has_value()) {
		document["crawl"] = Lotte::Gui::cursorCrawlModeName(*metadata.crawl);
	}
	document["alphaCrawl"] = metadata.alphaCrawl;
	document["alphaThreshold"] = metadata.alphaThreshold;
	if (metadata.hotspotPixels.has_value()) {
		document["hotspot"] = { metadata.hotspotPixels->x, metadata.hotspotPixels->y };
	}
	document["scale"] = metadata.scale;
	document["visible"] = metadata.visible;
	return document.dump(2);
}

} // namespace Sandbox
