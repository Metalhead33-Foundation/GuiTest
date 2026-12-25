/**
 * @file LteJklMap.cpp
 * @brief Clean-room ASCII parser for Sith-engine `.jkl` 3D sector/portal levels.
 */
#include <Jkl/LteJklMap.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace Lotte {
namespace Jkl {
namespace {

/// @brief Lowercases an ASCII string view.
std::string toLowerAscii(std::string_view s)
{
	std::string out(s.size(), '\0');
	for (std::size_t i = 0; i < s.size(); ++i)
		out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
	return out;
}

/// @brief Trims leading/trailing whitespace and strips `#` comments from one line.
std::string_view cleanLine(std::string_view line) noexcept
{
	if (const std::size_t hash = line.find('#'); hash != std::string_view::npos)
		line = line.substr(0, hash);
	while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
		line.remove_prefix(1);
	while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
		line.remove_suffix(1);
	return line;
}

/// @brief Splits a cleaned line on ASCII whitespace.
std::vector<std::string_view> splitWhitespace(std::string_view line)
{
	std::vector<std::string_view> out;
	std::size_t i = 0;
	const std::size_t n = line.size();
	while (i < n) {
		while (i < n && std::isspace(static_cast<unsigned char>(line[i])))
			++i;
		const std::size_t start = i;
		while (i < n && !std::isspace(static_cast<unsigned char>(line[i])))
			++i;
		if (i > start)
			out.push_back(line.substr(start, i - start));
	}
	return out;
}

/// @brief Parses a decimal or `0x`-prefixed unsigned integer.
std::uint32_t parseU32(std::string_view token) noexcept
{
	const std::string s(token);
	return static_cast<std::uint32_t>(std::strtoul(s.c_str(), nullptr, 0));
}

/// @brief Parses a signed integer.
std::int32_t parseI32(std::string_view token) noexcept
{
	const std::string s(token);
	return static_cast<std::int32_t>(std::strtol(s.c_str(), nullptr, 0));
}

/// @brief Parses a floating-point value.
float parseF32(std::string_view token) noexcept
{
	const std::string s(token);
	return std::strtof(s.c_str(), nullptr);
}

/// @brief True when @p token ends with `:` (an indexed table row like `0:`).
bool isRowIndex(std::string_view token) noexcept
{
	return token.size() >= 2u && token.back() == ':' &&
		   std::isdigit(static_cast<unsigned char>(token.front()));
}

/// @brief Computes a polygon normal using Newell's method.
glm::vec3 computePolygonNormal(const std::vector<glm::vec3>& vertices,
							   const std::vector<JklSurfaceVertex>& corners) noexcept
{
	if (corners.size() < 3u)
		return glm::vec3(0.0f, 0.0f, 1.0f);
	glm::vec3 n(0.0f);
	for (std::size_t i = 0; i < corners.size(); ++i) {
		const glm::vec3& a = vertices[corners[i].vertex];
		const glm::vec3& b = vertices[corners[(i + 1u) % corners.size()].vertex];
		n.x += (a.y - b.y) * (a.z + b.z);
		n.y += (a.z - b.z) * (a.x + b.x);
		n.z += (a.x - b.x) * (a.y + b.y);
	}
	const float len = glm::length(n);
	return len > 1e-6f ? (n / len) : glm::vec3(0.0f, 0.0f, 1.0f);
}

} // namespace

JklMap JklMap::parse(std::string_view text, std::string_view nameFallback)
{
	JklMap map;
	map.name = std::string(nameFallback);
	if (text.empty()) {
		map.error = "JKL text is empty";
		return map;
	}

	enum class Section { None, Materials, GeoResource, Sectors, Things };
	enum class GeoSub { None, Colormaps, Vertices, TexCoords, Adjoins, Surfaces };

	Section section = Section::None;
	GeoSub geoSub = GeoSub::None;
	std::int32_t currentSector = -1;

	std::size_t pos = 0;
	const std::size_t len = text.size();
	while (pos < len) {
		std::size_t eol = text.find('\n', pos);
		if (eol == std::string_view::npos)
			eol = len;
		const std::string_view raw = text.substr(pos, eol - pos);
		pos = (eol < len) ? (eol + 1u) : len;

		const std::string_view line = cleanLine(raw);
		if (line.empty())
			continue;

		const std::vector<std::string_view> tokens = splitWhitespace(line);
		if (tokens.empty())
			continue;

		const std::string firstLower = toLowerAscii(tokens[0]);
		if (firstLower == "section:" && tokens.size() >= 2u) {
			const std::string secName = toLowerAscii(tokens[1]);
			geoSub = GeoSub::None;
			currentSector = -1;
			if (secName == "materials")
				section = Section::Materials;
			else if (secName == "georesource")
				section = Section::GeoResource;
			else if (secName == "sectors")
				section = Section::Sectors;
			else if (secName == "things")
				section = Section::Things;
			else
				section = Section::None;
			continue;
		}

		if (section == Section::Materials) {
			if (firstLower == "world" && tokens.size() >= 3u &&
				toLowerAscii(tokens[1]) == "materials") {
				map.materials.reserve(parseU32(tokens[2]));
				continue;
			}
			if (isRowIndex(tokens[0]) && tokens.size() >= 4u) {
				JklMaterialRef mat;
				mat.name = std::string(tokens[1]);
				mat.xTile = parseF32(tokens[2]);
				mat.yTile = parseF32(tokens[3]);
				map.materials.push_back(std::move(mat));
			}
			continue;
		}

		if (section == Section::GeoResource) {
			if (firstLower == "world" && tokens.size() >= 3u) {
				const std::string sub = toLowerAscii(tokens[1]);
				if (sub == "colormaps") {
					geoSub = GeoSub::Colormaps;
					map.colormaps.reserve(parseU32(tokens[2]));
				} else if (sub == "vertices") {
					geoSub = GeoSub::Vertices;
					map.vertices.reserve(parseU32(tokens[2]));
				} else if (sub == "texture" && tokens.size() >= 4u &&
						   toLowerAscii(tokens[2]) == "vertices") {
					geoSub = GeoSub::TexCoords;
					map.texCoords.reserve(parseU32(tokens[3]));
				} else if (sub == "adjoins") {
					geoSub = GeoSub::Adjoins;
					map.adjoins.reserve(parseU32(tokens[2]));
				} else if (sub == "surfaces") {
					geoSub = GeoSub::Surfaces;
					map.surfaces.reserve(parseU32(tokens[2]));
				} else {
					geoSub = GeoSub::None;
				}
				continue;
			}
			if (!isRowIndex(tokens[0]))
				continue;

			if (geoSub == GeoSub::Colormaps && tokens.size() >= 2u) {
				map.colormaps.emplace_back(tokens[1]);
			} else if (geoSub == GeoSub::Vertices && tokens.size() >= 4u) {
				map.vertices.emplace_back(parseF32(tokens[1]), parseF32(tokens[2]),
										  parseF32(tokens[3]));
			} else if (geoSub == GeoSub::TexCoords && tokens.size() >= 3u) {
				map.texCoords.emplace_back(parseF32(tokens[1]), parseF32(tokens[2]));
			} else if (geoSub == GeoSub::Adjoins && tokens.size() >= 4u) {
				JklAdjoin adj;
				adj.flags = parseU32(tokens[1]);
				adj.mirror = parseI32(tokens[2]);
				adj.dist = parseF32(tokens[3]);
				map.adjoins.push_back(adj);
			} else if (geoSub == GeoSub::Surfaces && tokens.size() >= 10u) {
				// idx: mat surfflags faceflags geo light tex adjoin extralight nverts v,uv... int...
				JklSurface surf;
				surf.material = parseI32(tokens[1]);
				surf.surfaceFlags = parseU32(tokens[2]);
				surf.faceFlags = parseU32(tokens[3]);
				surf.geoMode = parseU32(tokens[4]);
				surf.lightMode = parseU32(tokens[5]);
				surf.texMode = parseU32(tokens[6]);
				surf.adjoin = parseI32(tokens[7]);
				surf.extraLight = parseF32(tokens[8]);
				const std::uint32_t nverts = parseU32(tokens[9]);
				if (10u + nverts <= tokens.size()) {
					surf.vertices.reserve(nverts);
					bool valid = true;
					for (std::uint32_t v = 0; v < nverts; ++v) {
						const std::string_view pair = tokens[10u + v];
						const std::size_t comma = pair.find(',');
						if (comma == std::string_view::npos) {
							valid = false;
							break;
						}
						const std::int32_t vIdx = parseI32(pair.substr(0, comma));
						const std::int32_t uvIdx = parseI32(pair.substr(comma + 1u));
						if (vIdx < 0 || static_cast<std::size_t>(vIdx) >= map.vertices.size()) {
							valid = false;
							break;
						}
						JklSurfaceVertex sv;
						sv.vertex = static_cast<std::uint32_t>(vIdx);
						sv.texCoord = (uvIdx >= 0 && static_cast<std::size_t>(uvIdx) < map.texCoords.size())
										  ? uvIdx
										  : -1;
						const std::size_t intIdx = 10u + nverts + v;
						if (intIdx < tokens.size())
							sv.intensity = parseF32(tokens[intIdx]);
						surf.vertices.push_back(sv);
					}
					if (valid)
						surf.normal = computePolygonNormal(map.vertices, surf.vertices);
					else
						surf.vertices.clear();
				}
				map.surfaces.push_back(std::move(surf));
			}
			continue;
		}

		if (section == Section::Sectors) {
			if (firstLower == "world" && tokens.size() >= 3u &&
				toLowerAscii(tokens[1]) == "sectors") {
				map.sectors.reserve(parseU32(tokens[2]));
				continue;
			}
			if (firstLower == "sector" && tokens.size() >= 2u) {
				const std::uint32_t id = parseU32(tokens[1]);
				if (id >= map.sectors.size())
					map.sectors.resize(std::size_t(id) + 1u);
				currentSector = static_cast<std::int32_t>(id);
				continue;
			}
			if (currentSector < 0 || static_cast<std::size_t>(currentSector) >= map.sectors.size())
				continue;
			JklSector& sec = map.sectors[static_cast<std::size_t>(currentSector)];
			if (firstLower == "flags" && tokens.size() >= 2u) {
				sec.flags = parseU32(tokens[1]);
			} else if (firstLower == "ambient" && tokens.size() >= 3u &&
					   toLowerAscii(tokens[1]) == "light") {
				sec.ambientLight = parseF32(tokens[2]);
			} else if (firstLower == "extra" && tokens.size() >= 3u &&
					   toLowerAscii(tokens[1]) == "light") {
				sec.extraLight = parseF32(tokens[2]);
			} else if (firstLower == "colormap" && tokens.size() >= 2u) {
				sec.colormap = parseI32(tokens[1]);
			} else if (firstLower == "tint" && tokens.size() >= 4u) {
				sec.tint = glm::vec3(parseF32(tokens[1]), parseF32(tokens[2]), parseF32(tokens[3]));
			} else if (firstLower == "boundbox" && tokens.size() >= 7u) {
				sec.bounds = Elv::Util::Aabb {
					glm::vec3(parseF32(tokens[1]), parseF32(tokens[2]), parseF32(tokens[3])),
					glm::vec3(parseF32(tokens[4]), parseF32(tokens[5]), parseF32(tokens[6]))
				};
			} else if (firstLower == "center" && tokens.size() >= 4u) {
				sec.center = glm::vec3(parseF32(tokens[1]), parseF32(tokens[2]), parseF32(tokens[3]));
			} else if (firstLower == "radius" && tokens.size() >= 2u) {
				sec.radius = parseF32(tokens[1]);
			} else if (firstLower == "surfaces" && tokens.size() >= 3u) {
				sec.firstSurface = parseU32(tokens[1]);
				sec.surfaceCount = parseU32(tokens[2]);
			}
			continue;
		}

		if (section == Section::Things && !map.hasStart) {
			// idx: template name X Y Z Pitch Yaw Roll Sector ...
			if (isRowIndex(tokens[0]) && tokens.size() >= 10u) {
				const std::string tmpl = toLowerAscii(tokens[1]);
				if (tmpl == "walkplayer") {
					map.startPosition = glm::vec3(parseF32(tokens[3]), parseF32(tokens[4]),
												  parseF32(tokens[5]));
					map.startYawDegrees = parseF32(tokens[7]);
					map.startSector = parseI32(tokens[9]);
					map.hasStart = true;
				}
			}
		}
	}

	if (map.sectors.empty() || map.surfaces.empty()) {
		map.error = "JKL file contains no sectors or surfaces";
		return map;
	}

	// Link each surface to its owning sector and populate adjoin back-links (`surface`, `sector`).
	for (std::size_t secIdx = 0; secIdx < map.sectors.size(); ++secIdx) {
		JklSector& sec = map.sectors[secIdx];
		const std::size_t first = sec.firstSurface;
		const std::size_t last = std::min(first + sec.surfaceCount, map.surfaces.size());
		for (std::size_t s = first; s < last; ++s) {
			JklSurface& surf = map.surfaces[s];
			surf.sector = static_cast<std::int32_t>(secIdx);
			if (surf.adjoin >= 0 && static_cast<std::size_t>(surf.adjoin) < map.adjoins.size()) {
				JklAdjoin& adj = map.adjoins[static_cast<std::size_t>(surf.adjoin)];
				adj.surface = static_cast<std::int32_t>(s);
				adj.sector = static_cast<std::int32_t>(secIdx);
			}
		}
	}

	return map;
}

} // namespace Jkl
} // namespace Lotte
