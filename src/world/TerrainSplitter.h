#ifndef BIRD_WORLD_TERRAINSPLITTER_H
#define BIRD_WORLD_TERRAINSPLITTER_H

#include <cstdint>
#include <string>

#include "../terrain/TerrainFormat.h"
#include "../util/Math.h"
#include "WorldManifest.h"

namespace bird::terrain_splitter {

/** How a terrain is cut into world cells. */
struct Settings {
	/** Height samples between tile borders: a multiple of the chunk size. */
	uint32_t tileQuads = 256;
	/** Quads along a horizon tile's edge (a power of two dividing tileQuads). */
	uint32_t horizonQuads = 16;
	/** Texels along a horizon tile's splat map. */
	uint32_t horizonSplat = 33;
	/**
	 * Surrounds the terrain with ground of the "noise" generator, at the mean
	 * height of the terrain's border. An existing world keeps its generator.
	 */
	bool surround = false;
};

/**
 * Cuts one tile. Neighboring tiles repeat the samples and texels on their
 * common border exactly and know each other's next samples (the apron), so
 * heights, normals and layer blending meet without a seam.
 *
 * @param step Keeps every step-th height sample.
 * @param splatSize Texels along the tile's splat map.
 * @throws std::invalid_argument when the tile does not fit the terrain.
 */
format::TerrainFileData cutTile(const format::TerrainFileData& terrain, uint32_t tileX,
		uint32_t tileZ, uint32_t tileQuads, uint32_t step, uint32_t splatSize);

/**
 * Writes a terrain as a streamed world: terrain and horizon tiles, and the
 * manifest, into a directory (created when missing). Existing tiles are
 * replaced; an existing manifest keeps its objects and foliage rules.
 *
 * @param origin World position of the terrain's (0, 0) corner.
 * @return The manifest written.
 * @throws std::invalid_argument when the terrain is not a whole number of tiles.
 * @throws std::runtime_error when a file cannot be written.
 */
WorldManifest splitToDirectory(const format::TerrainFileData& terrain, const WorldVector3& origin,
		const std::string& directory, const Settings& settings = {});

}  // namespace bird::terrain_splitter

#endif	// BIRD_WORLD_TERRAINSPLITTER_H
