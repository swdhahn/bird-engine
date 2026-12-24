#include "TerrainTileSource.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

#include "../terrain/HeightField.h"
#include "../terrain/TerrainGenerator.h"
#include "../terrain/TerrainPackage.h"
#include "../terrain/TerrainSplatMap.h"

namespace bird {

namespace {

constexpr uint32_t kHorizonQuads = 16;
constexpr uint32_t kHorizonSplat = 33;
constexpr uint32_t kRingScale = 4;
constexpr uint32_t kRingQuads = 32;
constexpr uint32_t kRingSplat = 65;
/** Some 20 MB at the default resolution: every tile foliage may still ask for. */
constexpr size_t kRememberedTiles = 64;
constexpr size_t kRememberedAuthoredTiles = 16;
/** Horizon files are tiny, and one ring cell reads hundreds. */
constexpr size_t kRememberedHorizonFiles = 1024;

/** Exact at both ends, unlike a + t * (b - a): tiles must agree on their borders. */
template <typename Value>
Value mixExact(const Value& a, const Value& b, float t) {
	return a * (1.0f - t) + b * t;
}

/** Bilinear interpolation between the samples around a fractional index. */
template <typename Fetch>
auto interpolate(double x, double z, uint32_t width, uint32_t depth, Fetch&& fetch) {
	const auto split = [](double value, uint32_t count) {
		const double clamped = std::clamp(value, 0.0, count - 1.0);
		// Rounding must not move a point that lies on a sample.
		const double nearest = std::round(clamped);
		const double exact = std::abs(clamped - nearest) < 1.0e-4 ? nearest : clamped;
		const int32_t low = std::min(static_cast<int32_t>(exact), static_cast<int32_t>(count) - 2);
		return std::make_pair(low, static_cast<float>(exact - low));
	};
	const auto [x0, tx] = split(x, width);
	const auto [z0, tz] = split(z, depth);
	return mixExact(mixExact(fetch(x0, z0), fetch(x0 + 1, z0), tx),
			mixExact(fetch(x0, z0 + 1), fetch(x0 + 1, z0 + 1), tx), tz);
}

float heightOn(const HeightField& heights, const WorldVector2& local) {
	return interpolate(local.x / heights.getSpacing(), local.y / heights.getSpacing(),
			heights.getWidth(), heights.getDepth(),
			[&](int32_t x, int32_t z) { return heights.getSample(x, z); });
}

/** Unlike HeightField::getNormalAt(), sees beyond the border, as the mesh does. */
Vector3 normalOn(const HeightField& heights, const WorldVector2& local) {
	return glm::normalize(interpolate(local.x / heights.getSpacing(),
			local.y / heights.getSpacing(), heights.getWidth(), heights.getDepth(),
			[&](int32_t x, int32_t z) { return heights.getSampleNormal(x, z); }));
}

Vector4 weightsOn(const format::TerrainFileData& look, const WorldVector2& uv) {
	return interpolate(uv.x * (look.splatWidth - 1), uv.y * (look.splatHeight - 1), look.splatWidth,
			look.splatHeight, [&](int32_t x, int32_t y) {
				const uint8_t* texel =
						&look.splat[(static_cast<size_t>(y) * look.splatWidth + x) * 4];
				return Vector4(texel[0], texel[1], texel[2], texel[3]) / 255.0f;
			});
}

/** World index of a tile's sample 0: shared borders have equal indices in both tiles. */
double firstIndex(int32_t cell, uint32_t quads) {
	return static_cast<double>(cell) * quads;
}

}  // namespace

/**
 * The ground near one tile: the generator's, bent toward the terrain files
 * within the blend width. Positions are relative to the grid origin.
 *
 * The difference between file and generator at the nearest point of a file's
 * border is added to generated ground and fades out over the blend width. The
 * weights of several files grow without bound toward their own border, so
 * each border is met exactly, and vanish at the blend width, so nothing jumps
 * where a file comes into reach. Used by one thread.
 */
class TerrainTileSource::Surface {
   public:
	Surface(const TerrainTileSource& source, const WorldVector2& low, const WorldVector2& high,
			bool coarse)
		: m_source(source), m_cellSize(source.m_manifest.grid.cellSize) {
		if (source.m_manifest.mode != WorldMode::Blended) return;
		const double reach = source.m_manifest.blendWidth;
		const auto cell = [&](double value) {
			return static_cast<int64_t>(std::floor(value / m_cellSize));
		};
		constexpr int64_t kLimit = std::numeric_limits<int32_t>::max();
		for (int64_t z = cell(low.y - reach); z <= cell(high.y + reach); z++) {
			for (int64_t x = cell(low.x - reach); x <= cell(high.x + reach); x++) {
				if (std::abs(x) >= kLimit || std::abs(z) >= kLimit) continue;
				const CellCoord coord{static_cast<int32_t>(x), static_cast<int32_t>(z)};
				if (!source.isAuthored(coord, coarse)) continue;
				File file;
				file.corner = WorldVector2(x * m_cellSize, z * m_cellSize);
				file.tile = source.authored(coord, coarse);
				m_files.push_back(std::move(file));
			}
		}
	}

