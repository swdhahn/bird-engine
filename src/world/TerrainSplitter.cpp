#include "TerrainSplitter.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace bird::terrain_splitter {

namespace {

double meanBorderHeight(const format::TerrainFileData& terrain) {
	double sum = 0.0;
	size_t count = 0;
	for (uint32_t z = 0; z < terrain.depth; z++) {
		const bool edgeRow = z == 0 || z == terrain.depth - 1;
		for (uint32_t x = 0; x < terrain.width; x += edgeRow ? 1 : terrain.width - 1) {
			sum += terrain.heights[static_cast<size_t>(z) * terrain.width + x];
			count++;
		}
	}
	const double range = static_cast<double>(terrain.maxHeight) - terrain.minHeight;
	return terrain.minHeight + sum / static_cast<double>(count) / 65535.0 * range;
}

/** Bilinear sample of one splat channel at a fractional texel position. */
uint8_t sampleSplat(const format::TerrainFileData& terrain, double x, double y, uint32_t channel) {
	const uint32_t x0 = static_cast<uint32_t>(x);
	const uint32_t y0 = static_cast<uint32_t>(y);
	const uint32_t x1 = std::min(x0 + 1, terrain.splatWidth - 1);
	const uint32_t y1 = std::min(y0 + 1, terrain.splatHeight - 1);
	const auto texel = [&](uint32_t tx, uint32_t ty) {
		return static_cast<double>(
				terrain.splat[(static_cast<size_t>(ty) * terrain.splatWidth + tx) * 4 + channel]);
	};
	const double fx = x - x0;
	const double fy = y - y0;
	const double top = texel(x0, y0) * (1.0 - fx) + texel(x1, y0) * fx;
	const double bottom = texel(x0, y1) * (1.0 - fx) + texel(x1, y1) * fx;
	return static_cast<uint8_t>(std::lround(top * (1.0 - fy) + bottom * fy));
}

}  // namespace

format::TerrainFileData cutTile(const format::TerrainFileData& terrain, uint32_t tileX,
		uint32_t tileZ, uint32_t tileQuads, uint32_t step, uint32_t splatSize) {
	const uint32_t tilesX = tileQuads > 0 ? (terrain.width - 1) / tileQuads : 0;
	const uint32_t tilesZ = tileQuads > 0 ? (terrain.depth - 1) / tileQuads : 0;
	if (tileX >= tilesX || tileZ >= tilesZ || step == 0 || tileQuads % step != 0 || splatSize < 2) {
		throw std::invalid_argument("terrain_splitter::cutTile: the tile does not fit the terrain");
	}
	const int64_t side = tileQuads / step + 1;
	const auto height = [&](int64_t x, int64_t z) {
		const int64_t column = static_cast<int64_t>(tileX) * tileQuads + x * step;
		const int64_t row = static_cast<int64_t>(tileZ) * tileQuads + z * step;
		return terrain
				.heights[static_cast<size_t>(std::clamp<int64_t>(row, 0, terrain.depth - 1)) *
								 terrain.width +
						 static_cast<size_t>(std::clamp<int64_t>(column, 0, terrain.width - 1))];
	};
	format::TerrainFileData tile = terrain;
	tile.width = tile.depth = static_cast<uint32_t>(side);
	tile.spacing = terrain.spacing * static_cast<float>(step);
	tile.heights.clear();
	for (int64_t z = 0; z < side; z++) {
		for (int64_t x = 0; x < side; x++) tile.heights.push_back(height(x, z));
	}
	tile.apron.clear();
	for (int64_t z : {int64_t{-1}, side}) {
		for (int64_t x = -1; x <= side; x++) tile.apron.push_back(height(x, z));
	}
	for (int64_t x : {int64_t{-1}, side}) {
		for (int64_t z = 0; z < side; z++) tile.apron.push_back(height(x, z));
	}
	tile.splatWidth = tile.splatHeight = splatSize;
	tile.splat.clear();
	// The position of a texel depends only on its index along the whole world,
	// so tiles compute identical texels on a common border.
	const auto position = [splatSize](uint32_t tileIndex, uint32_t texel, uint32_t tiles,
								  uint32_t texels) {
		const double index = static_cast<double>(tileIndex) * (splatSize - 1) + texel;
		return index * (texels - 1) / (static_cast<double>(tiles) * (splatSize - 1));
	};
	for (uint32_t y = 0; y < splatSize; y++) {
		for (uint32_t x = 0; x < splatSize; x++) {
			for (uint32_t channel = 0; channel < 4; channel++) {
				tile.splat.push_back(
						sampleSplat(terrain, position(tileX, x, tilesX, terrain.splatWidth),
								position(tileZ, y, tilesZ, terrain.splatHeight), channel));
			}
		}
	}
	return tile;
}

