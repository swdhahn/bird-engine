#ifndef BIRD_IMPOSTOR_ATLAS_H
#define BIRD_IMPOSTOR_ATLAS_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../util/Constants.h"
#include "../util/Math.h"
#include "FoliagePrototype.h"

namespace bird {

class Texture;

/**
 * A baked impostor: views of a prototype's level 0 rendered into a grid of
 * frames, as albedo (sRGB, alpha coverage) and normal (object space,
 * octahedral) atlases. Frames capture an orthographic square of side
 * 2 * radius centered on center, in the prototype's local space.
 */
struct BIRD_NO_EXPORT ImpostorAtlas {
	FoliageImpostorMode mode = FoliageImpostorMode::Billboard;
	/** Frames along each side of the square frame grid. */
	uint32_t framesPerSide = 4;
	/** Pixels along each side of one frame. */
	uint32_t frameSize = 128;
	/** Center of the capture sphere, prototype local space. */
	Vector3 center{0.0f};
	/** Radius of the capture sphere (half the frame's world-space side). */
	float radius = 1.0f;
	/** RGBA8 albedo pixels, rows bottom to top, atlasSize() squared. */
	std::vector<uint8_t> albedo;
	/** RGBA8: octahedral object-space normal (xy), roughness (z), coverage (w). */
	std::vector<uint8_t> normal;
	/** GPU copies, created by the renderer. */
	std::shared_ptr<Texture> albedoTexture;
	std::shared_ptr<Texture> normalTexture;

	uint32_t atlasSize() const {
		return framesPerSide * frameSize;
	}
};

namespace impostor {

/** Frames per side of a mode's grid: 4 for billboards (16 azimuths), 8 for octahedral. */
BIRD_NO_EXPORT uint32_t framesPerSide(FoliageImpostorMode mode);

/**
 * Unit direction, in prototype local space, from the object toward the
 * camera that captured frame (x, y) of the grid.
 * @throws std::invalid_argument for FoliageImpostorMode::None.
 */
BIRD_NO_EXPORT Vector3 frameDirection(FoliageImpostorMode mode, uint32_t x, uint32_t y);

/** Upper-hemisphere octahedral encoding of a direction (y up) into [0, 1]^2. */
BIRD_NO_EXPORT Vector2 hemiOctEncode(const Vector3& direction);

/** Inverse of hemiOctEncode. */
BIRD_NO_EXPORT Vector3 hemiOctDecode(const Vector2& uv);

/** Cache file next to a model: <model>.impostor.<mode><frameSize>.bird. */
BIRD_NO_EXPORT std::string cachePath(
		const std::string& modelPath, FoliageImpostorMode mode, uint32_t frameSize);

/**
 * Writes an atlas (BIMP format, version 1, little-endian).
 * @throws std::runtime_error when the file cannot be written.
 */
BIRD_NO_EXPORT void writeFile(const std::string& path, const ImpostorAtlas& atlas);

/** Reads an atlas; empty when the file is missing, truncated or of another version. */
BIRD_NO_EXPORT std::optional<ImpostorAtlas> readFile(const std::string& path);

/** The atlas an earlier bake of a prototype left beside its model, or null. */
BIRD_NO_EXPORT std::shared_ptr<ImpostorAtlas> readCached(const FoliagePrototype& prototype);
/** Where a prototype's atlas is cached; empty for one without a model file. */
BIRD_NO_EXPORT std::string cachePath(const FoliagePrototype& prototype);
/**
 * Writes an atlas to its cachePath(), so the next start need not bake. Logs
 * a failure. Does nothing for an empty path.
 */
BIRD_NO_EXPORT void writeCached(const std::string& path, const ImpostorAtlas& atlas);

/** An atlas with a prototype's capture settings, and pixels to be filled in. */
BIRD_NO_EXPORT std::shared_ptr<ImpostorAtlas> createAtlas(const FoliagePrototype& prototype);
/** View-projection that captures frame (x, y) of an atlas. */
BIRD_NO_EXPORT Matrix4 frameViewProjection(const ImpostorAtlas& atlas, uint32_t x, uint32_t y);
/** Creates the textures of an atlas from its pixels unless they exist. */
BIRD_NO_EXPORT void createTextures(ImpostorAtlas& atlas);

}  // namespace impostor

}  // namespace bird

#endif	// BIRD_IMPOSTOR_ATLAS_H