	void heights(const std::vector<WorldVector2>& positions, std::vector<float>& out) const {
		out.resize(positions.size());
		generated(positions, out.data());
		if (m_files.empty()) return;
		for (size_t i = 0; i < positions.size(); i++) {
			const Pull<float> pull = pullAt<float>(
					positions[i],
					[](const File& file, const WorldVector2& local) {
						return heightOn(*file.tile->heights, local);
					},
					[this](const File& file, const WorldVector2& local) {
						return borderDifference(file, local);
					});
			out[i] = pull.inside ? *pull.inside : out[i] + pull.mean * pull.strength;
		}
	}

	Vector4 ground(const WorldVector2& position, float height, const Vector3& normal) const {
		const auto weights = [this](const File& file, const WorldVector2& local) {
			return weightsOn(file.tile->look, local / m_cellSize);
		};
		const Pull<Vector4> pull = pullAt<Vector4>(position, weights, weights);
		if (pull.inside) return *pull.inside;
		TerrainSurfacePoint point;
		point.position = worldPosition(position);
		point.height = height;
		point.normal = normal;
		return mixExact(m_source.m_generator->groundWeights(point), pull.mean, pull.strength);
	}

   private:
	/** A terrain file within reach. */
	struct File {
		WorldVector2 corner;
		std::shared_ptr<const TerrainTile> tile;
		/** File minus generator along the edges z = 0, z = 1, x = 0, x = 1; made on demand. */
		mutable std::array<std::vector<float>, 4> differences;
	};

	template <typename Value>
	struct Pull {
		/** The file's own value, for a point it covers. */
		std::optional<Value> inside;
		/** Mean of the files' border values, and how strongly it applies (0 to 1). */
		Value mean{0.0f};
		float strength = 0.0f;
	};

	/** @param inside, border Value of a file at a local position inside it, or on its border. */
	template <typename Value, typename Inside, typename Border>
	Pull<Value> pullAt(const WorldVector2& position, Inside&& inside, Border&& border) const {
		Pull<Value> pull;
		const double reach = m_source.m_manifest.blendWidth;
		double total = 0.0;
		double nearest = reach;
		for (const File& file : m_files) {
			const WorldVector2 offset = position - file.corner;
			const WorldVector2 local = glm::clamp(offset, 0.0, m_cellSize);
			const double distance = glm::length(offset - local);
			if (distance <= m_cellSize * 1.0e-6) {
				pull.inside = inside(file, local);
				return pull;
			}
			if (distance >= reach) continue;
			const double share = (reach - distance) / distance;
			const double weight = share * share;
			pull.mean += border(file, local) * static_cast<float>(weight);
			total += weight;
			nearest = std::min(nearest, distance);
		}
		if (total <= 0.0) return pull;
		pull.mean /= static_cast<float>(total);
		const float t = static_cast<float>(nearest / reach);
		pull.strength = 1.0f - t * t * (3.0f - 2.0f * t);
		return pull;
	}

	WorldVector2 worldPosition(const WorldVector2& position) const {
		const WorldVector3& origin = m_source.m_manifest.grid.origin;
		return position + WorldVector2(origin.x, origin.z);
	}

	void generated(const std::vector<WorldVector2>& positions, float* out) const {
		std::vector<WorldVector2> world(positions.size());
		std::transform(positions.begin(), positions.end(), world.begin(),
				[this](const WorldVector2& position) { return worldPosition(position); });
		m_source.m_generator->heights(world.data(), world.size(), out);
		if (!std::all_of(out, out + world.size(), [](float h) { return std::isfinite(h); })) {
			throw std::runtime_error("the terrain generator returned a height that is not finite");
		}
	}