WorldManifest splitToDirectory(const format::TerrainFileData& terrain, const WorldVector3& origin,
		const std::string& directory, const Settings& settings) {
	const uint32_t quads = settings.tileQuads;
	const auto powerOfTwo = [](uint32_t value) { return value >= 2 && (value & (value - 1)) == 0; };
	if (terrain.chunkQuads == 0 || quads < 2 || quads % terrain.chunkQuads != 0 ||
			(terrain.width - 1) % quads != 0 || (terrain.depth - 1) % quads != 0) {
		throw std::invalid_argument(
				"terrain_splitter: tiles must be whole chunks, and the terrain (tiles * " +
				std::to_string(quads) + " + 1) samples per axis");
	}
	if (!powerOfTwo(settings.horizonQuads) || quads % settings.horizonQuads != 0) {
		throw std::invalid_argument(
				"terrain_splitter: horizonQuads must be a power of two dividing tileQuads");
	}
	const uint32_t tilesX = (terrain.width - 1) / quads;
	const uint32_t tilesZ = (terrain.depth - 1) / quads;
	// Keep the splat resolution: enough texels per tile for the finer axis.
	const uint32_t splatSize = std::max((terrain.splatWidth - 1 + tilesX - 1) / tilesX,
									   (terrain.splatHeight - 1 + tilesZ - 1) / tilesZ) +
							   1;
	std::filesystem::create_directories(std::filesystem::path(directory) / "cells");

	WorldManifest manifest;
	const std::string manifestPath = directory + "/" + WorldManifest::kFileName;
	if (std::ifstream existing(manifestPath, std::ios::binary); existing.is_open()) {
		manifest = WorldManifest::parse(
				std::string(std::istreambuf_iterator<char>(existing), {}), manifestPath);
	}
	manifest.grid.origin = origin;
	manifest.grid.cellSize = static_cast<double>(quads) * terrain.spacing;
	manifest.terrain.cells.clear();
	for (uint32_t z = 0; z < tilesZ; z++) {
		for (uint32_t x = 0; x < tilesX; x++) {
			const CellCoord coord{static_cast<int32_t>(x), static_cast<int32_t>(z)};
			format::writeTerrainFile(
					WorldManifest::cellPath(directory, coord, WorldManifest::kTerrainSuffix),
					cutTile(terrain, x, z, quads, 1, std::max(splatSize, 2u)));
			format::TerrainFileData horizon = cutTile(
					terrain, x, z, quads, quads / settings.horizonQuads, settings.horizonSplat);
			horizon.chunkQuads = settings.horizonQuads;
			horizon.lodLevels = 1;
			horizon.collision = 0;
			horizon.castShadows = 0;
			format::writeTerrainFile(
					WorldManifest::cellPath(directory, coord, WorldManifest::kHorizonSuffix),
					horizon);
			manifest.terrain.cells.insert(coord);
		}
	}
	manifest.horizon.cells = manifest.terrain.cells;
	if (settings.surround || manifest.mode != WorldMode::Handmade) {
		const bool hasGenerator = manifest.mode != WorldMode::Handmade;
		JsonValue parameters = manifest.generatorParameters;
		if (!hasGenerator) parameters.set("baseHeight", meanBorderHeight(terrain));
		manifest.makeInfinite(hasGenerator ? manifest.generator : "noise", std::move(parameters));
		manifest.ground.tileQuads = quads;
		manifest.ground.splatSize = std::max(splatSize, 2u);
		manifest.ground.look = terrain;
		manifest.ground.look.heights = {};
		manifest.ground.look.apron = {};
		manifest.ground.look.splat = {};
	}
	std::ofstream out(manifestPath, std::ios::binary | std::ios::trunc);
	out << manifest.toJson();
	out.close();
	if (!out) throw std::runtime_error("terrain_splitter: cannot write " + manifestPath);
	return manifest;
}

}  // namespace bird::terrain_splitter
