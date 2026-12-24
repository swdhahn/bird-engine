#ifndef BIRD_TERRAIN_TERRAINFORMAT_H
#define BIRD_TERRAIN_TERRAINFORMAT_H

#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

/**
 * Terrain package (<name>.terrain.bird) written beside a saved scene.
 * Header-only and free of engine types so the serializer and the tests
 * share one definition.
 *
 * Layout (little endian, packed):
 *   char     magic[4] = "BTRN"
 *   uint16   version
 *   uint32   width, depth
 *   float    spacing, minHeight, maxHeight
 *   uint16   heights[width * depth]   0 = minHeight, 65535 = maxHeight
 *   uint8    hasApron                 since version 2
 *   uint16   apron[2 * (width + 2) + 2 * depth]   when hasApron; the samples
 *            just outside the grid: row z = -1 and row z = depth (x from -1
 *            to width), then column x = -1 and column x = width (z from 0)
 *   uint32   splatWidth, splatHeight
 *   uint8    splat[splatWidth * splatHeight * 4]   RGBA layer weights
 *   uint32   chunkQuads, lodLevels
 *   float    lodDistance
 *   uint8    collision, castShadows
 *   float    heightBlend, triplanarSlope, triplanarWidth, macroStrength
 *   layer[4]:
 *     float  tint[3], tiling, roughness, metallic
 *     uint32 pathBytes
 *     char   path[pathBytes]          albedo asset path, no trailing NUL
 */
