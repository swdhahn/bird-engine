#ifndef BIRD_BUILDTOOLS_WORLDMAP_H
#define BIRD_BUILDTOOLS_WORLDMAP_H

#include <cstdint>
#include <optional>
#include <string>

#include "../terrain/TerrainGenerator.h"

/** Draws the generated ground of a streamed world as a picture. */
namespace bird::world_map {

struct Settings {
	/** Edge of the square shown, in meters. */
	double size = 20000.0;
	/** Edge of the picture, in [16, 8192]. */
	int pixels = 1000;
	/** World position in the middle. */
	WorldVector2 center{0.0};
	/** Replaces the seed the world names. */
	std::optional<uint32_t> seed;
};

/**
 * Writes a BMP picture with north (-Z) at the top: a color for each biome,
 * shaded by slope, with blue seas, rivers and lakes and a cross on the origin.
 * Terrain files are not shown.
 *
 * @param directory Holds world.bird.json.
 * @return A line of numbers: the middle's biome and height, and the shares of
 *         water and of each biome.
 * @throws std::runtime_error when the world cannot be read or the picture not
 *         written; std::invalid_argument for settings out of range.
 */
std::string draw(
		const std::string& directory, const std::string& picture, const Settings& settings);

}  // namespace bird::world_map

#endif	// BIRD_BUILDTOOLS_WORLDMAP_H
