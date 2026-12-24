#ifndef BIRD_FOLIAGE_TYPES_H
#define BIRD_FOLIAGE_TYPES_H

#include <cstddef>
#include <cstdint>

#include "../util/Constants.h"
#include "../util/Math.h"

namespace bird {

/**
 * Floats per instance in FoliageSystem::addInstances and getInstances:
 * x, y, z, yaw (radians), scale, tint (0..1), ground alignment (0..1), reserved.
 */
constexpr uint32_t FOLIAGE_INSTANCE_FLOATS = 8;

/** Sentinel level of detail for the impostor band of a draw. */
constexpr uint8_t FOLIAGE_IMPOSTOR_LOD = 0xFFu;

/** Maximum mesh levels of detail per prototype. */
constexpr uint32_t FOLIAGE_MAX_LODS = 6;

/** Maximum FoliageInteractor spheres uploaded to shaders per frame. */
constexpr uint32_t FOLIAGE_MAX_INTERACTORS = 16;

/** One placed plant, as the CPU keeps it. */
struct BIRD_NO_EXPORT FoliageInstance {
	Vector3 position{0.0f};
	/** Orientation: yaw about +Y, optionally tilted toward the ground normal. */
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	float scale = 1.0f;
	/** Color variation in [0, 1]; the shader blends toward a darker, warmer tint. */
	float tint = 0.5f;
	/** Stable id within the prototype; also seeds rank, phase and stiffness. */
	uint32_t id = 0;
	/** Hash of id in [0, 1): instances of a chunk are stored sorted by rank. */
	float rank = 0.0f;
	/**
	 * A number in (0, 1] of the game's own, which its vertex shader reads with
	 * foliageOwnNumber(); 0 for none. Not saved with a world.
	 */
	float own = 0.0f;
};

/**
 * The 32-byte GPU record of an instance (attribute locations 7 to 10).
 * Layout is part of the shader contract in include/foliage_vertex.glsl.
 */
struct BIRD_NO_EXPORT FoliageInstanceGpu {
	/** World position (location 7, 3 x float32). */
	float position[3];
	/** Rotation quaternion x, y, z, w (location 8, 4 x snorm16). */
	int16_t rotation[4];
	/** Scale and rank (location 9, 2 x float16). */
	uint16_t scaleRank[2];
	/**
	 * Tint, sway phase, stiffness, variant (location 10, 4 x unorm8). An
	 * instance's own number takes the bytes of phase and stiffness.
	 */
	uint8_t variation[4];
	/** Instance id (not read by shaders; picking and debugging). */
	uint32_t id;
};
static_assert(sizeof(FoliageInstanceGpu) == 32, "foliage instance record must stay 32 bytes");
static_assert(offsetof(FoliageInstanceGpu, rotation) == 12, "foliage record layout drift");
static_assert(offsetof(FoliageInstanceGpu, scaleRank) == 20, "foliage record layout drift");
static_assert(offsetof(FoliageInstanceGpu, variation) == 24, "foliage record layout drift");

namespace foliage {

/**
 * Deterministic hash of an instance id to [0, 1) (PCG output permutation).
 * The rank orders a chunk's instances so any prefix is a uniform subset.
 */
BIRD_NO_EXPORT float rankFromId(uint32_t id);

/** A second, independent hash of an id to [0, 1) (sway phase, stiffness). */
BIRD_NO_EXPORT float hashToUnit(uint32_t id, uint32_t salt);

/** IEEE-754 binary16 from a float (round to nearest even, saturating). */
BIRD_NO_EXPORT uint16_t floatToHalf(float value);

/** Float from IEEE-754 binary16. */
BIRD_NO_EXPORT float halfToFloat(uint16_t half);

/** Packs an instance into its 32-byte GPU record. */
BIRD_NO_EXPORT FoliageInstanceGpu pack(const FoliageInstance& instance);

/**
 * Builds an instance from the eight-float public layout
 * (x, y, z, yaw, scale, tint, alignment, own number), aligning toward a
 * ground normal by the alignment fraction.
 *
 * @throws std::invalid_argument when a value is not finite or scale <= 0.
 */
BIRD_NO_EXPORT FoliageInstance fromFloats(
		const float* values, const Vector3& groundNormal, uint32_t id);

/** Writes an instance back to the eight-float layout (yaw recovered from rotation). */
BIRD_NO_EXPORT void toFloats(const FoliageInstance& instance, float* out);

}  // namespace foliage

}  // namespace bird

#endif	// BIRD_FOLIAGE_TYPES_H
