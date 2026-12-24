#include "WorldMap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "../terrain/LandTerrainGenerator.h"
#include "../world/WorldManifest.h"

namespace bird::world_map {

namespace {

/** The biomes of a land; none for any other generator. */
std::vector<LandBiomeSettings> biomesOf(const TerrainGenerator& ground) {
	const auto* land = dynamic_cast<const LandTerrainGenerator*>(&ground);
	return land != nullptr ? land->regions().settings().biomes : std::vector<LandBiomeSettings>{};
}

/** Name of a number from TerrainGenerator::biomeAt(). */
std::string nameOf(int32_t biome, const std::vector<LandBiomeSettings>& biomes) {
	static const std::array<const char*, 5> kWaterside{
			"beach", "riverbank", "river", "lake", "sea"};
	const size_t number = static_cast<size_t>(biome);
	if (number < biomes.size()) return biomes[number].name;
	if (number >= kMaxLandBiomes && number < kMaxLandBiomes + kWaterside.size()) {
		return kWaterside[number - kMaxLandBiomes];
	}
	return std::to_string(biome);
}

Vector3 colorAt(int32_t biome, float height, float light,
		const std::vector<LandBiomeSettings>& biomes) {
	const auto is = [biome](LandWaterside place) { return biome == static_cast<int32_t>(place); };
	if (is(LandWaterside::River) || is(LandWaterside::Lake)) return Vector3(0.22f, 0.50f, 0.86f);
	if (is(LandWaterside::Beach) || is(LandWaterside::Riverbank)) {
		return Vector3(0.88f, 0.80f, 0.58f);
	}
	if (height < 0.0f) {
		const float depth = std::min(-height / 60.0f, 1.0f);
		return glm::mix(Vector3(0.24f, 0.52f, 0.78f), Vector3(0.05f, 0.15f, 0.36f), depth);
	}
	const size_t number = static_cast<size_t>(biome);
	return (number < biomes.size() ? biomes[number] : LandBiomeSettings{}).mapColor * light;
}

void writeBmp(const std::string& path, int size, const std::vector<Vector3>& colors) {
	const uint32_t row = (static_cast<uint32_t>(size) * 3 + 3) / 4 * 4;
	const uint32_t bytes = row * static_cast<uint32_t>(size);
	std::vector<uint8_t> file(54 + size_t{bytes}, 0);
	const auto put = [&file](size_t at, uint32_t value, int count) {
		for (int i = 0; i < count; i++) file[at + i] = static_cast<uint8_t>(value >> (8 * i));
	};
	file[0] = 'B';
	file[1] = 'M';
	put(2, static_cast<uint32_t>(file.size()), 4);
	put(10, 54, 4);
	put(14, 40, 4);
	put(18, static_cast<uint32_t>(size), 4);
	put(22, static_cast<uint32_t>(size), 4);
	put(26, 1, 2);
	put(28, 24, 2);
	put(34, bytes, 4);
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			const Vector3& color = colors[static_cast<size_t>(size - 1 - y) * size + x];
			for (int c = 0; c < 3; c++) {
				file[54 + size_t{row} * y + static_cast<size_t>(x) * 3 + c] = static_cast<uint8_t>(
						std::clamp(color[2 - c], 0.0f, 1.0f) * 255.0f + 0.5f);
			}
		}
	}
	std::ofstream out(path, std::ios::binary);
	out.write(reinterpret_cast<const char*>(file.data()),
			static_cast<std::streamsize>(file.size()));
	out.close();
	if (!out) throw std::runtime_error("cannot write " + path);
}

std::unique_ptr<TerrainGenerator> openGenerator(
		const std::string& directory, const std::optional<uint32_t>& seed) {
	const std::string path = directory + "/" + WorldManifest::kFileName;
	std::ifstream in(path, std::ios::binary);
	if (!in) throw std::runtime_error("cannot read " + path);
	const std::string json{std::istreambuf_iterator<char>(in), {}};
	WorldManifest world = WorldManifest::parse(json, path);
	if (world.mode == WorldMode::Handmade) {
		throw std::runtime_error(path + " has no generated ground");
	}
	if (seed) world.generatorParameters.set("seed", *seed);
	return TerrainGeneratorRegistry::create(world.generator, world.generatorParameters);
}

}  // namespace

std::string draw(
		const std::string& directory, const std::string& picture, const Settings& settings) {
	if (!(settings.size > 0.0) || settings.pixels < 16 || settings.pixels > 8192) {
		throw std::invalid_argument("the map needs a positive size and 16 to 8192 pixels");
	}
	const std::unique_ptr<TerrainGenerator> ground = openGenerator(directory, settings.seed);
	const std::vector<LandBiomeSettings> biomes = biomesOf(*ground);
	const int pixels = settings.pixels;
	const double step = settings.size / pixels;
	const WorldVector2 corner = settings.center - settings.size * 0.5 + step * 0.5;
	const auto isCross = [&](const WorldVector2& p) {
		const double x = std::abs(p.x) / step, z = std::abs(p.y) / step;
		return std::min(x, z) < 1.5 && std::max(x, z) < 12.0;
	};

	std::vector<Vector3> colors;
	colors.reserve(static_cast<size_t>(pixels) * pixels);
	std::map<int32_t, int> counts;
	std::vector<WorldVector2> row(static_cast<size_t>(pixels) + 1);
	std::vector<float> heights(row.size()), north(row.size());
	for (int y = 0; y < pixels; y++) {
		for (size_t x = 0; x < row.size(); x++) row[x] = corner + WorldVector2(x * step, y * step);
		ground->heights(row.data(), row.size(), heights.data());
		if (y == 0) north = heights;
		for (size_t x = 0; x < static_cast<size_t>(pixels); x++) {
			// Light from the northwest.
			const float rise = (heights[x] - north[x] + heights[x + 1] - heights[x]) /
							   static_cast<float>(step);
			const float light = std::clamp(0.85f + 0.9f * rise, 0.35f, 1.25f);
			const int32_t biome = ground->biomeAt(row[x]);
			counts[biome]++;
			colors.push_back(isCross(row[x]) ? Vector3(1.0f, 0.0f, 0.0f)
											 : colorAt(biome, heights[x], light, biomes));
		}
		std::swap(north, heights);
	}
	writeBmp(picture, pixels, colors);

	float middle = 0.0f;
	ground->heights(&settings.center, 1, &middle);
	std::ostringstream summary;
	summary << "middle: " << nameOf(ground->biomeAt(settings.center), biomes) << ", height "
			<< middle << " m; shares in percent:";
	for (const auto& [biome, count] : counts) {
		summary << " " << nameOf(biome, biomes) << "=" << std::lround(100.0 * count / colors.size());
	}
	return summary.str();
}

}  // namespace bird::world_map