namespace bird::format {

constexpr char TERRAIN_MAGIC[4] = {'B', 'T', 'R', 'N'};
constexpr uint16_t TERRAIN_FORMAT_VERSION = 2;
constexpr uint32_t TERRAIN_LAYER_COUNT = 4;

/** One splat layer as stored in the package. */
struct TerrainFileLayer {
	float tint[3] = {1.0f, 1.0f, 1.0f};
	float tiling = 4.0f;
	float roughness = 0.9f;
	float metallic = 0.0f;
	std::string albedoPath;
};

/** Decoded terrain package. */
struct TerrainFileData {
	uint32_t width = 0;
	uint32_t depth = 0;
	float spacing = 1.0f;
	float minHeight = 0.0f;
	float maxHeight = 0.0f;
	std::vector<uint16_t> heights;
	/** Neighboring samples of a world tile (see the layout above), or empty. */
	std::vector<uint16_t> apron;
	uint32_t splatWidth = 0;
	uint32_t splatHeight = 0;
	std::vector<uint8_t> splat;
	uint32_t chunkQuads = 32;
	uint32_t lodLevels = 4;
	float lodDistance = 60.0f;
	uint8_t collision = 1;
	uint8_t castShadows = 1;
	float heightBlend = 6.0f;
	float triplanarSlope = 40.0f;
	float triplanarWidth = 18.0f;
	float macroStrength = 1.0f;
	TerrainFileLayer layers[TERRAIN_LAYER_COUNT];
};

/** Samples in the ring around a width x depth grid. */
inline size_t terrainApronSize(uint32_t width, uint32_t depth) {
	return 2 * (static_cast<size_t>(width) + 2) + 2 * static_cast<size_t>(depth);
}

namespace detail {

inline void append(std::vector<uint8_t>& out, const void* data, size_t bytes) {
	const auto* src = static_cast<const uint8_t*>(data);
	out.insert(out.end(), src, src + bytes);
}

inline void readExact(const uint8_t*& cursor, const uint8_t* end, void* dst, size_t bytes,
					   const std::string& source) {
	if (static_cast<size_t>(end - cursor) < bytes) {
		throw std::runtime_error("readTerrain: truncated data: " + source);
	}
	std::memcpy(dst, cursor, bytes);
	cursor += bytes;
}

}  // namespace detail

/**
 * Serializes a terrain package.
 *
 * @throws std::invalid_argument when heights or splat texels do not match
 *         their dimensions, or a dimension is below the minimum.
 */
inline std::vector<uint8_t> writeTerrain(const TerrainFileData& data) {
	if (data.width < 2 || data.depth < 2 ||
		data.heights.size() != static_cast<size_t>(data.width) * data.depth) {
		throw std::invalid_argument("writeTerrain: needs width * depth heights, at least 2x2");
	}
	if (!data.apron.empty() && data.apron.size() != terrainApronSize(data.width, data.depth)) {
		throw std::invalid_argument("writeTerrain: the apron must surround the height grid");
	}
	if (data.splatWidth == 0 || data.splatHeight == 0 ||
		data.splat.size() != static_cast<size_t>(data.splatWidth) * data.splatHeight * 4) {
		throw std::invalid_argument("writeTerrain: splat must be width * height * 4 bytes");
	}
	std::vector<uint8_t> bytes;
	bytes.reserve(64 + data.heights.size() * 2 + data.splat.size());
	detail::append(bytes, TERRAIN_MAGIC, 4);
	const uint16_t version = TERRAIN_FORMAT_VERSION;
	detail::append(bytes, &version, 2);
	detail::append(bytes, &data.width, 4);
	detail::append(bytes, &data.depth, 4);
	detail::append(bytes, &data.spacing, 4);
	detail::append(bytes, &data.minHeight, 4);
	detail::append(bytes, &data.maxHeight, 4);
	detail::append(bytes, data.heights.data(), data.heights.size() * 2);
	const uint8_t hasApron = data.apron.empty() ? 0 : 1;
	detail::append(bytes, &hasApron, 1);
	detail::append(bytes, data.apron.data(), data.apron.size() * 2);
	detail::append(bytes, &data.splatWidth, 4);
	detail::append(bytes, &data.splatHeight, 4);
	detail::append(bytes, data.splat.data(), data.splat.size());
	detail::append(bytes, &data.chunkQuads, 4);
	detail::append(bytes, &data.lodLevels, 4);
	detail::append(bytes, &data.lodDistance, 4);
	detail::append(bytes, &data.collision, 1);
	detail::append(bytes, &data.castShadows, 1);
	detail::append(bytes, &data.heightBlend, 4);
	detail::append(bytes, &data.triplanarSlope, 4);
	detail::append(bytes, &data.triplanarWidth, 4);
	detail::append(bytes, &data.macroStrength, 4);
	for (uint32_t i = 0; i < TERRAIN_LAYER_COUNT; i++) {
		const TerrainFileLayer& layer = data.layers[i];
		detail::append(bytes, layer.tint, sizeof(layer.tint));
		detail::append(bytes, &layer.tiling, 4);
		detail::append(bytes, &layer.roughness, 4);
		detail::append(bytes, &layer.metallic, 4);
		const uint32_t pathBytes = static_cast<uint32_t>(layer.albedoPath.size());
		detail::append(bytes, &pathBytes, 4);
		if (pathBytes > 0) detail::append(bytes, layer.albedoPath.data(), pathBytes);
	}
	return bytes;
}

/**
 * Parses a terrain package.
 *
 * @throws std::runtime_error naming the source on a bad magic, an unknown
 *         version, implausible dimensions, or truncated data.
 */
inline TerrainFileData readTerrain(const uint8_t* bytes, size_t size, const std::string& source) {
	if (bytes == nullptr || size < 4 || std::memcmp(bytes, TERRAIN_MAGIC, 4) != 0) {
		throw std::runtime_error("readTerrain: not a terrain package: " + source);
	}
	const uint8_t* cursor = bytes;
	const uint8_t* end = bytes + size;
	char magic[4];
	detail::readExact(cursor, end, magic, 4, source);
	uint16_t version = 0;
	detail::readExact(cursor, end, &version, 2, source);
	if (version < 1 || version > TERRAIN_FORMAT_VERSION) {
		throw std::runtime_error("readTerrain: unsupported version " + std::to_string(version) +
								 ": " + source);
	}
	TerrainFileData data;
	detail::readExact(cursor, end, &data.width, 4, source);
	detail::readExact(cursor, end, &data.depth, 4, source);
	detail::readExact(cursor, end, &data.spacing, 4, source);
	detail::readExact(cursor, end, &data.minHeight, 4, source);
	detail::readExact(cursor, end, &data.maxHeight, 4, source);
	constexpr uint32_t kMaxDimension = 16385;
	if (data.width < 2 || data.depth < 2 || data.width > kMaxDimension ||
		data.depth > kMaxDimension || !(data.spacing > 0.0f)) {
		throw std::runtime_error("readTerrain: implausible height field: " + source);
	}
	const size_t heightCount = static_cast<size_t>(data.width) * data.depth;
	data.heights.resize(heightCount);
	detail::readExact(cursor, end, data.heights.data(), heightCount * 2, source);
	uint8_t hasApron = 0;
	if (version >= 2) detail::readExact(cursor, end, &hasApron, 1, source);
	if (hasApron != 0) {
		data.apron.resize(terrainApronSize(data.width, data.depth));
		detail::readExact(cursor, end, data.apron.data(), data.apron.size() * 2, source);
	}
	detail::readExact(cursor, end, &data.splatWidth, 4, source);
	detail::readExact(cursor, end, &data.splatHeight, 4, source);
	if (data.splatWidth == 0 || data.splatHeight == 0 || data.splatWidth > 8192 ||
		data.splatHeight > 8192) {
		throw std::runtime_error("readTerrain: implausible splat map: " + source);
	}
	const size_t splatBytes = static_cast<size_t>(data.splatWidth) * data.splatHeight * 4;
	data.splat.resize(splatBytes);
	detail::readExact(cursor, end, data.splat.data(), splatBytes, source);
	detail::readExact(cursor, end, &data.chunkQuads, 4, source);
	detail::readExact(cursor, end, &data.lodLevels, 4, source);
	detail::readExact(cursor, end, &data.lodDistance, 4, source);
	detail::readExact(cursor, end, &data.collision, 1, source);
	detail::readExact(cursor, end, &data.castShadows, 1, source);
	detail::readExact(cursor, end, &data.heightBlend, 4, source);
	detail::readExact(cursor, end, &data.triplanarSlope, 4, source);
	detail::readExact(cursor, end, &data.triplanarWidth, 4, source);
	detail::readExact(cursor, end, &data.macroStrength, 4, source);
	for (uint32_t i = 0; i < TERRAIN_LAYER_COUNT; i++) {
		TerrainFileLayer& layer = data.layers[i];
		detail::readExact(cursor, end, layer.tint, sizeof(layer.tint), source);
		detail::readExact(cursor, end, &layer.tiling, 4, source);
		detail::readExact(cursor, end, &layer.roughness, 4, source);
		detail::readExact(cursor, end, &layer.metallic, 4, source);
		uint32_t pathBytes = 0;
		detail::readExact(cursor, end, &pathBytes, 4, source);
		if (pathBytes > 4096) {
			throw std::runtime_error("readTerrain: albedo path is too long: " + source);
		}
		layer.albedoPath.assign(pathBytes, '\0');
		if (pathBytes > 0) {
			detail::readExact(cursor, end, layer.albedoPath.data(), pathBytes, source);
		}
	}
	if (cursor != end) {
		throw std::runtime_error("readTerrain: trailing bytes: " + source);
	}
	return data;
}

/**
 * Writes a package to disk, replacing any file already at `path`.
 *
 * @throws std::runtime_error when the file cannot be opened.
 * @throws std::invalid_argument as writeTerrain.
 */
inline void writeTerrainFile(const std::string& path, const TerrainFileData& data) {
	const std::vector<uint8_t> bytes = writeTerrain(data);
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out.is_open()) {
		throw std::runtime_error("writeTerrainFile: cannot open " + path);
	}
	out.write(reinterpret_cast<const char*>(bytes.data()),
			  static_cast<std::streamsize>(bytes.size()));
	if (!out.good()) {
		throw std::runtime_error("writeTerrainFile: failed while writing " + path);
	}
}

/**
 * Reads a package from disk.
 *
 * @throws std::runtime_error when the file is missing or malformed.
 */
inline TerrainFileData readTerrainFile(const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in.is_open()) {
		throw std::runtime_error("readTerrainFile: cannot open " + path);
	}
	std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
							   std::istreambuf_iterator<char>());
	return readTerrain(bytes.data(), bytes.size(), path);
}

}  // namespace bird::format

#endif	// BIRD_TERRAIN_TERRAINFORMAT_H