	float borderDifference(const File& file, const WorldVector2& local) const {
		const bool alongX = local.y <= 0.0 || local.y >= m_cellSize;
		const size_t edge = alongX ? (local.y <= 0.0 ? 0 : 1) : (local.x <= 0.0 ? 2 : 3);
		std::vector<float>& differences = file.differences[edge];
		const HeightField& heights = *file.tile->heights;
		const uint32_t count = heights.getWidth();
		const double spacing = m_cellSize / (count - 1);
		if (differences.empty()) {
			const double fixed = edge % 2 == 0 ? 0.0 : m_cellSize;
			std::vector<WorldVector2> positions;
			for (uint32_t i = 0; i < count; i++) {
				positions.push_back(alongX ? WorldVector2(i * spacing, fixed)
										   : WorldVector2(fixed, i * spacing));
				differences.push_back(heightOn(heights, positions.back()));
				positions.back() += file.corner;
			}
			std::vector<float> ground(count);
			generated(positions, ground.data());
			for (uint32_t i = 0; i < count; i++) differences[i] -= ground[i];
		}
		return interpolate((alongX ? local.x : local.y) / spacing, 0.0, count, 2,
				[&](int32_t i, int32_t) { return differences[static_cast<size_t>(i)]; });
	}

	const TerrainTileSource& m_source;
	double m_cellSize;
	std::vector<File> m_files;
};

std::shared_ptr<const TerrainTile> TerrainTileSource::Cache::get(
		const CellCoord& coord, const Build& build) {
	std::promise<std::shared_ptr<const TerrainTile>> promise;
	Result result;
	bool builds = false;
	{
		const std::lock_guard<std::mutex> lock(m_mutex);
		const auto found = m_index.find(coord);
		if (found != m_index.end()) {
			m_entries.splice(m_entries.begin(), m_entries, found->second);
			result = found->second->result;
		} else {
			builds = true;
			result = promise.get_future().share();
			m_entries.push_front({coord, result});
			m_index[coord] = m_entries.begin();
			if (m_entries.size() > m_capacity) {
				m_index.erase(m_entries.back().coord);
				m_entries.pop_back();
			}
		}
	}
	if (builds) {
		try {
			promise.set_value(build());
		} catch (...) {
			promise.set_exception(std::current_exception());
			// Forgotten, so a later request tries again.
			const std::lock_guard<std::mutex> lock(m_mutex);
			const auto found = m_index.find(coord);
			if (found != m_index.end()) {
				m_entries.erase(found->second);
				m_index.erase(found);
			}
		}
	}
	return result.get();
}

TerrainTileSource::TerrainTileSource(std::string directory, const WorldManifest& manifest,
		std::unique_ptr<const TerrainGenerator> generator)
	: m_directory(std::move(directory)),
	  m_manifest(manifest),
	  m_generator(std::move(generator)),
	  m_tiles(kRememberedTiles),
	  m_authoredTiles(kRememberedAuthoredTiles),
	  m_authoredHorizon(kRememberedHorizonFiles) {
	if (manifest.mode != WorldMode::Handmade && !m_generator) {
		throw std::invalid_argument("TerrainTileSource: this world needs a terrain generator");
	}
	const WorldGround& ground = m_manifest.ground;
	m_levels.push_back({1, manifest.terrain.loadRadius, ground.tileQuads, ground.splatSize,
			ground.look.chunkQuads});
	m_levels.push_back(
			{1, manifest.horizon.loadRadius, kHorizonQuads, kHorizonSplat, kHorizonQuads});
	if (manifest.mode == WorldMode::Handmade) return;
	uint32_t scale = 1;
	for (float radius : manifest.ringRadii) {
		scale *= kRingScale;
		m_levels.push_back({scale, radius, kRingQuads, kRingSplat, kRingQuads / kRingScale});
	}
}

TerrainTileSource::~TerrainTileSource() = default;

std::shared_ptr<const TerrainTileSource> TerrainTileSource::open(
		const std::string& directory, const WorldManifest& manifest) {
	std::unique_ptr<const TerrainGenerator> generator;
	if (manifest.mode != WorldMode::Handmade) {
		generator =
				TerrainGeneratorRegistry::create(manifest.generator, manifest.generatorParameters);
	}
	return std::make_shared<TerrainTileSource>(directory, manifest, std::move(generator));
}

WorldGrid TerrainTileSource::grid(size_t level) const {
	return {m_manifest.grid.origin, m_manifest.grid.cellSize * m_levels.at(level).cellScale};
}

bool TerrainTileSource::isAuthored(const CellCoord& coord, bool coarse) const {
	return (coarse ? m_manifest.horizon : m_manifest.terrain).cells.count(coord) != 0;
}

bool TerrainTileSource::hasCell(size_t level, const CellCoord& coord) const {
	return m_manifest.mode != WorldMode::Handmade || isAuthored(coord, level > 0);
}

std::shared_ptr<const TerrainTile> TerrainTileSource::authored(
		const CellCoord& coord, bool coarse) const {
	return (coarse ? m_authoredHorizon : m_authoredTiles).get(coord, [&] {
		auto tile = std::make_shared<TerrainTile>();
		tile->look = terrain_package::load(WorldManifest::cellPath(m_directory, coord,
				coarse ? WorldManifest::kHorizonSuffix : WorldManifest::kTerrainSuffix));
		tile->heights = terrain_package::heightField(tile->look);
		tile->look.heights = {};
		tile->look.apron = {};
		tile->authored = true;
		const HeightField& heights = *tile->heights;
		const format::TerrainFileData& look = m_manifest.ground.look;
		if (m_manifest.mode != WorldMode::Handmade &&
				(std::abs(heights.getSizeX() - m_manifest.grid.cellSize) > 1.0e-3 ||
						heights.getWidth() != heights.getDepth() ||
						(!coarse && (heights.getWidth() != m_manifest.ground.tileQuads + 1 ||
											tile->look.chunkQuads != look.chunkQuads ||
											tile->look.lodLevels != look.lodLevels)))) {
			throw std::runtime_error(
					"the terrain file's resolution differs from the world's ground");
		}
		return std::shared_ptr<const TerrainTile>(std::move(tile));
	});
}

std::shared_ptr<const TerrainTile> TerrainTileSource::tile(
		size_t level, const CellCoord& coord) const {
	if (!hasCell(level, coord)) {
		throw std::out_of_range("TerrainTileSource: cell " + std::to_string(coord.x) + "," +
								std::to_string(coord.z) + " has no ground");
	}
	const auto build = [&] {
		if (level > 1 || !isAuthored(coord, level > 0)) return generate(level, coord);
		const std::shared_ptr<const TerrainTile> file = authored(coord, level > 0);
		return m_manifest.mode == WorldMode::Blended ? surround(file, level, coord) : file;
	};
	return level == 0 ? m_tiles.get(coord, build) : build();
}

std::shared_ptr<const TerrainTile> TerrainTileSource::generate(
		size_t level, const CellCoord& coord) const {
	const uint32_t quads = m_levels.at(level).quads;
	const double spacing = grid(level).cellSize / quads;
	const auto positionOf = [&](int64_t x, int64_t z) {
		return WorldVector2((firstIndex(coord.x, quads) + x) * spacing,
				(firstIndex(coord.z, quads) + z) * spacing);
	};
	// The samples and the ring around them, row by row.
	const int64_t last = quads + 1;
	std::vector<WorldVector2> positions;
	positions.reserve(static_cast<size_t>((last + 2) * (last + 2)));
	for (int64_t z = -1; z <= last; z++) {
		for (int64_t x = -1; x <= last; x++) positions.push_back(positionOf(x, z));
	}
	const Surface surface(*this, positions.front(), positions.back(), level > 0);
	std::vector<float> all;
	surface.heights(positions, all);

	const auto at = [&](int64_t x, int64_t z) {
		return all[static_cast<size_t>((z + 1) * (last + 2) + x + 1)];
	};
	std::vector<float> samples;
	samples.reserve(static_cast<size_t>(last * last));
	std::vector<float> apron;
	for (int64_t z = 0; z < last; z++) {
		for (int64_t x = 0; x < last; x++) samples.push_back(at(x, z));
	}
	for (int64_t z : {int64_t{-1}, last}) {
		for (int64_t x = -1; x <= last; x++) apron.push_back(at(x, z));
	}
	for (int64_t x : {int64_t{-1}, last}) {
		for (int64_t z = 0; z < last; z++) apron.push_back(at(x, z));
	}
	const auto heights = HeightField::fromSamples(
			std::move(samples), quads + 1, quads + 1, static_cast<float>(spacing));
	heights->setApron(std::move(apron));

	auto tile = std::make_shared<TerrainTile>();
	tile->look = m_manifest.ground.look;
	tile->look.splatWidth = tile->look.splatHeight = m_levels[level].splatSize;
	tile->look.splat = generateSplat(surface, *heights, level, coord);
	if (level > 0) {
		tile->look.chunkQuads = m_levels[level].chunkQuads;
		tile->look.lodLevels = 1;
		tile->look.collision = 0;
		tile->look.castShadows = 0;
	}
	tile->heights = heights;
	return tile;
}

std::vector<uint8_t> TerrainTileSource::generateSplat(const Surface& surface,
		const HeightField& heights, size_t level, const CellCoord& coord) const {
	const uint32_t size = m_levels[level].splatSize;
	const double cellSize = grid(level).cellSize;
	const double step = cellSize / (size - 1);
	std::vector<uint8_t> splat(static_cast<size_t>(size) * size * 4);
	for (uint32_t y = 0; y < size; y++) {
		for (uint32_t x = 0; x < size; x++) {
			const WorldVector2 local(x * step, y * step);
			const WorldVector2 position((firstIndex(coord.x, size - 1) + x) * step,
					(firstIndex(coord.z, size - 1) + y) * step);
			const Vector4 weights = glm::max(
					surface.ground(position, heightOn(heights, local), normalOn(heights, local)),
					Vector4(0.0f));
			const float sum = weights.x + weights.y + weights.z + weights.w;
			if (!(sum > 0.0f) || !std::isfinite(sum)) {
				throw std::runtime_error("the terrain generator returned invalid ground weights");
			}
			TerrainSplatMap::quantize(
					weights / sum, &splat[(static_cast<size_t>(y) * size + x) * 4]);
		}
	}
	return splat;
}

std::shared_ptr<const TerrainTile> TerrainTileSource::surround(
		const std::shared_ptr<const TerrainTile>& file, size_t level,
		const CellCoord& coord) const {
	const int64_t side = file->heights->getWidth();
	const uint32_t quads = static_cast<uint32_t>(side - 1);
	const double spacing = grid(level).cellSize / quads;
	std::vector<WorldVector2> positions;
	const auto add = [&](int64_t x, int64_t z) {
		positions.emplace_back((firstIndex(coord.x, quads) + x) * spacing,
				(firstIndex(coord.z, quads) + z) * spacing);
	};
	for (int64_t z : {int64_t{-1}, side}) {
		for (int64_t x = -1; x <= side; x++) add(x, z);
	}
	for (int64_t x : {int64_t{-1}, side}) {
		for (int64_t z = 0; z < side; z++) add(x, z);
	}
	const Surface surface(*this, positions.front(),
			positions.front() + WorldVector2((side + 1) * spacing), level > 0);
	std::vector<float> apron;
	surface.heights(positions, apron);
	auto heights = std::make_shared<HeightField>(*file->heights);
	heights->setApron(std::move(apron));
	auto tile = std::make_shared<TerrainTile>(*file);
	tile->heights = std::move(heights);
	return tile;
}

double TerrainTileSource::heightAt(double worldX, double worldZ) const {
	const WorldGrid& grid = m_manifest.grid;
	const WorldVector3 position(worldX, 0.0, worldZ);
	const CellCoord coord = grid.cellAt(position);
	const WorldVector3 local = position - grid.cellOrigin(coord);
	if (hasCell(0, coord) && !isAuthored(coord, false)) {
		// Only the four samples around the point: a whole tile takes far longer.
		const uint32_t quads = m_levels.front().quads;
		const double spacing = grid.cellSize / quads;
		std::vector<WorldVector2> corners;
		interpolate(local.x / spacing, local.z / spacing, quads + 1, quads + 1,
				[&](int32_t x, int32_t z) {
					corners.emplace_back((firstIndex(coord.x, quads) + x) * spacing,
							(firstIndex(coord.z, quads) + z) * spacing);
					return 0.0f;
				});
		const auto [low, high] = std::minmax_element(corners.begin(), corners.end(),
				[](const WorldVector2& a, const WorldVector2& b) { return a.x + a.y < b.x + b.y; });
		std::vector<float> samples;
		Surface(*this, *low, *high, false).heights(corners, samples);
		return grid.origin.y + interpolate(local.x / spacing, local.z / spacing, quads + 1, quads + 1,
									   [&](int32_t x, int32_t z) {
										   const WorldVector2 at(
												   (firstIndex(coord.x, quads) + x) * spacing,
												   (firstIndex(coord.z, quads) + z) * spacing);
										   return samples[static_cast<size_t>(
												   std::find(corners.begin(), corners.end(), at) -
												   corners.begin())];
									   });
	}
	return grid.origin.y + tile(0, coord)->heights->getHeightAt(
								   static_cast<float>(local.x), static_cast<float>(local.z));
}

}  // namespace bird
