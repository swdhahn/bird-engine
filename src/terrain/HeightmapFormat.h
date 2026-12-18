#ifndef BIRD_TERRAIN_HEIGHTMAPFORMAT_H
#define BIRD_TERRAIN_HEIGHTMAPFORMAT_H

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

/**
 * Baked heightmap file (<name>.height.png.bird), shared by the offline baker
 * and the runtime loader. Header-only and free of engine types so both sides
 * use the same definition.
 *
 * Layout (little endian, packed):
 *   char     magic[4] = "BHGT"
 *   uint16   version
 *   uint32   width, depth            samples along X and Z
 *   uint16   samples[width * depth]  row-major (z * width + x), 0..65535
 *                                    mapping to the lowest..highest height
 */
namespace bird::format {

constexpr char HEIGHTMAP_MAGIC[4] = {'B', 'H', 'G', 'T'};
constexpr uint16_t HEIGHTMAP_FORMAT_VERSION = 1;
constexpr size_t HEIGHTMAP_HEADER_BYTES = 4 + 2 + 4 + 4;

/** Decoded heightmap: normalized 16-bit samples. */
struct HeightmapFileData {
	uint32_t width = 0;
	uint32_t depth = 0;
	std::vector<uint16_t> samples;
};

/**
 * Serializes a heightmap.
 *
 * @throws std::invalid_argument when the sample count does not equal
 *         width * depth or either dimension is below 2.
 */
inline std::vector<uint8_t> writeHeightmap(const HeightmapFileData& data) {
	if (data.width < 2 || data.depth < 2 ||
		data.samples.size() != static_cast<size_t>(data.width) * data.depth) {
		throw std::invalid_argument("writeHeightmap: needs width * depth samples, at least 2x2");
	}
	std::vector<uint8_t> bytes(HEIGHTMAP_HEADER_BYTES + data.samples.size() * 2);
	uint8_t* out = bytes.data();
	std::memcpy(out, HEIGHTMAP_MAGIC, 4);
	const uint16_t version = HEIGHTMAP_FORMAT_VERSION;
	std::memcpy(out + 4, &version, 2);
	std::memcpy(out + 6, &data.width, 4);
	std::memcpy(out + 10, &data.depth, 4);
	std::memcpy(out + HEIGHTMAP_HEADER_BYTES, data.samples.data(), data.samples.size() * 2);
	return bytes;
}

/**
 * Parses a heightmap, validating every size before reading.
 *
 * @throws std::runtime_error naming the source on a bad magic, an unknown
 *         version, implausible dimensions or truncated data.
 */
inline HeightmapFileData readHeightmap(const uint8_t* bytes, size_t size,
									   const std::string& source) {
	if (size < HEIGHTMAP_HEADER_BYTES || std::memcmp(bytes, HEIGHTMAP_MAGIC, 4) != 0) {
		throw std::runtime_error("readHeightmap: not a baked heightmap: " + source);
	}
	uint16_t version = 0;
	std::memcpy(&version, bytes + 4, 2);
	if (version != HEIGHTMAP_FORMAT_VERSION) {
		throw std::runtime_error("readHeightmap: unsupported version " +
								 std::to_string(version) + ": " + source);
	}
	HeightmapFileData data;
	std::memcpy(&data.width, bytes + 6, 4);
	std::memcpy(&data.depth, bytes + 10, 4);
	constexpr uint32_t kMaxDimension = 16385;
	if (data.width < 2 || data.depth < 2 || data.width > kMaxDimension ||
		data.depth > kMaxDimension) {
		throw std::runtime_error("readHeightmap: implausible dimensions: " + source);
	}
	const size_t count = static_cast<size_t>(data.width) * data.depth;
	if (size != HEIGHTMAP_HEADER_BYTES + count * 2) {
		throw std::runtime_error("readHeightmap: truncated or oversized data: " + source);
	}
	data.samples.resize(count);
	std::memcpy(data.samples.data(), bytes + HEIGHTMAP_HEADER_BYTES, count * 2);
	return data;
}

}  // namespace bird::format

#endif	// BIRD_TERRAIN_HEIGHTMAPFORMAT_H
